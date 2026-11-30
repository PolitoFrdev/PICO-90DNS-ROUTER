#include "dnsproxy.h"

#include <stdio.h>
#include <string.h>

#include "lwip/udp.h"
#include "lwip/ip4_addr.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"

#include "pico/time.h"

/* DNS relay configuration. */
#define DNS_PROXY_SLOTS       8
#define DNS_PROXY_TIMEOUT_MS  6000

/* 90DNS upstream servers. */
#define DNS1_A 163
#define DNS1_B 172
#define DNS1_C 141
#define DNS1_D 219

#define DNS2_A 207
#define DNS2_B 246
#define DNS2_C 121
#define DNS2_D 77

typedef struct {
    u8_t used;
    struct udp_pcb *pcb;

    ip_addr_t client;
    u16_t client_port;

    u8_t dns_id[2];
    u32_t started;
} dns_slot_t;

static struct netif *ap_netif = NULL;
static struct netif *sta_netif = NULL;

static struct udp_pcb *ap_pcb = NULL;

static ip_addr_t dns_servers[2];

static dns_slot_t slots[DNS_PROXY_SLOTS];


/* ---------------------------------------------------------
   RELEASE A REQUEST SLOT
   --------------------------------------------------------- */

static void slot_release(dns_slot_t *slot)
{
    struct udp_pcb *pcb;

    if (slot == NULL)
        return;

    pcb = slot->pcb;

    slot->used = 0;
    slot->pcb = NULL;

    if (pcb != NULL) {
        udp_recv(pcb, NULL, NULL);
        udp_remove(pcb);
    }
}


/* ---------------------------------------------------------
   IDENTIFY UPSTREAM DNS REPLIES FOR NAT
   --------------------------------------------------------- */

int dnsproxy_is_upstream_reply(
    u32_t src_ip,
    u16_t src_port,
    u32_t dst_ip,
    u16_t dst_port)
{
    int server_match = 0;

    if (src_port != 53)
        return 0;

    if (sta_netif == NULL)
        return 0;

    if (src_ip == ip4_addr_get_u32(
            ip_2_ip4(&dns_servers[0])) ||
        src_ip == ip4_addr_get_u32(
            ip_2_ip4(&dns_servers[1]))) {
        server_match = 1;
    }

    if (!server_match)
        return 0;

    if (dst_ip != ip4_addr_get_u32(
            netif_ip4_addr(sta_netif)))
        return 0;

    for (int i = 0; i < DNS_PROXY_SLOTS; i++) {
        if (slots[i].used &&
            slots[i].pcb != NULL &&
            slots[i].pcb->local_port == dst_port) {
            return 1;
        }
    }

    return 0;
}


/* ---------------------------------------------------------
   RECEIVE UPSTREAM DNS REPLIES
   --------------------------------------------------------- */

static void upstream_recv(
    void *arg,
    struct udp_pcb *pcb,
    struct pbuf *p,
    const ip_addr_t *addr,
    u16_t port)
{
    dns_slot_t *slot = (dns_slot_t *)arg;

    u8_t header[12];
    err_t result;

    (void)pcb;

    if (p == NULL)
        return;

    if (slot == NULL || !slot->used) {
        pbuf_free(p);
        return;
    }

    /* Verify the sender. */
    if (port != 53 ||
        (!ip_addr_cmp(addr, &dns_servers[0]) &&
         !ip_addr_cmp(addr, &dns_servers[1]))) {
        pbuf_free(p);
        return;
    }

    /* Verify the DNS packet size. */
    if (p->tot_len < sizeof(header) ||
        pbuf_copy_partial(
            p, header, sizeof(header), 0
        ) != sizeof(header)) {
        pbuf_free(p);
        return;
    }

    /* Verify the request identifier. */
    if (header[0] != slot->dns_id[0] ||
        header[1] != slot->dns_id[1]) {
        pbuf_free(p);
        return;
    }

    /* The QR bit must indicate a response. */
    if (!(header[2] & 0x80)) {
        pbuf_free(p);
        return;
    }

    /* Return the response to the client on the AP network. */
    result = udp_sendto_if(
        ap_pcb,
        p,
        &slot->client,
        slot->client_port,
        ap_netif
    );

    printf(
        "[DNS] Response sent to client, result=%d\n",
        result
    );

    pbuf_free(p);

    slot_release(slot);
}


/* ---------------------------------------------------------
   RECEIVE DNS REQUESTS FROM CLIENTS
   --------------------------------------------------------- */

