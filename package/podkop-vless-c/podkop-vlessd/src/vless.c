#define _GNU_SOURCE
#include "vless.h"
#include "crypto.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int hex_decode(const char *in, uint8_t *out, size_t max_out) {
    size_t len = strlen(in);
    if (len % 2 != 0 || len / 2 > max_out) return -1;
    for (size_t i = 0; i < len / 2; i++) {
        int hi = hex_val(in[2*i]), lo = hex_val(in[2*i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(len / 2);
}

int base64url_decode(const char *in, uint8_t *out, size_t max_out) {
    static const int8_t T[128] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,62,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,63,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
    };
    uint32_t acc = 0;
    int bits = 0;
    size_t out_len = 0;
    for (const char *p = in; *p && *p != '='; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 128 || T[c] < 0) return -1;
        acc = (acc << 6) | (uint32_t)T[c];
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (out_len >= max_out) return -1;
            out[out_len++] = (uint8_t)((acc >> bits) & 0xff);
        }
    }
    return (int)out_len;
}

int vless_parse_uuid(const char *str, uint8_t uuid[16]) {
    size_t j = 0;
    for (size_t i = 0; str[i] && j < 32; i++) {
        if (str[i] == '-') continue;
        int v = hex_val(str[i]);
        if (v < 0) return -1;
        if ((j & 1) == 0) uuid[j / 2] = (uint8_t)(v << 4);
        else              uuid[j / 2] |= (uint8_t)v;
        j++;
    }
    return (j == 32) ? 0 : -1;
}

