#define _GNU_SOURCE
#include "crypto.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/random.h>

static inline uint32_t load32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}
static inline void store32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}
static inline uint64_t load64_be(const uint8_t *p) {
    return ((uint64_t)load32_be(p) << 32) | load32_be(p + 4);
}
static inline void store64_be(uint8_t *p, uint64_t v) {
    store32_be(p, (uint32_t)(v >> 32));
    store32_be(p + 4, (uint32_t)v);
}
static inline uint32_t load32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;         p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t rotl32(uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); }
static inline uint64_t rotr64(uint64_t x, unsigned n) { return (x >> n) | (x << (64 - n)); }

int csprng_bytes(uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = getrandom(buf + off, len - off, 0);
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        while (off < len) {
            ssize_t r = read(fd, buf + off, len - off);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) { close(fd); return -1; }
            off += (size_t)r;
        }
        close(fd);
    }
    return 0;
}

int ct_memcmp(const void *a, const void *b, size_t len) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) diff |= pa[i] ^ pb[i];
    return diff != 0;
}

/* ==================== SHA-256 ==================== */
static const uint32_t K256[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

static void sha256_transform(uint32_t s[8], const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = load32_be(blk + i * 4);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i-15], 7) ^ rotr32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr32(w[i-2], 17) ^ rotr32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=s[0], b=s[1], c=s[2], d=s[3], e=s[4], f=s[5], g=s[6], h=s[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0]+=a; s[1]+=b; s[2]+=c; s[3]+=d; s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
}

void sha256_init(sha256_ctx *ctx) {
    ctx->state[0]=0x6a09e667u; ctx->state[1]=0xbb67ae85u;
    ctx->state[2]=0x3c6ef372u; ctx->state[3]=0xa54ff53au;
    ctx->state[4]=0x510e527fu; ctx->state[5]=0x9b05688cu;
    ctx->state[6]=0x1f83d9abu; ctx->state[7]=0x5be0cd19u;
    ctx->count = 0;
}

void sha256_update(sha256_ctx *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)(ctx->count & 63);
    ctx->count += len;
    if (idx && idx + len >= 64) {
        memcpy(ctx->buf + idx, data, 64 - idx);
        sha256_transform(ctx->state, ctx->buf);
        data += 64 - idx;
        len -= 64 - idx;
        idx = 0;
    }
    while (len >= 64) {
        sha256_transform(ctx->state, data);
        data += 64;
        len -= 64;
    }
    if (len) memcpy(ctx->buf + idx, data, len);
}

void sha256_final(sha256_ctx *ctx, uint8_t out[32]) {
    uint64_t bits = ctx->count * 8;
    size_t idx = (size_t)(ctx->count & 63);
    ctx->buf[idx++] = 0x80;
    if (idx > 56) {
        memset(ctx->buf + idx, 0, 64 - idx);
        sha256_transform(ctx->state, ctx->buf);
        idx = 0;
    }
    memset(ctx->buf + idx, 0, 56 - idx);
    store64_be(ctx->buf + 56, bits);
    sha256_transform(ctx->state, ctx->buf);
    for (int i = 0; i < 8; i++) store32_be(out + i * 4, ctx->state[i]);
}

void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

void hmac_sha256(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[32]) {
    uint8_t k[64];
    memset(k, 0, sizeof(k));
    if (key_len > 64) sha256(key, key_len, k);
    else memcpy(k, key, key_len);
    uint8_t pad[64];
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, pad, 64);
    sha256_update(&ctx, data, data_len);
    uint8_t inner[32];
    sha256_final(&ctx, inner);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
    sha256_init(&ctx);
    sha256_update(&ctx, pad, 64);
    sha256_update(&ctx, inner, 32);
    sha256_final(&ctx, out);
}

