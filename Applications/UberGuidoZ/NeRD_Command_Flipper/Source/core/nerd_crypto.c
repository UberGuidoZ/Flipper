// nerd_crypto.c - self-contained crypto for the NeRD/EACS stack.
//
// No external crypto library. The Flipper firmware's mbedTLS does not expose
// SHA-512, ChaCha20-Poly1305 or HKDF to apps (and keeps bignum symbols
// private), so every primitive here is vendored. The same code builds on the
// host and the ESP32 bridge, so the core has one implementation everywhere.
//
// Primitives: SHA-512, HMAC-SHA512, HKDF-SHA512, ChaCha20-Poly1305 (RFC 8439).
// All verified against known test vectors and cross-checked against mbedTLS in
// the host self-test.

#include "nerd_crypto.h"

#include <string.h>

// ======================= SHA-512 =======================

typedef struct {
    uint64_t h[8];
    uint64_t len; // message length in bytes (low 64 bits; enough here)
    uint8_t buf[128];
    size_t buf_len;
} sha512_ctx;

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

static uint64_t ror64(uint64_t x, int n) {
    return (x >> n) | (x << (64 - n));
}

static void sha512_init(sha512_ctx* c) {
    c->h[0] = 0x6a09e667f3bcc908ULL;
    c->h[1] = 0xbb67ae8584caa73bULL;
    c->h[2] = 0x3c6ef372fe94f82bULL;
    c->h[3] = 0xa54ff53a5f1d36f1ULL;
    c->h[4] = 0x510e527fade682d1ULL;
    c->h[5] = 0x9b05688c2b3e6c1fULL;
    c->h[6] = 0x1f83d9abfb41bd6bULL;
    c->h[7] = 0x5be0cd19137e2179ULL;
    c->len = 0;
    c->buf_len = 0;
}

