#define _GNU_SOURCE
#include "config.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void config_init_defaults(app_config *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->tproxy_ip, sizeof(cfg->tproxy_ip), "127.0.0.1");
    cfg->tproxy_port = 0;
    snprintf(cfg->socks_ip, sizeof(cfg->socks_ip), "127.0.0.1");
    cfg->socks_port = 0;
    snprintf(cfg->dns_ip, sizeof(cfg->dns_ip), "127.0.0.42");
    cfg->dns_port = 0;
    snprintf(cfg->upstream_dns_ip, sizeof(cfg->upstream_dns_ip), "77.88.8.8");
    cfg->upstream_dns_port = 53;
    cfg->fakeip_ttl = 60;
    snprintf(cfg->clash_ip, sizeof(cfg->clash_ip), "127.0.0.1");
    cfg->clash_port = 0;
    /* podkop's nftables rules let packets with this mark pass (NFT_OUTBOUND_MARK).
     * Its generated config has no default_mark. */
    cfg->outbound_mark = 0x00200000u;
    snprintf(cfg->group_tag, sizeof(cfg->group_tag), "main-out");
}

int config_parse_hostport(const char *s, char *ip_out, size_t ip_max, uint16_t *port_out) {
    const char *colon = strrchr(s, ':');
    if (!colon) return -1;
    size_t hlen = (size_t)(colon - s);
    if (hlen == 0) {
        snprintf(ip_out, ip_max, "0.0.0.0");
    } else {
        if (hlen >= ip_max) return -1;
        memcpy(ip_out, s, hlen);
        ip_out[hlen] = '\0';
    }
    int port = atoi(colon + 1);
    if (port <= 0 || port > 65535) return -1;
    *port_out = (uint16_t)port;
    return 0;
}

/* There is no X.509 chain validation here: without REALITY the peer is not
 * authenticated and would be handed the UUID and the traffic. */
static int tls_cfg_allowed(const tls_client_cfg *tls, const char *tag) {
    if (tls->is_reality) return 1;
    if (!tls->insecure) {
        fprintf(stderr, "podkop-vlessd: outbound %s: plain TLS refused, this client cannot verify the server certificate. "
                "Use a REALITY link, or add allowInsecure=1 to the link to connect without verification\n", tag);
        return 0;
    }
    fprintf(stderr, "podkop-vlessd: outbound %s: the server certificate is NOT verified (insecure is set)\n", tag);
    return 1;
}

int config_add_url_file(app_config *cfg, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[1024];
    int added = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (strncmp(p, "vless://", 8) != 0) continue;
        if (cfg->outbound_count >= MAX_OUTBOUNDS) break;
        if (vless_parse_url(p, &cfg->outbounds[cfg->outbound_count]) == 0) {
            if (!cfg->outbounds[cfg->outbound_count].tag[0]) {
                snprintf(cfg->outbounds[cfg->outbound_count].tag, 64, "vless-%d", cfg->outbound_count);
            }
            if (!tls_cfg_allowed(&cfg->outbounds[cfg->outbound_count].tls, cfg->outbounds[cfg->outbound_count].tag)) continue;
            cfg->outbound_count++;
            added++;
        }
    }
    fclose(f);
    return added > 0 ? 0 : -1;
}

/* ==================== Minimal JSON Parser (podkop / sing-box config.json) ==================== */
typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype;

typedef struct jval jval;
struct jval {
    jtype type;
    double num;
    int boolean;
    char *str;
    char **keys;
    jval **items;
    size_t len;
    size_t cap;
};

static void jval_free(jval *v) {
    if (!v) return;
    free(v->str);
    for (size_t i = 0; i < v->len; i++) {
        if (v->keys) free(v->keys[i]);
        jval_free(v->items[i]);
    }
    free(v->keys);
    free(v->items);
    free(v);
}

static const char *skip_ws(const char *p) {
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static char *parse_jstr(const char **pp) {
    const char *p = *pp;
    if (*p != '"') return NULL;
    p++;
    size_t cap = 64, len = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            switch (e) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case '"': c = '"'; break;
                case '\\': c = '\\'; break;
                case '/': c = '/'; break;
                default: c = e; break;
            }
        }
        if (len + 2 >= cap) { cap *= 2; char *n = realloc(out, cap); if (!n) { free(out); return NULL; } out = n; }
        out[len++] = c;
    }
    if (*p != '"') { free(out); return NULL; }
    out[len] = '\0';
    *pp = p + 1;
    return out;
}