void hkdf_sha256_extract(const uint8_t *salt, size_t salt_len,
                         const uint8_t *ikm, size_t ikm_len, uint8_t prk[32]) {
    uint8_t zeros[32];
    if (!salt || salt_len == 0) {
        memset(zeros, 0, 32);
        salt = zeros;
        salt_len = 32;
    }
    hmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

void hkdf_sha256_expand(const uint8_t prk[32], const uint8_t *info, size_t info_len,
                        uint8_t *okm, size_t okm_len) {
    uint8_t t[32];
    size_t t_len = 0, pos = 0;
    uint8_t ctr = 1;
    uint8_t buf[32 + 256 + 1];
    while (pos < okm_len) {
        size_t n = 0;
        if (t_len) { memcpy(buf, t, t_len); n += t_len; }
        if (info_len && info_len <= 256) { memcpy(buf + n, info, info_len); n += info_len; }
        buf[n++] = ctr++;
        hmac_sha256(prk, 32, buf, n, t);
        t_len = 32;
        size_t take = (okm_len - pos < 32) ? (okm_len - pos) : 32;
        memcpy(okm + pos, t, take);
        pos += take;
    }
}

/* ==================== SHA-384 / SHA-512 ==================== */
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

static void sha512_transform(uint64_t s[8], const uint8_t blk[128]) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) w[i] = load64_be(blk + i * 8);
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i-15], 1) ^ rotr64(w[i-15], 8) ^ (w[i-15] >> 7);
        uint64_t s1 = rotr64(w[i-2], 19) ^ rotr64(w[i-2], 61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint64_t a=s[0], b=s[1], c=s[2], d=s[3], e=s[4], f=s[5], g=s[6], h=s[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + K512[i] + w[i];
        uint64_t S0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s[0]+=a; s[1]+=b; s[2]+=c; s[3]+=d; s[4]+=e; s[5]+=f; s[6]+=g; s[7]+=h;
}

void sha512_init(sha512_ctx *ctx) {
    ctx->state[0]=0x6a09e667f3bcc908ULL; ctx->state[1]=0xbb67ae8584caa73bULL;
    ctx->state[2]=0x3c6ef372fe94f82bULL; ctx->state[3]=0xa54ff53a5f1d36f1ULL;
    ctx->state[4]=0x510e527fade682d1ULL; ctx->state[5]=0x9b05688c2b3e6c1fULL;
    ctx->state[6]=0x1f83d9abfb41bd6bULL; ctx->state[7]=0x5be0cd19137e2179ULL;
    ctx->count_lo = ctx->count_hi = 0;
    ctx->is384 = 0;
}

void sha384_init(sha512_ctx *ctx) {
    ctx->state[0]=0xcbbb9d5dc1059ed8ULL; ctx->state[1]=0x629a292a367cd507ULL;
    ctx->state[2]=0x9159015a3070dd17ULL; ctx->state[3]=0x152fecd8f70e5939ULL;
    ctx->state[4]=0x67332667ffc00b31ULL; ctx->state[5]=0x8eb44a8768581511ULL;
    ctx->state[6]=0xdb0c2e0d64f98fa7ULL; ctx->state[7]=0x47b5481dbefa4fa4ULL;
    ctx->count_lo = ctx->count_hi = 0;
    ctx->is384 = 1;
}

void sha512_update(sha512_ctx *ctx, const uint8_t *data, size_t len) {
    size_t idx = (size_t)(ctx->count_lo & 127);
    uint64_t old = ctx->count_lo;
    ctx->count_lo += len;
    if (ctx->count_lo < old) ctx->count_hi++;
    if (idx && idx + len >= 128) {
        memcpy(ctx->buf + idx, data, 128 - idx);
        sha512_transform(ctx->state, ctx->buf);
        data += 128 - idx;
        len -= 128 - idx;
        idx = 0;
    }
    while (len >= 128) {
        sha512_transform(ctx->state, data);
        data += 128;
        len -= 128;
    }
    if (len) memcpy(ctx->buf + idx, data, len);
}

static void sha512_finish_raw(sha512_ctx *ctx) {
    uint64_t bits_hi = (ctx->count_hi << 3) | (ctx->count_lo >> 61);
    uint64_t bits_lo = ctx->count_lo << 3;
    size_t idx = (size_t)(ctx->count_lo & 127);
    ctx->buf[idx++] = 0x80;
    if (idx > 112) {
        memset(ctx->buf + idx, 0, 128 - idx);
        sha512_transform(ctx->state, ctx->buf);
        idx = 0;
    }
    memset(ctx->buf + idx, 0, 112 - idx);
    store64_be(ctx->buf + 112, bits_hi);
    store64_be(ctx->buf + 120, bits_lo);
    sha512_transform(ctx->state, ctx->buf);
}

void sha512_final(sha512_ctx *ctx, uint8_t out[64]) {
    sha512_finish_raw(ctx);
    for (int i = 0; i < 8; i++) store64_be(out + i * 8, ctx->state[i]);
}

void sha384_final(sha512_ctx *ctx, uint8_t out[48]) {
    sha512_finish_raw(ctx);
    for (int i = 0; i < 6; i++) store64_be(out + i * 8, ctx->state[i]);
}

void sha512(const uint8_t *data, size_t len, uint8_t out[64]) {
    sha512_ctx ctx; sha512_init(&ctx); sha512_update(&ctx, data, len); sha512_final(&ctx, out);
}

void sha384(const uint8_t *data, size_t len, uint8_t out[48]) {
    sha512_ctx ctx; sha384_init(&ctx); sha512_update(&ctx, data, len); sha384_final(&ctx, out);
}

void hmac_sha512(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[64]) {
    uint8_t k[128];
    memset(k, 0, sizeof(k));
    if (key_len > 128) sha512(key, key_len, k);
    else memcpy(k, key, key_len);
    uint8_t pad[128];
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x36;
    sha512_ctx ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, pad, 128);
    sha512_update(&ctx, data, data_len);
    uint8_t inner[64];
    sha512_final(&ctx, inner);
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x5c;
    sha512_init(&ctx);
    sha512_update(&ctx, pad, 128);
    sha512_update(&ctx, inner, 64);
    sha512_final(&ctx, out);
}

