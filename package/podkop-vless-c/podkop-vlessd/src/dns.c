#define _GNU_SOURCE
#include "dns.h"
#include "crypto.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#define DOM_OFF_MASK 0x3fffffffu

typedef struct {
    uint32_t off_flags; /* bits 0..29 = arena offset + 1 (0=empty), bit 30 = EXACT, bit 31 = SUFFIX */
    uint32_t hash;
} dom_slot;

typedef struct {
    uint32_t from; /* host byte order */
    uint32_t to;   /* host byte order */
} ip_range_t;

typedef struct {
    char domain[256];
    uint32_t hash;
    int used;
} fakeip_entry;

struct dns_engine {
    /* Contiguous string arena for all domains & keywords (zero per-entry malloc overhead) */
    char *arena;
    size_t arena_len;
    size_t arena_cap;

    /* Open-addressing hash table (8 bytes/slot) */
    dom_slot *slots;
    size_t count;
    size_t cap;

    /* Dynamic domain_keyword offsets into arena */
    uint32_t *kw_offs;
    size_t kw_count;
    size_t kw_cap;

    /* Dynamic sorted+merged IPv4 ranges (8 bytes/range) */
    ip_range_t *ip_ranges;
    size_t ip_count;
    size_t ip_cap;
    int ip_sorted;

    /* FakeIP pool (198.18.0.1 .. 198.18.7.255) protected by mu for worker threads */
    fakeip_entry pool[FAKEIP_POOL_SIZE];
    uint32_t next_idx;
    pthread_mutex_t mu;

    char upstream_ip[64];
    uint16_t upstream_port;
    uint32_t fakeip_ttl;
};

static uint32_t fnv1a_lower(const char *s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint8_t)tolower((unsigned char)*s);
        h *= 16777619u;
    }
    return h;
}

static uint32_t arena_append(dns_engine *eng, const char *s, size_t len) {
    size_t need = eng->arena_len + len + 1;
    if (need > DOM_OFF_MASK) return 0;
    if (need > eng->arena_cap) {
        size_t ncap = eng->arena_cap ? eng->arena_cap * 2 : 16384;
        while (ncap < need) ncap *= 2;
        char *na = realloc(eng->arena, ncap);
        if (!na) return 0;
        eng->arena = na;
        eng->arena_cap = ncap;
    }
    uint32_t off1 = (uint32_t)(eng->arena_len + 1);
    memcpy(eng->arena + eng->arena_len, s, len);
    eng->arena[eng->arena_len + len] = '\0';
    eng->arena_len += len + 1;
    return off1;
}

static int dom_table_grow(dns_engine *eng, size_t new_cap) {
    dom_slot *ns = calloc(new_cap, sizeof(dom_slot));
    if (!ns) return -1;
    for (size_t i = 0; i < eng->cap; i++) {
        if (eng->slots[i].off_flags == 0) continue;
        size_t idx = eng->slots[i].hash & (new_cap - 1);
        while (ns[idx].off_flags) idx = (idx + 1) & (new_cap - 1);
        ns[idx] = eng->slots[i];
    }
    free(eng->slots);
    eng->slots = ns;
    eng->cap = new_cap;
    return 0;
}

dns_engine *dns_engine_create(const char *upstream_ip, uint16_t upstream_port, uint32_t fakeip_ttl) {
    dns_engine *eng = calloc(1, sizeof(*eng));
    if (!eng) return NULL;
    pthread_mutex_init(&eng->mu, NULL);
    snprintf(eng->upstream_ip, sizeof(eng->upstream_ip), "%s", upstream_ip ? upstream_ip : "77.88.8.8");
    eng->upstream_port = upstream_port ? upstream_port : 53;
    eng->fakeip_ttl = fakeip_ttl ? fakeip_ttl : 60;
    dom_table_grow(eng, 256);
    /* The pool does not survive a restart. Start at a random place, so that an
     * address still cached by a client does not name another domain now. */
    if (csprng_bytes((uint8_t *)&eng->next_idx, sizeof(eng->next_idx)) != 0) eng->next_idx = 0;
    return eng;
}

void dns_engine_clear_rules(dns_engine *eng) {
    if (!eng) return;
    free(eng->arena);   eng->arena = NULL;   eng->arena_len = 0; eng->arena_cap = 0;
    free(eng->slots);   eng->slots = NULL;   eng->count = 0;     eng->cap = 0;
    free(eng->kw_offs); eng->kw_offs = NULL; eng->kw_count = 0;  eng->kw_cap = 0;
    free(eng->ip_ranges); eng->ip_ranges = NULL; eng->ip_count = 0; eng->ip_cap = 0;
    eng->ip_sorted = 0;
    dom_table_grow(eng, 256);
}