static void sha512_block(sha512_ctx* c, const uint8_t* p) {
    uint64_t w[80];
    for(int i = 0; i < 16; i++) {
        w[i] = ((uint64_t)p[i * 8] << 56) | ((uint64_t)p[i * 8 + 1] << 48) |
               ((uint64_t)p[i * 8 + 2] << 40) | ((uint64_t)p[i * 8 + 3] << 32) |
               ((uint64_t)p[i * 8 + 4] << 24) | ((uint64_t)p[i * 8 + 5] << 16) |
               ((uint64_t)p[i * 8 + 6] << 8) | ((uint64_t)p[i * 8 + 7]);
    }
    for(int i = 16; i < 80; i++) {
        uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint64_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for(int i = 0; i < 80; i++) {
        uint64_t S1 = ror64(e, 14) ^ ror64(e, 18) ^ ror64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + K512[i] + w[i];
        uint64_t S0 = ror64(a, 28) ^ ror64(a, 34) ^ ror64(a, 39);
        uint64_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint64_t t2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = cc;
        cc = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += cc;
    c->h[3] += d;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += h;
}

static void sha512_update(sha512_ctx* c, const uint8_t* data, size_t len) {
    c->len += len;
    while(len > 0) {
        size_t take = 128 - c->buf_len;
        if(take > len) take = len;
        memcpy(c->buf + c->buf_len, data, take);
        c->buf_len += take;
        data += take;
        len -= take;
        if(c->buf_len == 128) {
            sha512_block(c, c->buf);
            c->buf_len = 0;
        }
    }
}

static void sha512_final(sha512_ctx* c, uint8_t out[64]) {
    uint64_t bitlen = c->len * 8;
    uint8_t pad = 0x80;
    sha512_update(c, &pad, 1);
    uint8_t zero = 0;
    while(c->buf_len != 112) sha512_update(c, &zero, 1);
    uint8_t lenbuf[16];
    memset(lenbuf, 0, 8); // high 64 bits of the 128-bit length (always 0 here)
    for(int i = 0; i < 8; i++) lenbuf[15 - i] = (uint8_t)(bitlen >> (i * 8));
    sha512_update(c, lenbuf, 16);
    for(int i = 0; i < 8; i++) {
        out[i * 8] = (uint8_t)(c->h[i] >> 56);
        out[i * 8 + 1] = (uint8_t)(c->h[i] >> 48);
        out[i * 8 + 2] = (uint8_t)(c->h[i] >> 40);
        out[i * 8 + 3] = (uint8_t)(c->h[i] >> 32);
        out[i * 8 + 4] = (uint8_t)(c->h[i] >> 24);
        out[i * 8 + 5] = (uint8_t)(c->h[i] >> 16);
        out[i * 8 + 6] = (uint8_t)(c->h[i] >> 8);
        out[i * 8 + 7] = (uint8_t)(c->h[i]);
    }
}

int nerd_sha512(const nerd_chunk_t* chunks, size_t n_chunks, uint8_t out[NERD_SHA512_LEN]) {
    sha512_ctx c;
    sha512_init(&c);
    for(size_t i = 0; i < n_chunks; i++) {
        if(chunks[i].len == 0 || chunks[i].ptr == NULL) continue;
        sha512_update(&c, chunks[i].ptr, chunks[i].len);
    }
    sha512_final(&c, out);
    return 0;
}

int nerd_sha512_one(const uint8_t* data, size_t len, uint8_t out[NERD_SHA512_LEN]) {
    nerd_chunk_t c = {data, len};
    return nerd_sha512(&c, 1, out);
}

// ======================= HMAC-SHA512 / HKDF =======================

#define SHA512_BLOCK 128

static void hmac_sha512(const uint8_t* key, size_t key_len, const uint8_t* msg, size_t msg_len,
                        uint8_t out[64]) {
    uint8_t k[SHA512_BLOCK];
    memset(k, 0, sizeof(k));
    if(key_len > SHA512_BLOCK) {
        nerd_sha512_one(key, key_len, k); // 64 bytes, rest stays zero
    } else {
        memcpy(k, key, key_len);
    }
    uint8_t ipad[SHA512_BLOCK], opad[SHA512_BLOCK];
    for(int i = 0; i < SHA512_BLOCK; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    uint8_t inner[64];
    nerd_chunk_t ic[2] = {{ipad, SHA512_BLOCK}, {msg, msg_len}};
    nerd_sha512(ic, 2, inner);
    nerd_chunk_t oc[2] = {{opad, SHA512_BLOCK}, {inner, 64}};
    nerd_sha512(oc, 2, out);
}

int nerd_hkdf_sha512(const uint8_t* ikm, size_t ikm_len,
                     const uint8_t* salt, size_t salt_len,
                     const uint8_t* info, size_t info_len,
                     uint8_t out[NERD_STREAM_KEY_LEN]) {
    // A NULL/empty salt becomes 64 zero bytes (matches the Java/Swift port's
    // explicit choice, not RFC 5869's HashLen-zero default).
    uint8_t zero_salt[64];
    if(salt == NULL || salt_len == 0) {
        memset(zero_salt, 0, sizeof(zero_salt));
        salt = zero_salt;
        salt_len = sizeof(zero_salt);
    }
    // Extract.
    uint8_t prk[64];
    hmac_sha512(salt, salt_len, ikm, ikm_len, prk);
    // Expand, first 32 bytes (one block of SHA-512 output is plenty).
    // T(1) = HMAC(PRK, info || 0x01)
    uint8_t t1[64];
    uint8_t ctr = 0x01;
    // Build info||ctr into a small buffer.
    uint8_t buf[256];
    if(info_len > sizeof(buf) - 1) return -1;
    if(info_len) memcpy(buf, info, info_len);
    buf[info_len] = ctr;
    hmac_sha512(prk, 64, buf, info_len + 1, t1);
    memcpy(out, t1, NERD_STREAM_KEY_LEN);
    return 0;
}

// ======================= ChaCha20 (RFC 8439) =======================

static uint32_t rotl32(uint32_t x, int n) {
    return (x << n) | (x >> (32 - n));
}

static uint32_t load32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#define QR(a, b, c, d)            \
    a += b, d ^= a, d = rotl32(d, 16); \
    c += d, b ^= c, b = rotl32(b, 12); \
    a += b, d ^= a, d = rotl32(d, 8);  \
    c += d, b ^= c, b = rotl32(b, 7)

static void chacha20_block(const uint32_t in[16], uint8_t out[64]) {
    uint32_t x[16];
    for(int i = 0; i < 16; i++) x[i] = in[i];
    for(int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]);
        QR(x[1], x[5], x[9], x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8], x[13]);
        QR(x[3], x[4], x[9], x[14]);
    }
    for(int i = 0; i < 16; i++) {
        uint32_t v = x[i] + in[i];
        out[i * 4] = (uint8_t)v;
        out[i * 4 + 1] = (uint8_t)(v >> 8);
        out[i * 4 + 2] = (uint8_t)(v >> 16);
        out[i * 4 + 3] = (uint8_t)(v >> 24);
    }
}

