#include "../src/crypto.h"
#include <stdio.h>
#include <string.h>

static void hex(const char *name, const uint8_t *b, size_t n) {
    printf("%s=", name);
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}

int main(void) {
    uint8_t out[64], ct[64], pt[64], tag[16];
    const uint8_t msg[] = "abc";
    sha256(msg, 3, out); hex("sha256", out, 32);
    sha384(msg, 3, out); hex("sha384", out, 48);
    sha512(msg, 3, out); hex("sha512", out, 64);

    const uint8_t key[] = "0123456789abcdef0123456789abcdef";
    const uint8_t nonce[12] = {1,2,3,4,5,6,7,8,9,10,11,12};
    const uint8_t aad[] = "REALITY-AAD";
    const uint8_t plain[] = "Hello VLESS+REALITY+Vision!";
    size_t plen = strlen((const char *)plain);

    hmac_sha256(key, 32, plain, plen, out); hex("hmac256", out, 32);
    hmac_sha512(key, 32, plain, plen, out); hex("hmac512", out, 64);

    uint8_t prk[32], okm[42];
    hkdf_sha256_extract(nonce, 12, key, 32, prk);
    hkdf_sha256_expand(prk, (const uint8_t *)"REALITY", 7, okm, 42);
    hex("hkdf256", okm, 42);

    chacha20_poly1305_encrypt(key, nonce, aad, 11, plain, plen, ct, tag);
    hex("chacha_ct", ct, plen);
    hex("chacha_tag", tag, 16);
    if (chacha20_poly1305_decrypt(key, nonce, aad, 11, ct, plen, tag, pt) != 0 || memcmp(pt, plain, plen) != 0) {
        fprintf(stderr, "CHACHA DECRYPT FAIL\n"); return 1;
    }

    aes_gcm_encrypt(key, 16, nonce, aad, 11, plain, plen, ct, tag);
    hex("aes128_ct", ct, plen); hex("aes128_tag", tag, 16);
    if (aes_gcm_decrypt(key, 16, nonce, aad, 11, ct, plen, tag, pt) != 0 || memcmp(pt, plain, plen) != 0) {
        fprintf(stderr, "AES128 DECRYPT FAIL\n"); return 1;
    }

    aes_gcm_encrypt(key, 32, nonce, aad, 11, plain, plen, ct, tag);
    hex("aes256_ct", ct, plen); hex("aes256_tag", tag, 16);
    if (aes_gcm_decrypt(key, 32, nonce, aad, 11, ct, plen, tag, pt) != 0 || memcmp(pt, plain, plen) != 0) {
        fprintf(stderr, "AES256 DECRYPT FAIL\n"); return 1;
    }

    /* RFC 7748 X25519 test vector */
    const uint8_t scalar[32] = {
        0xa5,0x46,0xe3,0x6b,0xf0,0x52,0x7c,0x9d,0x3b,0x16,0x15,0x4b,0x82,0x46,0x5e,0xdd,
        0x62,0x14,0x4c,0x0a,0xc1,0xfc,0x5a,0x18,0x50,0x6a,0x22,0x44,0xba,0x44,0x9a,0xc4
    };
    const uint8_t point[32] = {
        0xe6,0xdb,0x68,0x67,0x58,0x30,0x30,0xdb,0x35,0x94,0xc1,0xa4,0x24,0xb1,0x5f,0x7c,
        0x72,0x66,0x24,0xec,0x26,0xb3,0x35,0x3b,0x10,0xa9,0x03,0xa6,0xd0,0xab,0x1c,0x4c
    };
    x25519(out, scalar, point);
    hex("x25519", out, 32);
    return 0;
}