void dns_engine_destroy(dns_engine *eng) {
    if (!eng) return;
    free(eng->arena);
    free(eng->slots);
    free(eng->kw_offs);
    free(eng->ip_ranges);
    pthread_mutex_destroy(&eng->mu);
    free(eng);
}

int dns_engine_add_domain_flags(dns_engine *eng, const char *domain, uint32_t flags) {
    if (!eng || !domain || !*domain || !(flags & (DOM_FLAG_EXACT | DOM_FLAG_SUFFIX))) return -1;
    char clean[256];
    const char *p = domain;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '.') {
        /* Leading dot (e.g. ".ua") means subdomains only */
        while (*p == '.') p++;
        flags = DOM_FLAG_SUFFIX;
    }
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == '.' || isspace((unsigned char)p[len - 1]))) len--;
    if (len == 0 || len >= sizeof(clean)) return -1;
    for (size_t i = 0; i < len; i++) clean[i] = (char)tolower((unsigned char)p[i]);
    clean[len] = '\0';

    if ((eng->count + 1) * 10 >= eng->cap * 6) {
        size_t ncap = eng->cap ? eng->cap * 2 : 256;
        if (dom_table_grow(eng, ncap) != 0) return -1;
    }

    uint32_t h = fnv1a_lower(clean);
    size_t idx = h & (eng->cap - 1);
    while (eng->slots[idx].off_flags) {
        if (eng->slots[idx].hash == h) {
            uint32_t off = (eng->slots[idx].off_flags & DOM_OFF_MASK) - 1;
            if (strcmp(eng->arena + off, clean) == 0) {
                eng->slots[idx].off_flags |= (flags & (DOM_FLAG_EXACT | DOM_FLAG_SUFFIX));
                return 0;
            }
        }
        idx = (idx + 1) & (eng->cap - 1);
    }

    uint32_t off1 = arena_append(eng, clean, len);
    if (off1 == 0) return -1;
    eng->slots[idx].off_flags = off1 | (flags & (DOM_FLAG_EXACT | DOM_FLAG_SUFFIX));
    eng->slots[idx].hash = h;
    eng->count++;
    return 0;
}

int dns_engine_add_domain(dns_engine *eng, const char *domain) {
    return dns_engine_add_domain_flags(eng, domain, DOM_FLAG_EXACT | DOM_FLAG_SUFFIX);
}

int dns_engine_add_exact_domain(dns_engine *eng, const char *domain) {
    return dns_engine_add_domain_flags(eng, domain, DOM_FLAG_EXACT);
}

int dns_engine_add_keyword(dns_engine *eng, const char *keyword) {
    if (!eng || !keyword || !*keyword) return -1;
    char clean[256];
    size_t len = strlen(keyword);
    if (len == 0 || len >= sizeof(clean)) return -1;
    for (size_t i = 0; i < len; i++) clean[i] = (char)tolower((unsigned char)keyword[i]);
    clean[len] = '\0';

    for (size_t i = 0; i < eng->kw_count; i++) {
        if (strcmp(eng->arena + (eng->kw_offs[i] - 1), clean) == 0) return 0;
    }
    if (eng->kw_count == eng->kw_cap) {
        size_t ncap = eng->kw_cap ? eng->kw_cap * 2 : 16;
        uint32_t *nk = realloc(eng->kw_offs, ncap * sizeof(uint32_t));
        if (!nk) return -1;
        eng->kw_offs = nk;
        eng->kw_cap = ncap;
    }
    uint32_t off1 = arena_append(eng, clean, len);
    if (off1 == 0) return -1;
    eng->kw_offs[eng->kw_count++] = off1;
    return 0;
}

int dns_engine_add_ip_range(dns_engine *eng, uint32_t from_host, uint32_t to_host) {
    if (!eng || from_host > to_host) return -1;
    if (eng->ip_count == eng->ip_cap) {
        size_t ncap = eng->ip_cap ? eng->ip_cap * 2 : 64;
        ip_range_t *nr = realloc(eng->ip_ranges, ncap * sizeof(ip_range_t));
        if (!nr) return -1;
        eng->ip_ranges = nr;
        eng->ip_cap = ncap;
    }
    eng->ip_ranges[eng->ip_count].from = from_host;
    eng->ip_ranges[eng->ip_count].to = to_host;
    eng->ip_count++;
    eng->ip_sorted = 0;
    return 0;
}

int dns_engine_add_cidr(dns_engine *eng, const char *cidr) {
    if (!eng || !cidr || !*cidr) return -1;
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", cidr);
    int prefix = 32;
    char *slash = strchr(buf, '/');
    if (slash) {
        *slash = '\0';
        prefix = atoi(slash + 1);
        if (prefix < 0 || prefix > 32) return -1;
    }
    struct in_addr in;
    if (inet_pton(AF_INET, buf, &in) != 1) return -1;
    uint32_t ip = ntohl(in.s_addr);
    uint32_t mask = (prefix == 0) ? 0u : (~0u << (32 - prefix));
    uint32_t from = ip & mask;
    uint32_t to = from | ~mask;
    return dns_engine_add_ip_range(eng, from, to);
}