static void chacha20_init_state(uint32_t s[16], const uint8_t key[32], uint32_t counter,
                                const uint8_t nonce[12]) {
    s[0] = 0x61707865;
    s[1] = 0x3320646e;
    s[2] = 0x79622d32;
    s[3] = 0x6b206574;
    for(int i = 0; i < 8; i++) s[4 + i] = load32_le(key + i * 4);
    s[12] = counter;
    s[13] = load32_le(nonce + 0);
    s[14] = load32_le(nonce + 4);
    s[15] = load32_le(nonce + 8);
}

// Encrypt/decrypt with an explicit starting counter.
static void chacha20_xor(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12],
                         const uint8_t* in, uint8_t* out, size_t len) {
    uint32_t s[16];
    chacha20_init_state(s, key, counter, nonce);
    uint8_t block[64];
    size_t off = 0;
    while(off < len) {
        chacha20_block(s, block);
        s[12]++; // next block counter
        size_t n = len - off;
        if(n > 64) n = 64;
        for(size_t i = 0; i < n; i++) out[off + i] = in[off + i] ^ block[i];
        off += n;
    }
}

// ======================= Poly1305 (RFC 8439) =======================
// 32-bit limb implementation (poly1305-donna style).

typedef struct {
    uint32_t r[5];
    uint32_t h[5];
    uint32_t pad[4];
} poly1305_ctx;

static void poly1305_init(poly1305_ctx* st, const uint8_t key[32]) {
    uint32_t t0 = load32_le(key + 0);
    uint32_t t1 = load32_le(key + 4);
    uint32_t t2 = load32_le(key + 8);
    uint32_t t3 = load32_le(key + 12);
    st->r[0] = t0 & 0x3ffffff;
    st->r[1] = ((t0 >> 26) | (t1 << 6)) & 0x3ffff03;
    st->r[2] = ((t1 >> 20) | (t2 << 12)) & 0x3ffc0ff;
    st->r[3] = ((t2 >> 14) | (t3 << 18)) & 0x3f03fff;
    st->r[4] = (t3 >> 8) & 0x00fffff;
    for(int i = 0; i < 5; i++) st->h[i] = 0;
    st->pad[0] = load32_le(key + 16);
    st->pad[1] = load32_le(key + 20);
    st->pad[2] = load32_le(key + 24);
    st->pad[3] = load32_le(key + 28);
}