void hmac_sha384(const uint8_t *key, size_t key_len,
                 const uint8_t *data, size_t data_len, uint8_t out[48]) {
    uint8_t k[128];
    memset(k, 0, sizeof(k));
    if (key_len > 128) sha384(key, key_len, k);
    else memcpy(k, key, key_len);
    uint8_t pad[128];
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x36;
    sha512_ctx ctx;
    sha384_init(&ctx);
    sha512_update(&ctx, pad, 128);
    sha512_update(&ctx, data, data_len);
    uint8_t inner[48];
    sha384_final(&ctx, inner);
    for (int i = 0; i < 128; i++) pad[i] = k[i] ^ 0x5c;
    sha384_init(&ctx);
    sha512_update(&ctx, pad, 128);
    sha512_update(&ctx, inner, 48);
    sha384_final(&ctx, out);
}

void hkdf_sha384_extract(const uint8_t *salt, size_t salt_len,
                         const uint8_t *ikm, size_t ikm_len, uint8_t prk[48]) {
    uint8_t zeros[48];
    if (!salt || salt_len == 0) {
        memset(zeros, 0, 48);
        salt = zeros;
        salt_len = 48;
    }
    hmac_sha384(salt, salt_len, ikm, ikm_len, prk);
}

void hkdf_sha384_expand(const uint8_t prk[48], const uint8_t *info, size_t info_len,
                        uint8_t *okm, size_t okm_len) {
    uint8_t t[48];
    size_t t_len = 0, pos = 0;
    uint8_t ctr = 1;
    uint8_t buf[48 + 256 + 1];
    while (pos < okm_len) {
        size_t n = 0;
        if (t_len) { memcpy(buf, t, t_len); n += t_len; }
        if (info_len && info_len <= 256) { memcpy(buf + n, info, info_len); n += info_len; }
        buf[n++] = ctr++;
        hmac_sha384(prk, 48, buf, n, t);
        t_len = 48;
        size_t take = (okm_len - pos < 48) ? (okm_len - pos) : 48;
        memcpy(okm + pos, t, take);
        pos += take;
    }
}

/* ==================== ChaCha20-Poly1305 (RFC 8439) ==================== */
#define QR(a,b,c,d) do {     a += b; d ^= a; d = rotl32(d, 16);     c += d; b ^= c; b = rotl32(b, 12);     a += b; d ^= a; d = rotl32(d, 8);      c += d; b ^= c; b = rotl32(b, 7);  } while (0)

