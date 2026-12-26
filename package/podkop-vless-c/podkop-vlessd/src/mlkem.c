/* ML-KEM-768 (FIPS 203), key generation and decapsulation only: what a TLS
 * client needs for the X25519MLKEM768 key share. No branch or table index
 * depends on secret data. */
#include "mlkem.h"
#include "crypto.h"

#include <string.h>

#define Q 3329u
#define N 256
#define K 3

typedef struct { uint16_t c[N]; } poly;

/* zeta^BitRev7(i) and zeta^(2 BitRev7(i) + 1) mod q, zeta = 17 */
static const uint16_t ZETA[128] = {
       1, 1729, 2580, 3289, 2642,  630, 1897,  848, 1062, 1919,  193,  797,
    2786, 3260,  569, 1746,  296, 2447, 1339, 1476, 3046,   56, 2240, 1333,
    1426, 2094,  535, 2882, 2393, 2879, 1974,  821,  289,  331, 3253, 1756,
    1197, 2304, 2277, 2055,  650, 1977, 2513,  632, 2865,   33, 1320, 1915,
    2319, 1435,  807,  452, 1438, 2868, 1534, 2402, 2647, 2617, 1481,  648,
    2474, 3110, 1227,  910,   17, 2761,  583, 2649, 1637,  723, 2288, 1100,
    1409, 2662, 3281,  233,  756, 2156, 3015, 3050, 1703, 1651, 2789, 1789,
    1847,  952, 1461, 2687,  939, 2308, 2437, 2388,  733, 2337,  268,  641,
    1584, 2298, 2037, 3220,  375, 2549, 2090, 1645, 1063,  319, 2773,  757,
    2099,  561, 2466, 2594, 2804, 1092,  403, 1026, 1143, 2150, 2775,  886,
    1722, 1212, 1874, 1029, 2110, 2935,  885, 2154,
};
static const uint16_t GAMMA[128] = {
      17, 3312, 2761,  568,  583, 2746, 2649,  680, 1637, 1692,  723, 2606,
    2288, 1041, 1100, 2229, 1409, 1920, 2662,  667, 3281,   48,  233, 3096,
     756, 2573, 2156, 1173, 3015,  314, 3050,  279, 1703, 1626, 1651, 1678,
    2789,  540, 1789, 1540, 1847, 1482,  952, 2377, 1461, 1868, 2687,  642,
     939, 2390, 2308, 1021, 2437,  892, 2388,  941,  733, 2596, 2337,  992,
     268, 3061,  641, 2688, 1584, 1745, 2298, 1031, 2037, 1292, 3220,  109,
     375, 2954, 2549,  780, 2090, 1239, 1645, 1684, 1063, 2266,  319, 3010,
    2773,  556,  757, 2572, 2099, 1230,  561, 2768, 2466,  863, 2594,  735,
    2804,  525, 1092, 2237,  403, 2926, 1026, 2303, 1143, 2186, 2150, 1179,
    2775,  554,  886, 2443, 1722, 1607, 1212, 2117, 1874, 1455, 1029, 2300,
    2110, 1219, 2935,  394,  885, 2444, 2154, 1175,
};

/* ==================== Keccak ==================== */
typedef struct {
    uint64_t s[25];
    unsigned pos, rate;
} sponge;