static jval *parse_jval(const char **pp);

static jval *parse_jarr(const char **pp) {
    const char *p = skip_ws(*pp + 1);
    jval *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->type = J_ARR;
    if (*p == ']') { *pp = p + 1; return v; }
    for (;;) {
        jval *item = parse_jval(&p);
        if (!item) { jval_free(v); return NULL; }
        if (v->len == v->cap) {
            v->cap = v->cap ? v->cap * 2 : 8;
            v->items = realloc(v->items, v->cap * sizeof(jval *));
        }
        v->items[v->len++] = item;
        p = skip_ws(p);
        if (*p == ',') { p = skip_ws(p + 1); continue; }
        if (*p == ']') { *pp = p + 1; return v; }
        jval_free(v); return NULL;
    }
}

static jval *parse_jobj(const char **pp) {
    const char *p = skip_ws(*pp + 1);
    jval *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    v->type = J_OBJ;
    if (*p == '}') { *pp = p + 1; return v; }
    for (;;) {
        char *k = parse_jstr(&p);
        if (!k) { jval_free(v); return NULL; }
        p = skip_ws(p);
        if (*p != ':') { free(k); jval_free(v); return NULL; }
        p = skip_ws(p + 1);
        jval *val = parse_jval(&p);
        if (!val) { free(k); jval_free(v); return NULL; }
        if (v->len == v->cap) {
            v->cap = v->cap ? v->cap * 2 : 8;
            v->keys = realloc(v->keys, v->cap * sizeof(char *));
            v->items = realloc(v->items, v->cap * sizeof(jval *));
        }
        v->keys[v->len] = k;
        v->items[v->len] = val;
        v->len++;
        p = skip_ws(p);
        if (*p == ',') { p = skip_ws(p + 1); continue; }
        if (*p == '}') { *pp = p + 1; return v; }
        jval_free(v); return NULL;
    }
}

static jval *parse_jval(const char **pp) {
    const char *p = skip_ws(*pp);
    if (*p == '{') { *pp = p; return parse_jobj(pp); }
    if (*p == '[') { *pp = p; return parse_jarr(pp); }
    if (*p == '"') {
        char *s = parse_jstr(&p);
        if (!s) return NULL;
        jval *v = calloc(1, sizeof(*v));
        v->type = J_STR; v->str = s;
        *pp = p;
        return v;
    }
    if (strncmp(p, "true", 4) == 0) {
        jval *v = calloc(1, sizeof(*v)); v->type = J_BOOL; v->boolean = 1; *pp = p + 4; return v;
    }
    if (strncmp(p, "false", 5) == 0) {
        jval *v = calloc(1, sizeof(*v)); v->type = J_BOOL; v->boolean = 0; *pp = p + 5; return v;
    }
    if (strncmp(p, "null", 4) == 0) {
        jval *v = calloc(1, sizeof(*v)); v->type = J_NULL; *pp = p + 4; return v;
    }
    char *end = NULL;
    double d = strtod(p, &end);
    if (end != p) {
        jval *v = calloc(1, sizeof(*v)); v->type = J_NUM; v->num = d; *pp = end; return v;
    }
    return NULL;
}

static const jval *jobj_get(const jval *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->len; i++) {
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    }
    return NULL;
}

static const char *jstr(const jval *v) { return (v && v->type == J_STR) ? v->str : NULL; }
static int jint(const jval *v, int def) { return (v && v->type == J_NUM) ? (int)v->num : def; }
static int jbool(const jval *v, int def) { return (v && v->type == J_BOOL) ? v->boolean : def; }

static void add_jval_domains_eng(dns_engine *eng, const jval *v, int is_exact) {
    if (!v || !eng) return;
    if (v->type == J_STR) {
        if (is_exact) dns_engine_add_exact_domain(eng, v->str);
        else dns_engine_add_domain(eng, v->str);
    } else if (v->type == J_ARR) {
        for (size_t j = 0; j < v->len; j++) {
            const char *d = jstr(v->items[j]);
            if (d) {
                if (is_exact) dns_engine_add_exact_domain(eng, d);
                else dns_engine_add_domain(eng, d);
            }
        }
    }
}

static void add_jval_keywords_eng(dns_engine *eng, const jval *v) {
    if (!v || !eng) return;
    if (v->type == J_STR) {
        dns_engine_add_keyword(eng, v->str);
    } else if (v->type == J_ARR) {
        for (size_t j = 0; j < v->len; j++) {
            const char *d = jstr(v->items[j]);
            if (d) dns_engine_add_keyword(eng, d);
        }
    }
}

