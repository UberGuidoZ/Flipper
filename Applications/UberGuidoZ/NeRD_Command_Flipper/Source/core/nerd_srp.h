// nerd_srp.h - SRP-6a client (RFC 5054 3072-bit group, g=5, H=SHA-512,
// identity="Pair-Setup"). Faithful port of SrpClient.java / SRP.swift, backed
// by mbedTLS bignum instead of the hand-rolled BigUInt.
#ifndef NERD_SRP_H
#define NERD_SRP_H

#include <stddef.h>
#include <stdint.h>

#define SRP_MAX_PUBLIC 384 // 3072 bits
#define SRP_HASH_LEN 64

typedef struct {
    uint8_t A[SRP_MAX_PUBLIC]; // client public, minimal big-endian (no leading zeros)
    size_t A_len;
    uint8_t M1[SRP_HASH_LEN];     // client proof
    uint8_t M2[SRP_HASH_LEN];     // expected server proof (verify against M4)
    uint8_t S_hash[SRP_HASH_LEN]; // SHA-512(S) - the pairing secret
} srp_result_t;

// Compute the SRP client values. salt and serverB come from M2. pin is the
// 6-digit code shown on the target. Returns 0 on success, <0 on bad input /
// crypto failure.
int srp_compute(const uint8_t* salt, size_t salt_len,
                const uint8_t* serverB, size_t B_len,
                const char* pin, size_t pin_len,
                srp_result_t* out);

// Same, but with a caller-supplied 32-byte 'a' seed instead of the RNG. Used
// only by the deterministic self-test vector. a_rand must be 32 bytes.
int srp_compute_ex(const uint8_t* salt, size_t salt_len,
                   const uint8_t* serverB, size_t B_len,
                   const char* pin, size_t pin_len,
                   const uint8_t* a_rand /* 32 bytes, or NULL for RNG */,
                   srp_result_t* out);

#endif // NERD_SRP_H
