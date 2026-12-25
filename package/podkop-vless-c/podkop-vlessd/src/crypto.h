#ifndef PODKOP_CRYPTO_H
#define PODKOP_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

/* CSPRNG */
int csprng_bytes(uint8_t *buf, size_t len);
int ct_memcmp(const void *a, const void *b, size_t len);

/* SHA-256 */
typedef struct {
    uint32_t state[8];
    uint64_t count;
    uint8_t buf[64];
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const uint8_t *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[32]);
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[32]);
void hkdf_sha256_extract(const uint8_t *salt, size_t salt_len,
                         const uint8_t *ikm, size_t ikm_len, uint8_t prk[32]);
void hkdf_sha256_expand(const uint8_t prk[32], const uint8_t *info, size_t info_len,
                        uint8_t *okm, size_t okm_len);

/* SHA-384 / SHA-512 */
typedef struct {
    uint64_t state[8];
    uint64_t count_lo, count_hi;
    uint8_t buf[128];
    int is384;
} sha512_ctx;

void sha384_init(sha512_ctx *ctx);
void sha512_init(sha512_ctx *ctx);
void sha512_update(sha512_ctx *ctx, const uint8_t *data, size_t len);
void sha384_final(sha512_ctx *ctx, uint8_t out[48]);
void sha512_final(sha512_ctx *ctx, uint8_t out[64]);
void sha384(const uint8_t *data, size_t len, uint8_t out[48]);
void sha512(const uint8_t *data, size_t len, uint8_t out[64]);

void hmac_sha384(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[48]);
void hmac_sha512(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[64]);
void hkdf_sha384_extract(const uint8_t *salt, size_t salt_len,
                         const uint8_t *ikm, size_t ikm_len, uint8_t prk[48]);
void hkdf_sha384_expand(const uint8_t prk[48], const uint8_t *info, size_t info_len,
                        uint8_t *okm, size_t okm_len);

/* ChaCha20-Poly1305 (RFC 8439) */
void chacha20_poly1305_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                               const uint8_t *aad, size_t aad_len,
                               const uint8_t *pt, size_t pt_len,
                               uint8_t *ct, uint8_t tag[16]);
int chacha20_poly1305_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *ct, size_t ct_len,
                              const uint8_t tag[16], uint8_t *pt);

/* AES-128/256-GCM (NIST SP 800-38D) */
int aes_gcm_encrypt(const uint8_t *key, size_t key_len,
                    const uint8_t nonce[12],
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *pt, size_t pt_len,
                    uint8_t *ct, uint8_t tag[16]);
int aes_gcm_decrypt(const uint8_t *key, size_t key_len,
                    const uint8_t nonce[12],
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *ct, size_t ct_len,
                    const uint8_t tag[16], uint8_t *pt);

/* X25519 (RFC 7748) */
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519_public_key(uint8_t pub[32], const uint8_t priv[32]);

#endif /* PODKOP_CRYPTO_H */