static void keccak_f(uint64_t s[25]) {
    static const uint64_t RC[24] = {
        0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
        0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
        0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
        0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
        0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
        0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
        0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
        0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
    };
    static const uint8_t ROT[24] = { 1, 3, 6, 10, 15, 21, 28, 36, 45, 55, 2, 14, 27, 41, 56, 8, 25, 43, 62, 18, 39, 61, 20, 44 };
    static const uint8_t PIL[24] = { 10, 7, 11, 17, 18, 3, 5, 16, 8, 21, 24, 4, 15, 23, 19, 13, 12, 2, 20, 14, 22, 9, 6, 1 };
    for (int r = 0; r < 24; r++) {
        uint64_t c[5], t;
        for (int x = 0; x < 5; x++) c[x] = s[x] ^ s[x + 5] ^ s[x + 10] ^ s[x + 15] ^ s[x + 20];
        for (int x = 0; x < 5; x++) {
            t = c[(x + 4) % 5] ^ ((c[(x + 1) % 5] << 1) | (c[(x + 1) % 5] >> 63));
            for (int y = 0; y < 25; y += 5) s[x + y] ^= t;
        }
        t = s[1];
        for (int i = 0; i < 24; i++) {
            uint64_t next = s[PIL[i]];
            s[PIL[i]] = (t << ROT[i]) | (t >> (64 - ROT[i]));
            t = next;
        }
        for (int y = 0; y < 25; y += 5) {
            uint64_t a[5];
            memcpy(a, s + y, sizeof(a));
            for (int x = 0; x < 5; x++) s[y + x] = a[x] ^ (~a[(x + 1) % 5] & a[(x + 2) % 5]);
        }
        s[0] ^= RC[r];
    }
}

static void absorb(sponge *sp, const uint8_t *in, size_t len) {
    while (len--) {
        sp->s[sp->pos >> 3] ^= (uint64_t)*in++ << (8 * (sp->pos & 7));
        if (++sp->pos == sp->rate) { keccak_f(sp->s); sp->pos = 0; }
    }
}

static void init(sponge *sp, unsigned rate) {
    memset(sp, 0, sizeof(*sp));
    sp->rate = rate;
}

static void finish(sponge *sp, uint8_t domain) {
    sp->s[sp->pos >> 3] ^= (uint64_t)domain << (8 * (sp->pos & 7));
    sp->s[(sp->rate - 1) >> 3] ^= 0x8000000000000000ULL;
    sp->pos = sp->rate;
}

static void squeeze(sponge *sp, uint8_t *out, size_t len) {
    while (len--) {
        if (sp->pos == sp->rate) { keccak_f(sp->s); sp->pos = 0; }
        *out++ = (uint8_t)(sp->s[sp->pos >> 3] >> (8 * (sp->pos & 7)));
        sp->pos++;
    }
}

/* SHA3-256 = (136, 0x06), SHA3-512 = (72, 0x06), SHAKE256 = (136, 0x1f) */
static void keccak(unsigned rate, uint8_t domain, const uint8_t *a, size_t alen,
                   const uint8_t *b, size_t blen, uint8_t *out, size_t outlen) {
    sponge sp;
    init(&sp, rate);
    absorb(&sp, a, alen);
    absorb(&sp, b, blen);
    finish(&sp, domain);
    squeeze(&sp, out, outlen);
}

/* ==================== Arithmetic mod q ==================== */

/* Quotient and remainder of x / q for x < 2^31, without a division: its time
 * would depend on the secret operand. */
static uint32_t divq(uint32_t x, uint32_t *rem) {
    uint32_t d = (uint32_t)(((uint64_t)x * 1290167u) >> 32);
    uint32_t r = x - d * Q;
    uint32_t ge = 1u ^ ((r - Q) >> 31);
    *rem = r - (Q & (0u - ge));
    return d + ge;
}
static uint16_t modq(uint32_t x) { uint32_t r; divq(x, &r); return (uint16_t)r; }
static uint16_t csubq(uint32_t x) { x -= Q; x += Q & (0u - (x >> 31)); return (uint16_t)x; }

static void poly_add(poly *r, const poly *a) {
    for (int i = 0; i < N; i++) r->c[i] = csubq((uint32_t)r->c[i] + a->c[i]);
}

static void ntt(poly *f) {
    int k = 1;
    for (int len = 128; len >= 2; len >>= 1) {
        for (int start = 0; start < N; start += 2 * len) {
            uint32_t z = ZETA[k++];
            for (int j = start; j < start + len; j++) {
                uint32_t t = modq(z * f->c[j + len]);
                f->c[j + len] = csubq(f->c[j] + Q - t);
                f->c[j] = csubq(f->c[j] + t);
            }
        }
    }
}