static void chacha20_block(const uint32_t in[16], uint8_t out[64]) {
    uint32_t x[16];
    memcpy(x, in, 64);
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8],  x[12]);
        QR(x[1], x[5], x[9],  x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8],  x[13]);
        QR(x[3], x[4], x[9],  x[14]);
    }
    for (int i = 0; i < 16; i++) store32_le(out + i * 4, x[i] + in[i]);
}

static void chacha20_init_state(uint32_t s[16], const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12]) {
    s[0] = 0x61707865u; s[1] = 0x3320646eu; s[2] = 0x79622d32u; s[3] = 0x6b206574u;
    for (int i = 0; i < 8; i++) s[4 + i] = load32_le(key + i * 4);
    s[12] = ctr;
    s[13] = load32_le(nonce);
    s[14] = load32_le(nonce + 4);
    s[15] = load32_le(nonce + 8);
}

static void chacha20_xor(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12],
                         const uint8_t *in, uint8_t *out, size_t len) {
    uint32_t s[16];
    uint8_t blk[64];
    chacha20_init_state(s, key, ctr, nonce);
    while (len > 0) {
        chacha20_block(s, blk);
        s[12]++;
        size_t take = len < 64 ? len : 64;
        for (size_t i = 0; i < take; i++) out[i] = in[i] ^ blk[i];
        in += take; out += take; len -= take;
    }
}

/* Poly1305 (Donna 26-bit limb) */
typedef struct {
    uint32_t r[5];
    uint32_t h[5];
    uint32_t pad[4];
    uint8_t buf[16];
    size_t leftover;
} poly1305_ctx;

static void poly1305_init(poly1305_ctx *st, const uint8_t key[32]) {
    st->r[0] = (load32_le(key + 0)     ) & 0x3ffffffu;
    st->r[1] = (load32_le(key + 3) >> 2) & 0x3ffff03u;
    st->r[2] = (load32_le(key + 6) >> 4) & 0x3ffc0ffu;
    st->r[3] = (load32_le(key + 9) >> 6) & 0x3f03fffu;
    st->r[4] = (load32_le(key +12) >> 8) & 0x00fffffu;
    st->h[0] = st->h[1] = st->h[2] = st->h[3] = st->h[4] = 0;
    st->pad[0] = load32_le(key + 16);
    st->pad[1] = load32_le(key + 20);
    st->pad[2] = load32_le(key + 24);
    st->pad[3] = load32_le(key + 28);
    st->leftover = 0;
}

static void poly1305_blocks(poly1305_ctx *st, const uint8_t *m, size_t bytes, int is_final) {
    const uint32_t hibit = is_final ? 0 : (1u << 24);
    uint32_t r0=st->r[0], r1=st->r[1], r2=st->r[2], r3=st->r[3], r4=st->r[4];
    uint32_t s1=r1*5, s2=r2*5, s3=r3*5, s4=r4*5;
    uint32_t h0=st->h[0], h1=st->h[1], h2=st->h[2], h3=st->h[3], h4=st->h[4];
    while (bytes >= 16) {
        h0 += (load32_le(m + 0)     ) & 0x3ffffffu;
        h1 += (load32_le(m + 3) >> 2) & 0x3ffffffu;
        h2 += (load32_le(m + 6) >> 4) & 0x3ffffffu;
        h3 += (load32_le(m + 9) >> 6) & 0x3ffffffu;
        h4 += (load32_le(m +12) >> 8) | hibit;

        uint64_t d0 = (uint64_t)h0*r0 + (uint64_t)h1*s4 + (uint64_t)h2*s3 + (uint64_t)h3*s2 + (uint64_t)h4*s1;
        uint64_t d1 = (uint64_t)h0*r1 + (uint64_t)h1*r0 + (uint64_t)h2*s4 + (uint64_t)h3*s3 + (uint64_t)h4*s2;
        uint64_t d2 = (uint64_t)h0*r2 + (uint64_t)h1*r1 + (uint64_t)h2*r0 + (uint64_t)h3*s4 + (uint64_t)h4*s3;
        uint64_t d3 = (uint64_t)h0*r3 + (uint64_t)h1*r2 + (uint64_t)h2*r1 + (uint64_t)h3*r0 + (uint64_t)h4*s4;
        uint64_t d4 = (uint64_t)h0*r4 + (uint64_t)h1*r3 + (uint64_t)h2*r2 + (uint64_t)h3*r1 + (uint64_t)h4*r0;

        uint32_t c;
        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffffu; d1 += c;
        c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffffu; d2 += c;
        c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffffu; d3 += c;
        c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffffu; d4 += c;
        c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffffu;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffffu; h1 += c;
        m += 16; bytes -= 16;
    }
    st->h[0]=h0; st->h[1]=h1; st->h[2]=h2; st->h[3]=h3; st->h[4]=h4;
}

