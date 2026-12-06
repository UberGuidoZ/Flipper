// nerd_bn.h - minimal fixed-capacity big-integer for SRP-6a (3072-bit).
//
// Self-contained (no mbedTLS). Little-endian 32-bit limbs. Modular multiply and
// exponentiation use Montgomery reduction, so there is no general long-division
// routine to get wrong. Only the operations SRP needs are implemented.
#ifndef NERD_BN_H
#define NERD_BN_H

#include <stddef.h>
#include <stdint.h>

// 3072-bit modulus = 96 limbs. Capacity leaves room for N+2 (montgomery temp),
// B+N (97) and the u*x product (32). We never form a full NxN product.
#define BN_MAX_LIMBS 104

typedef struct {
    uint32_t d[BN_MAX_LIMBS]; // little-endian limbs; limbs >= n are always 0
    int n;                    // significant limb count (0 == value 0)
} bn_t;

typedef struct {
    bn_t N;         // modulus
    int n;          // N's limb count
    uint32_t n0inv; // -N[0]^{-1} mod 2^32
    bn_t rr;        // R^2 mod N, R = 2^(32*n)
} bn_mont_t;

void bn_zero(bn_t* a);
void bn_set_u32(bn_t* a, uint32_t v);
void bn_copy(bn_t* r, const bn_t* a);

// Big-endian byte / hex loaders. Return 0 on success, -1 on overflow.
int bn_from_bytes(bn_t* r, const uint8_t* p, size_t len);
int bn_from_hex(bn_t* r, const char* hex);

// Minimal big-endian serialization (no leading zeros); value 0 -> single 0x00.
// Returns 0 on success, -1 if it does not fit in cap.
int bn_to_bytes_min(const bn_t* a, uint8_t* out, size_t cap, size_t* out_len);
// Left-padded big-endian to exactly out_len bytes. -1 if a does not fit.
int bn_to_bytes_fixed(const bn_t* a, uint8_t* out, size_t out_len);

int bn_cmp(const bn_t* a, const bn_t* b); // -1 / 0 / 1
int bn_is_zero(const bn_t* a);
int bn_bitlen(const bn_t* a);
int bn_get_bit(const bn_t* a, int i);

void bn_add(bn_t* r, const bn_t* a, const bn_t* b);        // r = a + b
void bn_sub(bn_t* r, const bn_t* a, const bn_t* b);        // r = a - b, requires a >= b
void bn_mul(bn_t* r, const bn_t* a, const bn_t* b);        // r = a * b (schoolbook)

// Montgomery context for modulus N (N must be odd). Returns 0 on success.
int bn_mont_init(bn_mont_t* m, const bn_t* N);
void bn_modmul(bn_t* r, const bn_t* a, const bn_t* b, const bn_mont_t* m); // a*b mod N
void bn_modexp(bn_t* r, const bn_t* base, const bn_t* exp, const bn_mont_t* m); // base^exp mod N

#endif // NERD_BN_H