static void poly1305_blocks(poly1305_ctx* st, const uint8_t* m, size_t bytes, int final) {
    const uint32_t hibit = final ? 0 : (1UL << 24);
    uint32_t r0 = st->r[0], r1 = st->r[1], r2 = st->r[2], r3 = st->r[3], r4 = st->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];

    while(bytes >= 16) {
        h0 += load32_le(m + 0) & 0x3ffffff;
        h1 += (load32_le(m + 3) >> 2) & 0x3ffffff;
        h2 += (load32_le(m + 6) >> 4) & 0x3ffffff;
        h3 += (load32_le(m + 9) >> 6) & 0x3ffffff;
        h4 += (load32_le(m + 12) >> 8) | hibit;

        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 +
                      (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 +
                      (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 +
                      (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 +
                      (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 +
                      (uint64_t)h3 * r1 + (uint64_t)h4 * r0;

        uint32_t c;
        c = (uint32_t)(d0 >> 26);
        h0 = (uint32_t)d0 & 0x3ffffff;
        d1 += c;
        c = (uint32_t)(d1 >> 26);
        h1 = (uint32_t)d1 & 0x3ffffff;
        d2 += c;
        c = (uint32_t)(d2 >> 26);
        h2 = (uint32_t)d2 & 0x3ffffff;
        d3 += c;
        c = (uint32_t)(d3 >> 26);
        h3 = (uint32_t)d3 & 0x3ffffff;
        d4 += c;
        c = (uint32_t)(d4 >> 26);
        h4 = (uint32_t)d4 & 0x3ffffff;
        h0 += c * 5;
        c = h0 >> 26;
        h0 = h0 & 0x3ffffff;
        h1 += c;

        m += 16;
        bytes -= 16;
    }
    st->h[0] = h0;
    st->h[1] = h1;
    st->h[2] = h2;
    st->h[3] = h3;
    st->h[4] = h4;
}

static void poly1305_finish(poly1305_ctx* st, const uint8_t* leftover, size_t rem, uint8_t mac[16]) {
    if(rem) {
        uint8_t block[16];
        memset(block, 0, 16);
        memcpy(block, leftover, rem);
        block[rem] = 1;
        poly1305_blocks(st, block, 16, 1);
    }
    uint32_t h0 = st->h[0], h1 = st->h[1], h2 = st->h[2], h3 = st->h[3], h4 = st->h[4];
    uint32_t c;
    c = h1 >> 26;
    h1 &= 0x3ffffff;
    h2 += c;
    c = h2 >> 26;
    h2 &= 0x3ffffff;
    h3 += c;
    c = h3 >> 26;
    h3 &= 0x3ffffff;
    h4 += c;
    c = h4 >> 26;
    h4 &= 0x3ffffff;
    h0 += c * 5;
    c = h0 >> 26;
    h0 &= 0x3ffffff;
    h1 += c;

    uint32_t g0 = h0 + 5;
    c = g0 >> 26;
    g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c;
    c = g1 >> 26;
    g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c;
    c = g2 >> 26;
    g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c;
    c = g3 >> 26;
    g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1UL << 26);

    uint32_t mask = (g4 >> ((sizeof(uint32_t) * 8) - 1)) - 1;
    g0 &= mask;
    g1 &= mask;
    g2 &= mask;
    g3 &= mask;
    g4 &= mask;
    uint32_t nmask = ~mask;
    h0 = (h0 & nmask) | g0;
    h1 = (h1 & nmask) | g1;
    h2 = (h2 & nmask) | g2;
    h3 = (h3 & nmask) | g3;
    h4 = (h4 & nmask) | g4;

    // Serialize h (mod 2^128) packed, then add pad.
    uint64_t f;
    uint32_t hh0 = (h0 | (h1 << 26)) & 0xffffffff;
    uint32_t hh1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffff;
    uint32_t hh2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffff;
    uint32_t hh3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffff;

    f = (uint64_t)hh0 + st->pad[0];
    hh0 = (uint32_t)f;
    f = (uint64_t)hh1 + st->pad[1] + (f >> 32);
    hh1 = (uint32_t)f;
    f = (uint64_t)hh2 + st->pad[2] + (f >> 32);
    hh2 = (uint32_t)f;
    f = (uint64_t)hh3 + st->pad[3] + (f >> 32);
    hh3 = (uint32_t)f;

    mac[0] = (uint8_t)hh0;
    mac[1] = (uint8_t)(hh0 >> 8);
    mac[2] = (uint8_t)(hh0 >> 16);
    mac[3] = (uint8_t)(hh0 >> 24);
    mac[4] = (uint8_t)hh1;
    mac[5] = (uint8_t)(hh1 >> 8);
    mac[6] = (uint8_t)(hh1 >> 16);
    mac[7] = (uint8_t)(hh1 >> 24);
    mac[8] = (uint8_t)hh2;
    mac[9] = (uint8_t)(hh2 >> 8);
    mac[10] = (uint8_t)(hh2 >> 16);
    mac[11] = (uint8_t)(hh2 >> 24);
    mac[12] = (uint8_t)hh3;
    mac[13] = (uint8_t)(hh3 >> 8);
    mac[14] = (uint8_t)(hh3 >> 16);
    mac[15] = (uint8_t)(hh3 >> 24);
}

// ======================= ChaCha20-Poly1305 AEAD =======================

// Full AEAD per RFC 8439 2.8. We compute the one-time Poly1305 key from the
// ChaCha20 keystream block 0, encrypt with counter starting at 1, then MAC
// AAD || pad || ct || pad || len(AAD) || len(CT).
static void chacha20poly1305_mac(const uint8_t poly_key[32], const uint8_t* aad, size_t aad_len,
                                 const uint8_t* ct, size_t ct_len, uint8_t tag[16]) {
    poly1305_ctx st;
    poly1305_init(&st, poly_key);

    uint8_t zeros[16];
    memset(zeros, 0, 16);

    // AAD + pad
    size_t aad_full = aad_len - (aad_len % 16);
    if(aad_full) poly1305_blocks(&st, aad, aad_full, 0);
    size_t aad_rem = aad_len - aad_full;
    if(aad_rem) {
        uint8_t block[16];
        memset(block, 0, 16);
        memcpy(block, aad + aad_full, aad_rem);
        poly1305_blocks(&st, block, 16, 0);
    }
    // CT + pad
    size_t ct_full = ct_len - (ct_len % 16);
    if(ct_full) poly1305_blocks(&st, ct, ct_full, 0);
    size_t ct_rem = ct_len - ct_full;
    if(ct_rem) {
        uint8_t block[16];
        memset(block, 0, 16);
        memcpy(block, ct + ct_full, ct_rem);
        poly1305_blocks(&st, block, 16, 0);
    }
    // lengths (little-endian 64-bit each)
    uint8_t lenblock[16];
    uint64_t al = aad_len, cl = ct_len;
    for(int i = 0; i < 8; i++) lenblock[i] = (uint8_t)(al >> (i * 8));
    for(int i = 0; i < 8; i++) lenblock[8 + i] = (uint8_t)(cl >> (i * 8));
    poly1305_blocks(&st, lenblock, 16, 0);

    poly1305_finish(&st, NULL, 0, tag);
    (void)zeros;
}

int nerd_chacha_seal(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* pt, size_t pt_len,
                     uint8_t* out) {
    // one-time Poly1305 key = ChaCha20 keystream block with counter 0
    uint8_t poly_key[64];
    uint32_t s[16];
    chacha20_init_state(s, key, 0, nonce);
    chacha20_block(s, poly_key); // first 32 bytes are the poly key

    // ciphertext with counter starting at 1
    chacha20_xor(key, 1, nonce, pt, out, pt_len);

    chacha20poly1305_mac(poly_key, aad, aad_len, out, pt_len, out + pt_len);
    return 0;
}

int nerd_chacha_open(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* ct, size_t ct_len,
                     uint8_t* out) {
    if(ct_len < NERD_AEAD_TAG_LEN) return -1;
    size_t data_len = ct_len - NERD_AEAD_TAG_LEN;
    const uint8_t* tag = ct + data_len;

    uint8_t poly_key[64];
    uint32_t s[16];
    chacha20_init_state(s, key, 0, nonce);
    chacha20_block(s, poly_key);

    uint8_t computed[16];
    chacha20poly1305_mac(poly_key, aad, aad_len, ct, data_len, computed);
    if(nerd_ct_equal(computed, tag, NERD_AEAD_TAG_LEN) != 1) return -1;

    chacha20_xor(key, 1, nonce, ct, out, data_len);
    return 0;
}

// ======================= misc =======================

void nerd_nonce_increment(uint8_t nonce[NERD_AEAD_NONCE_LEN]) {
    for(size_t i = 0; i < NERD_AEAD_NONCE_LEN; i++) {
        uint16_t v = (uint16_t)nonce[i] + 1u;
        nonce[i] = (uint8_t)v;
        if((v & 0xff) != 0) break;
    }
}

int nerd_ct_equal(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t d = 0;
    for(size_t i = 0; i < len; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0 ? 1 : 0;
}

// ======================= platform RNG =======================

#if defined(NERD_PLATFORM_FLIPPER)
#include <furi_hal_random.h>
int nerd_random(uint8_t* out, size_t len) {
    furi_hal_random_fill_buf(out, len);
    return 0;
}
#elif defined(NERD_PLATFORM_ESP32)
#include <esp_random.h>
int nerd_random(uint8_t* out, size_t len) {
    esp_fill_random(out, len);
    return 0;
}
#else
// Host: getrandom(), falling back to /dev/urandom.
#include <stddef.h>
#include <stdio.h>
#if defined(__linux__)
#include <sys/random.h>
#endif
int nerd_random(uint8_t* out, size_t len) {
#if defined(__linux__)
    size_t off = 0;
    while(off < len) {
        ssize_t r = getrandom(out + off, len - off, 0);
        if(r < 0) break;
        off += (size_t)r;
    }
    if(off == len) return 0;
#endif
    FILE* f = fopen("/dev/urandom", "rb");
    if(!f) return -1;
    size_t got = fread(out, 1, len, f);
    fclose(f);
    return got == len ? 0 : -1;
}
#endif