static void poly1305_update(poly1305_ctx *st, const uint8_t *m, size_t bytes) {
    if (st->leftover) {
        size_t want = 16 - st->leftover;
        if (want > bytes) want = bytes;
        memcpy(st->buf + st->leftover, m, want);
        bytes -= want; m += want; st->leftover += want;
        if (st->leftover < 16) return;
        poly1305_blocks(st, st->buf, 16, 0);
        st->leftover = 0;
    }
    if (bytes >= 16) {
        size_t want = bytes & ~(size_t)15;
        poly1305_blocks(st, m, want, 0);
        m += want; bytes -= want;
    }
    if (bytes) {
        memcpy(st->buf, m, bytes);
        st->leftover = bytes;
    }
}

static void poly1305_final(poly1305_ctx *st, uint8_t mac[16]) {
    if (st->leftover) {
        st->buf[st->leftover++] = 1;
        while (st->leftover < 16) st->buf[st->leftover++] = 0;
        poly1305_blocks(st, st->buf, 16, 1);
    }
    uint32_t h0=st->h[0], h1=st->h[1], h2=st->h[2], h3=st->h[3], h4=st->h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffffu; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffffu; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffffu; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffffu; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffffu; h1 += c;

    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffffu;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffffu;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffffu;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffffu;
    uint32_t g4 = h4 + c - (1u << 26);

    uint32_t mask = (g4 >> 31) - 1;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1;
    h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;

    h0 = (h0      ) | (h1 << 26);
    h1 = (h1 >>  6) | (h2 << 20);
    h2 = (h2 >> 12) | (h3 << 14);
    h3 = (h3 >> 18) | (h4 <<  8);

    uint64_t f;
    f = (uint64_t)h0 + st->pad[0];                h0 = (uint32_t)f;
    f = (uint64_t)h1 + st->pad[1] + (f >> 32);    h1 = (uint32_t)f;
    f = (uint64_t)h2 + st->pad[2] + (f >> 32);    h2 = (uint32_t)f;
    f = (uint64_t)h3 + st->pad[3] + (f >> 32);    h3 = (uint32_t)f;

    store32_le(mac +  0, h0); store32_le(mac +  4, h1);
    store32_le(mac +  8, h2); store32_le(mac + 12, h3);
}

static void poly1305_aead_tag(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *ct, size_t ct_len, uint8_t tag[16]) {
    uint32_t s[16];
    uint8_t otk[64];
    chacha20_init_state(s, key, 0, nonce);
    chacha20_block(s, otk);
    poly1305_ctx p;
    poly1305_init(&p, otk);
    static const uint8_t zeros[16] = {0};
    if (aad_len) {
        poly1305_update(&p, aad, aad_len);
        if (aad_len & 15) poly1305_update(&p, zeros, 16 - (aad_len & 15));
    }
    if (ct_len) {
        poly1305_update(&p, ct, ct_len);
        if (ct_len & 15) poly1305_update(&p, zeros, 16 - (ct_len & 15));
    }
    uint8_t lens[16];
    store32_le(lens + 0, (uint32_t)aad_len);
    store32_le(lens + 4, (uint32_t)((uint64_t)aad_len >> 32));
    store32_le(lens + 8, (uint32_t)ct_len);
    store32_le(lens + 12, (uint32_t)((uint64_t)ct_len >> 32));
    poly1305_update(&p, lens, 16);
    poly1305_final(&p, tag);
}

