#ifndef NAT_H
#define NAT_H

#include "lwip/err.h"
#include "lwip/pbuf.h"
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"

void nat_init(struct netif *ap_netif, struct netif *sta_netif);

int nat_input(struct pbuf *p, struct netif *input_netif);

#endif