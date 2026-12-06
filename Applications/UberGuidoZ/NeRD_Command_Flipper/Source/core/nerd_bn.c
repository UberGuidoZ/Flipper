#include "nerd_bn.h"

#include <string.h>

void bn_zero(bn_t* a) {
    memset(a, 0, sizeof(*a));
}

void bn_copy(bn_t* r, const bn_t* a) {
    memcpy(r, a, sizeof(*a));
}

void bn_set_u32(bn_t* a, uint32_t v) {
    bn_zero(a);
    if(v) {
        a->d[0] = v;
        a->n = 1;
    }
}

static void bn_norm(bn_t* a) {
    while(a->n > 0 && a->d[a->n - 1] == 0) a->n--;
}

int bn_from_bytes(bn_t* r, const uint8_t* p, size_t len) {
    bn_zero(r);
    // skip leading zero bytes
    size_t start = 0;
    while(start < len && p[start] == 0) start++;
    size_t sig = len - start;
    if((sig + 3) / 4 > BN_MAX_LIMBS) return -1;
    for(size_t i = 0; i < sig; i++) {
        uint8_t byte = p[len - 1 - i]; // least significant first
        size_t limb = i / 4;
        size_t sh = (i % 4) * 8;
        r->d[limb] |= (uint32_t)byte << sh;
    }
    r->n = (int)((sig + 3) / 4);
    bn_norm(r);
    return 0;
}