static void inv_ntt(poly *f) {
    int k = 127;
    for (int len = 2; len <= 128; len <<= 1) {
        for (int start = 0; start < N; start += 2 * len) {
            uint32_t z = ZETA[k--];
            for (int j = start; j < start + len; j++) {
                uint32_t t = f->c[j];
                f->c[j] = csubq(t + f->c[j + len]);
                f->c[j + len] = modq(z * (f->c[j + len] + Q - t));
            }
        }
    }
    for (int i = 0; i < N; i++) f->c[i] = modq(f->c[i] * 3303u); /* 128^-1 */
}

/* r += a * b in the NTT domain */
static void mul_acc(poly *r, const poly *a, const poly *b) {
    for (int i = 0; i < N; i += 2) {
        uint32_t a0 = a->c[i], a1 = a->c[i + 1], b0 = b->c[i], b1 = b->c[i + 1];
        uint32_t t = modq(a1 * b1);
        r->c[i]     = modq(r->c[i] + a0 * b0 + t * GAMMA[i >> 1]);
        r->c[i + 1] = modq(r->c[i + 1] + a0 * b1 + a1 * b0);
    }
}

/* ==================== Sampling and encoding ==================== */

/* SampleNTT for A[i][j]. rho is public, so rejection may take variable time. */
static void sample_matrix(poly *a, const uint8_t rho[32], uint8_t j, uint8_t i) {
    sponge sp;
    uint8_t idx[2] = { j, i }, b[168];
    init(&sp, 168);
    absorb(&sp, rho, 32);
    absorb(&sp, idx, 2);
    finish(&sp, 0x1f);
    for (int n = 0; n < N;) {
        squeeze(&sp, b, sizeof(b));
        for (size_t p = 0; p < sizeof(b) && n < N; p += 3) {
            uint16_t d1 = (uint16_t)(b[p] | ((b[p + 1] & 15) << 8));
            uint16_t d2 = (uint16_t)((b[p + 1] >> 4) | (b[p + 2] << 4));
            if (d1 < Q) a->c[n++] = d1;
            if (d2 < Q && n < N) a->c[n++] = d2;
        }
    }
}

/* SamplePolyCBD, eta = 2, from PRF(s, nonce) */
static void sample_noise(poly *f, const uint8_t s[32], uint8_t nonce) {
    uint8_t b[128];
    keccak(136, 0x1f, s, 32, &nonce, 1, b, sizeof(b));
    for (int i = 0; i < N; i++) {
        uint32_t v = b[i >> 1] >> (4 * (i & 1));
        uint32_t x = (v & 1) + ((v >> 1) & 1), y = ((v >> 2) & 1) + ((v >> 3) & 1);
        f->c[i] = csubq(x + Q - y);
    }
}

static void encode(uint8_t *out, const poly *f, int d) {
    uint32_t acc = 0;
    int bits = 0;
    for (int i = 0; i < N; i++) {
        acc |= (uint32_t)f->c[i] << bits;
        for (bits += d; bits >= 8; bits -= 8) { *out++ = (uint8_t)acc; acc >>= 8; }
    }
}

static void decode(poly *f, const uint8_t *in, int d) {
    uint32_t acc = 0;
    int bits = 0;
    for (int i = 0; i < N; i++) {
        for (; bits < d; bits += 8) acc |= (uint32_t)*in++ << bits;
        f->c[i] = (uint16_t)(acc & ((1u << d) - 1));
        acc >>= d;
        bits -= d;
    }
}

static void compress(poly *f, int d) {
    uint32_t r;
    for (int i = 0; i < N; i++) f->c[i] = (uint16_t)(divq(((uint32_t)f->c[i] << d) + Q / 2, &r) & ((1u << d) - 1));
}

static void decompress(poly *f, int d) {
    for (int i = 0; i < N; i++) f->c[i] = (uint16_t)((f->c[i] * Q + (1u << (d - 1))) >> d);
}

/* ==================== K-PKE and ML-KEM ==================== */