static int cmp_ip_range(const void *a, const void *b) {
    const ip_range_t *ra = (const ip_range_t *)a;
    const ip_range_t *rb = (const ip_range_t *)b;
    if (ra->from < rb->from) return -1;
    if (ra->from > rb->from) return 1;
    if (ra->to < rb->to) return -1;
    if (ra->to > rb->to) return 1;
    return 0;
}

void dns_engine_finalize(dns_engine *eng) {
    if (!eng || eng->ip_count == 0 || eng->ip_sorted) return;
    qsort(eng->ip_ranges, eng->ip_count, sizeof(ip_range_t), cmp_ip_range);
    size_t out = 0;
    for (size_t i = 0; i < eng->ip_count; i++) {
        if (out > 0 && eng->ip_ranges[i].from <= eng->ip_ranges[out - 1].to + (eng->ip_ranges[out - 1].to < 0xffffffffu ? 1u : 0u)) {
            if (eng->ip_ranges[i].to > eng->ip_ranges[out - 1].to)
                eng->ip_ranges[out - 1].to = eng->ip_ranges[i].to;
        } else {
            eng->ip_ranges[out++] = eng->ip_ranges[i];
        }
    }
    eng->ip_count = out;
    eng->ip_sorted = 1;
}

int dns_engine_match_ip(const dns_engine *eng, uint32_t ip_net) {
    if (!eng || eng->ip_count == 0) return 0;
    uint32_t ip = ntohl(ip_net);
    if (!eng->ip_sorted) {
        for (size_t i = 0; i < eng->ip_count; i++) {
            if (ip >= eng->ip_ranges[i].from && ip <= eng->ip_ranges[i].to) return 1;
        }
        return 0;
    }
    size_t lo = 0, hi = eng->ip_count;
    while (lo < hi) {
        size_t mid = lo + ((hi - lo) >> 1);
        if (ip < eng->ip_ranges[mid].from) hi = mid;
        else if (ip > eng->ip_ranges[mid].to) lo = mid + 1;
        else return 1;
    }
    return 0;
}

int dns_engine_load_file(dns_engine *eng, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    int added = 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '#' || *p == ';' || *p == '\0') continue;
        char *end = p + strlen(p);
        while (end > p && isspace((unsigned char)end[-1])) *--end = '\0';
        if (strncmp(p, "domain:", 7) == 0) {
            p += 7;
            if (*p && dns_engine_add_domain(eng, p) == 0) added++;
        } else if (strncmp(p, "full:", 5) == 0) {
            p += 5;
            if (*p && dns_engine_add_exact_domain(eng, p) == 0) added++;
        } else if (strncmp(p, "keyword:", 8) == 0) {
            p += 8;
            if (*p && dns_engine_add_keyword(eng, p) == 0) added++;
        } else if (*p) {
            if (dns_engine_add_domain(eng, p) == 0) added++;
        }
    }
    fclose(f);
    return added;
}

/* ==================== Native sing-box .srs (v1/v2/v3) Binary Rule-Set Decoder ==================== */

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
} srs_rd;

static int srs_u8(srs_rd *r, uint8_t *out) {
    if (r->pos >= r->len) return -1;
    *out = r->buf[r->pos++];
    return 0;
}

static int srs_u64be(srs_rd *r, uint64_t *out) {
    if (r->pos + 8 > r->len) return -1;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | r->buf[r->pos + (size_t)i];
    r->pos += 8;
    *out = v;
    return 0;
}

static int srs_uvarint(srs_rd *r, uint64_t *out) {
    uint64_t x = 0;
    unsigned s = 0;
    for (int i = 0; i < 10; i++) {
        if (r->pos >= r->len) return -1;
        uint8_t b = r->buf[r->pos++];
        if (b < 0x80) {
            *out = x | ((uint64_t)b << s);
            return 0;
        }
        x |= (uint64_t)(b & 0x7fu) << s;
        s += 7;
    }
    return -1;
}

static int srs_skip_bytes(srs_rd *r, size_t n) {
    if (n > r->len - r->pos) return -1;
    r->pos += n;
    return 0;
}