static void add_jval_cidrs_eng(dns_engine *eng, const jval *v) {
    if (!v || !eng) return;
    if (v->type == J_STR) {
        dns_engine_add_cidr(eng, v->str);
    } else if (v->type == J_ARR) {
        for (size_t j = 0; j < v->len; j++) {
            const char *d = jstr(v->items[j]);
            if (d) dns_engine_add_cidr(eng, d);
        }
    }
}

static int load_ruleset_json_into_eng(dns_engine *eng, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 8 * 1024 * 1024) { fclose(f); return -1; }
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    buf[sz] = '\0';
    fclose(f);
    const char *p = buf;
    jval *root = parse_jval(&p);
    free(buf);
    if (!root || root->type != J_OBJ) { jval_free(root); return -1; }
    const jval *rules = jobj_get(root, "rules");
    if (rules && rules->type == J_ARR) {
        for (size_t i = 0; i < rules->len; i++) {
            add_jval_domains_eng(eng, jobj_get(rules->items[i], "domain_suffix"), 0);
            add_jval_domains_eng(eng, jobj_get(rules->items[i], "domain"), 1);
            add_jval_keywords_eng(eng, jobj_get(rules->items[i], "domain_keyword"));
            add_jval_cidrs_eng(eng, jobj_get(rules->items[i], "ip_cidr"));
        }
    }
    jval_free(root);
    return 0;
}

static void load_remote_cached_ruleset(dns_engine *eng, const char *tag, const char *url, int is_binary) {
    char pbuf[384];
    const char *ext = is_binary ? "srs" : "json";
    if (tag && *tag) {
        snprintf(pbuf, sizeof(pbuf), "/tmp/sing-box/rulesets/%s.%s", tag, ext);
        if (is_binary ? (dns_engine_load_srs(eng, pbuf) == 0) : (load_ruleset_json_into_eng(eng, pbuf) == 0))
            return;
        snprintf(pbuf, sizeof(pbuf), "/etc/sing-box/rulesets/%s.%s", tag, ext);
        if (is_binary ? (dns_engine_load_srs(eng, pbuf) == 0) : (load_ruleset_json_into_eng(eng, pbuf) == 0))
            return;
    }
    if (url && *url) {
        const char *slash = strrchr(url, '/');
        if (slash && slash[1]) {
            snprintf(pbuf, sizeof(pbuf), "/tmp/sing-box/rulesets/%s", slash + 1);
            if (is_binary ? (dns_engine_load_srs(eng, pbuf) == 0) : (load_ruleset_json_into_eng(eng, pbuf) == 0))
                return;
            snprintf(pbuf, sizeof(pbuf), "/etc/sing-box/rulesets/%s", slash + 1);
            if (is_binary) dns_engine_load_srs(eng, pbuf);
            else load_ruleset_json_into_eng(eng, pbuf);
        }
    }
}

/* Plain UDP to an IPv4 address is the only upstream DNS this daemon can do.
 * Returns 1 and fills cfg if the server is one, 0 if its address is a name,
 * -1 if it asks for an encrypted or another unsupported protocol. */
static int use_dns_server(app_config *cfg, const jval *s) {
    const char *type = jstr(jobj_get(s, "type"));
    const char *addr = jstr(jobj_get(s, "server"));
    if (!addr) addr = jstr(jobj_get(s, "address"));
    if (!addr) return 0;
    if (type && strcmp(type, "udp") != 0) return -1;
    if (strncmp(addr, "udp://", 6) == 0) addr += 6;
    else if (strstr(addr, "://")) return -1;
    struct in_addr ip4;
    if (inet_pton(AF_INET, addr, &ip4) != 1) return 0;
    snprintf(cfg->upstream_dns_ip, sizeof(cfg->upstream_dns_ip), "%s", addr);
    int port = jint(jobj_get(s, "server_port"), 53);
    cfg->upstream_dns_port = (port > 0 && port <= 65535) ? (uint16_t)port : 53;
    return 1;
}

/* dns.final names the server for ordinary queries. The other ones in a podkop
 * config are the bootstrap server and FakeIP. */