void chacha20_poly1305_encrypt(const uint8_t key[32], const uint8_t nonce[12],
                               const uint8_t *aad, size_t aad_len,
                               const uint8_t *pt, size_t pt_len,
                               uint8_t *ct, uint8_t tag[16]) {
    chacha20_xor(key, 1, nonce, pt, ct, pt_len);
    poly1305_aead_tag(key, nonce, aad, aad_len, ct, pt_len, tag);
}

int chacha20_poly1305_decrypt(const uint8_t key[32], const uint8_t nonce[12],
                              const uint8_t *aad, size_t aad_len,
                              const uint8_t *ct, size_t ct_len,
                              const uint8_t tag[16], uint8_t *pt) {
    uint8_t expected[16];
    poly1305_aead_tag(key, nonce, aad, aad_len, ct, ct_len, expected);
    if (ct_memcmp(expected, tag, 16) != 0) return -1;
    chacha20_xor(key, 1, nonce, ct, pt, ct_len);
    return 0;
}

/* ==================== AES-128/256 + GCM ==================== */
static const uint8_t SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t RCON[11] = {0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

typedef struct {
    uint32_t rk[60];
    int nr;
} aes_ctx;

static inline uint32_t sub_word(uint32_t w) {
    return ((uint32_t)SBOX[(w >> 24) & 0xff] << 24) |
           ((uint32_t)SBOX[(w >> 16) & 0xff] << 16) |
           ((uint32_t)SBOX[(w >>  8) & 0xff] <<  8) |
           ((uint32_t)SBOX[ w        & 0xff]);
}

static int aes_init(aes_ctx *ctx, const uint8_t *key, size_t key_len) {
    int nk;
    if (key_len == 16) { nk = 4; ctx->nr = 10; }
    else if (key_len == 32) { nk = 8; ctx->nr = 14; }
    else return -1;
    for (int i = 0; i < nk; i++) ctx->rk[i] = load32_be(key + i * 4);
    int total = 4 * (ctx->nr + 1);
    for (int i = nk; i < total; i++) {
        uint32_t t = ctx->rk[i - 1];
        if (i % nk == 0) {
            t = sub_word(rotl32(t, 8)) ^ ((uint32_t)RCON[i / nk] << 24);
        } else if (nk > 6 && (i % nk) == 4) {
            t = sub_word(t);
        }
        ctx->rk[i] = ctx->rk[i - nk] ^ t;
    }
    return 0;
}

static inline uint8_t xtime(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }

static void aes_encrypt_block(const aes_ctx *ctx, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 4; i++) {
        uint32_t w = load32_be(in + i * 4) ^ ctx->rk[i];
        store32_be(s + i * 4, w);
    }
    for (int r = 1; r <= ctx->nr; r++) {
        uint8_t t[16];
        /* SubBytes + ShiftRows */
        t[0]  = SBOX[s[0]];  t[1]  = SBOX[s[5]];  t[2]  = SBOX[s[10]]; t[3]  = SBOX[s[15]];
        t[4]  = SBOX[s[4]];  t[5]  = SBOX[s[9]];  t[6]  = SBOX[s[14]]; t[7]  = SBOX[s[3]];
        t[8]  = SBOX[s[8]];  t[9]  = SBOX[s[13]]; t[10] = SBOX[s[2]];  t[11] = SBOX[s[7]];
        t[12] = SBOX[s[12]]; t[13] = SBOX[s[1]];  t[14] = SBOX[s[6]];  t[15] = SBOX[s[11]];
        if (r < ctx->nr) {
            /* MixColumns */
            for (int c = 0; c < 4; c++) {
                uint8_t a0=t[c*4], a1=t[c*4+1], a2=t[c*4+2], a3=t[c*4+3];
                uint8_t u = a0 ^ a1 ^ a2 ^ a3;
                s[c*4+0] = a0 ^ u ^ xtime(a0 ^ a1);
                s[c*4+1] = a1 ^ u ^ xtime(a1 ^ a2);
                s[c*4+2] = a2 ^ u ^ xtime(a2 ^ a3);
                s[c*4+3] = a3 ^ u ^ xtime(a3 ^ a0);
            }
        } else {
            memcpy(s, t, 16);
        }
        /* AddRoundKey */
        for (int i = 0; i < 4; i++) {
            uint32_t w = load32_be(s + i * 4) ^ ctx->rk[r * 4 + i];
            store32_be(s + i * 4, w);
        }
    }
    memcpy(out, s, 16);
}