static void url_decode(const char *src, char *dst, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < max_len; i++) {
        if (src[i] == '%' && src[i+1] && src[i+2]) {
            int hi = hex_val(src[i+1]), lo = hex_val(src[i+2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

int vless_parse_url(const char *url, vless_outbound_cfg *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    if (strncmp(url, "vless://", 8) != 0) return -1;
    const char *p = url + 8;

    const char *at = strchr(p, '@');
    if (!at) return -2;
    char uuid_str[64];
    size_t ulen = (size_t)(at - p);
    if (ulen >= sizeof(uuid_str)) return -3;
    memcpy(uuid_str, p, ulen); uuid_str[ulen] = '\0';
    if (vless_parse_uuid(uuid_str, cfg->uuid) != 0) return -4;

    p = at + 1;
    const char *qmark = strchr(p, '?');
    const char *hash = strchr(p, '#');
    const char *host_end = qmark ? qmark : (hash ? hash : p + strlen(p));

    const char *colon = NULL;
    if (*p == '[') {
        const char *rb = memchr(p, ']', (size_t)(host_end - p));
        if (!rb) return -5;
        size_t hlen = (size_t)(rb - p - 1);
        if (hlen >= sizeof(cfg->server)) return -5;
        memcpy(cfg->server, p + 1, hlen);
        if (rb + 1 < host_end && rb[1] == ':') colon = rb + 1;
    } else {
        colon = memchr(p, ':', (size_t)(host_end - p));
        size_t hlen = colon ? (size_t)(colon - p) : (size_t)(host_end - p);
        if (hlen == 0 || hlen >= sizeof(cfg->server)) return -5;
        memcpy(cfg->server, p, hlen);
    }
    cfg->port = colon ? (uint16_t)atoi(colon + 1) : 443;

    if (hash) url_decode(hash + 1, cfg->tag, sizeof(cfg->tag));
    else snprintf(cfg->tag, sizeof(cfg->tag), "vless-out");

    if (qmark) {
        const char *qp = qmark + 1;
        const char *qend = hash ? hash : qp + strlen(qp);
        while (qp < qend) {
            const char *amp = memchr(qp, '&', (size_t)(qend - qp));
            const char *item_end = amp ? amp : qend;
            const char *eq = memchr(qp, '=', (size_t)(item_end - qp));
            if (eq) {
                char k[64], v[256], vd[256];
                size_t klen = (size_t)(eq - qp);
                size_t vlen = (size_t)(item_end - eq - 1);
                if (klen < sizeof(k) && vlen < sizeof(v)) {
                    memcpy(k, qp, klen); k[klen] = '\0';
                    memcpy(v, eq + 1, vlen); v[vlen] = '\0';
                    url_decode(v, vd, sizeof(vd));
                    if (strcmp(k, "security") == 0) {
                        if (strcmp(vd, "reality") == 0) cfg->tls.is_reality = 1;
                    } else if (strcmp(k, "flow") == 0) {
                        if (strstr(vd, "xtls-rprx-vision") != NULL) cfg->use_vision = 1;
                    } else if (strcmp(k, "sni") == 0) {
                        snprintf(cfg->tls.sni, sizeof(cfg->tls.sni), "%s", vd);
                    } else if (strcmp(k, "allowInsecure") == 0 || strcmp(k, "insecure") == 0) {
                        if (strcmp(vd, "1") == 0 || strcmp(vd, "true") == 0) cfg->tls.insecure = 1;
                    } else if (strcmp(k, "pbk") == 0) {
                        if (base64url_decode(vd, cfg->tls.reality_pbk, 32) != 32) return -6;
                    } else if (strcmp(k, "sid") == 0) {
                        int n = hex_decode(vd, cfg->tls.reality_sid, 8);
                        if (n < 0) return -7;
                        cfg->tls.reality_sid_len = n;
                    }
                }
            }
            qp = amp ? amp + 1 : qend;
        }
    }
    return 0;
}

static int tcp_connect_timeout(const char *host, uint16_t port, int timeout_ms, uint32_t outbound_mark) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        if (outbound_mark) setsockopt(fd, SOL_SOCKET, SO_MARK, &outbound_mark, sizeof(outbound_mark));
        int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc == 0) break;
        if (errno == EINPROGRESS) {
            struct pollfd pfd = { .fd = fd, .events = POLLOUT };
            if (poll(&pfd, 1, timeout_ms) > 0) {
                int err = 0;
                socklen_t elen = sizeof(err);
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) == 0 && err == 0) break;
            }
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        struct timeval tv = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    return fd;
}

int vless_connect(vless_conn *vc, const vless_outbound_cfg *cfg,
                  uint8_t atyp, const uint8_t *addr, uint8_t addr_len,
                  uint16_t dst_port, int timeout_ms, uint32_t outbound_mark) {
    memset(vc, 0, sizeof(*vc));
    vc->tls.fd = -1;
    memcpy(vc->uuid, cfg->uuid, 16);
    vc->use_vision = cfg->use_vision;
    vc->atyp = atyp;
    vc->addr_len = addr_len;
    memcpy(vc->addr, addr, addr_len);
    vc->dst_port = dst_port;
    vc->cmd = 1;

    vc->number_of_packet_to_filter = 8;
    vc->remaining_server_hello = -1;
    vc->is_padding = cfg->use_vision ? 1 : 0;
    vc->write_uuid = cfg->use_vision ? 1 : 0;
    vc->within_padding = cfg->use_vision ? 1 : 0;
    vc->remaining_content = -1;
    vc->remaining_padding = -1;

    int fd = tcp_connect_timeout(cfg->server, cfg->port, timeout_ms, outbound_mark);
    if (fd < 0) return -1;

    int rc = tls_client_handshake(&vc->tls, fd, &cfg->tls);
    if (rc != 0) {
        close(fd);
        vc->tls.fd = -1;
        return rc - 100;
    }
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    return 0;
}

static void vision_filter_tls(vless_conn *vc, const uint8_t *buf, size_t len) {
    if (vc->number_of_packet_to_filter <= 0) return;
    vc->number_of_packet_to_filter--;

    if (len > 6) {
        if (buf[0] == 0x16 && buf[1] == 0x03 && buf[2] == 0x03) {
            vc->is_tls = 1;
            if (buf[5] == 0x02) {
                vc->is_tls12_or_above = 1;
                vc->remaining_server_hello = (int32_t)(((uint16_t)buf[3] << 8) | buf[4]) + 5;
                if (len >= 79 && vc->remaining_server_hello >= 79) {
                    size_t sid_len = buf[43];
                    if (43 + sid_len + 3 <= len) {
                        vc->inner_cipher = (uint16_t)(((uint16_t)buf[43 + sid_len + 1] << 8) | buf[43 + sid_len + 2]);
                    }
                }
            }
        } else if (buf[0] == 0x16 && buf[1] == 0x03 && buf[5] == 0x01) {
            vc->is_tls = 1;
        }
    }

    if (vc->remaining_server_hello > 0) {
        size_t end = (size_t)vc->remaining_server_hello;
        if (end > len) end = len;
        vc->remaining_server_hello -= (int32_t)end;
        static const uint8_t tls13_ext[6] = { 0x00, 0x2b, 0x00, 0x02, 0x03, 0x04 };
        for (size_t i = 0; i + 6 <= end; i++) {
            if (memcmp(buf + i, tls13_ext, 6) == 0) {
                if (vc->inner_cipher == 0x1301 || vc->inner_cipher == 0x1302 ||
                    vc->inner_cipher == 0x1303 || vc->inner_cipher == 0x1304) {
                    vc->enable_xtls = 1;
                }
                vc->number_of_packet_to_filter = 0;
                return;
            }
        }
        if (vc->remaining_server_hello == 0) {
            vc->number_of_packet_to_filter = 0;
        }
    }
}

static size_t build_vless_header(const vless_conn *vc, uint8_t *out) {
    size_t p = 0;
    out[p++] = 0x00;
    memcpy(out + p, vc->uuid, 16); p += 16;
    if (vc->use_vision) {
        out[p++] = 18;
        out[p++] = 0x0a; out[p++] = 16;
        memcpy(out + p, "xtls-rprx-vision", 16); p += 16;
    } else {
        out[p++] = 0x00;
    }
    out[p++] = vc->cmd;
    out[p++] = (uint8_t)(vc->dst_port >> 8);
    out[p++] = (uint8_t)(vc->dst_port & 0xff);
    out[p++] = vc->atyp;
    if (vc->atyp == 2) out[p++] = vc->addr_len;
    memcpy(out + p, vc->addr, vc->addr_len); p += vc->addr_len;
    return p;
}

static int raw_send_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                if (poll(&pfd, 1, 30000) > 0) continue;
            }
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static size_t vision_pack_block(vless_conn *vc, uint8_t cmd, const uint8_t *data, size_t len, uint8_t *out) {
    uint8_t rnd[2] = { 0, 0 };
    csprng_bytes(rnd, 2);
    uint16_t rv = (uint16_t)(((uint16_t)rnd[0] << 8) | rnd[1]);
    size_t pad_len;
    if (len < 900 && vc->is_tls) {
        pad_len = (rv % 500) + 900 - len;
    } else {
        pad_len = rv % 256;
    }
    size_t p = 0;
    if (vc->write_uuid) {
        memcpy(out + p, vc->uuid, 16); p += 16;
        vc->write_uuid = 0;
    }
    out[p++] = cmd;
    out[p++] = (uint8_t)(len >> 8);
    out[p++] = (uint8_t)(len & 0xff);
    out[p++] = (uint8_t)(pad_len >> 8);
    out[p++] = (uint8_t)(pad_len & 0xff);
    if (len) { memcpy(out + p, data, len); p += len; }
    if (pad_len) { memset(out + p, 0, pad_len); p += pad_len; }
    return p;
}