static void client_recv(
    void *arg,
    struct udp_pcb *pcb,
    struct pbuf *p,
    const ip_addr_t *addr,
    u16_t port)
{
    dns_slot_t *slot = NULL;

    struct udp_pcb *upstream_pcb = NULL;

    ip_addr_t local_ip;

    u8_t header[12];

    err_t result;

    (void)arg;
    (void)pcb;

    if (p == NULL)
        return;

    printf(
        "[DNS] Request received from client, port=%u\n",
        port
    );

    /* Only IPv4 requests are supported. */
    if (!IP_IS_V4(addr)) {
        printf("[DNS] Ignoring IPv6 client.\n");
        pbuf_free(p);
        return;
    }

    /* Verify the DNS header. */
    if (p->tot_len < sizeof(header) ||
        pbuf_copy_partial(
            p, header, sizeof(header), 0
        ) != sizeof(header)) {
        printf("[DNS] Invalid DNS packet.\n");
        pbuf_free(p);
        return;
    }

    /* QR = 1 means that this is already a response. */
    if (header[2] & 0x80) {
        pbuf_free(p);
        return;
    }

    /* Verify the station connection. */
    if (sta_netif == NULL ||
        ip4_addr_isany(netif_ip4_addr(sta_netif))) {
        printf("[DNS] Station interface has no IP address.\n");
        pbuf_free(p);
        return;
    }

    /* Find an available request slot. */
    for (int i = 0; i < DNS_PROXY_SLOTS; i++) {
        if (!slots[i].used) {
            slot = &slots[i];
            break;
        }
    }

    if (slot == NULL) {
        printf("[DNS] Request table is full.\n");
        pbuf_free(p);
        return;
    }

    memset(slot, 0, sizeof(*slot));

    slot->used = 1;

    ip_addr_copy(slot->client, *addr);

    slot->client_port = port;

    slot->dns_id[0] = header[0];
    slot->dns_id[1] = header[1];

    slot->started = (u32_t)
        to_ms_since_boot(get_absolute_time());

    /* Create the upstream UDP PCB. */
    upstream_pcb = udp_new_ip_type(IPADDR_TYPE_V4);

    if (upstream_pcb == NULL) {
        printf("[DNS] Unable to create the UDP PCB.\n");
        slot_release(slot);
        pbuf_free(p);
        return;
    }

    slot->pcb = upstream_pcb;

    /* Bind to an ephemeral local port on the station interface. */
    ip_addr_copy_from_ip4(
        local_ip,
        *netif_ip4_addr(sta_netif)
    );

    result = udp_bind(
        upstream_pcb,
        &local_ip,
        0
    );

    if (result != ERR_OK) {
        printf("[DNS] udp_bind failed: %d\n", result);
        slot_release(slot);
        pbuf_free(p);
        return;
    }

    /* Force use of the station interface. */
    udp_bind_netif(upstream_pcb, sta_netif);

    /* Register the receive callback. */
    udp_recv(
        upstream_pcb,
        upstream_recv,
        slot
    );

    /* Send to the primary 90DNS server. */
    result = udp_sendto_if(
        upstream_pcb,
        p,
        &dns_servers[0],
        53,
        sta_netif
    );

    printf(
        "[DNS] Client port=%u -> upstream DNS, result=%d\n",
        port,
        result
    );

    pbuf_free(p);

    if (result != ERR_OK) {
        printf("[DNS] Upstream transmission failed.\n");
        slot_release(slot);
    }
}


/* ---------------------------------------------------------
   INITIALIZE THE DNS RELAY
   --------------------------------------------------------- */

int dnsproxy_init(
    struct netif *ap,
    struct netif *sta)
{
    ip_addr_t ap_ip;

    err_t result;

    if (ap == NULL || sta == NULL)
        return -1;

    ap_netif = ap;
    sta_netif = sta;

    memset(slots, 0, sizeof(slots));

    /* Configure the 90DNS server addresses. */
    IP_ADDR4(
        &dns_servers[0],
        DNS1_A, DNS1_B, DNS1_C, DNS1_D
    );

    IP_ADDR4(
        &dns_servers[1],
        DNS2_A, DNS2_B, DNS2_C, DNS2_D
    );

    /* Remove an old PCB if this is a reinitialization. */
    if (ap_pcb != NULL) {
        udp_recv(ap_pcb, NULL, NULL);
        udp_remove(ap_pcb);
        ap_pcb = NULL;
    }

    /* Create the local DNS server. */
    ap_pcb = udp_new_ip_type(IPADDR_TYPE_V4);

    if (ap_pcb == NULL) {
        printf("[DNS] Unable to create the AP PCB.\n");
        return -2;
    }

    ip_addr_copy_from_ip4(
        ap_ip,
        *netif_ip4_addr(ap_netif)
    );

    /* Listen on 192.168.4.1, UDP port 53. */
    result = udp_bind(
        ap_pcb,
        &ap_ip,
        53
    );

    if (result != ERR_OK) {
        printf("[DNS] Port 53 bind failed: %d\n", result);

        udp_remove(ap_pcb);
        ap_pcb = NULL;

        return -3;
    }

    udp_bind_netif(ap_pcb, ap_netif);

    udp_recv(
        ap_pcb,
        client_recv,
        NULL
    );

    printf("[DNS] DNS relay active.\n");
    printf("[DNS] AP listener: UDP 53.\n");
    printf("[DNS] Primary upstream DNS: 163.172.141.219.\n");
    printf("[DNS] Secondary upstream DNS: 207.246.121.77.\n");

    return 0;
}


/* ---------------------------------------------------------
   HANDLE REQUEST TIMEOUTS
   --------------------------------------------------------- */

void dnsproxy_poll(void)
{
    u32_t now = (u32_t)
        to_ms_since_boot(get_absolute_time());

    for (int i = 0; i < DNS_PROXY_SLOTS; i++) {

        if (!slots[i].used)
            continue;

        if ((u32_t)(now - slots[i].started) >
            DNS_PROXY_TIMEOUT_MS) {

            printf(
                "[DNS] Request timeout, client port=%u\n",
                slots[i].client_port
            );

            slot_release(&slots[i]);
        }
    }
}