static void pke_encrypt(uint8_t ct[MLKEM768_CT_LEN], const uint8_t ek[MLKEM768_EK_LEN],
                        const uint8_t m[32], const uint8_t r[32]) {
    const uint8_t *rho = ek + 384 * K;
    poly y[K], u, v, t;
    for (int i = 0; i < K; i++) { sample_noise(&y[i], r, (uint8_t)i); ntt(&y[i]); }
    for (int i = 0; i < K; i++) {
        memset(&u, 0, sizeof(u));
        for (int j = 0; j < K; j++) { sample_matrix(&t, rho, (uint8_t)i, (uint8_t)j); mul_acc(&u, &t, &y[j]); }
        inv_ntt(&u);
        sample_noise(&t, r, (uint8_t)(K + i));
        poly_add(&u, &t);
        compress(&u, 10);
        encode(ct + 320 * i, &u, 10);
    }
    memset(&v, 0, sizeof(v));
    for (int i = 0; i < K; i++) { decode(&t, ek + 384 * i, 12); mul_acc(&v, &t, &y[i]); }
    inv_ntt(&v);
    sample_noise(&t, r, 2 * K);
    poly_add(&v, &t);
    decode(&t, m, 1);
    decompress(&t, 1);
    poly_add(&v, &t);
    compress(&v, 4);
    encode(ct + 320 * K, &v, 4);
}

static void pke_decrypt(uint8_t m[32], const uint8_t *dk, const uint8_t ct[MLKEM768_CT_LEN]) {
    poly w, u, s;
    memset(&w, 0, sizeof(w));
    for (int i = 0; i < K; i++) {
        decode(&u, ct + 320 * i, 10);
        decompress(&u, 10);
        ntt(&u);
        decode(&s, dk + 384 * i, 12);
        mul_acc(&w, &s, &u);
    }
    inv_ntt(&w);
    decode(&u, ct + 320 * K, 4);
    decompress(&u, 4);
    for (int i = 0; i < N; i++) w.c[i] = csubq(u.c[i] + Q - w.c[i]);
    compress(&w, 1);
    encode(m, &w, 1);
}

void mlkem768_keypair(uint8_t ek[MLKEM768_EK_LEN], uint8_t dk[MLKEM768_DK_LEN], const uint8_t seed[64]) {
    uint8_t g[64], k = K;
    poly s[K], t, a;
    keccak(72, 0x06, seed, 32, &k, 1, g, 64);
    for (int i = 0; i < K; i++) {
        sample_noise(&s[i], g + 32, (uint8_t)i);
        ntt(&s[i]);
        encode(dk + 384 * i, &s[i], 12);
    }
    for (int i = 0; i < K; i++) {
        sample_noise(&t, g + 32, (uint8_t)(K + i));
        ntt(&t);
        for (int j = 0; j < K; j++) { sample_matrix(&a, g, (uint8_t)j, (uint8_t)i); mul_acc(&t, &a, &s[j]); }
        encode(ek + 384 * i, &t, 12);
    }
    memcpy(ek + 384 * K, g, 32);
    memcpy(dk + 384 * K, ek, MLKEM768_EK_LEN);
    keccak(136, 0x06, ek, MLKEM768_EK_LEN, NULL, 0, dk + 384 * K + MLKEM768_EK_LEN, 32);
    memcpy(dk + MLKEM768_DK_LEN - 32, seed + 32, 32);
}

void mlkem768_decaps(uint8_t ss[32], const uint8_t dk[MLKEM768_DK_LEN], const uint8_t ct[MLKEM768_CT_LEN]) {
    const uint8_t *ek = dk + 384 * K, *h = ek + MLKEM768_EK_LEN, *z = h + 32;
    uint8_t m[32], kr[64], reject[32], ct2[MLKEM768_CT_LEN];
    pke_decrypt(m, dk, ct);
    keccak(72, 0x06, m, 32, h, 32, kr, 64);
    keccak(136, 0x1f, z, 32, ct, MLKEM768_CT_LEN, reject, 32);
    pke_encrypt(ct2, ek, m, kr + 32);
    /* A wrong ciphertext gives a pseudorandom secret, not an error */
    uint8_t bad = (uint8_t)(0u - (unsigned)ct_memcmp(ct, ct2, MLKEM768_CT_LEN));
    for (int i = 0; i < 32; i++) ss[i] = (uint8_t)((kr[i] & ~bad) | (reject[i] & bad));
}