/* Split buffer at exact TLS record boundaries so CCS + ApplicationData are never merged */
static size_t next_vision_chunk(const uint8_t *buf, size_t len) {
    size_t max_c = len > 8192 ? 8192 : len;
    if (max_c >= 5 && (buf[0] == 0x14 || buf[0] == 0x16 || buf[0] == 0x17) &&
        buf[1] == 0x03 && (buf[2] == 0x01 || buf[2] == 0x03)) {
        size_t rlen = 5 + (((size_t)buf[3] << 8) | buf[4]);
        if (rlen >= 5 && rlen <= max_c) return rlen;
    }
    return max_c;
}

ssize_t vless_write(vless_conn *vc, const uint8_t *buf, size_t len) {
    if (vc->direct_write) {
        return raw_send_all(vc->tls.fd, buf, len) == 0 ? (ssize_t)len : -1;
    }

    if (vc->use_vision && vc->number_of_packet_to_filter > 0) {
        vision_filter_tls(vc, buf, len);
    }

    uint8_t hdr[320];
    size_t hdr_len = 0;
    if (!vc->req_sent) {
        hdr_len = build_vless_header(vc, hdr);
        vc->req_sent = 1;
    }

    if (!vc->use_vision || !vc->is_padding) {
        if (hdr_len > 0) {
            if (len <= 14000) {
                uint8_t tmp[16384];
                memcpy(tmp, hdr, hdr_len);
                memcpy(tmp + hdr_len, buf, len);
                return tls_write(&vc->tls, tmp, hdr_len + len) >= 0 ? (ssize_t)len : -1;
            }
            if (tls_write(&vc->tls, hdr, hdr_len) < 0) return -1;
        }
        return tls_write(&vc->tls, buf, len);
    }

    size_t off = 0;
    uint8_t out[16384];
    while (off < len || (len == 0 && hdr_len > 0)) {
        size_t chunk = next_vision_chunk(buf + off, len - off);

        uint8_t cmd = 0; /* Continue */
        int switch_direct = 0;
        if (vc->is_tls && chunk > 6 && buf[off] == 0x17 && buf[off+1] == 0x03 && buf[off+2] == 0x03) {
            vc->is_padding = 0;
            if (vc->enable_xtls) {
                cmd = 2; /* Direct! */
                switch_direct = 1;
            } else {
                cmd = 1; /* End */
            }
        } else if (!vc->is_tls12_or_above && vc->number_of_packet_to_filter <= 1) {
            vc->is_padding = 0;
            cmd = 1; /* End */
        }

        size_t out_len = 0;
        if (hdr_len > 0) {
            memcpy(out, hdr, hdr_len);
            out_len = hdr_len;
            hdr_len = 0;
        }
        out_len += vision_pack_block(vc, cmd, buf + off, chunk, out + out_len);
        if (tls_write(&vc->tls, out, out_len) < 0) return -1;
        off += chunk;

        if (switch_direct) {
            vc->direct_write = 1;
            if (off < len) {
                if (raw_send_all(vc->tls.fd, buf + off, len - off) != 0) return -1;
            }
            break;
        }
        if (cmd == 1) {
            /* Command 1 ends the padding: whatever follows must go unframed. */
            if (off < len && tls_write(&vc->tls, buf + off, len - off) < 0) return -1;
            break;
        }
        if (len == 0) break;
    }
    return (ssize_t)len;
}

