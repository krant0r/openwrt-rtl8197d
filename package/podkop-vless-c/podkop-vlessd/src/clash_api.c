#define _GNU_SOURCE
#include "clash_api.h"
#include "crypto.h"
#include "vless.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int clash_api_open_socket(const char *bind_ip, uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) { close(fd); return -1; }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }
    if (listen(fd, 16) != 0) { close(fd); return -1; }
    return fd;
}

static void send_json(int fd, int status, const char *status_text, const char *body) {
    char hdr[512];
    size_t blen = strlen(body);
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        status, status_text, blen);
    send(fd, hdr, (size_t)hlen, MSG_NOSIGNAL);
    send(fd, body, blen, MSG_NOSIGNAL);
}

static int measure_outbound_delay_ms(const vless_outbound_cfg *ob, uint32_t outbound_mark) {
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    vless_conn *vc = calloc(1, sizeof(*vc));
    if (!vc) return -1;
    const char *host = "cp.cloudflare.com";
    int rc = vless_connect(vc, ob, 2, (const uint8_t *)host, (uint8_t)strlen(host), 80, 5000, outbound_mark);
    if (rc == 0) {
        const char *req = "GET /generate_204 HTTP/1.1\r\nHost: cp.cloudflare.com\r\nConnection: close\r\n\r\n";
        if (vless_write(vc, (const uint8_t *)req, strlen(req)) > 0) {
            uint8_t buf[256];
            /* The socket is non-blocking after vless_connect() */
            ssize_t rn;
            while ((rn = vless_read(vc, buf, sizeof(buf))) == -2) {
                struct pollfd pfd = { .fd = vc->tls.fd, .events = POLLIN };
                clock_gettime(CLOCK_MONOTONIC, &t1);
                long left = 10000 - ((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
                if (left <= 0 || poll(&pfd, 1, (int)left) <= 0) break;
            }
            if (rn <= 0) rc = -1;
        } else {
            rc = -1;
        }
    }
    vless_close(vc);
    free(vc);
    if (rc != 0) return -1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    return ms > 0 ? (int)ms : 1;
}

static int authorized(const char *req, const char *secret) {
    if (!secret[0]) return 1;
    const char *end = strstr(req, "\r\n\r\n");
    const char *h = strcasestr(req, "\r\nAuthorization: Bearer ");
    if (!h || (end && h > end)) return 0;
    h += strlen("\r\nAuthorization: Bearer ");
    size_t len = strcspn(h, "\r\n");
    return len == strlen(secret) && ct_memcmp(h, secret, len) == 0;
}

void clash_api_handle_client(int fd, app_config *cfg) {
    struct timeval tv = { .tv_sec = 3, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    char req[2048];
    ssize_t n = recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0) { close(fd); return; }
    req[n] = '\0';

    char method[16] = {0}, path[256] = {0};
    if (sscanf(req, "%15s %255s", method, path) != 2) {
        send_json(fd, 400, "Bad Request", "{\"message\":\"bad request\"}");
        close(fd);
        return;
    }
    char *q = strchr(path, '?');
    if (q) *q = '\0';

    if (!authorized(req, cfg->clash_secret)) {
        send_json(fd, 401, "Unauthorized", "{\"message\":\"Unauthorized\"}");
        close(fd);
        return;
    }

    if (strcmp(method, "GET") == 0 && strcmp(path, "/version") == 0) {
        extern volatile unsigned long g_stat_conns, g_stat_vision_dw, g_stat_vision_dr;
        extern dns_engine *g_dns;
        char vbuf[384];
        snprintf(vbuf, sizeof(vbuf),
            "{\"version\":\"podkop-vlessd 1.0.0\",\"meta\":true,\"connections\":%lu,\"vision_direct_write\":%lu,\"vision_direct_read\":%lu,\"domains\":%zu,\"keywords\":%zu,\"ip_ranges\":%zu,\"rules_mem_kb\":%zu}",
            g_stat_conns, g_stat_vision_dw, g_stat_vision_dr,
            dns_engine_domain_count(g_dns),
            dns_engine_keyword_count(g_dns),
            dns_engine_ip_range_count(g_dns),
            (dns_engine_memory_bytes(g_dns) + 1023) / 1024);
        send_json(fd, 200, "OK", vbuf);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/proxies") == 0) {
        char body[8192];
        size_t pos = 0;
        pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "{\"proxies\":{");
        for (int i = 0; i < cfg->outbound_count; i++) {
            pos += (size_t)snprintf(body + pos, sizeof(body) - pos,
                "%s\"%s\":{\"name\":\"%s\",\"type\":\"VLESS\",\"udp\":false,\"history\":[]}",
                i ? "," : "", cfg->outbounds[i].tag, cfg->outbounds[i].tag);
        }
        int has_group = 0;
        for (int i = 0; i < cfg->outbound_count; i++) {
            if (strcmp(cfg->outbounds[i].tag, cfg->group_tag) == 0) has_group = 1;
        }
        if (!has_group) {
            const char *now = cfg->outbound_count > 0 ? cfg->outbounds[cfg->active_outbound].tag : "DIRECT";
            pos += (size_t)snprintf(body + pos, sizeof(body) - pos,
                "%s\"%s\":{\"name\":\"%s\",\"type\":\"Selector\",\"now\":\"%s\",\"all\":[",
                cfg->outbound_count ? "," : "", cfg->group_tag, cfg->group_tag, now);
            for (int i = 0; i < cfg->outbound_count; i++) {
                pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "%s\"%s\"", i ? "," : "", cfg->outbounds[i].tag);
            }
            pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "]}}");
        } else {
            pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "}}");
        }
        send_json(fd, 200, "OK", body);
    } else if (strcmp(method, "GET") == 0 && strncmp(path, "/proxies/", 9) == 0 && strstr(path, "/delay")) {
        char tag[64] = {0};
        const char *end = strstr(path + 9, "/delay");
        size_t tlen = (size_t)(end - (path + 9));
        if (tlen >= sizeof(tag)) tlen = sizeof(tag) - 1;
        memcpy(tag, path + 9, tlen);
        int idx = -1;
        for (int i = 0; i < cfg->outbound_count; i++) {
            if (strcmp(cfg->outbounds[i].tag, tag) == 0) { idx = i; break; }
        }
        if (idx < 0 && strcmp(tag, cfg->group_tag) == 0 && cfg->outbound_count > 0) idx = cfg->active_outbound;
        if (idx < 0) {
            send_json(fd, 404, "Not Found", "{\"message\":\"proxy not found\"}");
        } else {
            int ms = measure_outbound_delay_ms(&cfg->outbounds[idx], cfg->outbound_mark);
            if (ms < 0) {
                send_json(fd, 504, "Gateway Timeout", "{\"message\":\"timeout\"}");
            } else {
                char body[64];
                snprintf(body, sizeof(body), "{\"delay\":%d}", ms);
                send_json(fd, 200, "OK", body);
            }
        }
    } else if (strcmp(method, "GET") == 0 && strncmp(path, "/group/", 7) == 0 && strstr(path, "/delay")) {
        char body[2048];
        size_t pos = 0;
        pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "{");
        int first = 1;
        for (int i = 0; i < cfg->outbound_count; i++) {
            int ms = measure_outbound_delay_ms(&cfg->outbounds[i], cfg->outbound_mark);
            if (ms > 0) {
                pos += (size_t)snprintf(body + pos, sizeof(body) - pos, "%s\"%s\":%d",
                                        first ? "" : ",", cfg->outbounds[i].tag, ms);
                first = 0;
            }
        }
        snprintf(body + pos, sizeof(body) - pos, "}");
        send_json(fd, 200, "OK", body);
    } else if (strcmp(method, "PUT") == 0 && strncmp(path, "/proxies/", 9) == 0) {
        const char *body = strstr(req, "\r\n\r\n");
        if (body) {
            const char *np = strstr(body, "\"name\"");
            if (np) {
                const char *q1 = strchr(np + 6, '"');
                const char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                if (q1 && q2) {
                    char target[64] = {0};
                    size_t tl = (size_t)(q2 - q1 - 1);
                    if (tl >= sizeof(target)) tl = sizeof(target) - 1;
                    memcpy(target, q1 + 1, tl);
                    for (int i = 0; i < cfg->outbound_count; i++) {
                        if (strcmp(cfg->outbounds[i].tag, target) == 0) {
                            cfg->active_outbound = i;
                            send_json(fd, 204, "No Content", "");
                            close(fd);
                            return;
                        }
                    }
                }
            }
        }
        send_json(fd, 400, "Bad Request", "{\"message\":\"invalid proxy\"}");
    } else {
        send_json(fd, 200, "OK", "{\"hello\":\"podkop-vlessd\"}");
    }
    close(fd);
}
