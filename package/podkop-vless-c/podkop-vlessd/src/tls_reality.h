#ifndef PODKOP_TLS_REALITY_H
#define PODKOP_TLS_REALITY_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define TLS_CIPHER_AES_128_GCM_SHA256       0x1301
#define TLS_CIPHER_AES_256_GCM_SHA384       0x1302
#define TLS_CIPHER_CHACHA20_POLY1305_SHA256 0x1303

#define TLS_MAX_RECORD_PAYLOAD 16384
#define TLS_RAW_BUF_SIZE       (16384 + 512)

typedef struct {
    int is_reality;           /* 1 = XTLS-REALITY, 0 = standard TLS 1.3 */
    char sni[256];
    uint8_t reality_pbk[32];  /* X25519 server public key */
    uint8_t reality_sid[8];   /* short_id (zero-padded) */
    int reality_sid_len;
    int insecure;             /* plain TLS only: accept an unverified server */
} tls_client_cfg;

typedef struct {
    int fd;
    uint16_t cipher;
    int hash_len;             /* 32 for SHA-256, 48 for SHA-384 */
    int key_len;              /* 16 for AES-128, 32 for ChaCha20/AES-256 */

    uint8_t c_key[32], c_iv[12];
    uint8_t s_key[32], s_iv[12];
    uint64_t c_seq, s_seq;

    /* Raw socket read buffer (also drained by Vision directRead!) */
    uint8_t raw_buf[TLS_RAW_BUF_SIZE];
    size_t raw_pos;
    size_t raw_len;

    /* Decrypted application data buffer */
    uint8_t app_buf[TLS_MAX_RECORD_PAYLOAD + 256];
    size_t app_pos;
    size_t app_len;

    int handshake_done;
    int peer_closed;
} tls_conn;

int tls_client_handshake(tls_conn *tc, int fd, const tls_client_cfg *cfg);
ssize_t tls_read(tls_conn *tc, uint8_t *buf, size_t len);
ssize_t tls_write(tls_conn *tc, const uint8_t *buf, size_t len);
size_t tls_drain_buffered(tls_conn *tc, uint8_t *out, size_t max_len);

#endif /* PODKOP_TLS_REALITY_H */