static void append_read_buf(vless_conn *vc, const uint8_t *src, size_t n) {
    if (n == 0) return;
    size_t space = sizeof(vc->read_buf) - vc->read_len;
    if (n > space) n = space;
    memcpy(vc->read_buf + vc->read_len, src, n);
    vc->read_len += n;
}

static void vision_unpad_append(vless_conn *vc, const uint8_t *in, size_t in_len) {
    size_t idx = 0;
    if (vc->remaining_content == -1 && vc->remaining_padding == -1) {
        if (in_len >= 21 && memcmp(vc->uuid, in, 16) == 0) {
            idx = 16;
            vc->remaining_content = 0;
            vc->remaining_padding = 0;
            vc->current_command = 0;
            vc->pad_hdr_len = 0;
        } else {
            append_read_buf(vc, in, in_len);
            vc->within_padding = 0;
            return;
        }
    }

    while (idx < in_len) {
        if (vc->remaining_content <= 0 && vc->remaining_padding <= 0) {
            if (vc->current_command == 1 || vc->current_command == 2) {
                append_read_buf(vc, in + idx, in_len - idx);
                break;
            }
            while (vc->pad_hdr_len < 5 && idx < in_len) {
                vc->pad_hdr[vc->pad_hdr_len++] = in[idx++];
            }
            if (vc->pad_hdr_len < 5) break;
            vc->current_command = vc->pad_hdr[0];
            vc->remaining_content = ((int)vc->pad_hdr[1] << 8) | vc->pad_hdr[2];
            vc->remaining_padding = ((int)vc->pad_hdr[3] << 8) | vc->pad_hdr[4];
            vc->pad_hdr_len = 0;
        } else if (vc->remaining_content > 0) {
            size_t end = (size_t)vc->remaining_content;
            if (end > in_len - idx) end = in_len - idx;
            append_read_buf(vc, in + idx, end);
            vc->remaining_content -= (int)end;
            idx += end;
        } else {
            size_t end = (size_t)vc->remaining_padding;
            if (end > in_len - idx) end = in_len - idx;
            vc->remaining_padding -= (int)end;
            idx += end;
        }
    }

    if (vc->remaining_content == 0 && vc->remaining_padding == 0 && vc->pad_hdr_len == 0) {
        if (vc->current_command == 1) {
            vc->within_padding = 0;
            vc->remaining_content = -1;
            vc->remaining_padding = -1;
        } else if (vc->current_command == 2) {
            vc->within_padding = 0;
            vc->direct_read = 1;
            size_t space = sizeof(vc->read_buf) - vc->read_len;
            if (space > 0) {
                vc->read_len += tls_drain_buffered(&vc->tls, vc->read_buf + vc->read_len, space);
            }
        }
    }
}

