#ifndef PODKOP_CONFIG_H
#define PODKOP_CONFIG_H

#include "vless.h"
#include "dns.h"
#include <stdint.h>

#define MAX_OUTBOUNDS 16

typedef struct {
    char tproxy_ip[64];
    uint16_t tproxy_port;

    char socks_ip[64];
    uint16_t socks_port;

    char dns_ip[64];
    uint16_t dns_port;

    char upstream_dns_ip[64];
    uint16_t upstream_dns_port;
    uint32_t fakeip_ttl;

    char clash_ip[64];
    uint16_t clash_port;
    char clash_secret[128];

    uint32_t outbound_mark;

    vless_outbound_cfg outbounds[MAX_OUTBOUNDS];
    int outbound_count;
    int active_outbound;
    char group_tag[64];
} app_config;

void config_init_defaults(app_config *cfg);
int config_load_json(app_config *cfg, const char *path);
int config_load_rules(const char *path, dns_engine *eng);
int config_add_url_file(app_config *cfg, const char *path);
int config_parse_hostport(const char *s, char *ip_out, size_t ip_max, uint16_t *port_out);

#endif /* PODKOP_CONFIG_H */
