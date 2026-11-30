#ifndef DNSPROXY_H
#define DNSPROXY_H

#include "lwip/def.h"
#include "lwip/netif.h"

int dnsproxy_init(struct netif *ap, struct netif *sta);
void dnsproxy_poll(void);

int dnsproxy_is_upstream_reply(
    u32_t src_ip,
    u16_t src_port,
    u32_t dst_ip,
    u16_t dst_port
);

#endif