ssize_t vless_read(vless_conn *vc, uint8_t *buf, size_t len) {
    if (vc->read_pos < vc->read_len) {
        size_t avail = vc->read_len - vc->read_pos;
        size_t take = avail < len ? avail : len;
        memcpy(buf, vc->read_buf + vc->read_pos, take);
        vc->read_pos += take;
        if (vc->read_pos == vc->read_len) vc->read_pos = vc->read_len = 0;
        return (ssize_t)take;
    }

    if (vc->direct_read) {
        if (vc->tls.app_pos < vc->tls.app_len || vc->tls.raw_pos < vc->tls.raw_len) {
            size_t drained = tls_drain_buffered(&vc->tls, buf, len);
            if (drained > 0) return (ssize_t)drained;
        }
        for (;;) {
            ssize_t n = recv(vc->tls.fd, buf, len, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return -2;
            return n;
        }
    }

    for (;;) {
        uint8_t tmp[16384];
        ssize_t n = tls_read(&vc->tls, tmp, sizeof(tmp));
        if (n <= 0) return n;

        const uint8_t *data = tmp;
        size_t dlen = (size_t)n;

        if (!vc->resp_received) {
            if (dlen < 2 || data[0] != 0x00) return -1;
            uint8_t addons_len = data[1];
            if ((size_t)(2 + addons_len) > dlen) return -1;
            data += 2 + addons_len;
            dlen -= 2 + addons_len;
            vc->resp_received = 1;
            if (dlen == 0) continue;
        }

        if (vc->use_vision && vc->within_padding) {
            vc->read_pos = vc->read_len = 0;
            vision_unpad_append(vc, data, dlen);
            if (vc->read_len > 0) {
                if (vc->number_of_packet_to_filter > 0) {
                    vision_filter_tls(vc, vc->read_buf, vc->read_len);
                }
                size_t take = vc->read_len < len ? vc->read_len : len;
                memcpy(buf, vc->read_buf, take);
                vc->read_pos = take;
                if (vc->read_pos == vc->read_len) vc->read_pos = vc->read_len = 0;
                return (ssize_t)take;
            }
            continue;
        }

        if (vc->use_vision && vc->number_of_packet_to_filter > 0) {
            vision_filter_tls(vc, data, dlen);
        }
        size_t take = dlen < len ? dlen : len;
        memcpy(buf, data, take);
        if (dlen > take) {
            append_read_buf(vc, data + take, dlen - take);
        }
        return (ssize_t)take;
    }
}

void vless_close(vless_conn *vc) {
    if (vc->tls.fd >= 0) {
        close(vc->tls.fd);
        vc->tls.fd = -1;
    }
}
