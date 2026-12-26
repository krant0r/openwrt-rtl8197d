#define _GNU_SOURCE
#include "clash_api.h"
#include "config.h"
#include "dns.h"
#include "vless.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>

#ifndef IP_TRANSPARENT
#define IP_TRANSPARENT 19
#endif
#ifndef SO_ORIGINAL_DST
#define SO_ORIGINAL_DST 80
#endif

volatile unsigned long g_stat_conns = 0;
volatile unsigned long g_stat_vision_dw = 0;
volatile unsigned long g_stat_vision_dr = 0;

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_reload = 0;
static void on_hup(int s) { (void)s; g_reload = 1; }
static app_config g_cfg;
dns_engine *g_dns = NULL;
static pthread_attr_t g_thr_attr;

static void on_sig(int sig) { (void)sig; g_stop = 1; }

static int send_all_raw(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int recv_exact(int fd, uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = recv(fd, buf + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

/* A connection takes about 150 KB. Above the limit new ones wait in the listen
 * queue. */
#define MAX_WORKERS     80
#define MAX_API_WORKERS 4
#define RELAY_IDLE_S    300
static volatile int g_workers = 0;
static volatile int g_api_workers = 0;

static void relay_vless(int client_fd, vless_conn *vc) {
    uint8_t buf[16384];
    int c_eof = 0, s_eof = 0;
    int counted_dw = 0, counted_dr = 0;
    int idle_s = 0;
    __sync_fetch_and_add(&g_stat_conns, 1);

    while (!g_stop && (!c_eof || !s_eof)) {
        /* Drain any already-buffered bytes from vless_conn before polling */
        if (!s_eof && (vc->read_pos < vc->read_len ||
                       vc->tls.app_pos < vc->tls.app_len ||
                       (vc->tls.raw_pos < vc->tls.raw_len))) {
            ssize_t n = vless_read(vc, buf, sizeof(buf));
            if (n > 0) {
                if (!counted_dr && vc->direct_read) { counted_dr = 1; __sync_fetch_and_add(&g_stat_vision_dr, 1); }
                if (send_all_raw(client_fd, buf, (size_t)n) != 0) break;
                continue;
            } else if (n == 0) {
                s_eof = 1;
                shutdown(client_fd, SHUT_WR);
                continue;
            } else if (n != -2) {
                break;
            }
        }

        struct pollfd pfds[2];
        pfds[0].fd = c_eof ? -1 : client_fd;
        pfds[0].events = POLLIN;
        pfds[1].fd = s_eof ? -1 : vc->tls.fd;
        pfds[1].events = POLLIN;

        /* The request goes out with the first bytes of the client. If the server
         * has to talk first (SMTP, FTP), send it alone. */
        int busy = g_workers > MAX_WORKERS / 2;
        int wait_ms = !vc->req_sent ? 200 : (busy && (c_eof || s_eof)) ? 3000 : 30000;
        int pr = poll(pfds, 2, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            if (!vc->req_sent) {
                if (vless_write(vc, buf, 0) < 0) break;
                continue;
            }
            idle_s += 30;
            if (idle_s >= RELAY_IDLE_S || c_eof || s_eof || busy) break;
            continue;
        }
        idle_s = 0;

        if (!c_eof && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(client_fd, buf, sizeof(buf), 0);
            if (n > 0) {
                if (vless_write(vc, buf, (size_t)n) < 0) break;
                if (!counted_dw && vc->direct_write) { counted_dw = 1; __sync_fetch_and_add(&g_stat_vision_dw, 1); }
            } else {
                c_eof = 1;
                if (!vc->req_sent) break;
                if (vc->direct_write) shutdown(vc->tls.fd, SHUT_WR);
                if (s_eof) break;
            }
        }
        if (!s_eof && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = vless_read(vc, buf, sizeof(buf));
            if (n > 0) {
                if (!counted_dr && vc->direct_read) { counted_dr = 1; __sync_fetch_and_add(&g_stat_vision_dr, 1); }
                if (send_all_raw(client_fd, buf, (size_t)n) != 0) break;
            } else if (n == 0) {
                s_eof = 1;
                shutdown(client_fd, SHUT_WR);
                if (c_eof) break;
            } else if (n != -2) {
                break;
            }
        }
    }
}

/* A FakeIP address that names no domain (handed out before a restart). It means
 * nothing to the server. */
static int is_unknown_fakeip(uint32_t ip_net) {
    return (ntohl(ip_net) & FAKEIP_MASK) == FAKEIP_NET;
}

typedef struct {
    int fd;
    int mode; /* 0 = TPROXY, 1 = SOCKS5/HTTP, 2 = Clash API */
} worker_arg;

static void handle_tproxy_conn(int cfd) {
    struct sockaddr_in dst;
    socklen_t dlen = sizeof(dst);
    if (getsockopt(cfd, SOL_IP, SO_ORIGINAL_DST, &dst, &dlen) != 0) {
        dlen = sizeof(dst);
        if (getsockname(cfd, (struct sockaddr *)&dst, &dlen) != 0) { close(cfd); return; }
    }
    uint16_t dst_port = ntohs(dst.sin_port);
    if (dst_port == g_cfg.tproxy_port || dst.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) { close(cfd); return; }

    uint8_t atyp = 1;
    uint8_t addr[256];
    uint8_t addr_len = 4;
    char domain[256];
    if (g_dns && dns_engine_fakeip_lookup(g_dns, dst.sin_addr.s_addr, domain, sizeof(domain))) {
        atyp = 2;
        addr_len = (uint8_t)strlen(domain);
        memcpy(addr, domain, addr_len);
    } else if (is_unknown_fakeip(dst.sin_addr.s_addr)) {
        close(cfd); return;
    } else {
        memcpy(addr, &dst.sin_addr.s_addr, 4);
    }

    if (g_cfg.outbound_count <= 0) { close(cfd); return; }
    vless_conn *vc = calloc(1, sizeof(*vc));
    if (!vc) { close(cfd); return; }
    int one = 1;
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    if (vless_connect(vc, &g_cfg.outbounds[g_cfg.active_outbound],
                      atyp, addr, addr_len, dst_port, 10000, g_cfg.outbound_mark) == 0) {
        relay_vless(cfd, vc);
    }
    vless_close(vc);
    free(vc);
    close(cfd);
}

static void handle_socks_conn(int cfd) {
    struct timeval tv = { .tv_sec = 10, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int one = 1;
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    uint8_t ver;
    if (recv_exact(cfd, &ver, 1) != 0) { close(cfd); return; }

    uint8_t atyp = 0, addr[256], addr_len = 0;
    uint16_t dst_port = 0;
    int is_http_connect = 0;

    if (ver == 0x05) {
        /* SOCKS5 */
        uint8_t nmethods = 0, methods[256];
        if (recv_exact(cfd, &nmethods, 1) != 0 || recv_exact(cfd, methods, nmethods) != 0) { close(cfd); return; }
        uint8_t greet[2] = { 0x05, 0x00 };
        if (send_all_raw(cfd, greet, 2) != 0) { close(cfd); return; }

        uint8_t req[4];
        if (recv_exact(cfd, req, 4) != 0 || req[0] != 0x05 || req[1] != 0x01) { close(cfd); return; }
        if (req[3] == 0x01) {
            atyp = 1; addr_len = 4;
            if (recv_exact(cfd, addr, 4) != 0) { close(cfd); return; }
            /* Check if FakeIP was passed by IPv4! */
            uint32_t ip_net;
            memcpy(&ip_net, addr, 4);
            char dom[256];
            if (g_dns && dns_engine_fakeip_lookup(g_dns, ip_net, dom, sizeof(dom))) {
                atyp = 2; addr_len = (uint8_t)strlen(dom); memcpy(addr, dom, addr_len);
            } else if (is_unknown_fakeip(ip_net)) {
                close(cfd); return;
            }
        } else if (req[3] == 0x03) {
            atyp = 2;
            if (recv_exact(cfd, &addr_len, 1) != 0 || recv_exact(cfd, addr, addr_len) != 0) { close(cfd); return; }
        } else if (req[3] == 0x04) {
            atyp = 3; addr_len = 16;
            if (recv_exact(cfd, addr, 16) != 0) { close(cfd); return; }
        } else {
            close(cfd); return;
        }
        uint8_t pbuf[2];
        if (recv_exact(cfd, pbuf, 2) != 0) { close(cfd); return; }
        dst_port = (uint16_t)(((uint16_t)pbuf[0] << 8) | pbuf[1]);
    }

    uint8_t leftover[1024];
    size_t leftover_len = 0;

    if (ver == 'C') {
        /* HTTP CONNECT host:port HTTP/1.1 */
        is_http_connect = 1;
        char hdr[1024];
        hdr[0] = (char)ver;
        size_t pos = 1;
        char *hdr_end = NULL;
        while (pos + 1 < sizeof(hdr)) {
            ssize_t n = recv(cfd, hdr + pos, sizeof(hdr) - 1 - pos, 0);
            if (n <= 0) { close(cfd); return; }
            pos += (size_t)n;
            hdr[pos] = '\0';
            hdr_end = strstr(hdr, "\r\n\r\n");
            if (hdr_end) break;
        }
        if (!hdr_end) { close(cfd); return; }
        size_t body_off = (size_t)((hdr_end + 4) - hdr);
        if (pos > body_off) {
            leftover_len = pos - body_off;
            memcpy(leftover, hdr + body_off, leftover_len);
        }
        char method[16], target[300];
        if (sscanf(hdr, "%15s %299s", method, target) != 2 || strcmp(method, "CONNECT") != 0) {
            close(cfd); return;
        }
        char *host_str = target;
        char *colon = NULL;
        if (target[0] == '[') {
            char *rb = strchr(target, ']');
            if (!rb || rb[1] != ':') { close(cfd); return; }
            *rb = '\0';
            host_str = target + 1;
            colon = rb + 1;
        } else {
            colon = strrchr(target, ':');
            if (!colon) { close(cfd); return; }
            *colon = '\0';
        }
        int pnum = atoi(colon + 1);
        if (pnum <= 0 || pnum > 65535) { close(cfd); return; }
        dst_port = (uint16_t)pnum;

        struct in_addr in4;
        struct in6_addr in6;
        if (inet_pton(AF_INET, host_str, &in4) == 1) {
            char dom[256];
            if (g_dns && dns_engine_fakeip_lookup(g_dns, in4.s_addr, dom, sizeof(dom))) {
                atyp = 2; addr_len = (uint8_t)strlen(dom); memcpy(addr, dom, addr_len);
            } else if (is_unknown_fakeip(in4.s_addr)) {
                close(cfd); return;
            } else {
                atyp = 1; addr_len = 4; memcpy(addr, &in4.s_addr, 4);
            }
        } else if (inet_pton(AF_INET6, host_str, &in6) == 1) {
            atyp = 3; addr_len = 16; memcpy(addr, &in6, 16);
        } else {
            size_t hlen = strlen(host_str);
            if (hlen == 0 || hlen > 255) { close(cfd); return; }
            atyp = 2; addr_len = (uint8_t)hlen; memcpy(addr, host_str, addr_len);
        }
    } else if (ver != 0x05) {
        close(cfd);
        return;
    }

    if (g_cfg.outbound_count <= 0) { close(cfd); return; }
    vless_conn *vc = calloc(1, sizeof(*vc));
    if (!vc) { close(cfd); return; }

    int rc = vless_connect(vc, &g_cfg.outbounds[g_cfg.active_outbound],
                           atyp, addr, addr_len, dst_port, 10000, g_cfg.outbound_mark);
    if (rc != 0) {
        if (is_http_connect) {
            const char *err = "HTTP/1.1 502 Bad Gateway\r\n\r\n";
            send_all_raw(cfd, (const uint8_t *)err, strlen(err));
        } else {
            uint8_t rep[10] = { 0x05, 0x05, 0x00, 0x01, 0,0,0,0, 0,0 };
            send_all_raw(cfd, rep, 10);
        }
        vless_close(vc);
        free(vc);
        close(cfd);
        return;
    }

    if (is_http_connect) {
        const char *ok = "HTTP/1.1 200 Connection Established\r\n\r\n";
        if (send_all_raw(cfd, (const uint8_t *)ok, strlen(ok)) != 0) {
            vless_close(vc); free(vc); close(cfd); return;
        }
    } else {
        uint8_t rep[10] = { 0x05, 0x00, 0x00, 0x01, 0,0,0,0, 0,0 };
        if (send_all_raw(cfd, rep, 10) != 0) {
            vless_close(vc); free(vc); close(cfd); return;
        }
    }

    struct timeval tv0 = { .tv_sec = 0, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv0, sizeof(tv0));
    if (leftover_len > 0) {
        if (vless_write(vc, leftover, leftover_len) < 0) {
            vless_close(vc); free(vc); close(cfd); return;
        }
    }
    relay_vless(cfd, vc);
    vless_close(vc);
    free(vc);
    close(cfd);
}

static void *worker_thread(void *arg) {
    worker_arg *wa = (worker_arg *)arg;
    int fd = wa->fd;
    int mode = wa->mode;
    free(wa);
    /* A client that stops reading must not hold a thread for ever */
    struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (mode == 0) handle_tproxy_conn(fd);
    else if (mode == 1) handle_socks_conn(fd);
    else clash_api_handle_client(fd, &g_cfg);
    __sync_fetch_and_sub(mode == 2 ? &g_api_workers : &g_workers, 1);
    return NULL;
}

static void spawn_worker(int fd, int mode) {
    worker_arg *wa = malloc(sizeof(*wa));
    if (!wa) { close(fd); return; }
    wa->fd = fd;
    wa->mode = mode;
    volatile int *count = mode == 2 ? &g_api_workers : &g_workers;
    __sync_fetch_and_add(count, 1);
    pthread_t th;
    if (pthread_create(&th, &g_thr_attr, worker_thread, wa) != 0) {
        __sync_fetch_and_sub(count, 1);
        free(wa);
        close(fd);
    }
}

static int open_tcp_listener(const char *ip, uint16_t port, int transparent) {
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int redirect_fallback = 0;
    if (transparent) {
        if (setsockopt(fd, SOL_IP, IP_TRANSPARENT, &one, sizeof(one)) != 0) {
            fprintf(stderr, "podkop-vlessd: IP_TRANSPARENT unavailable (%s), using NAT REDIRECT mode on 0.0.0.0:%u\n", strerror(errno), port);
            redirect_fallback = 1;
        }
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (transparent || redirect_fallback || strcmp(ip, "::") == 0 || strcmp(ip, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) { close(fd); return -1; }
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    if (listen(fd, 64) != 0) { close(fd); return -1; }
    return fd;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_hup);

    config_init_defaults(&g_cfg);

    int check_only = 0;
    const char *cfg_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "version") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("sing-box version 1.14.10-podkop-vless-c\n");
            printf("Environment: native C11/musl (VLESS+REALITY+Vision only, zero Go)\n");
            return 0;
        } else if (strcmp(argv[i], "run") == 0) {
            continue;
        } else if (strcmp(argv[i], "check") == 0) {
            check_only = 1;
        } else if ((strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--config") == 0) && i + 1 < argc) {
            cfg_path = argv[++i];
        } else if (strcmp(argv[i], "--url-file") == 0 && i + 1 < argc) {
            if (config_add_url_file(&g_cfg, argv[++i]) != 0) {
                fprintf(stderr, "Failed to load VLESS URL file\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--socks") == 0 && i + 1 < argc) {
            config_parse_hostport(argv[++i], g_cfg.socks_ip, sizeof(g_cfg.socks_ip), &g_cfg.socks_port);
        } else if (strcmp(argv[i], "--tproxy") == 0 && i + 1 < argc) {
            config_parse_hostport(argv[++i], g_cfg.tproxy_ip, sizeof(g_cfg.tproxy_ip), &g_cfg.tproxy_port);
        } else if (strcmp(argv[i], "--dns") == 0 && i + 1 < argc) {
            config_parse_hostport(argv[++i], g_cfg.dns_ip, sizeof(g_cfg.dns_ip), &g_cfg.dns_port);
        } else if (strcmp(argv[i], "--upstream-dns") == 0 && i + 1 < argc) {
            config_parse_hostport(argv[++i], g_cfg.upstream_dns_ip, sizeof(g_cfg.upstream_dns_ip), &g_cfg.upstream_dns_port);
        } else if (strcmp(argv[i], "--clash-api") == 0 && i + 1 < argc) {
            config_parse_hostport(argv[++i], g_cfg.clash_ip, sizeof(g_cfg.clash_ip), &g_cfg.clash_port);
        } else if (strcmp(argv[i], "--domain") == 0 && i + 1 < argc) {
            i++; /* loaded after g_dns is created */
        } else if (strcmp(argv[i], "--domain-list") == 0 && i + 1 < argc) {
            i++;
        } else if (strcmp(argv[i], "--srs") == 0 && i + 1 < argc) {
            i++;
        } else if (strcmp(argv[i], "--outbound-mark") == 0 && i + 1 < argc) {
            g_cfg.outbound_mark = (uint32_t)strtoul(argv[++i], NULL, 0);
        } else if ((strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--directory") == 0) && i + 1 < argc) {
            i++; /* sing-box option without a meaning here */
        } else if (strcmp(argv[i], "--disable-color") != 0) {
            /* Do not start a daemon for "tools", "rule-set" and the like */
            fprintf(stderr, "podkop-vlessd: unsupported command or option: %s\n", argv[i]);
            return 1;
        }
    }

    if (cfg_path) {
        int rc = config_load_json(&g_cfg, cfg_path);
        if (rc != 0) {
            fprintf(stderr, "Config check failed (rc=%d)\n", rc);
            return 1;
        }
    }

    if (check_only) {
        if (g_cfg.outbound_count == 0) {
            fprintf(stderr, "Config check failed: no VLESS outbounds configured\n");
            return 1;
        }
        return 0;
    }

    /* Initialize DNS engine & load all rules dynamically (zero static domain limits) */
    g_dns = dns_engine_create(g_cfg.upstream_dns_ip, g_cfg.upstream_dns_port, g_cfg.fakeip_ttl);
    if (cfg_path) config_load_rules(cfg_path, g_dns);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--domain") == 0 && i + 1 < argc) dns_engine_add_domain(g_dns, argv[++i]);
        else if (strcmp(argv[i], "--domain-list") == 0 && i + 1 < argc) dns_engine_load_file(g_dns, argv[++i]);
        else if (strcmp(argv[i], "--srs") == 0 && i + 1 < argc) dns_engine_load_srs(g_dns, argv[++i]);
    }
    dns_engine_finalize(g_dns);

    pthread_attr_init(&g_thr_attr);
    pthread_attr_setdetachstate(&g_thr_attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&g_thr_attr, 128 * 1024);

    int tproxy_fd = g_cfg.tproxy_port ? open_tcp_listener(g_cfg.tproxy_ip, g_cfg.tproxy_port, 1) : -1;
    int socks_fd  = g_cfg.socks_port  ? open_tcp_listener(g_cfg.socks_ip, g_cfg.socks_port, 0) : -1;
    int dns_fd    = g_cfg.dns_port    ? dns_open_socket(g_cfg.dns_ip, g_cfg.dns_port) : -1;
    int clash_fd  = g_cfg.clash_port  ? clash_api_open_socket(g_cfg.clash_ip, g_cfg.clash_port) : -1;

    fprintf(stderr, "podkop-vlessd started: outbounds=%d domains=%zu keywords=%zu ip_ranges=%zu rules_mem=%zuKB tproxy=%u socks=%u dns=%u clash=%u\n",
            g_cfg.outbound_count, dns_engine_domain_count(g_dns),
            dns_engine_keyword_count(g_dns), dns_engine_ip_range_count(g_dns),
            (dns_engine_memory_bytes(g_dns) + 1023) / 1024,
            tproxy_fd >= 0 ? g_cfg.tproxy_port : 0,
            socks_fd  >= 0 ? g_cfg.socks_port  : 0,
            dns_fd    >= 0 ? g_cfg.dns_port    : 0,
            clash_fd  >= 0 ? g_cfg.clash_port  : 0);

    if (dns_fd >= 0) {
        int fl = fcntl(dns_fd, F_GETFL, 0);
        if (fl >= 0) fcntl(dns_fd, F_SETFL, fl | O_NONBLOCK);
    }

    enum { MAX_PENDING_DNS = 32 };
    struct {
        int fd;
        struct sockaddr_in client;
        socklen_t client_len;
        uint64_t deadline_ms;
    } pdns[MAX_PENDING_DNS];
    for (int i = 0; i < MAX_PENDING_DNS; i++) pdns[i].fd = -1;

    struct sockaddr_in up_dst;
    int has_upstream = (dns_engine_get_upstream(g_dns, &up_dst) == 0);

    while (!g_stop) {
        if (g_reload) {
            g_reload = 0;
            dns_engine_clear_rules(g_dns);
            if (cfg_path) config_load_rules(cfg_path, g_dns);
            for (int i = 1; i < argc; i++) {
                if (strcmp(argv[i], "--domain") == 0 && i + 1 < argc) dns_engine_add_domain(g_dns, argv[++i]);
                else if (strcmp(argv[i], "--domain-list") == 0 && i + 1 < argc) dns_engine_load_file(g_dns, argv[++i]);
                else if (strcmp(argv[i], "--srs") == 0 && i + 1 < argc) dns_engine_load_srs(g_dns, argv[++i]);
            }
            dns_engine_finalize(g_dns);
            fprintf(stderr, "podkop-vlessd reloaded rules: domains=%zu keywords=%zu ip_ranges=%zu rules_mem=%zuKB\n",
                    dns_engine_domain_count(g_dns), dns_engine_keyword_count(g_dns),
                    dns_engine_ip_range_count(g_dns), (dns_engine_memory_bytes(g_dns) + 1023) / 1024);
        }
        struct pollfd pfds[4 + MAX_PENDING_DNS];
        int pmap[MAX_PENDING_DNS];
        int full = g_workers >= MAX_WORKERS;
        int api_full = g_api_workers >= MAX_API_WORKERS;
        memset(pfds, 0, sizeof(pfds));
        pfds[0].fd = full ? -1 : tproxy_fd; pfds[0].events = POLLIN;
        pfds[1].fd = full ? -1 : socks_fd;  pfds[1].events = POLLIN;
        pfds[2].fd = dns_fd;    pfds[2].events = POLLIN;
        pfds[3].fd = api_full ? -1 : clash_fd;  pfds[3].events = POLLIN;

        int nfds = 4;
        for (int i = 0; i < MAX_PENDING_DNS; i++) {
            if (pdns[i].fd >= 0) {
                pfds[nfds].fd = pdns[i].fd;
                pfds[nfds].events = POLLIN;
                pmap[nfds - 4] = i;
                nfds++;
            }
        }

        int pr = poll(pfds, (nfds_t)nfds, (full || api_full) ? 100 : (nfds > 4 ? 250 : 1000));
        struct timespec ts_now;
        clock_gettime(CLOCK_MONOTONIC, &ts_now);
        uint64_t now_ms = (uint64_t)ts_now.tv_sec * 1000ULL + (uint64_t)(ts_now.tv_nsec / 1000000L);

        if (pr > 0) {
            if (tproxy_fd >= 0 && (pfds[0].revents & POLLIN)) {
                int cfd = accept(tproxy_fd, NULL, NULL);
                if (cfd >= 0) spawn_worker(cfd, 0);
            }
            if (socks_fd >= 0 && (pfds[1].revents & POLLIN)) {
                int cfd = accept(socks_fd, NULL, NULL);
                if (cfd >= 0) spawn_worker(cfd, 1);
            }
            if (dns_fd >= 0 && (pfds[2].revents & POLLIN)) {
                /* Drain all queued DNS queries non-blockingly so FakeIP answers immediately */
                for (int batch = 0; batch < 64; batch++) {
                    uint8_t q[1500], r[1500];
                    struct sockaddr_in from;
                    socklen_t flen = sizeof(from);
                    ssize_t qn = recvfrom(dns_fd, q, sizeof(q), MSG_DONTWAIT, (struct sockaddr *)&from, &flen);
                    if (qn <= 0) break;
                    int rn = dns_engine_handle_local(g_dns, q, (size_t)qn, r, sizeof(r));
                    if (rn > 0) {
                        sendto(dns_fd, r, (size_t)rn, 0, (struct sockaddr *)&from, flen);
                    } else if (rn == 0 && has_upstream) {
                        int slot = -1;
                        uint64_t oldest_dl = UINT64_MAX;
                        int oldest_slot = 0;
                        for (int i = 0; i < MAX_PENDING_DNS; i++) {
                            if (pdns[i].fd < 0) { slot = i; break; }
                            if (pdns[i].deadline_ms < oldest_dl) { oldest_dl = pdns[i].deadline_ms; oldest_slot = i; }
                        }
                        if (slot < 0) {
                            close(pdns[oldest_slot].fd);
                            pdns[oldest_slot].fd = -1;
                            slot = oldest_slot;
                        }
                        int ufd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
                        if (ufd >= 0) {
                            if (g_cfg.outbound_mark) {
                                setsockopt(ufd, SOL_SOCKET, SO_MARK, &g_cfg.outbound_mark, sizeof(g_cfg.outbound_mark));
                            }
                            /* A connected socket takes answers from the upstream server only */
                            if (connect(ufd, (struct sockaddr *)&up_dst, sizeof(up_dst)) == 0 &&
                                send(ufd, q, (size_t)qn, 0) == qn) {
                                pdns[slot].fd = ufd;
                                pdns[slot].client = from;
                                pdns[slot].client_len = flen;
                                pdns[slot].deadline_ms = now_ms + 2000ULL;
                            } else {
                                close(ufd);
                            }
                        }
                    }
                }
            }
            if (clash_fd >= 0 && (pfds[3].revents & POLLIN)) {
                int cfd = accept(clash_fd, NULL, NULL);
                if (cfd >= 0) spawn_worker(cfd, 2);
            }
            for (int k = 4; k < nfds; k++) {
                int slot = pmap[k - 4];
                if (pdns[slot].fd < 0) continue;
                if (pfds[k].revents & (POLLIN | POLLERR | POLLHUP)) {
                    uint8_t r[1500];
                    ssize_t rn = recv(pdns[slot].fd, r, sizeof(r), MSG_DONTWAIT);
                    if (rn > 0 && dns_fd >= 0) {
                        sendto(dns_fd, r, (size_t)rn, 0,
                               (struct sockaddr *)&pdns[slot].client, pdns[slot].client_len);
                    }
                    close(pdns[slot].fd);
                    pdns[slot].fd = -1;
                }
            }
        }

        /* Expire timed-out upstream DNS queries */
        for (int i = 0; i < MAX_PENDING_DNS; i++) {
            if (pdns[i].fd >= 0 && now_ms >= pdns[i].deadline_ms) {
                close(pdns[i].fd);
                pdns[i].fd = -1;
            }
        }
    }

    for (int i = 0; i < MAX_PENDING_DNS; i++) {
        if (pdns[i].fd >= 0) close(pdns[i].fd);
    }

    if (tproxy_fd >= 0) close(tproxy_fd);
    if (socks_fd  >= 0) close(socks_fd);
    if (dns_fd    >= 0) close(dns_fd);
    if (clash_fd  >= 0) close(clash_fd);
    /* g_dns is not destroyed: workers may still use it */
    return 0;
}