static int select_upstream_dns(app_config *cfg, const jval *dns) {
    const jval *servers = jobj_get(dns, "servers");
    const char *final = jstr(jobj_get(dns, "final"));
    if (!servers || servers->type != J_ARR) return 0;
    for (size_t i = 0; final && i < servers->len; i++) {
        const char *tag = jstr(jobj_get(servers->items[i], "tag"));
        if (!tag || strcmp(tag, final) != 0) continue;
        int r = use_dns_server(cfg, servers->items[i]);
        if (r > 0) return 0;
        if (r < 0) {
            fprintf(stderr, "podkop-vlessd: DNS server %s: only plain UDP DNS is supported, not DoH or DoT. "
                    "Set the DNS protocol to udp (dns_type in podkop)\n", tag);
            return -1;
        }
        fprintf(stderr, "podkop-vlessd: DNS server %s has no IPv4 address, using the first server that has one\n", tag);
        break;
    }
    for (size_t i = 0; i < servers->len; i++) {
        if (use_dns_server(cfg, servers->items[i]) > 0) return 0;
    }
    return 0;
}

/* 1 if tag names the outbound with first_tag or a group that contains it */
static int outbound_leads_to(const jval *outbounds, const char *tag, const char *first_tag, int depth) {
    if (strcmp(tag, first_tag) == 0) return 1;
    if (depth > 4) return 0;
    for (size_t i = 0; i < outbounds->len; i++) {
        const char *t = jstr(jobj_get(outbounds->items[i], "tag"));
        const jval *members = jobj_get(outbounds->items[i], "outbounds");
        if (!t || strcmp(t, tag) != 0 || !members || members->type != J_ARR) continue;
        for (size_t k = 0; k < members->len; k++) {
            const char *m = jstr(members->items[k]);
            if (m && outbound_leads_to(outbounds, m, first_tag, depth + 1)) return 1;
        }
    }
    return 0;
}

/* Everything that reaches the daemon goes to one VLESS outbound: route rules
 * are not evaluated. Refuse a config whose rules ask for anything else. */
static int check_route_rules(const jval *root, const char *first_tag) {
    static const char *const match_keys[] = {
        "rule_set", "domain", "domain_suffix", "domain_keyword", "ip_cidr", "source_ip_cidr", "port"
    };
    const jval *outbounds = jobj_get(root, "outbounds");
    const jval *rules = jobj_get(jobj_get(root, "route"), "rules");
    if (!first_tag || !outbounds || outbounds->type != J_ARR || !rules || rules->type != J_ARR) return 0;
    for (size_t i = 0; i < rules->len; i++) {
        const jval *r = rules->items[i];
        const char *action = jstr(jobj_get(r, "action"));
        const char *out = jstr(jobj_get(r, "outbound"));
        if (action && strcmp(action, "reject") == 0) {
            for (size_t k = 0; k < sizeof(match_keys) / sizeof(match_keys[0]); k++) {
                if (!jobj_get(r, match_keys[k])) continue;
                fprintf(stderr, "podkop-vlessd: reject route rules are not supported, the traffic would go through "
                        "the tunnel. Remove the sections with connection type block\n");
                return -1;
            }
        } else if ((!action || strcmp(action, "route") == 0) && out &&
                   !outbound_leads_to(outbounds, out, first_tag, 0)) {
            fprintf(stderr, "podkop-vlessd: route rule to outbound %s is not supported, the traffic would go to %s. "
                    "Only one proxy section works, without exclusion sections and routing_excluded_ips\n", out, first_tag);
            return -1;
        }
    }
    return 0;
}