static int srs_read_strings(srs_rd *r, dns_engine *eng, int add_as_keyword) {
    uint64_t cnt = 0;
    if (srs_uvarint(r, &cnt) != 0 || cnt > 1000000) return -1;
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t slen = 0;
        if (srs_uvarint(r, &slen) != 0 || slen > r->len - r->pos) return -1;
        if (add_as_keyword && slen > 0 && slen < 256) {
            char tmp[256];
            memcpy(tmp, r->buf + r->pos, (size_t)slen);
            tmp[slen] = '\0';
            dns_engine_add_keyword(eng, tmp);
        }
        r->pos += (size_t)slen;
    }
    return 0;
}

static int srs_read_u16_slice(srs_rd *r) {
    uint64_t cnt = 0;
    if (srs_uvarint(r, &cnt) != 0 || cnt > 1000000) return -1;
    return srs_skip_bytes(r, (size_t)(cnt * 2));
}

static int srs_read_u8_slice(srs_rd *r) {
    uint64_t cnt = 0;
    if (srs_uvarint(r, &cnt) != 0 || cnt > 1000000) return -1;
    return srs_skip_bytes(r, (size_t)cnt);
}

static int srs_read_ip_set(srs_rd *r, dns_engine *eng, int store_ipv4) {
    uint8_t ver = 0;
    if (srs_u8(r, &ver) != 0 || ver != 1) return -1;
    uint64_t cnt = 0;
    if (srs_u64be(r, &cnt) != 0 || cnt > 2000000) return -1;
    for (uint64_t i = 0; i < cnt; i++) {
        uint64_t alen1 = 0, alen2 = 0;
        if (srs_uvarint(r, &alen1) != 0 || (alen1 != 4 && alen1 != 16) || alen1 > r->len - r->pos) return -1;
        const uint8_t *a1 = r->buf + r->pos;
        r->pos += (size_t)alen1;
        if (srs_uvarint(r, &alen2) != 0 || (alen2 != 4 && alen2 != 16) || alen2 > r->len - r->pos) return -1;
        const uint8_t *a2 = r->buf + r->pos;
        r->pos += (size_t)alen2;
        if (store_ipv4 && alen1 == 4 && alen2 == 4) {
            uint32_t from = ((uint32_t)a1[0] << 24) | ((uint32_t)a1[1] << 16) | ((uint32_t)a1[2] << 8) | a1[3];
            uint32_t to   = ((uint32_t)a2[0] << 24) | ((uint32_t)a2[1] << 16) | ((uint32_t)a2[2] << 8) | a2[3];
            dns_engine_add_ip_range(eng, from, to);
        }
    }
    return 0;
}

