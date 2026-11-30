
#include "nat.h"
#include "dnsproxy.h"

#include <stdio.h>
#include <string.h>

#include "lwip/def.h"
#include "lwip/ip4.h"
#include "lwip/ip4_addr.h"
#include "lwip/prot/ip.h"
#include "lwip/prot/tcp.h"
#include "lwip/prot/udp.h"
#include "lwip/inet_chksum.h"
#include "lwip/sys.h"

#define NAT_TABLE_SIZE 128
#define NAT_PORT_FIRST 40000
#define NAT_PORT_LAST 60000
#define NAT_UDP_TIMEOUT 60000
#define NAT_TCP_TIMEOUT 300000

typedef struct {
    u8_t used;
    u8_t proto;
    u32_t client_ip;
    u32_t remote_ip;
    u16_t client_port;
    u16_t remote_port;
    u16_t mapped_port;
    u32_t last_seen;
} nat_entry_t;

static nat_entry_t table[NAT_TABLE_SIZE];
static struct netif *ap_netif;
static struct netif *sta_netif;
static u16_t next_port = NAT_PORT_FIRST;

/* ---------- CHECKSUMS ---------- */

static u16_t replace16(u16_t checksum, u16_t oldv, u16_t newv)
{
    u32_t sum = (u32_t)(~lwip_ntohs(checksum) & 0xffff);
    sum += (u32_t)(~oldv & 0xffff);
    sum += newv;

    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);

    return lwip_htons((u16_t)~sum);
}
static u16_t replace_addr(
    u16_t checksum,
    const u8_t *old_addr,
    const u8_t *new_addr)
{
    for (int i = 0; i < 4; i += 2) {
        u16_t oldv = ((u16_t)old_addr[i] << 8) | old_addr[i + 1];
        u16_t newv = ((u16_t)new_addr[i] << 8) | new_addr[i + 1];
        checksum = replace16(checksum, oldv, newv);
    }
    return checksum;
}

/* Recalcule le checksum TCP/UDP sur le paquet complet apres traduction. */
static int recalc_transport_checksum(
    struct pbuf *p,
    u16_t ihl,
    u16_t total,
    u8_t proto,
    u16_t checksum_offset,
    const ip4_addr_t *src,
    const ip4_addr_t *dest)
{
    u16_t zero = 0;
    u16_t checksum;

    if (pbuf_take_at(p, &zero, sizeof(zero),
                     (u16_t)(ihl + checksum_offset)) != ERR_OK)
        return -1;

    if (pbuf_remove_header(p, ihl) != 0)
        return -1;

    checksum = inet_chksum_pseudo(
        p,
        proto,
        (u16_t)(total - ihl),
        src,
        dest
    );

    if (pbuf_add_header(p, ihl) != 0)
        return -1;

    if (proto == IP_PROTO_UDP && checksum == 0)
        checksum = 0xFFFF;

    if (pbuf_take_at(p, &checksum, sizeof(checksum),
                     (u16_t)(ihl + checksum_offset)) != ERR_OK)
        return -1;

    return 0;
}
/* ---------- TABLE ---------- */

static void expire_entries(void)
{
    u32_t now = sys_now();

    for (int i = 0; i < NAT_TABLE_SIZE; i++) {
        if (!table[i].used)
            continue;

        u32_t timeout = table[i].proto == IP_PROTO_TCP
            ? NAT_TCP_TIMEOUT : NAT_UDP_TIMEOUT;

        if ((u32_t)(now - table[i].last_seen) > timeout)
            table[i].used = 0;
    }
}

static int port_in_use(u8_t proto, u16_t port)
{
    for (int i = 0; i < NAT_TABLE_SIZE; i++) {
        if (table[i].used &&
            table[i].proto == proto &&
            table[i].mapped_port == port)
            return 1;
    }
    return 0;
}

static u16_t allocate_port(u8_t proto)
{
    for (int i = 0; i <= NAT_PORT_LAST - NAT_PORT_FIRST; i++) {
        u16_t port = next_port++;

        if (next_port > NAT_PORT_LAST)
            next_port = NAT_PORT_FIRST;

        if (!port_in_use(proto, port))
            return port;
    }
    return 0;
}

static nat_entry_t *find_out(
    u8_t proto, u32_t cip, u16_t cp,
    u32_t rip, u16_t rp)
{
    for (int i = 0; i < NAT_TABLE_SIZE; i++) {
        nat_entry_t *e = &table[i];

        if (e->used && e->proto == proto &&
            e->client_ip == cip && e->client_port == cp &&
            e->remote_ip == rip && e->remote_port == rp)
            return e;
    }
    return NULL;
}