int config_load_json(app_config *cfg, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return -2; }
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -3; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -4; }
    buf[sz] = '\0';
    fclose(f);

    const char *p = buf;
    jval *root = parse_jval(&p);
    free(buf);
    if (!root || root->type != J_OBJ) { jval_free(root); return -5; }

    /* Inbounds */
    const jval *inbounds = jobj_get(root, "inbounds");
    if (inbounds && inbounds->type == J_ARR) {
        for (size_t i = 0; i < inbounds->len; i++) {
            const jval *inb = inbounds->items[i];
            const char *type = jstr(jobj_get(inb, "type"));
            const char *tag = jstr(jobj_get(inb, "tag"));
            const char *listen = jstr(jobj_get(inb, "listen"));
            int port = jint(jobj_get(inb, "listen_port"), 0);
            if (!type || port <= 0) continue;
            if (strcmp(type, "tproxy") == 0) {
                if (listen) snprintf(cfg->tproxy_ip, sizeof(cfg->tproxy_ip), "%s", listen);
                cfg->tproxy_port = (uint16_t)port;
            } else if (strcmp(type, "direct") == 0 && ((tag && strstr(tag, "dns")) || port == 53)) {
                if (listen) snprintf(cfg->dns_ip, sizeof(cfg->dns_ip), "%s", listen);
                cfg->dns_port = (uint16_t)port;
            } else if (strcmp(type, "mixed") == 0 || strcmp(type, "socks") == 0) {
                if (listen) snprintf(cfg->socks_ip, sizeof(cfg->socks_ip), "%s", listen);
                cfg->socks_port = (uint16_t)port;
            }
        }
    }

    /* Outbounds: VLESS client ONLY! Reject non-VLESS proxy outbounds cleanly or ignore direct/block */
    const jval *outbounds = jobj_get(root, "outbounds");
    if (outbounds && outbounds->type == J_ARR) {
        for (size_t i = 0; i < outbounds->len; i++) {
            const jval *ob = outbounds->items[i];
            const char *type = jstr(jobj_get(ob, "type"));
            if (!type) continue;
            if (strcmp(type, "selector") == 0 || strcmp(type, "urltest") == 0) {
                const char *tag = jstr(jobj_get(ob, "tag"));
                if (tag) snprintf(cfg->group_tag, sizeof(cfg->group_tag), "%s", tag);
                if (strcmp(type, "urltest") == 0) {
                    fprintf(stderr, "podkop-vlessd: automatic selection (urltest) is not implemented, "
                            "the first server is used until another one is chosen by hand\n");
                }
                continue;
            }
            if (strcmp(type, "direct") == 0 || strcmp(type, "block") == 0 || strcmp(type, "dns") == 0) {
                continue;
            }
            if (strcmp(type, "vless") != 0) {
                jval_free(root);
                return -10; /* Non-VLESS outbound rejected! */
            }
            if (cfg->outbound_count >= MAX_OUTBOUNDS) continue;
            vless_outbound_cfg *v = &cfg->outbounds[cfg->outbound_count];
            memset(v, 0, sizeof(*v));
            const char *tag = jstr(jobj_get(ob, "tag"));
            const char *srv = jstr(jobj_get(ob, "server"));
            int sport = jint(jobj_get(ob, "server_port"), 443);
            const char *uuid = jstr(jobj_get(ob, "uuid"));
            const char *flow = jstr(jobj_get(ob, "flow"));
            if (!srv || !uuid || vless_parse_uuid(uuid, v->uuid) != 0) {
                jval_free(root);
                return -11;
            }
            snprintf(v->tag, sizeof(v->tag), "%s", tag ? tag : "vless-out");
            snprintf(v->server, sizeof(v->server), "%s", srv);
            v->port = (uint16_t)sport;
            if (flow && strstr(flow, "xtls-rprx-vision")) v->use_vision = 1;

            const jval *transport = jobj_get(ob, "transport");
            if (transport && transport->type == J_OBJ) {
                const char *tt = jstr(jobj_get(transport, "type"));
                fprintf(stderr, "podkop-vlessd: outbound %s: transport %s is not supported, only tcp\n", v->tag, tt ? tt : "?");
                jval_free(root);
                return -16;
            }

            const jval *tls = jobj_get(ob, "tls");
            if (!tls || tls->type != J_OBJ || !jbool(jobj_get(tls, "enabled"), 0)) {
                fprintf(stderr, "podkop-vlessd: outbound %s: VLESS without TLS or REALITY is not supported\n", v->tag);
                jval_free(root);
                return -17;
            }
            if (tls && tls->type == J_OBJ) {
                const char *sni = jstr(jobj_get(tls, "server_name"));
                if (sni) snprintf(v->tls.sni, sizeof(v->tls.sni), "%s", sni);
                v->tls.insecure = jbool(jobj_get(tls, "insecure"), 0);
                const jval *real = jobj_get(tls, "reality");
                if (real && real->type == J_OBJ && jbool(jobj_get(real, "enabled"), 0)) {
                    v->tls.is_reality = 1;
                    const char *pbk = jstr(jobj_get(real, "public_key"));
                    const char *sid = jstr(jobj_get(real, "short_id"));
                    if (!pbk || base64url_decode(pbk, v->tls.reality_pbk, 32) != 32) {
                        jval_free(root);
                        return -12;
                    }
                    if (sid && *sid) {
                        int n = hex_decode(sid, v->tls.reality_sid, 8);
                        if (n < 0) { jval_free(root); return -13; }
                        v->tls.reality_sid_len = n;
                    }
                }
            }
            if (!tls_cfg_allowed(&v->tls, v->tag)) { jval_free(root); return -14; }
            cfg->outbound_count++;
        }
    }

    /* DNS */
    const jval *dns = jobj_get(root, "dns");
    if (dns && dns->type == J_OBJ) {
        if (select_upstream_dns(cfg, dns) != 0) { jval_free(root); return -15; }
    }

    /* Route: default_mark + local source rule_set JSON files */
    const jval *route = jobj_get(root, "route");
    if (route && route->type == J_OBJ) {
        int mark = jint(jobj_get(route, "default_mark"), 0);
        if (mark > 0) cfg->outbound_mark = (uint32_t)mark;
    }
    if (check_route_rules(root, cfg->outbound_count > 0 ? cfg->outbounds[0].tag : NULL) != 0) {
        jval_free(root);
        return -18;
    }

    /* Experimental: clash_api */
    const jval *exp = jobj_get(root, "experimental");
    if (exp && exp->type == J_OBJ) {
        const jval *ca = jobj_get(exp, "clash_api");
        if (ca && ca->type == J_OBJ) {
            const char *ctrl = jstr(jobj_get(ca, "external_controller"));
            if (ctrl) config_parse_hostport(ctrl, cfg->clash_ip, sizeof(cfg->clash_ip), &cfg->clash_port);
            const char *secret = jstr(jobj_get(ca, "secret"));
            if (secret && strlen(secret) >= sizeof(cfg->clash_secret)) {
                fprintf(stderr, "podkop-vlessd: the Clash API secret is too long\n");
                jval_free(root);
                return -19;
            }
            if (secret) snprintf(cfg->clash_secret, sizeof(cfg->clash_secret), "%s", secret);
        }
    }

    jval_free(root);
    return 0;
}

