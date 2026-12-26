#define _GNU_SOURCE
#include "tls_reality.h"
#include "crypto.h"
#include "mlkem.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>

static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void put24(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v; }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline uint16_t get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static inline uint32_t get24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }

static int send_all(int fd, const uint8_t *buf, size_t len) {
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

static int raw_ensure(tls_conn *tc, size_t need) {
    if (tc->raw_len - tc->raw_pos >= need) return 0;
    if (tc->raw_pos > 0) {
        size_t rem = tc->raw_len - tc->raw_pos;
        if (rem > 0) memmove(tc->raw_buf, tc->raw_buf + tc->raw_pos, rem);
        tc->raw_pos = 0;
        tc->raw_len = rem;
    }
    if (need > sizeof(tc->raw_buf)) return -1;
    while (tc->raw_len < need) {
        ssize_t n = recv(tc->fd, tc->raw_buf + tc->raw_len, sizeof(tc->raw_buf) - tc->raw_len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return (errno == EAGAIN || errno == EWOULDBLOCK) ? -2 : -1;
        }
        if (n == 0) {
            tc->peer_closed = 1;
            return -3;
        }
        tc->raw_len += (size_t)n;
    }
    return 0;
}

static void hkdf_expand_label(int is384, const uint8_t *secret,
                              const char *label, const uint8_t *ctx, size_t ctx_len,
                              uint8_t *out, size_t out_len) {
    uint8_t info[256];
    size_t l_len = strlen(label);
    size_t pos = 0;
    put16(info + pos, (uint16_t)out_len); pos += 2;
    info[pos++] = (uint8_t)(6 + l_len);
    memcpy(info + pos, "tls13 ", 6); pos += 6;
    memcpy(info + pos, label, l_len); pos += l_len;
    info[pos++] = (uint8_t)ctx_len;
    if (ctx_len) { memcpy(info + pos, ctx, ctx_len); pos += ctx_len; }
    if (is384) hkdf_sha384_expand(secret, info, pos, out, out_len);
    else       hkdf_sha256_expand(secret, info, pos, out, out_len);
}

static void derive_traffic_keys(int is384, int key_len, const uint8_t *secret,
                                uint8_t key[32], uint8_t iv[12]) {
    hkdf_expand_label(is384, secret, "key", NULL, 0, key, (size_t)key_len);
    hkdf_expand_label(is384, secret, "iv", NULL, 0, iv, 12);
}

static void make_nonce(const uint8_t iv[12], uint64_t seq, uint8_t nonce[12]) {
    memcpy(nonce, iv, 12);
    for (int i = 0; i < 8; i++) nonce[11 - i] ^= (uint8_t)(seq >> (i * 8));
}

static int aead_encrypt(uint16_t cipher, const uint8_t *key, int key_len,
                        const uint8_t iv[12], uint64_t seq,
                        const uint8_t aad[5], const uint8_t *pt, size_t pt_len,
                        uint8_t *ct, uint8_t tag[16]) {
    uint8_t nonce[12];
    make_nonce(iv, seq, nonce);
    if (cipher == TLS_CIPHER_CHACHA20_POLY1305_SHA256) {
        chacha20_poly1305_encrypt(key, nonce, aad, 5, pt, pt_len, ct, tag);
        return 0;
    }
    return aes_gcm_encrypt(key, (size_t)key_len, nonce, aad, 5, pt, pt_len, ct, tag);
}

static int aead_decrypt(uint16_t cipher, const uint8_t *key, int key_len,
                        const uint8_t iv[12], uint64_t seq,
                        const uint8_t aad[5], const uint8_t *ct, size_t ct_len,
                        const uint8_t tag[16], uint8_t *pt) {
    uint8_t nonce[12];
    make_nonce(iv, seq, nonce);
    if (cipher == TLS_CIPHER_CHACHA20_POLY1305_SHA256) {
        return chacha20_poly1305_decrypt(key, nonce, aad, 5, ct, ct_len, tag, pt);
    }
    return aes_gcm_decrypt(key, (size_t)key_len, nonce, aad, 5, ct, ct_len, tag, pt);
}

static int send_encrypted_record(tls_conn *tc, uint8_t inner_type, const uint8_t *data, size_t len) {
    uint8_t plain[TLS_MAX_RECORD_PAYLOAD + 1];
    uint8_t rec[5 + TLS_MAX_RECORD_PAYLOAD + 1 + 16];
    if (len > TLS_MAX_RECORD_PAYLOAD) return -1;
    memcpy(plain, data, len);
    plain[len] = inner_type;
    size_t pt_len = len + 1;
    size_t rec_payload_len = pt_len + 16;
    rec[0] = 0x17; rec[1] = 0x03; rec[2] = 0x03;
    put16(rec + 3, (uint16_t)rec_payload_len);
    if (aead_encrypt(tc->cipher, tc->c_key, tc->key_len, tc->c_iv, tc->c_seq++,
                     rec, plain, pt_len, rec + 5, rec + 5 + pt_len) != 0)
        return -1;
    return send_all(tc->fd, rec, 5 + rec_payload_len);
}

static int read_record(tls_conn *tc, int encrypted, uint8_t *out, size_t *out_len) {
    for (;;) {
        int r = raw_ensure(tc, 5);
        if (r != 0) return r;
        const uint8_t *hdr = tc->raw_buf + tc->raw_pos;
        uint8_t rtype = hdr[0];
        uint16_t rlen = get16(hdr + 3);
        if (rlen > TLS_MAX_RECORD_PAYLOAD + 256) return -10;
        r = raw_ensure(tc, 5 + rlen);
        if (r != 0) return r;
        const uint8_t *payload = tc->raw_buf + tc->raw_pos + 5;

        if (rtype == 0x14) {
            tc->raw_pos += 5 + rlen;
            continue;
        }
        if (!encrypted) {
            memcpy(out, payload, rlen);
            *out_len = rlen;
            tc->raw_pos += 5 + rlen;
            return (int)rtype;
        }
        if (rtype == 0x15) {
            tc->raw_pos += 5 + rlen;
            return -20;
        }
        if (rtype != 0x17 || rlen < 17) return -11;
        size_t ct_len = rlen - 16;
        uint8_t aad[5];
        memcpy(aad, tc->raw_buf + tc->raw_pos, 5);
        if (aead_decrypt(tc->cipher, tc->s_key, tc->key_len, tc->s_iv, tc->s_seq++,
                         aad, payload, ct_len, payload + ct_len, out) != 0) {
            return -12;
        }
        tc->raw_pos += 5 + rlen;
        size_t end = ct_len;
        while (end > 0 && out[end - 1] == 0) end--;
        if (end == 0) return -13;
        uint8_t inner_type = out[end - 1];
        *out_len = end - 1;
        return (int)inner_type;
    }
}

static int asn1_next(const uint8_t *buf, size_t len, size_t *pos,
                     uint8_t *tag, const uint8_t **val, size_t *vlen) {
    if (*pos >= len) return -1;
    *tag = buf[(*pos)++];
    if (*pos >= len) return -1;
    uint8_t b = buf[(*pos)++];
    size_t l = 0;
    if ((b & 0x80) == 0) {
        l = b;
    } else {
        int nbytes = b & 0x7f;
        if (nbytes == 0 || nbytes > 4 || *pos + (size_t)nbytes > len) return -1;
        for (int i = 0; i < nbytes; i++) l = (l << 8) | buf[(*pos)++];
    }
    if (*pos + l > len) return -1;
    *val = buf + *pos;
    *vlen = l;
    *pos += l;
    return 0;
}

static int verify_reality_cert(const uint8_t *der, size_t der_len, const uint8_t auth_key[32]) {
    size_t pos = 0;
    uint8_t tag;
    const uint8_t *cert_body, *tbs, *sig_alg, *sig_val;
    size_t cert_len, tbs_len, sig_alg_len, sig_val_len;

    if (asn1_next(der, der_len, &pos, &tag, &cert_body, &cert_len) != 0 || tag != 0x30) return -1;
    size_t cpos = 0;
    if (asn1_next(cert_body, cert_len, &cpos, &tag, &tbs, &tbs_len) != 0 || tag != 0x30) return -2;
    if (asn1_next(cert_body, cert_len, &cpos, &tag, &sig_alg, &sig_alg_len) != 0 || tag != 0x30) return -3;
    if (asn1_next(cert_body, cert_len, &cpos, &tag, &sig_val, &sig_val_len) != 0 || tag != 0x03) return -4;

    if (sig_val_len != 65 || sig_val[0] != 0x00) return -5;
    const uint8_t *cert_sig = sig_val + 1;

    static const uint8_t ed25519_prefix[12] = {
        0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x03, 0x21, 0x00
    };
    const uint8_t *pubkey = NULL;
    for (size_t i = 0; i + 12 + 32 <= tbs_len; i++) {
        if (memcmp(tbs + i, ed25519_prefix, 12) == 0) {
            pubkey = tbs + i + 12;
            break;
        }
    }
    if (!pubkey) return -6;

    uint8_t expected[64];
    hmac_sha512(auth_key, 32, pubkey, 32, expected);
    if (ct_memcmp(expected, cert_sig, 64) != 0) return -7;
    return 0;
}

/* RFC 7748 section 6.1, RFC 8446 section 7.4.2: a low-order peer key gives a
 * shared secret that everybody knows. */
static int is_all_zero(const uint8_t *p, size_t len) {
    uint8_t acc = 0;
    for (size_t i = 0; i < len; i++) acc |= p[i];
    return acc == 0;
}

#define GROUP_X25519         0x001d
#define GROUP_X25519MLKEM768 0x11ec

static int build_client_hello(const tls_client_cfg *cfg,
                              const uint8_t mlkem_ek[MLKEM768_EK_LEN],
                              const uint8_t client_priv[32],
                              uint8_t auth_key_out[32],
                              uint8_t *rec_out, size_t *rec_len_out) {
    uint8_t client_pub[32];
    x25519_public_key(client_pub, client_priv);

    uint8_t random_bytes[32];
    if (csprng_bytes(random_bytes, 32) != 0) return -1;

    uint8_t *hs = rec_out + 5;
    size_t p = 0;
    hs[p++] = 0x01;
    p += 3;
    hs[p++] = 0x03; hs[p++] = 0x03;
    memcpy(hs + p, random_bytes, 32); p += 32;
    hs[p++] = 32;
    memset(hs + p, 0, 32); p += 32;

    /* ChaCha20-Poly1305 FIRST for Lexra speed! */
    put16(hs + p, 6); p += 2;
    put16(hs + p, TLS_CIPHER_CHACHA20_POLY1305_SHA256); p += 2;
    put16(hs + p, TLS_CIPHER_AES_128_GCM_SHA256); p += 2;
    put16(hs + p, TLS_CIPHER_AES_256_GCM_SHA384); p += 2;

    hs[p++] = 1; hs[p++] = 0;

    size_t ext_len_pos = p;
    p += 2;

    size_t sni_len = strlen(cfg->sni);
    if (sni_len > 0) {
        put16(hs + p, 0x0000); p += 2;
        put16(hs + p, (uint16_t)(sni_len + 5)); p += 2;
        put16(hs + p, (uint16_t)(sni_len + 3)); p += 2;
        hs[p++] = 0x00;
        put16(hs + p, (uint16_t)sni_len); p += 2;
        memcpy(hs + p, cfg->sni, sni_len); p += sni_len;
    }

    put16(hs + p, 0x0017); p += 2; put16(hs + p, 0); p += 2;
    put16(hs + p, 0xff01); p += 2; put16(hs + p, 1); p += 2; hs[p++] = 0;

    put16(hs + p, 0x000a); p += 2; put16(hs + p, 8); p += 2;
    put16(hs + p, 6); p += 2;
    put16(hs + p, GROUP_X25519MLKEM768); p += 2;
    put16(hs + p, GROUP_X25519); p += 2;
    put16(hs + p, 0x0017); p += 2;

    put16(hs + p, 0x000b); p += 2; put16(hs + p, 2); p += 2;
    hs[p++] = 1; hs[p++] = 0;

    put16(hs + p, 0x0010); p += 2; put16(hs + p, 14); p += 2;
    put16(hs + p, 12); p += 2;
    hs[p++] = 2; memcpy(hs + p, "h2", 2); p += 2;
    hs[p++] = 8; memcpy(hs + p, "http/1.1", 8); p += 8;

    put16(hs + p, 0x0005); p += 2; put16(hs + p, 5); p += 2;
    hs[p++] = 1; put16(hs + p, 0); p += 2; put16(hs + p, 0); p += 2;

    put16(hs + p, 0x0033); p += 2;
    put16(hs + p, 38 + 4 + MLKEM768_EK_LEN + 32); p += 2;
    put16(hs + p, 36 + 4 + MLKEM768_EK_LEN + 32); p += 2;
    /* REALITY servers since September 2026 (Xray 26.9.9) take a client without
     * this share, placed before X25519, for a stranger. */
    put16(hs + p, GROUP_X25519MLKEM768); p += 2;
    put16(hs + p, MLKEM768_EK_LEN + 32); p += 2;
    memcpy(hs + p, mlkem_ek, MLKEM768_EK_LEN); p += MLKEM768_EK_LEN;
    memcpy(hs + p, client_pub, 32); p += 32;
    put16(hs + p, GROUP_X25519); p += 2;
    put16(hs + p, 32); p += 2;
    memcpy(hs + p, client_pub, 32); p += 32;

    put16(hs + p, 0x002b); p += 2; put16(hs + p, 3); p += 2;
    hs[p++] = 2; put16(hs + p, 0x0304); p += 2;

    static const uint16_t sigalgs[] = {
        0x0403, 0x0503, 0x0603, 0x0804, 0x0805, 0x0806, 0x0807, 0x0401, 0x0501, 0x0601
    };
    size_t nsig = sizeof(sigalgs) / sizeof(sigalgs[0]);
    put16(hs + p, 0x000d); p += 2;
    put16(hs + p, (uint16_t)(2 + nsig * 2)); p += 2;
    put16(hs + p, (uint16_t)(nsig * 2)); p += 2;
    for (size_t i = 0; i < nsig; i++) { put16(hs + p, sigalgs[i]); p += 2; }

    put16(hs + p, 0x002d); p += 2; put16(hs + p, 2); p += 2;
    hs[p++] = 1; hs[p++] = 1;

    put16(hs + p, 0x001c); p += 2; put16(hs + p, 2); p += 2;
    put16(hs + p, 0x4001); p += 2;

    put16(hs + ext_len_pos, (uint16_t)(p - ext_len_pos - 2));
    put24(hs + 1, (uint32_t)(p - 4));

    if (cfg->is_reality) {
        uint8_t shared[32], prk[32];
        x25519(shared, client_priv, cfg->reality_pbk);
        if (is_all_zero(shared, 32)) return -1;
        hkdf_sha256_extract(random_bytes, 20, shared, 32, prk);
        hkdf_sha256_expand(prk, (const uint8_t *)"REALITY", 7, auth_key_out, 32);

        uint8_t pt[16];
        memset(pt, 0, sizeof(pt));
        pt[0] = 26; pt[1] = 3; pt[2] = 27; pt[3] = 0;
        put32(pt + 4, (uint32_t)time(NULL));
        memcpy(pt + 8, cfg->reality_sid, 8);

        uint8_t ct[16], tag[16];
        aes_gcm_encrypt(auth_key_out, 32, random_bytes + 20, hs, p, pt, 16, ct, tag);
        memcpy(hs + 39, ct, 16);
        memcpy(hs + 39 + 16, tag, 16);
    } else {
        if (csprng_bytes(hs + 39, 32) != 0) return -1;
    }

    rec_out[0] = 0x16; rec_out[1] = 0x03; rec_out[2] = 0x01;
    put16(rec_out + 3, (uint16_t)p);
    *rec_len_out = 5 + p;
    return (int)p;
}

int tls_client_handshake(tls_conn *tc, int fd, const tls_client_cfg *cfg) {
    memset(tc, 0, sizeof(*tc));
    tc->fd = fd;

    uint8_t client_priv[32];
    if (csprng_bytes(client_priv, 32) != 0) return -1;

    uint8_t mlkem_seed[64], mlkem_ek[MLKEM768_EK_LEN], mlkem_dk[MLKEM768_DK_LEN];
    if (csprng_bytes(mlkem_seed, sizeof(mlkem_seed)) != 0) return -1;
    mlkem768_keypair(mlkem_ek, mlkem_dk, mlkem_seed);

    uint8_t ch_rec[2048];
    size_t ch_rec_len = 0;
    uint8_t auth_key[32];
    int ch_hs_len = build_client_hello(cfg, mlkem_ek, client_priv, auth_key, ch_rec, &ch_rec_len);
    if (ch_hs_len < 0) return -2;

    if (send_all(fd, ch_rec, ch_rec_len) != 0) return -3;

    sha256_ctx th256; sha256_init(&th256);
    sha512_ctx th384; sha384_init(&th384);
    sha256_update(&th256, ch_rec + 5, (size_t)ch_hs_len);
    sha512_update(&th384, ch_rec + 5, (size_t)ch_hs_len);

    uint8_t rec_buf[TLS_MAX_RECORD_PAYLOAD + 256];
    size_t rec_len = 0;
    int rtype = read_record(tc, 0, rec_buf, &rec_len);
    if (rtype != 0x16 || rec_len < 42 || rec_buf[0] != 0x02) return -4;

    uint32_t sh_len = get24(rec_buf + 1);
    if (4 + sh_len > rec_len) return -5;

    sha256_update(&th256, rec_buf, 4 + sh_len);
    sha512_update(&th384, rec_buf, 4 + sh_len);

    size_t p = 4 + 2 + 32;
    if (p >= 4 + sh_len) return -6;
    uint8_t sid_len = rec_buf[p++];
    p += sid_len;
    if (p + 3 > 4 + sh_len) return -7;
    tc->cipher = get16(rec_buf + p); p += 2;
    p += 1;

    int is384 = 0;
    if (tc->cipher == TLS_CIPHER_CHACHA20_POLY1305_SHA256) {
        tc->hash_len = 32; tc->key_len = 32;
    } else if (tc->cipher == TLS_CIPHER_AES_128_GCM_SHA256) {
        tc->hash_len = 32; tc->key_len = 16;
    } else if (tc->cipher == TLS_CIPHER_AES_256_GCM_SHA384) {
        tc->hash_len = 48; tc->key_len = 32; is384 = 1;
    } else {
        return -8;
    }

    if (p + 2 > 4 + sh_len) return -9;
    uint16_t exts_len = get16(rec_buf + p); p += 2;
    size_t exts_end = p + exts_len;
    if (exts_end > 4 + sh_len) return -10;

    uint8_t server_pub[32];
    /* HKDF input: ML-KEM secret (only with the hybrid group), then X25519 */
    uint8_t shared[64];
    size_t shared_len = 32;
    int got_key_share = 0, got_tls13 = 0;
    while (p + 4 <= exts_end) {
        uint16_t etype = get16(rec_buf + p); p += 2;
        uint16_t elen  = get16(rec_buf + p); p += 2;
        if (p + elen > exts_end) return -11;
        if (etype == 0x002b && elen == 2 && get16(rec_buf + p) == 0x0304) {
            got_tls13 = 1;
        } else if (etype == 0x0033 && elen >= 4) {
            uint16_t group = get16(rec_buf + p);
            uint16_t klen  = get16(rec_buf + p + 2);
            if (group == GROUP_X25519 && klen == 32 && elen >= 36) {
                memcpy(server_pub, rec_buf + p + 4, 32);
                shared_len = 32;
                got_key_share = 1;
            } else if (group == GROUP_X25519MLKEM768 && klen == MLKEM768_CT_LEN + 32 && elen >= 4 + klen) {
                mlkem768_decaps(shared, mlkem_dk, rec_buf + p + 4);
                memcpy(server_pub, rec_buf + p + 4 + MLKEM768_CT_LEN, 32);
                shared_len = 64;
                got_key_share = 1;
            }
        }
        p += elen;
    }
    if (!got_tls13 || !got_key_share) return -12;

    uint8_t ecdhe_shared[32];
    x25519(ecdhe_shared, client_priv, server_pub);
    if (is_all_zero(ecdhe_shared, 32)) return -21;
    memcpy(shared + shared_len - 32, ecdhe_shared, 32);

    uint8_t zeros[48] = {0};
    uint8_t early_secret[48], empty_hash[48], derived[48], hs_secret[48];
    uint8_t th_sh[48], c_hs_secret[48], s_hs_secret[48];

    if (is384) {
        sha384(NULL, 0, empty_hash);
        hkdf_sha384_extract(zeros, 48, zeros, 48, early_secret);
        hkdf_expand_label(1, early_secret, "derived", empty_hash, 48, derived, 48);
        hkdf_sha384_extract(derived, 48, shared, shared_len, hs_secret);
        sha512_ctx tmp = th384; sha384_final(&tmp, th_sh);
        hkdf_expand_label(1, hs_secret, "c hs traffic", th_sh, 48, c_hs_secret, 48);
        hkdf_expand_label(1, hs_secret, "s hs traffic", th_sh, 48, s_hs_secret, 48);
    } else {
        sha256(NULL, 0, empty_hash);
        hkdf_sha256_extract(zeros, 32, zeros, 32, early_secret);
        hkdf_expand_label(0, early_secret, "derived", empty_hash, 32, derived, 32);
        hkdf_sha256_extract(derived, 32, shared, shared_len, hs_secret);
        sha256_ctx tmp = th256; sha256_final(&tmp, th_sh);
        hkdf_expand_label(0, hs_secret, "c hs traffic", th_sh, 32, c_hs_secret, 32);
        hkdf_expand_label(0, hs_secret, "s hs traffic", th_sh, 32, s_hs_secret, 32);
    }

    derive_traffic_keys(is384, tc->key_len, c_hs_secret, tc->c_key, tc->c_iv);
    derive_traffic_keys(is384, tc->key_len, s_hs_secret, tc->s_key, tc->s_iv);
    tc->c_seq = 0; tc->s_seq = 0;

    uint8_t hs_acc[32768];
    size_t hs_acc_len = 0;
    int got_finished = 0;
    int reality_ok = cfg->is_reality ? 0 : 1;

    while (!got_finished) {
        rtype = read_record(tc, 1, rec_buf, &rec_len);
        if (rtype != 0x16) return -13;
        if (hs_acc_len + rec_len > sizeof(hs_acc)) return -14;
        memcpy(hs_acc + hs_acc_len, rec_buf, rec_len);
        hs_acc_len += rec_len;

        size_t off = 0;
        while (off + 4 <= hs_acc_len) {
            uint8_t mtype = hs_acc[off];
            uint32_t mlen = get24(hs_acc + off + 1);
            if (off + 4 + mlen > hs_acc_len) break;
            const uint8_t *msg = hs_acc + off;
            const uint8_t *body = msg + 4;

            if (mtype == 0x0b && cfg->is_reality) {
                if (mlen >= 5) {
                    uint8_t ctx_len = body[0];
                    size_t cp = 1 + ctx_len;
                    if (cp + 6 <= mlen) {
                        cp += 3;
                        uint32_t c0_len = get24(body + cp); cp += 3;
                        if (cp + c0_len <= mlen) {
                            if (verify_reality_cert(body + cp, c0_len, auth_key) == 0)
                                reality_ok = 1;
                        }
                    }
                }
            } else if (mtype == 0x14) {
                if ((int)mlen != tc->hash_len) return -15;
                uint8_t fin_key[48], th_pre_fin[48], expected_fin[48];
                hkdf_expand_label(is384, s_hs_secret, "finished", NULL, 0, fin_key, (size_t)tc->hash_len);
                if (is384) {
                    sha512_ctx tmp = th384; sha384_final(&tmp, th_pre_fin);
                    hmac_sha384(fin_key, 48, th_pre_fin, 48, expected_fin);
                } else {
                    sha256_ctx tmp = th256; sha256_final(&tmp, th_pre_fin);
                    hmac_sha256(fin_key, 32, th_pre_fin, 32, expected_fin);
                }
                if (ct_memcmp(expected_fin, body, (size_t)tc->hash_len) != 0) return -16;
                got_finished = 1;
            }

            sha256_update(&th256, msg, 4 + mlen);
            sha512_update(&th384, msg, 4 + mlen);
            off += 4 + mlen;
        }
        if (off > 0) {
            memmove(hs_acc, hs_acc + off, hs_acc_len - off);
            hs_acc_len -= off;
        }
    }

    if (!reality_ok) return -17;

    uint8_t th_sfin[48], derived2[48], master_secret[48];
    uint8_t c_ap_secret[48], s_ap_secret[48];
    if (is384) {
        sha512_ctx tmp = th384; sha384_final(&tmp, th_sfin);
        hkdf_expand_label(1, hs_secret, "derived", empty_hash, 48, derived2, 48);
        hkdf_sha384_extract(derived2, 48, zeros, 48, master_secret);
        hkdf_expand_label(1, master_secret, "c ap traffic", th_sfin, 48, c_ap_secret, 48);
        hkdf_expand_label(1, master_secret, "s ap traffic", th_sfin, 48, s_ap_secret, 48);
    } else {
        sha256_ctx tmp = th256; sha256_final(&tmp, th_sfin);
        hkdf_expand_label(0, hs_secret, "derived", empty_hash, 32, derived2, 32);
        hkdf_sha256_extract(derived2, 32, zeros, 32, master_secret);
        hkdf_expand_label(0, master_secret, "c ap traffic", th_sfin, 32, c_ap_secret, 32);
        hkdf_expand_label(0, master_secret, "s ap traffic", th_sfin, 32, s_ap_secret, 32);
    }

    static const uint8_t ccs[6] = { 0x14, 0x03, 0x03, 0x00, 0x01, 0x01 };
    if (send_all(fd, ccs, sizeof(ccs)) != 0) return -18;

    uint8_t c_fin_key[48], c_fin_msg[4 + 48];
    hkdf_expand_label(is384, c_hs_secret, "finished", NULL, 0, c_fin_key, (size_t)tc->hash_len);
    c_fin_msg[0] = 0x14;
    put24(c_fin_msg + 1, (uint32_t)tc->hash_len);
    if (is384) hmac_sha384(c_fin_key, 48, th_sfin, 48, c_fin_msg + 4);
    else       hmac_sha256(c_fin_key, 32, th_sfin, 32, c_fin_msg + 4);

    if (send_encrypted_record(tc, 0x16, c_fin_msg, (size_t)(4 + tc->hash_len)) != 0) return -19;

    derive_traffic_keys(is384, tc->key_len, c_ap_secret, tc->c_key, tc->c_iv);
    derive_traffic_keys(is384, tc->key_len, s_ap_secret, tc->s_key, tc->s_iv);
    tc->c_seq = 0; tc->s_seq = 0;
    tc->handshake_done = 1;
    return 0;
}

ssize_t tls_write(tls_conn *tc, const uint8_t *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > TLS_MAX_RECORD_PAYLOAD) chunk = TLS_MAX_RECORD_PAYLOAD;
        if (send_encrypted_record(tc, 0x17, buf + sent, chunk) != 0) return -1;
        sent += chunk;
    }
    return (ssize_t)sent;
}