static nat_entry_t *find_in(
    u8_t proto, u16_t mapped,
    u32_t rip, u16_t rp)
{
    for (int i = 0; i < NAT_TABLE_SIZE; i++) {
        nat_entry_t *e = &table[i];

        if (e->used && e->proto == proto &&
            e->mapped_port == mapped &&
            e->remote_ip == rip && e->remote_port == rp)
            return e;
    }
    return NULL;
}

static nat_entry_t *create_entry(
    u8_t proto, u32_t cip, u16_t cp,
    u32_t rip, u16_t rp)
{
    nat_entry_t *slot = NULL;
    u32_t oldest = 0;

    for (int i = 0; i < NAT_TABLE_SIZE; i++) {
        if (!table[i].used) {
            slot = &table[i];
            break;
        }
    }

    /* If full, recycle only the oldest UDP entry. */
    if (!slot) {
        for (int i = 0; i < NAT_TABLE_SIZE; i++) {
            nat_entry_t *e = &table[i];
            u32_t age = sys_now() - e->last_seen;

            if (e->used && e->proto == IP_PROTO_UDP &&
                age >= oldest) {
                oldest = age;
                slot = e;
            }
        }
    }

    if (!slot) {
        printf("[NAT DROP] Table full; no UDP entry can be recycled\n");
        return NULL;
    }

    slot->used = 0;

    u16_t mapped = allocate_port(proto);
    if (!mapped)
        return NULL;

    slot->proto = proto;
    slot->client_ip = cip;
    slot->client_port = cp;
    slot->remote_ip = rip;
    slot->remote_port = rp;
    slot->mapped_port = mapped;
    slot->last_seen = sys_now();
    slot->used = 1;

    printf("[NAT] New flow proto=%u port=%u -> %u\n",
           proto, cp, mapped);

    return slot;
}

/* ---------- INITIALIZATION ---------- */

void nat_init(struct netif *ap, struct netif *sta)
{
    memset(table, 0, sizeof(table));

    ap_netif = ap;
    sta_netif = sta;
    next_port = NAT_PORT_FIRST;

    printf("[NAT] AP and station interfaces registered.\n");
    printf("[NAT] Table with %d entries initialized.\n",
           NAT_TABLE_SIZE);
}

/* ---------- TRAITEMENT IP ---------- */
/* Return 0: let lwIP continue processing.
   Return 1: drop the packet. */