int config_load_rules(const char *path, dns_engine *eng) {
    if (!path || !eng) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return -2; }
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -3; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -4; }
    buf[sz] = '\0';
    fclose(f);

    const char *p = buf;
    jval *root = parse_jval(&p);
    free(buf);
    if (!root || root->type != J_OBJ) { jval_free(root); return -5; }

    /* 1. Inline DNS rules (skip reject rules) */
    const jval *dns = jobj_get(root, "dns");
    if (dns && dns->type == J_OBJ) {
        const jval *rules = jobj_get(dns, "rules");
        if (rules && rules->type == J_ARR) {
            for (size_t i = 0; i < rules->len; i++) {
                const jval *r = rules->items[i];
                const char *act = jstr(jobj_get(r, "action"));
                if (act && strcmp(act, "reject") == 0) continue;
                add_jval_domains_eng(eng, jobj_get(r, "domain_suffix"), 0);
                add_jval_domains_eng(eng, jobj_get(r, "domain"), 1);
                add_jval_keywords_eng(eng, jobj_get(r, "domain_keyword"));
                const jval *dl = jobj_get(r, "domain_list_files");
                if (dl && dl->type == J_ARR) {
                    for (size_t j = 0; j < dl->len; j++) {
                        const char *p2 = jstr(dl->items[j]);
                        if (p2) dns_engine_load_file(eng, p2);
                    }
                }
            }
        }
    }

    /* 2. Route rule_set entries: local source (.json), local binary (.srs), and remote cached (.srs/.json) */
    const jval *route = jobj_get(root, "route");
    if (route && route->type == J_OBJ) {
        const jval *rsets = jobj_get(route, "rule_set");
        if (rsets && rsets->type == J_ARR) {
            for (size_t i = 0; i < rsets->len; i++) {
                const jval *rs = rsets->items[i];
                const char *rtype = jstr(jobj_get(rs, "type"));
                const char *rfmt = jstr(jobj_get(rs, "format"));
                const char *rpath = jstr(jobj_get(rs, "path"));
                const char *rtag = jstr(jobj_get(rs, "tag"));
                const char *rurl = jstr(jobj_get(rs, "url"));
                if (!rtype) continue;
                if (strcmp(rtype, "local") == 0 && rpath) {
                    if (rfmt && strcmp(rfmt, "binary") == 0)
                        dns_engine_load_srs(eng, rpath);
                    else
                        load_ruleset_json_into_eng(eng, rpath);
                } else if (strcmp(rtype, "remote") == 0) {
                    int is_bin = (!rfmt || strcmp(rfmt, "binary") == 0);
                    load_remote_cached_ruleset(eng, rtag, rurl, is_bin);
                }
            }
        }
    }

    dns_engine_finalize(eng);
    jval_free(root);
    return 0;
}