/* Decode sagernet/sing succinctSet (LOUDS trie) and extract all domains & suffixes in O(N) */
static int srs_read_succinct_domains(srs_rd *r, dns_engine *eng, int store_domains) {
    uint8_t ver = 0;
    if (srs_u8(r, &ver) != 0 || ver != 0) return -1;

    uint64_t leaves_cnt = 0, bm_cnt = 0, lbl_cnt = 0;
    if (srs_uvarint(r, &leaves_cnt) != 0 || leaves_cnt > 1000000) return -1;
    if (leaves_cnt * 8 > r->len - r->pos) return -1;
    uint64_t *leaves = leaves_cnt ? malloc((size_t)leaves_cnt * sizeof(uint64_t)) : NULL;
    if (leaves_cnt && !leaves) return -1;
    for (uint64_t i = 0; i < leaves_cnt; i++) srs_u64be(r, &leaves[i]);

    if (srs_uvarint(r, &bm_cnt) != 0 || bm_cnt > 1000000 || bm_cnt * 8 > r->len - r->pos) {
        free(leaves); return -1;
    }
    uint64_t *bm = bm_cnt ? malloc((size_t)bm_cnt * sizeof(uint64_t)) : NULL;
    if (bm_cnt && !bm) { free(leaves); return -1; }
    for (uint64_t i = 0; i < bm_cnt; i++) srs_u64be(r, &bm[i]);

    if (srs_uvarint(r, &lbl_cnt) != 0 || lbl_cnt > r->len - r->pos) {
        free(leaves); free(bm); return -1;
    }
    const uint8_t *labels = r->buf + r->pos;
    r->pos += (size_t)lbl_cnt;

    if (!store_domains || bm_cnt == 0 || lbl_cnt == 0) {
        free(leaves); free(bm);
        return 0;
    }

    /* Count nodes (= number of 1-bits in labelBitmap) */
    int64_t last_one = -1;
    size_t ones = 0;
    for (uint64_t w = 0; w < bm_cnt; w++) {
        uint64_t v = bm[w];
        if (v) {
            for (int b = 0; b < 64; b++) {
                if ((v >> b) & 1ULL) {
                    ones++;
                    last_one = (int64_t)((w << 6) | (uint64_t)b);
                }
            }
        }
    }
    size_t zeros = (last_one >= 0) ? (size_t)(last_one + 1) - ones : 0;
    if (ones == 0 || ones != zeros + 1 || lbl_cnt != zeros) {
        free(leaves); free(bm);
        return -1;
    }

    /* Build compact LOUDS node index: for each node u in 0..ones-1,
     * child_start[u] = first edge index in labels[], child_end[u] = one past last edge.
     * Edge k connects node u -> child node (k + 1) with character labels[k]. */
    uint32_t *cstart = malloc((ones + 1) * sizeof(uint32_t));
    if (!cstart) { free(leaves); free(bm); return -1; }

    size_t cur_node = 0;
    uint32_t cur_zero = 0;
    cstart[0] = 0;
    for (int64_t bit = 0; bit <= last_one; bit++) {
        int is_one = (int)((bm[(size_t)bit >> 6] >> (bit & 63)) & 1ULL);
        if (is_one) {
            cur_node++;
            cstart[cur_node] = cur_zero;
        } else {
            cur_zero++;
        }
    }

    /* Iterative DFS over the LOUDS trie (max domain length <= 255) */
    typedef struct { uint32_t node; uint32_t edge; } dfs_frame;
    dfs_frame stack[260];
    char rev[260];
    char dom[260];
    int sp = 0;
    stack[0].node = 0;
    stack[0].edge = cstart[0];

    while (sp >= 0) {
        uint32_t u = stack[sp].node;
        if (stack[sp].edge == cstart[u]) {
            /* First visit to node u: check if it is a leaf */
            size_t lw = u >> 6;
            if (lw < (size_t)leaves_cnt && ((leaves[lw] >> (u & 63)) & 1ULL)) {
                int len = sp;
                if (len > 0 && len < 255) {
                    /* Reverse ASCII domain string */
                    for (int k = 0; k < len; k++) dom[k] = rev[len - 1 - k];
                    dom[len] = '\0';
                    if (dom[0] == '\r') {
                        /* prefixLabel: suffix match (e.g. ".example.com" or ".ua") */
                        dns_engine_add_domain_flags(eng, dom + 1, DOM_FLAG_SUFFIX);
                    } else if (dom[0] == '\n') {
                        /* rootLabel: matches both root and subdomains (example.com + *.example.com) */
                        dns_engine_add_domain_flags(eng, dom + 1, DOM_FLAG_EXACT | DOM_FLAG_SUFFIX);
                    } else {
                        /* exact domain */
                        dns_engine_add_domain_flags(eng, dom, DOM_FLAG_EXACT);
                    }
                }
            }
        }
        if (stack[sp].edge < cstart[u + 1]) {
            uint32_t e = stack[sp].edge++;
            if (sp < 256) {
                rev[sp] = (char)labels[e];
                uint32_t child = e + 1;
                if (child < ones) {
                    sp++;
                    stack[sp].node = child;
                    stack[sp].edge = cstart[child];
                }
            }
        } else {
            sp--;
        }
    }

    free(cstart);
    free(leaves);
    free(bm);
    return 0;
}

static int srs_skip_prefix(srs_rd *r) {
    uint64_t alen = 0;
    if (srs_uvarint(r, &alen) != 0 || (alen != 4 && alen != 16)) return -1;
    return srs_skip_bytes(r, (size_t)alen + 1); /* addr + bits byte */
}

static int srs_read_rule(srs_rd *r, dns_engine *eng, int depth);

static int srs_read_default_rule(srs_rd *r, dns_engine *eng) {
    for (;;) {
        uint8_t item = 0;
        if (srs_u8(r, &item) != 0) return -1;
        if (item == 0xFF) {
            /* The final item carries the invert flag. */
            uint8_t inv = 0;
            return srs_u8(r, &inv);
        }
        switch (item) {
            case 0x00: /* query_type */
                if (srs_read_u16_slice(r) != 0) return -1;
                break;
            case 0x01: /* network */
            case 0x04: /* domain_regex */
            case 0x08: /* source_port_range */
            case 0x0A: /* port_range */
            case 0x0B: /* process_name */
            case 0x0C: /* process_path */
            case 0x0D: /* package_name */
            case 0x0E: /* wifi_ssid */
            case 0x0F: /* wifi_bssid */
            case 0x11: /* process_path_regex */
            case 0x17: /* package_name_regex */
                if (srs_read_strings(r, eng, 0) != 0) return -1;
                break;
            case 0x02: /* domain (succinctSet) */
                if (srs_read_succinct_domains(r, eng, 1) != 0) return -1;
                break;
            case 0x03: /* domain_keyword */
                if (srs_read_strings(r, eng, 1) != 0) return -1;
                break;
            case 0x05: /* source_ip_cidr */
                if (srs_read_ip_set(r, eng, 0) != 0) return -1;
                break;
            case 0x06: /* ip_cidr */
                if (srs_read_ip_set(r, eng, 1) != 0) return -1;
                break;
            case 0x07: /* source_port */
            case 0x09: /* port */
                if (srs_read_u16_slice(r) != 0) return -1;
                break;
            case 0x10: /* adguard_domain (succinctSet) */
                if (srs_read_succinct_domains(r, eng, 0) != 0) return -1;
                break;
            case 0x12: /* network_type */
                if (srs_read_u8_slice(r) != 0) return -1;
                break;
            case 0x13: /* network_is_expensive (no payload) */
            case 0x14: /* network_is_constrained (no payload) */
                break;
            case 0x15: { /* network_interface_address */
                uint64_t sz = 0;
                if (srs_uvarint(r, &sz) != 0) return -1;
                for (uint64_t i = 0; i < sz; i++) {
                    uint8_t k = 0; uint64_t pc = 0;
                    if (srs_u8(r, &k) != 0 || srs_uvarint(r, &pc) != 0) return -1;
                    for (uint64_t j = 0; j < pc; j++) if (srs_skip_prefix(r) != 0) return -1;
                }
                break;
            }
            case 0x16: { /* default_interface_address */
                uint64_t pc = 0;
                if (srs_uvarint(r, &pc) != 0) return -1;
                for (uint64_t j = 0; j < pc; j++) if (srs_skip_prefix(r) != 0) return -1;
                break;
            }
            default: {
                uint16_t unused_check = 0;
                (void)unused_check;
                return -1;
            }
        }
    }
}