static const uint16_t GHASH_R[16] = {
    0x0000,0x1c20,0x3840,0x2460,0x7080,0x6ca0,0x48c0,0x54e0,
    0xe100,0xfd20,0xd940,0xc560,0x9180,0x8da0,0xa9c0,0xb5e0
};

static void ghash_table_init(uint64_t th[16], uint64_t tl[16], const uint8_t h[16]) {
    th[0] = 0; tl[0] = 0;
    th[8] = load64_be(h); tl[8] = load64_be(h + 8);
    for (int i = 4; i >= 1; i >>= 1) {
        uint64_t vh = th[i * 2], vl = tl[i * 2];
        uint64_t lsb = vl & 1;
        tl[i] = (vl >> 1) | (vh << 63);
        th[i] = (vh >> 1) ^ (lsb ? 0xe100000000000000ULL : 0);
    }
    for (int i = 2; i < 16; i <<= 1) {
        for (int j = 1; j < i; j++) {
            th[i + j] = th[i] ^ th[j];
            tl[i + j] = tl[i] ^ tl[j];
        }
    }
}

static void ghash_mul_tbl(uint8_t x[16], const uint64_t th[16], const uint64_t tl[16]) {
    uint64_t zh = 0, zl = 0;
    for (int i = 15; i >= 0; i--) {
        uint8_t lo = x[i] & 0x0f;
        uint8_t hi = x[i] >> 4;
        uint8_t rem = (uint8_t)(zl & 0x0f);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ ((uint64_t)GHASH_R[rem] << 48);
        zh ^= th[lo]; zl ^= tl[lo];

        rem = (uint8_t)(zl & 0x0f);
        zl = (zl >> 4) | (zh << 60);
        zh = (zh >> 4) ^ ((uint64_t)GHASH_R[rem] << 48);
        zh ^= th[hi]; zl ^= tl[hi];
    }
    store64_be(x, zh);
    store64_be(x + 8, zl);
}

static void ghash_update(uint8_t y[16], const uint8_t h[16], const uint8_t *data, size_t len) {
    uint64_t th[16], tl[16];
    ghash_table_init(th, tl, h);
    while (len > 0) {
        size_t take = len < 16 ? len : 16;
        for (size_t i = 0; i < take; i++) y[i] ^= data[i];
        ghash_mul_tbl(y, th, tl);
        data += take;
        len -= take;
    }
}

static void aes_gcm_tag(const aes_ctx *aes, const uint8_t h[16], const uint8_t j0[16],
                        const uint8_t *aad, size_t aad_len,
                        const uint8_t *ct, size_t ct_len, uint8_t tag[16]) {
    uint8_t y[16];
    memset(y, 0, 16);
    if (aad_len) ghash_update(y, h, aad, aad_len);
    if (ct_len)  ghash_update(y, h, ct, ct_len);
    uint8_t lens[16];
    store64_be(lens, (uint64_t)aad_len * 8);
    store64_be(lens + 8, (uint64_t)ct_len * 8);
    ghash_update(y, h, lens, 16);
    uint8_t s[16];
    aes_encrypt_block(aes, j0, s);
    for (int i = 0; i < 16; i++) tag[i] = y[i] ^ s[i];
}

static void aes_gctr(const aes_ctx *aes, const uint8_t j0[16],
                     const uint8_t *in, uint8_t *out, size_t len) {
    uint8_t cb[16], ks[16];
    memcpy(cb, j0, 16);
    uint32_t ctr = load32_be(cb + 12);
    while (len > 0) {
        ctr++;
        store32_be(cb + 12, ctr);
        aes_encrypt_block(aes, cb, ks);
        size_t take = len < 16 ? len : 16;
        for (size_t i = 0; i < take; i++) out[i] = in[i] ^ ks[i];
        in += take; out += take; len -= take;
    }
}

