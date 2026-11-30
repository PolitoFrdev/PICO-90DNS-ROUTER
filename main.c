
#include <stdio.h>

#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "cyw43.h"

#include "lwip/ip4_addr.h"
#include "lwip/init.h"

#include "dhcpserver.h"
#include "config.h"
#include "lwip/netif.h"
#include "nat.h"
#include "dnsproxy.h"

static dhcp_server_t dhcp_server;
static bool sta_is_default = false;

int main(void)
{
    stdio_init_all();
    sleep_ms(2000);

    printf("\n=============================\n");
    printf(" PICO-90DNS-ROUTER V2\n");
    printf(" Raspberry Pi Pico 2 W\n");
    printf("=============================\n");

    if (cyw43_arch_init()) {
        printf("[ERROR] Wi-Fi initialization failed.\n");
        return 1;
    }

    printf("[OK] Wi-Fi module initialized.\n");

    // Enable the access point.
    cyw43_arch_enable_ap_mode(AP_SSID, NULL, CYW43_AUTH_OPEN);
    // Initialize NAT between the AP and station interfaces.
    nat_init(
    &cyw43_state.netif[CYW43_ITF_AP],
    &cyw43_state.netif[CYW43_ITF_STA]
    );

    printf("[OK] Access point enabled: %s\n", AP_SSID);

    // Configure the access-point network address.
    ip4_addr_t gw;
    ip4_addr_t mask;

    IP4_ADDR(&gw, 192, 168, 4, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);

    // Start the DHCP server on the AP interface.
    dhcp_server_init(
        &dhcp_server,
        &cyw43_state.netif[CYW43_ITF_AP],
        &gw,
        &mask
    );
    // Initialize the DNS relay.
    cyw43_arch_lwip_begin();
    int dns_result = dnsproxy_init(
        &cyw43_state.netif[CYW43_ITF_AP],
        &cyw43_state.netif[CYW43_ITF_STA]
    );
    cyw43_arch_lwip_end();

    if (dns_result == 0) {
        printf("[DNS] DNS relay initialized.\n");
    } else {
        printf("[ERROR] DNS initialization failed: %d\n", dns_result);
    }
    printf("[AP] IP address: %s\n",
       ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_AP])));

    printf("[AP] Netmask: %s\n",
       ip4addr_ntoa(netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_AP])));

    printf("[AP] Gateway: %s\n",
       ip4addr_ntoa(netif_ip4_gw(&cyw43_state.netif[CYW43_ITF_AP])));

    printf("[DHCP] DHCP server started.\n");
    printf("[DHCP] Gateway: 192.168.4.1\n");
    printf("[DHCP] Address range: 192.168.4.16 to 192.168.4.23\n");

    // Enable Wi-Fi station mode.
    cyw43_arch_enable_sta_mode();

    printf("[OK] Station mode enabled.\n");

    // Connect asynchronously to the upstream Wi-Fi network.
    int result = cyw43_arch_wifi_connect_async(
        WIFI_SSID,
        WIFI_PASSWORD,
        CYW43_AUTH_WPA2_AES_PSK
    );

    if (result == 0) {
        printf("[INFO] Connecting to upstream Wi-Fi...\n");
    } else {
        printf("[ERROR] Connection failed: %d\n", result);
    }

    // Monitor the connection and route selection continuously.
    while (true) {
        cyw43_arch_lwip_begin();
        dnsproxy_poll();
        cyw43_arch_lwip_end();

        int status = cyw43_tcpip_link_status(
            &cyw43_state,
            CYW43_ITF_STA
        );

        if (status == CYW43_LINK_UP && !sta_is_default) {

    cyw43_arch_lwip_begin();

    netif_set_default(
        &cyw43_state.netif[CYW43_ITF_STA]
    );

    cyw43_arch_lwip_end();

    printf("[ROUTING] Station interface selected as default.\n");

    printf("[STA] IP address: %s\n",
       ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));

    printf("[STA] Netmask: %s\n",
       ip4addr_ntoa(netif_ip4_netmask(&cyw43_state.netif[CYW43_ITF_STA])));

    printf("[STA] Gateway: %s\n",
       ip4addr_ntoa(netif_ip4_gw(&cyw43_state.netif[CYW43_ITF_STA])));

sta_is_default = true;
}

if (status != CYW43_LINK_UP && sta_is_default) {

    cyw43_arch_lwip_begin();

    netif_set_default(
        &cyw43_state.netif[CYW43_ITF_AP]
    );

    cyw43_arch_lwip_end();

    printf("[ROUTING] Falling back to the AP interface.\n");

    sta_is_default = false;
}

        switch (status) {

            case CYW43_LINK_DOWN:
                printf("[WIFI] Disconnected\n");
                break;

            case CYW43_LINK_JOIN:
                printf("[WIFI] Connecting\n");
                break;

            case CYW43_LINK_NOIP:
                printf("[WIFI] Waiting for an IP address\n");
                break;

            case CYW43_LINK_UP:
                printf("[WIFI] Connected with an IP address\n");
                printf("[WIFI] Station IP address: %s\n",
                ip4addr_ntoa(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA])));
                break;

            case CYW43_LINK_FAIL:
                printf("[ERROR] Connection failed\n");
                break;

            case CYW43_LINK_NONET:
                printf("[ERROR] Network not found\n");
                break;

            case CYW43_LINK_BADAUTH:
                printf("[ERROR] Incorrect password\n");
                break;

            default:
                printf("[WIFI] Status: %d\n", status);
                break;
        }

        sleep_ms(5000);
    }

    return 0;
}