static int srs_read_rule(srs_rd *r, dns_engine *eng, int depth) {
    if (depth > 32) return -1;
    uint8_t rtype = 0;
    if (srs_u8(r, &rtype) != 0) return -1;
    if (rtype == 0) {
        return srs_read_default_rule(r, eng);
    } else if (rtype == 1) {
        uint8_t mode = 0, inv = 0;
        uint64_t cnt = 0;
        if (srs_u8(r, &mode) != 0 || srs_uvarint(r, &cnt) != 0 || cnt > 10000) return -1;
        for (uint64_t i = 0; i < cnt; i++) {
            if (srs_read_rule(r, eng, depth + 1) != 0) return -1;
        }
        if (srs_u8(r, &inv) != 0) return -1;
        return 0;
    }
    return -1;
}

int dns_engine_load_srs(dns_engine *eng, const char *path) {
    if (!eng || !path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    if (fsz <= 4 || fsz > 8 * 1024 * 1024) { fclose(f); return -1; }
    fseek(f, 0, SEEK_SET);
    uint8_t *comp = malloc((size_t)fsz);
    if (!comp) { fclose(f); return -1; }
    if (fread(comp, 1, (size_t)fsz, f) != (size_t)fsz) { free(comp); fclose(f); return -1; }
    fclose(f);

    if (comp[0] != 'S' || comp[1] != 'R' || comp[2] != 'S' || comp[3] == 0 || comp[3] > 3) {
        free(comp);
        return -1;
    }

    /* Inflate zlib stream */
    size_t out_cap = (size_t)fsz * 4;
    if (out_cap < 16384) out_cap = 16384;
    uint8_t *raw = malloc(out_cap);
    if (!raw) { free(comp); return -1; }

    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    zs.next_in = comp + 4;
    zs.avail_in = (uInt)(fsz - 4);
    if (inflateInit(&zs) != Z_OK) { free(comp); free(raw); return -1; }

    size_t out_len = 0;
    int zrc = Z_OK;
    while (zrc != Z_STREAM_END) {
        if (out_len == out_cap) {
            if (out_cap >= 16 * 1024 * 1024) { inflateEnd(&zs); free(comp); free(raw); return -1; }
            out_cap *= 2;
            uint8_t *nr = realloc(raw, out_cap);
            if (!nr) { inflateEnd(&zs); free(comp); free(raw); return -1; }
            raw = nr;
        }
        zs.next_out = raw + out_len;
        zs.avail_out = (uInt)(out_cap - out_len);
        zrc = inflate(&zs, Z_NO_FLUSH);
        if (zrc != Z_OK && zrc != Z_STREAM_END) {
            inflateEnd(&zs); free(comp); free(raw); return -1;
        }
        out_len = out_cap - zs.avail_out;
    }
    inflateEnd(&zs);
    free(comp);

    srs_rd rd = { .buf = raw, .len = out_len, .pos = 0 };
    uint64_t rcount = 0;
    int rc = 0;
    if (srs_uvarint(&rd, &rcount) != 0 || rcount > 100000) {
        rc = -1;
    } else {
        for (uint64_t i = 0; i < rcount; i++) {
            if (srs_read_rule(&rd, eng, 0) != 0) { rc = -1; break; }
        }
    }
    free(raw);
    return rc;
}

/* ==================== Fast O(labels) Domain Matching ==================== */

static uint32_t dom_table_lookup_flags(const dns_engine *eng, const char *s) {
    if (!eng->cap) return 0;
    uint32_t h = fnv1a_lower(s);
    size_t idx = h & (eng->cap - 1);
    while (eng->slots[idx].off_flags) {
        if (eng->slots[idx].hash == h) {
            uint32_t off = (eng->slots[idx].off_flags & DOM_OFF_MASK) - 1;
            if (strcmp(eng->arena + off, s) == 0) {
                return eng->slots[idx].off_flags & (DOM_FLAG_EXACT | DOM_FLAG_SUFFIX);
            }
        }
        idx = (idx + 1) & (eng->cap - 1);
    }
    return 0;
}

int dns_engine_match_domain(const dns_engine *eng, const char *domain) {
    if (!eng || !domain || !*domain) return 0;
    char clean[256];
    size_t len = strlen(domain);
    while (len > 0 && domain[len - 1] == '.') len--;
    if (len == 0 || len >= sizeof(clean)) return 0;
    for (size_t i = 0; i < len; i++) clean[i] = (char)tolower((unsigned char)domain[i]);
    clean[len] = '\0';

    /* 1. Exact match check on full domain */
    uint32_t f = dom_table_lookup_flags(eng, clean);
    if (f & DOM_FLAG_EXACT) return 1;

    /* 2. Walk parent labels for suffix match (handles both "example.com" and ".ua") */
    const char *p = strchr(clean, '.');
    while (p && p[1]) {
        p++;
        f = dom_table_lookup_flags(eng, p);
        if (f & DOM_FLAG_SUFFIX) return 1;
        p = strchr(p, '.');
    }

    /* 3. Keyword substring fallback (only if keywords exist) */
    for (size_t i = 0; i < eng->kw_count; i++) {
        if (strstr(clean, eng->arena + (eng->kw_offs[i] - 1)) != NULL) return 1;
    }
    return 0;
}

/* ==================== FakeIP Pool & DNS Packet Handling ==================== */

uint32_t dns_engine_fakeip_alloc(dns_engine *eng, const char *domain) {
    char clean[256];
    size_t len = strlen(domain);
    while (len > 0 && domain[len - 1] == '.') len--;
    if (len >= sizeof(clean)) len = sizeof(clean) - 1;
    for (size_t i = 0; i < len; i++) clean[i] = (char)tolower((unsigned char)domain[i]);
    clean[len] = '\0';
    uint32_t h = fnv1a_lower(clean);

    pthread_mutex_lock(&eng->mu);
    for (uint32_t i = 0; i < FAKEIP_POOL_SIZE; i++) {
        if (eng->pool[i].used && eng->pool[i].hash == h && strcmp(eng->pool[i].domain, clean) == 0) {
            pthread_mutex_unlock(&eng->mu);
            return htonl(FAKEIP_BASE_IP + i);
        }
    }
    uint32_t slot = eng->next_idx % FAKEIP_POOL_SIZE;
    eng->next_idx = (slot + 1) % FAKEIP_POOL_SIZE;
    snprintf(eng->pool[slot].domain, sizeof(eng->pool[slot].domain), "%s", clean);
    eng->pool[slot].hash = h;
    eng->pool[slot].used = 1;
    pthread_mutex_unlock(&eng->mu);
    return htonl(FAKEIP_BASE_IP + slot);
}

int dns_engine_fakeip_lookup(dns_engine *eng, uint32_t ip_net, char *out_domain, size_t max_len) {
    uint32_t ip = ntohl(ip_net);
    if ((ip & FAKEIP_MASK) != FAKEIP_NET) return 0;
    if (ip < FAKEIP_BASE_IP) return 0;
    uint32_t slot = ip - FAKEIP_BASE_IP;
    if (slot >= FAKEIP_POOL_SIZE) return 0;

    pthread_mutex_lock(&eng->mu);
    if (!eng->pool[slot].used) {
        pthread_mutex_unlock(&eng->mu);
        return 0;
    }
    snprintf(out_domain, max_len, "%s", eng->pool[slot].domain);
    pthread_mutex_unlock(&eng->mu);
    return 1;
}

static int parse_dns_question(const uint8_t *pkt, size_t len, char *qname, size_t qmax,
                              uint16_t *qtype, uint16_t *qclass, size_t *qend) {
    if (len < 17) return -1;
    size_t pos = 12, out = 0;
    while (pos < len) {
        uint8_t llen = pkt[pos++];
        if (llen == 0) break;
        if ((llen & 0xc0) != 0 || pos + llen > len) return -1;
        if (out > 0) {
            if (out + 1 >= qmax) return -1;
            qname[out++] = '.';
        }
        if (out + llen >= qmax) return -1;
        memcpy(qname + out, pkt + pos, llen);
        out += llen;
        pos += llen;
    }
    qname[out] = '\0';
    if (pos + 4 > len) return -1;
    *qtype  = (uint16_t)(((uint16_t)pkt[pos] << 8) | pkt[pos + 1]);
    *qclass = (uint16_t)(((uint16_t)pkt[pos + 2] << 8) | pkt[pos + 3]);
    *qend = pos + 4;
    return 0;
}

static int forward_upstream_udp(const dns_engine *eng, const uint8_t *query, size_t qlen,
                                uint8_t *resp, size_t resp_max) {
    struct sockaddr_in dst;
    if (dns_engine_get_upstream(eng, &dst) != 0) return -1;

    for (int attempt = 0; attempt < 2; attempt++) {
        int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return -1;
        if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) == 0 &&
            send(fd, query, qlen, 0) == (ssize_t)qlen) {
            struct pollfd pfd = { .fd = fd, .events = POLLIN };
            if (poll(&pfd, 1, 1500) > 0) {
                ssize_t n = recv(fd, resp, resp_max, 0);
                close(fd);
                if (n > 0) return (int)n;
                continue;
            }
        }
        close(fd);
    }
    return -1;
}