int aes_gcm_encrypt(const uint8_t *key, size_t key_len, const uint8_t nonce[12],
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *pt, size_t pt_len,
                    uint8_t *ct, uint8_t tag[16]) {
    aes_ctx aes;
    if (aes_init(&aes, key, key_len) != 0) return -1;
    uint8_t h[16] = {0}, j0[16];
    aes_encrypt_block(&aes, h, h);
    memcpy(j0, nonce, 12);
    j0[12]=0; j0[13]=0; j0[14]=0; j0[15]=1;
    aes_gctr(&aes, j0, pt, ct, pt_len);
    aes_gcm_tag(&aes, h, j0, aad, aad_len, ct, pt_len, tag);
    return 0;
}

int aes_gcm_decrypt(const uint8_t *key, size_t key_len, const uint8_t nonce[12],
                    const uint8_t *aad, size_t aad_len,
                    const uint8_t *ct, size_t ct_len,
                    const uint8_t tag[16], uint8_t *pt) {
    aes_ctx aes;
    if (aes_init(&aes, key, key_len) != 0) return -1;
    uint8_t h[16] = {0}, j0[16], expected[16];
    aes_encrypt_block(&aes, h, h);
    memcpy(j0, nonce, 12);
    j0[12]=0; j0[13]=0; j0[14]=0; j0[15]=1;
    aes_gcm_tag(&aes, h, j0, aad, aad_len, ct, ct_len, expected);
    if (ct_memcmp(expected, tag, 16) != 0) return -1;
    aes_gctr(&aes, j0, ct, pt, ct_len);
    return 0;
}

/* ==================== X25519 (RFC 7748, TweetNaCl gf) ==================== */
typedef int64_t gf[16];

static void car25519(gf o) {
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static void sel25519(gf p, gf q, int b) {
    int64_t c = ~(b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void pack25519(uint8_t *o, const gf n) {
    gf m, t;
    for (int i = 0; i < 16; i++) t[i] = n[i];
    car25519(t); car25519(t); car25519(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        sel25519(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void unpack25519(gf o, const uint8_t *n) {
    for (int i = 0; i < 16; i++) o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

static void A(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void Z(gf o, const gf a, const gf b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }
static void M(gf o, const gf a, const gf b) {
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    car25519(o); car25519(o);
}
static void S(gf o, const gf a) { M(o, a, a); }
static void inv25519(gf o, const gf i) {
    gf c;
    for (int a = 0; a < 16; a++) c[a] = i[a];
    for (int a = 253; a >= 0; a--) {
        S(c, c);
        if (a != 2 && a != 4) M(c, c, i);
    }
    for (int a = 0; a < 16; a++) o[a] = c[a];
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    uint8_t z[32];
    memcpy(z, scalar, 32);
    z[0] &= 248;
    z[31] = (uint8_t)((z[31] & 127) | 64);

    gf x, a = {1}, b, c = {0}, d = {1}, e, f;
    static const gf _121665 = {0xdb41, 1};
    unpack25519(x, point);
    for (int i = 0; i < 16; i++) b[i] = x[i];

    for (int i = 254; i >= 0; i--) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, r);
        sel25519(c, d, r);
        A(e, a, c);
        Z(a, a, c);
        A(c, b, d);
        Z(b, b, d);
        S(d, e);
        S(f, a);
        M(a, c, a);
        M(c, b, e);
        A(e, a, c);
        Z(a, a, c);
        S(b, a);
        Z(c, d, f);
        M(a, c, _121665);
        A(a, a, d);
        M(c, c, a);
        M(a, d, f);
        M(d, b, x);
        S(b, e);
        sel25519(a, b, r);
        sel25519(c, d, r);
    }
    inv25519(c, c);
    M(a, a, c);
    pack25519(out, a);
}

void x25519_public_key(uint8_t pub[32], const uint8_t priv[32]) {
    static const uint8_t base[32] = {9};
    x25519(pub, priv, base);
}