static int bn_hexval(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int bn_from_hex(bn_t* r, const char* hex) {
    size_t hlen = strlen(hex);
    uint8_t buf[BN_MAX_LIMBS * 4];
    // right-align: interpret hex as big-endian number
    size_t nbytes = (hlen + 1) / 2;
    if(nbytes > sizeof(buf)) return -1;
    memset(buf, 0, nbytes);
    // process from the end, two nibbles per byte
    int bi = (int)nbytes - 1;
    int pos = (int)hlen - 1;
    while(pos >= 0 && bi >= 0) {
        int lo = bn_hexval(hex[pos--]);
        if(lo < 0) return -1;
        int hi = 0;
        if(pos >= 0) {
            hi = bn_hexval(hex[pos--]);
            if(hi < 0) return -1;
        }
        buf[bi--] = (uint8_t)((hi << 4) | lo);
    }
    return bn_from_bytes(r, buf, nbytes);
}

int bn_bitlen(const bn_t* a) {
    if(a->n == 0) return 0;
    uint32_t top = a->d[a->n - 1];
    int bits = (a->n - 1) * 32;
    while(top) {
        bits++;
        top >>= 1;
    }
    return bits;
}

int bn_get_bit(const bn_t* a, int i) {
    int limb = i / 32, bit = i % 32;
    if(limb >= a->n) return 0;
    return (a->d[limb] >> bit) & 1;
}

int bn_is_zero(const bn_t* a) {
    return a->n == 0;
}

int bn_cmp(const bn_t* a, const bn_t* b) {
    if(a->n != b->n) return a->n > b->n ? 1 : -1;
    for(int i = a->n - 1; i >= 0; i--) {
        if(a->d[i] != b->d[i]) return a->d[i] > b->d[i] ? 1 : -1;
    }
    return 0;
}

int bn_to_bytes_min(const bn_t* a, uint8_t* out, size_t cap, size_t* out_len) {
    int bits = bn_bitlen(a);
    if(bits == 0) {
        if(cap < 1) return -1;
        out[0] = 0;
        *out_len = 1;
        return 0;
    }
    size_t nbytes = (size_t)((bits + 7) / 8);
    if(nbytes > cap) return -1;
    for(size_t i = 0; i < nbytes; i++) {
        size_t srcbit = (nbytes - 1 - i) * 8; // byte value at this big-endian pos
        size_t limb = srcbit / 32;
        size_t sh = srcbit % 32;
        out[i] = (uint8_t)(a->d[limb] >> sh);
    }
    *out_len = nbytes;
    return 0;
}

int bn_to_bytes_fixed(const bn_t* a, uint8_t* out, size_t out_len) {
    int bits = bn_bitlen(a);
    size_t need = (size_t)((bits + 7) / 8);
    if(need > out_len) return -1;
    memset(out, 0, out_len);
    for(size_t i = 0; i < need; i++) {
        size_t srcbit = i * 8; // i-th least significant byte
        size_t limb = srcbit / 32;
        size_t sh = srcbit % 32;
        out[out_len - 1 - i] = (uint8_t)(a->d[limb] >> sh);
    }
    return 0;
}

void bn_add(bn_t* r, const bn_t* a, const bn_t* b) {
    bn_t out;
    bn_zero(&out);
    int n = a->n > b->n ? a->n : b->n;
    uint64_t carry = 0;
    for(int i = 0; i < n; i++) {
        uint64_t s = (uint64_t)(i < a->n ? a->d[i] : 0) + (i < b->n ? b->d[i] : 0) + carry;
        out.d[i] = (uint32_t)s;
        carry = s >> 32;
    }
    out.n = n;
    if(carry) {
        out.d[n] = (uint32_t)carry;
        out.n = n + 1;
    }
    bn_norm(&out);
    bn_copy(r, &out);
}

void bn_sub(bn_t* r, const bn_t* a, const bn_t* b) {
    // requires a >= b
    bn_t out;
    bn_zero(&out);
    int64_t borrow = 0;
    for(int i = 0; i < a->n; i++) {
        int64_t s = (int64_t)a->d[i] - (i < b->n ? b->d[i] : 0) - borrow;
        if(s < 0) {
            s += ((int64_t)1 << 32);
            borrow = 1;
        } else {
            borrow = 0;
        }
        out.d[i] = (uint32_t)s;
    }
    out.n = a->n;
    bn_norm(&out);
    bn_copy(r, &out);
}

void bn_mul(bn_t* r, const bn_t* a, const bn_t* b) {
    bn_t out;
    bn_zero(&out);
    for(int i = 0; i < a->n; i++) {
        uint64_t carry = 0;
        uint64_t ai = a->d[i];
        for(int j = 0; j < b->n; j++) {
            uint64_t s = (uint64_t)out.d[i + j] + ai * b->d[j] + carry;
            out.d[i + j] = (uint32_t)s;
            carry = s >> 32;
        }
        out.d[i + b->n] += (uint32_t)carry;
    }
    out.n = a->n + b->n;
    bn_norm(&out);
    bn_copy(r, &out);
}

// in-place multiply by 2
static void bn_shl1(bn_t* a) {
    uint32_t carry = 0;
    for(int i = 0; i < a->n; i++) {
        uint32_t nc = a->d[i] >> 31;
        a->d[i] = (a->d[i] << 1) | carry;
        carry = nc;
    }
    if(carry) {
        a->d[a->n] = carry;
        a->n++;
    }
}

int bn_mont_init(bn_mont_t* m, const bn_t* N) {
    if(N->n == 0 || (N->d[0] & 1) == 0) return -1; // must be odd
    bn_copy(&m->N, N);
    m->n = N->n;

    // n0inv = -N[0]^{-1} mod 2^32 (Newton's iteration)
    uint32_t N0 = N->d[0];
    uint32_t inv = 1;
    for(int i = 0; i < 6; i++) inv *= (2u - N0 * inv);
    m->n0inv = (uint32_t)(0u - inv);

    // rr = R^2 mod N, R = 2^(32*n). Compute by doubling 2*32*n times from 1.
    bn_t v;
    bn_set_u32(&v, 1);
    int iters = 2 * 32 * m->n;
    for(int i = 0; i < iters; i++) {
        bn_shl1(&v);
        if(bn_cmp(&v, &m->N) >= 0) bn_sub(&v, &v, &m->N);
    }
    bn_copy(&m->rr, &v);
    return 0;
}

// Montgomery product: r = a*b*R^{-1} mod N. a,b < N. CIOS form.
static void bn_montmul(bn_t* r, const bn_t* a, const bn_t* b, const bn_mont_t* m) {
    int n = m->n;
    uint32_t t[BN_MAX_LIMBS + 2];
    memset(t, 0, sizeof(uint32_t) * (n + 2));

    for(int i = 0; i < n; i++) {
        uint32_t bi = (i < b->n) ? b->d[i] : 0;
        uint64_t C = 0;
        for(int j = 0; j < n; j++) {
            uint32_t aj = (j < a->n) ? a->d[j] : 0;
            uint64_t p = (uint64_t)aj * bi + t[j] + C;
            t[j] = (uint32_t)p;
            C = p >> 32;
        }
        uint64_t s = (uint64_t)t[n] + C;
        t[n] = (uint32_t)s;
        t[n + 1] += (uint32_t)(s >> 32);

        uint32_t mm = (uint32_t)((uint64_t)t[0] * m->n0inv);
        uint64_t p0 = (uint64_t)mm * m->N.d[0] + t[0];
        C = p0 >> 32; // low 32 bits are zero by construction
        for(int j = 1; j < n; j++) {
            uint64_t p = (uint64_t)mm * m->N.d[j] + t[j] + C;
            t[j - 1] = (uint32_t)p;
            C = p >> 32;
        }
        uint64_t s2 = (uint64_t)t[n] + C;
        t[n - 1] = (uint32_t)s2;
        C = s2 >> 32;
        t[n] = t[n + 1] + (uint32_t)C;
        t[n + 1] = 0;
    }

    bn_zero(r);
    for(int j = 0; j < n; j++) r->d[j] = t[j];
    r->n = n;
    bn_norm(r);
    if(t[n] != 0 || bn_cmp(r, &m->N) >= 0) bn_sub(r, r, &m->N);
}

void bn_modmul(bn_t* r, const bn_t* a, const bn_t* b, const bn_mont_t* m) {
    bn_t t;
    bn_montmul(&t, a, b, m);     // a*b*R^{-1}
    bn_montmul(r, &t, &m->rr, m); // *R^2*R^{-1} = a*b mod N
}

void bn_modexp(bn_t* r, const bn_t* base, const bn_t* exp, const bn_mont_t* m) {
    bn_t one, base_mont, result;
    bn_set_u32(&one, 1);
    bn_montmul(&base_mont, base, &m->rr, m); // base * R mod N
    bn_montmul(&result, &one, &m->rr, m);    // 1 * R mod N (= mont(1))

    int bits = bn_bitlen(exp);
    for(int i = bits - 1; i >= 0; i--) {
        bn_montmul(&result, &result, &result, m);
        if(bn_get_bit(exp, i)) bn_montmul(&result, &result, &base_mont, m);
    }
    bn_montmul(r, &result, &one, m); // convert out of Montgomery form
}