int nat_input(struct pbuf *p, struct netif *input)
{
    u8_t ipbuf[IP_HLEN_MAX];
    u8_t transport[sizeof(struct tcp_hdr)];

    struct ip_hdr *ip;
    u16_t ihl, total, tlen, csum_offset;
    u16_t raw, sport, dport, mapped, tcheck;
    u8_t proto;
    u8_t oldaddr[4], newaddr[4];
    u32_t sip, dip;
    ip4_addr_t checksum_src;
    ip4_addr_t checksum_dest;
    nat_entry_t *e;

    if (!p || !input || !ap_netif || !sta_netif)
        return 0;

    if (input != ap_netif && input != sta_netif)
        return 0;

    if (p->tot_len < IP_HLEN)
        return 1;

    if (pbuf_copy_partial(p, ipbuf, IP_HLEN, 0) != IP_HLEN)
        return 1;

    ip = (struct ip_hdr *)ipbuf;
    ihl = IPH_HL_BYTES(ip);
    total = lwip_ntohs(IPH_LEN(ip));

    if (ihl < IP_HLEN || ihl > IP_HLEN_MAX ||
        total < ihl || total > p->tot_len)
        return 1;

    if (pbuf_copy_partial(p, ipbuf, ihl, 0) != ihl)
        return 1;

    ip = (struct ip_hdr *)ipbuf;

    /* IP fragments are not supported. */
    if (lwip_ntohs(IPH_OFFSET(ip)) & (IP_OFFMASK | IP_MF))
        return 1;

    proto = IPH_PROTO(ip);

    if (proto == IP_PROTO_TCP) {
        tlen = sizeof(struct tcp_hdr);
        csum_offset = 16;
    } else if (proto == IP_PROTO_UDP) {
        tlen = sizeof(struct udp_hdr);
        csum_offset = 6;
    } else {
        if (input == ap_netif)
            printf("[NAT DROP] Protocole IP %u non gere\n", proto);
        return input == ap_netif ? 1 : 0;
    }

    if (total < ihl + tlen)
        return 1;

    if (pbuf_copy_partial(p, transport, tlen, ihl) != tlen)
        return 1;

    memcpy(&raw, transport, 2);
    sport = lwip_ntohs(raw);

    memcpy(&raw, transport + 2, 2);
    dport = lwip_ntohs(raw);

    memcpy(&sip, &ip->src, 4);
    memcpy(&dip, &ip->dest, 4);

    expire_entries();

    /* ===== SORTIE AP VERS STA ===== */

    if (input == ap_netif) {
        ip4_addr_t dest;
        memcpy(&dest, &ip->dest, 4);

        /* Local, multicast, broadcast, DHCP, and mDNS traffic. */
        if (ip4_addr_netcmp(&dest,
                netif_ip4_addr(ap_netif),
                netif_ip4_netmask(ap_netif)))
            return 0;

        if (((const u8_t *)&ip->dest)[0] >= 224)
            return 0;

        if (sport == 67 || sport == 68 ||
            dport == 67 || dport == 68 ||
            sport == 5353 || dport == 5353)
            return 0;

        e = find_out(proto, sip, sport, dip, dport);

        if (!e)
            e = create_entry(proto, sip, sport, dip, dport);

        if (!e)
            return 1;

        mapped = e->mapped_port;

        memcpy(oldaddr, &ip->src, 4);
        memcpy(newaddr, netif_ip4_addr(sta_netif), 4);

        memcpy(&ip->src, newaddr, 4);

        IPH_CHKSUM_SET(ip, 0);
        IPH_CHKSUM_SET(ip, inet_chksum(ipbuf, ihl));

        memcpy(&tcheck, transport + csum_offset, 2);

        if (!(proto == IP_PROTO_UDP && tcheck == 0)) {
            tcheck = replace_addr(tcheck, oldaddr, newaddr);
            tcheck = replace16(tcheck, sport, mapped);

            if (proto == IP_PROTO_UDP && tcheck == 0)
                tcheck = 0xFFFF;

            memcpy(transport + csum_offset, &tcheck, 2);
        }

        raw = lwip_htons(mapped);
        memcpy(transport, &raw, 2);

        e->last_seen = sys_now();

        if (pbuf_take_at(p, ipbuf, ihl, 0) != ERR_OK)
            return 1;

        if (pbuf_take_at(p, transport, tlen, ihl) != ERR_OK)
            return 1;

        memcpy(&checksum_src, &ip->src, sizeof(checksum_src));
        memcpy(&checksum_dest, &ip->dest, sizeof(checksum_dest));

    if (recalc_transport_checksum(
            p,
            ihl,
            total,
            proto,
            csum_offset,
            &checksum_src,
            &checksum_dest) != 0)
        return 1;

        printf("[NAT OUT] %u -> %u, proto=%u\n",
               sport, mapped, proto);

        return 0;
    }

    /* ===== RETURN TRAFFIC FROM STA TO AP ===== */

    if (dip != ip4_addr_get_u32(netif_ip4_addr(sta_netif)))
        return 0;

    /* Upstream DNS replies are handled by the local DNS relay. */
    if (proto == IP_PROTO_UDP &&
        dnsproxy_is_upstream_reply(sip, sport, dip, dport))
        return 0;

    e = find_in(proto, dport, sip, sport);

    if (!e) {
        printf("[NAT DROP] No return mapping for port=%u proto=%u\n",
               dport, proto);
        return 1;
    }

    mapped = e->client_port;

    memcpy(oldaddr, &ip->dest, 4);
    memcpy(newaddr, &e->client_ip, 4);

    memcpy(&ip->dest, newaddr, 4);

    IPH_CHKSUM_SET(ip, 0);
    IPH_CHKSUM_SET(ip, inet_chksum(ipbuf, ihl));

    memcpy(&tcheck, transport + csum_offset, 2);

    if (!(proto == IP_PROTO_UDP && tcheck == 0)) {
        tcheck = replace_addr(tcheck, oldaddr, newaddr);
        tcheck = replace16(tcheck, dport, mapped);

        if (proto == IP_PROTO_UDP && tcheck == 0)
            tcheck = 0xFFFF;

        memcpy(transport + csum_offset, &tcheck, 2);
    }

    raw = lwip_htons(mapped);
    memcpy(transport + 2, &raw, 2);

    e->last_seen = sys_now();

    if (pbuf_take_at(p, ipbuf, ihl, 0) != ERR_OK)
        return 1;

    if (pbuf_take_at(p, transport, tlen, ihl) != ERR_OK)
        return 1;

    memcpy(&checksum_src, &ip->src, sizeof(checksum_src));
    memcpy(&checksum_dest, &ip->dest, sizeof(checksum_dest));

    if (recalc_transport_checksum(
            p,
            ihl,
            total,
            proto,
            csum_offset,
        &checksum_src,
        &checksum_dest) != 0)
        return 1;

    printf("[NAT IN] Response port=%u -> client port=%u\n",
           dport, mapped);

    return 0;
}