int dns_engine_get_upstream(const dns_engine *eng, struct sockaddr_in *dst) {
    if (!eng || !dst) return -1;
    memset(dst, 0, sizeof(*dst));
    dst->sin_family = AF_INET;
    dst->sin_port = htons(eng->upstream_port);
    return inet_pton(AF_INET, eng->upstream_ip, &dst->sin_addr) == 1 ? 0 : -1;
}

int dns_engine_handle_local(dns_engine *eng, const uint8_t *query, size_t qlen,
                            uint8_t *resp_buf, size_t resp_max) {
    char qname[256];
    uint16_t qtype = 0, qclass = 0;
    size_t qend = 0;
    if (parse_dns_question(query, qlen, qname, sizeof(qname), &qtype, &qclass, &qend) != 0)
        return -1;

    if (dns_engine_match_domain(eng, qname)) {
        if (qend + 16 > resp_max) return -1;
        memcpy(resp_buf, query, qend);
        resp_buf[2] = (uint8_t)(0x81 | (query[2] & 0x01));
        resp_buf[3] = 0x80;
        resp_buf[4] = 0; resp_buf[5] = 1;
        resp_buf[8] = 0; resp_buf[9] = 0;
        resp_buf[10] = 0; resp_buf[11] = 0;

        if (qtype == 1 && qclass == 1) {
            uint32_t fake_ip = dns_engine_fakeip_alloc(eng, qname);
            resp_buf[6] = 0; resp_buf[7] = 1;
            size_t p = qend;
            resp_buf[p++] = 0xc0; resp_buf[p++] = 0x0c;
            resp_buf[p++] = 0x00; resp_buf[p++] = 0x01;
            resp_buf[p++] = 0x00; resp_buf[p++] = 0x01;
            uint32_t ttl = eng->fakeip_ttl;
            resp_buf[p++] = (uint8_t)(ttl >> 24);
            resp_buf[p++] = (uint8_t)(ttl >> 16);
            resp_buf[p++] = (uint8_t)(ttl >> 8);
            resp_buf[p++] = (uint8_t)ttl;
            resp_buf[p++] = 0x00; resp_buf[p++] = 0x04;
            memcpy(resp_buf + p, &fake_ip, 4); p += 4;
            return (int)p;
        }
        resp_buf[6] = 0; resp_buf[7] = 0;
        return (int)qend;
    }

    return 0;
}

int dns_engine_handle_query(dns_engine *eng, const uint8_t *query, size_t qlen,
                            uint8_t *resp_buf, size_t resp_max) {
    int local_rc = dns_engine_handle_local(eng, query, qlen, resp_buf, resp_max);
    if (local_rc != 0) return local_rc;
    return forward_upstream_udp(eng, query, qlen, resp_buf, resp_max);
}

int dns_open_socket(const char *bind_ip, uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) { close(fd); return -1; }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }
    return fd;
}

size_t dns_engine_domain_count(const dns_engine *eng) { return eng ? eng->count : 0; }
size_t dns_engine_keyword_count(const dns_engine *eng) { return eng ? eng->kw_count : 0; }
size_t dns_engine_ip_range_count(const dns_engine *eng) { return eng ? eng->ip_count : 0; }
size_t dns_engine_memory_bytes(const dns_engine *eng) {
    if (!eng) return 0;
    return eng->arena_cap + eng->cap * sizeof(dom_slot)
         + eng->kw_cap * sizeof(uint32_t) + eng->ip_cap * sizeof(ip_range_t);
}
