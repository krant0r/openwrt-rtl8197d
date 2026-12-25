#ifndef PODKOP_DNS_H
#define PODKOP_DNS_H

#include <stddef.h>
#include <stdint.h>

#define FAKEIP_POOL_SIZE 2048
#define FAKEIP_BASE_IP   0xc6120001u /* 198.18.0.1 host byte order */
#define FAKEIP_MASK      0xfffe0000u /* 198.18.0.0/15 */
#define FAKEIP_NET       0xc6120000u

#define DOM_FLAG_EXACT   (1u << 30)
#define DOM_FLAG_SUFFIX  (1u << 31)

typedef struct dns_engine dns_engine;
struct sockaddr_in;

dns_engine *dns_engine_create(const char *upstream_ip, uint16_t upstream_port, uint32_t fakeip_ttl);
void dns_engine_destroy(dns_engine *eng);

/* Clear domain/keyword/IP ruleset tables while preserving active FakeIP pool (for SIGHUP hot-reload) */
void dns_engine_clear_rules(dns_engine *eng);

/* Add domain rule: flags = DOM_FLAG_EXACT, DOM_FLAG_SUFFIX, or both */
int dns_engine_add_domain_flags(dns_engine *eng, const char *domain, uint32_t flags);

/* Convenience: add domain suffix (matches domain and *.domain; leading '.' matches *.domain only) */
int dns_engine_add_domain(dns_engine *eng, const char *domain);

/* Add exact domain (matches only exact domain, not subdomains) */
int dns_engine_add_exact_domain(dns_engine *eng, const char *domain);

/* Add domain keyword substring match */
int dns_engine_add_keyword(dns_engine *eng, const char *keyword);

/* Add IPv4 CIDR ("1.2.3.0/24" or "1.2.3.4") or inclusive host-order range [from, to] */
int dns_engine_add_cidr(dns_engine *eng, const char *cidr);
int dns_engine_add_ip_range(dns_engine *eng, uint32_t from_host, uint32_t to_host);

/* Sort & merge IPv4 ranges after bulk loading */
void dns_engine_finalize(dns_engine *eng);

/* Load domain suffixes from a plain text file (one domain per line) */
int dns_engine_load_file(dns_engine *eng, const char *path);

/* Load a sing-box binary .srs rule-set file (v1/v2/v3: domains, suffixes, keywords, IPv4 CIDRs) */
int dns_engine_load_srs(dns_engine *eng, const char *path);

/* Check if domain matches hash table (exact/suffix) or keyword list */
int dns_engine_match_domain(const dns_engine *eng, const char *domain);

/* Check if IPv4 address (network byte order) matches any loaded IPv4 CIDR/range */
int dns_engine_match_ip(const dns_engine *eng, uint32_t ip_net);

/* Allocate or look up FakeIP (network byte order uint32_t) for domain */
uint32_t dns_engine_fakeip_alloc(dns_engine *eng, const char *domain);

/* Reverse lookup: given IPv4 in network byte order, copy domain into out_domain.
 * Returns 1 if found, 0 if not a FakeIP or unknown. */
int dns_engine_fakeip_lookup(dns_engine *eng, uint32_t ip_net, char *out_domain, size_t max_len);

/* Process one raw UDP DNS query packet; writes response into resp_buf, returns response len (or <0). */
int dns_engine_handle_query(dns_engine *eng, const uint8_t *query, size_t qlen,
                            uint8_t *resp_buf, size_t resp_max);

/* Non-blocking local FakeIP handler: returns >0 if answered locally, 0 if upstream needed, <0 on error. */
int dns_engine_handle_local(dns_engine *eng, const uint8_t *query, size_t qlen,
                            uint8_t *resp_buf, size_t resp_max);

/* Fill upstream DNS sockaddr_in; returns 0 on success, -1 on error. */
int dns_engine_get_upstream(const dns_engine *eng, struct sockaddr_in *dst);

/* Open UDP listening socket for DNS */
int dns_open_socket(const char *bind_ip, uint16_t port);

/* Introspection counters */
size_t dns_engine_domain_count(const dns_engine *eng);
size_t dns_engine_keyword_count(const dns_engine *eng);
size_t dns_engine_ip_range_count(const dns_engine *eng);
size_t dns_engine_memory_bytes(const dns_engine *eng);

#endif /* PODKOP_DNS_H */
