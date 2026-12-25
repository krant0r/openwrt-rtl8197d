#ifndef PODKOP_VLESS_H
#define PODKOP_VLESS_H

#include "tls_reality.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char tag[64];
    char server[256];
    uint16_t port;
    uint8_t uuid[16];
    int use_vision;       /* 1 if flow == xtls-rprx-vision */
    tls_client_cfg tls;
} vless_outbound_cfg;

typedef struct {
    tls_conn tls;
    uint8_t uuid[16];
    int use_vision;
    int req_sent;
    int resp_received;

    /* Vision state machine */
    int number_of_packet_to_filter;
    int is_tls;
    int is_tls12_or_above;
    int32_t remaining_server_hello;
    uint16_t inner_cipher;
    int enable_xtls;

    int is_padding;       /* write side: currently padding */
    int write_uuid;       /* write side: prepend UUID on first padded block */
    int direct_write;     /* write side: raw TCP splice active! */

    int within_padding;   /* read side: expecting Vision padding blocks */
    int remaining_content;
    int remaining_padding;
    uint8_t current_command;
    uint8_t pad_hdr[5];
    int pad_hdr_len;
    int direct_read;      /* read side: raw TCP splice active! */

    /* Residual unpadded bytes buffered for caller */
    uint8_t read_buf[65536];
    size_t read_pos;
    size_t read_len;

    /* Pending target info for first VLESS request header */
    uint8_t atyp;         /* 1=IPv4, 2=Domain, 3=IPv6 */
    uint8_t addr[256];
    uint8_t addr_len;
    uint16_t dst_port;
    uint8_t cmd;          /* 1=TCP, 2=UDP */
} vless_conn;

int vless_parse_url(const char *url, vless_outbound_cfg *cfg);
int vless_parse_uuid(const char *str, uint8_t uuid[16]);
int base64url_decode(const char *in, uint8_t *out, size_t max_out);
int hex_decode(const char *in, uint8_t *out, size_t max_out);

int vless_connect(vless_conn *vc, const vless_outbound_cfg *cfg,
                  uint8_t atyp, const uint8_t *addr, uint8_t addr_len,
                  uint16_t dst_port, int timeout_ms, uint32_t outbound_mark);

ssize_t vless_write(vless_conn *vc, const uint8_t *buf, size_t len);
ssize_t vless_read(vless_conn *vc, uint8_t *buf, size_t len);
void vless_close(vless_conn *vc);

#endif /* PODKOP_VLESS_H */