ssize_t tls_read(tls_conn *tc, uint8_t *buf, size_t len) {
    if (tc->app_pos < tc->app_len) {
        size_t avail = tc->app_len - tc->app_pos;
        size_t take = avail < len ? avail : len;
        memcpy(buf, tc->app_buf + tc->app_pos, take);
        tc->app_pos += take;
        if (tc->app_pos == tc->app_len) tc->app_pos = tc->app_len = 0;
        return (ssize_t)take;
    }
    for (;;) {
        size_t rlen = 0;
        int rtype = read_record(tc, 1, tc->app_buf, &rlen);
        if (rtype == -2) return -2;
        if (rtype == -3) return 0;
        if (rtype < 0) return -1;
        if (rtype == 0x16) continue;
        if (rtype == 0x15) {
            if (rlen >= 2 && tc->app_buf[1] == 0) return 0;
            return -1;
        }
        if (rtype == 0x17) {
            if (rlen == 0) continue;
            tc->app_pos = 0;
            tc->app_len = rlen;
            size_t take = rlen < len ? rlen : len;
            memcpy(buf, tc->app_buf, take);
            tc->app_pos = take;
            if (tc->app_pos == tc->app_len) tc->app_pos = tc->app_len = 0;
            return (ssize_t)take;
        }
    }
}

size_t tls_drain_buffered(tls_conn *tc, uint8_t *out, size_t max_len) {
    size_t n = 0;
    if (tc->app_pos < tc->app_len && n < max_len) {
        size_t take = tc->app_len - tc->app_pos;
        if (take > max_len - n) take = max_len - n;
        memcpy(out + n, tc->app_buf + tc->app_pos, take);
        tc->app_pos += take;
        n += take;
        if (tc->app_pos == tc->app_len) tc->app_pos = tc->app_len = 0;
    }
    if (tc->raw_pos < tc->raw_len && n < max_len) {
        size_t take = tc->raw_len - tc->raw_pos;
        if (take > max_len - n) take = max_len - n;
        memcpy(out + n, tc->raw_buf + tc->raw_pos, take);
        tc->raw_pos += take;
        n += take;
        if (tc->raw_pos == tc->raw_len) tc->raw_pos = tc->raw_len = 0;
    }
    return n;
}
