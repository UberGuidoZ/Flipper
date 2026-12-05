#include "nerd_srp.h"

#include <string.h>

#include <mbedtls/bignum.h>

#include "nerd_crypto.h"

// RFC 5054 3072-bit prime N (big-endian hex), identical to SRP.swift.
static const char* N_HEX =
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
    "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7ed"
    "ee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05"
    "98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb"
    "9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3b"
    "e39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf695581718"
    "3995497cea956ae515d2261898fa051015728e5a8aaac42dad33170d04507a33"
    "a85521abdf1cba64ecfb850458dbef0a8aea71575d060c7db3970f85a6e1e4c7"
    "abf5ae8cdb0933d71e8c94e04a25619dcee3d2261ad2ee6bf12ffa06d98a0864"
    "d87602733ec86a64521f2b18177b200cbbe117577a615d6c770988c0bad946e2"
    "08e24fa074e5ab3143db5bfce0fd108e4b82d120a93ad2caffffffffffffffff";

static const char IDENTITY[] = "Pair-Setup";
static const uint8_t G_BYTE[1] = {5};

// Minimal big-endian serialization (no leading zeros), zero -> single 0x00.
static int mpi_min_bytes(const mbedtls_mpi* X, uint8_t* out, size_t cap, size_t* out_len) {
    size_t n = mbedtls_mpi_size(X);
    if(n == 0) {
        if(cap < 1) return -1;
        out[0] = 0;
        *out_len = 1;
        return 0;
    }
    if(n > cap) return -1;
    if(mbedtls_mpi_write_binary(X, out, n) != 0) return -1;
    *out_len = n;
    return 0;
}

// Left-pad `in` (<=384 bytes) to exactly 384 big-endian bytes.
static int pad384(const uint8_t* in, size_t len, uint8_t out[384]) {
    if(len > 384) return -1;
    memset(out, 0, 384);
    memcpy(out + (384 - len), in, len);
    return 0;
}

int srp_compute(const uint8_t* salt, size_t salt_len,
                const uint8_t* serverB, size_t B_len,
                const char* pin, size_t pin_len,
                srp_result_t* out) {
    return srp_compute_ex(salt, salt_len, serverB, B_len, pin, pin_len, NULL, out);
}

int srp_compute_ex(const uint8_t* salt, size_t salt_len,
                   const uint8_t* serverB, size_t B_len,
                   const char* pin, size_t pin_len,
                   const uint8_t* a_rand,
                   srp_result_t* out) {
    int ret = -1;
    if(salt_len == 0) return -1;
    if(B_len == 0 || B_len > SRP_MAX_PUBLIC) return -1;

    mbedtls_mpi N, g, B, a, A, k, u, x, gxN, kg, base, expo, S, tmp;
    mbedtls_mpi_init(&N);
    mbedtls_mpi_init(&g);
    mbedtls_mpi_init(&B);
    mbedtls_mpi_init(&a);
    mbedtls_mpi_init(&A);
    mbedtls_mpi_init(&k);
    mbedtls_mpi_init(&u);
    mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&gxN);
    mbedtls_mpi_init(&kg);
    mbedtls_mpi_init(&base);
    mbedtls_mpi_init(&expo);
    mbedtls_mpi_init(&S);
    mbedtls_mpi_init(&tmp);

    uint8_t N_bytes[384];
    uint8_t hash[64];
    uint8_t A_bytes[SRP_MAX_PUBLIC];
    size_t A_len = 0;
    uint8_t padA[384], padB[384], padG[384];

    if(mbedtls_mpi_read_string(&N, 16, N_HEX) != 0) goto done;
    if(mbedtls_mpi_write_binary(&N, N_bytes, sizeof(N_bytes)) != 0) goto done;
    if(mbedtls_mpi_lset(&g, 5) != 0) goto done;

    // B from wire; require 0 < B < N.
    if(mbedtls_mpi_read_binary(&B, serverB, B_len) != 0) goto done;
    if(mbedtls_mpi_cmp_int(&B, 0) == 0) goto done;
    if(mbedtls_mpi_cmp_mpi(&B, &N) >= 0) goto done;

    // a = random(32 bytes) + 3072
    {
        uint8_t rnd[32];
        if(a_rand) {
            memcpy(rnd, a_rand, 32);
        } else if(nerd_random(rnd, sizeof(rnd)) != 0) {
            goto done;
        }
        if(mbedtls_mpi_read_binary(&a, rnd, sizeof(rnd)) != 0) goto done;
        if(mbedtls_mpi_add_int(&a, &a, 3072) != 0) goto done;
    }

    // A = g^a mod N
    if(mbedtls_mpi_exp_mod(&A, &g, &a, &N, NULL) != 0) goto done;
    if(mbedtls_mpi_cmp_int(&A, 0) == 0) goto done; // degenerate
    if(mpi_min_bytes(&A, A_bytes, sizeof(A_bytes), &A_len) != 0) goto done;

    // k = SHA-512(N || pad384(g)) mod N
    if(pad384(G_BYTE, sizeof(G_BYTE), padG) != 0) goto done;
    {
        nerd_chunk_t c[2] = {{N_bytes, sizeof(N_bytes)}, {padG, 384}};
        if(nerd_sha512(c, 2, hash) != 0) goto done;
    }
    if(mbedtls_mpi_read_binary(&k, hash, 64) != 0) goto done;
    if(mbedtls_mpi_mod_mpi(&k, &k, &N) != 0) goto done;
    if(mbedtls_mpi_cmp_int(&k, 0) == 0) goto done;

    // u = SHA-512(pad384(A) || pad384(B))
    if(pad384(A_bytes, A_len, padA) != 0) goto done;
    if(pad384(serverB, B_len, padB) != 0) goto done;
    {
        nerd_chunk_t c[2] = {{padA, 384}, {padB, 384}};
        if(nerd_sha512(c, 2, hash) != 0) goto done;
    }
    if(mbedtls_mpi_read_binary(&u, hash, 64) != 0) goto done;
    if(mbedtls_mpi_cmp_int(&u, 0) == 0) goto done;

    // x = SHA-512(salt || SHA-512(identity || ":" || pin))
    {
        uint8_t inner[64];
        uint8_t colon = 0x3a;
        nerd_chunk_t ic[3] = {
            {(const uint8_t*)IDENTITY, sizeof(IDENTITY) - 1},
            {&colon, 1},
            {(const uint8_t*)pin, pin_len}};
        if(nerd_sha512(ic, 3, inner) != 0) goto done;
        nerd_chunk_t xc[2] = {{salt, salt_len}, {inner, 64}};
        if(nerd_sha512(xc, 2, hash) != 0) goto done;
    }
    if(mbedtls_mpi_read_binary(&x, hash, 64) != 0) goto done;

    // S = (B - k * g^x)^(a + u*x) mod N
    if(mbedtls_mpi_exp_mod(&gxN, &g, &x, &N, NULL) != 0) goto done; // g^x mod N
    if(mbedtls_mpi_mul_mpi(&kg, &k, &gxN) != 0) goto done;
    if(mbedtls_mpi_mod_mpi(&kg, &kg, &N) != 0) goto done; // (k*g^x) mod N
    // base = (B + N - kg) mod N  (stay non-negative)
    if(mbedtls_mpi_add_mpi(&tmp, &B, &N) != 0) goto done;
    if(mbedtls_mpi_sub_mpi(&base, &tmp, &kg) != 0) goto done;
    if(mbedtls_mpi_mod_mpi(&base, &base, &N) != 0) goto done;
    // expo = a + u*x
    if(mbedtls_mpi_mul_mpi(&expo, &u, &x) != 0) goto done;
    if(mbedtls_mpi_add_mpi(&expo, &expo, &a) != 0) goto done;
    if(mbedtls_mpi_exp_mod(&S, &base, &expo, &N, NULL) != 0) goto done;

    // S_hash = SHA-512(S minimal bytes)
    {
        uint8_t S_bytes[SRP_MAX_PUBLIC];
        size_t S_len;
        if(mpi_min_bytes(&S, S_bytes, sizeof(S_bytes), &S_len) != 0) goto done;
        if(nerd_sha512_one(S_bytes, S_len, out->S_hash) != 0) goto done;
    }

    // xor = SHA-512(N) ^ SHA-512(g)
    {
        uint8_t N_hash[64], g_hash[64], xorv[64];
        if(nerd_sha512_one(N_bytes, sizeof(N_bytes), N_hash) != 0) goto done;
        if(nerd_sha512_one(G_BYTE, sizeof(G_BYTE), g_hash) != 0) goto done;
        for(int i = 0; i < 64; i++) xorv[i] = (uint8_t)(N_hash[i] ^ g_hash[i]);

        // M1 = SHA-512(xor || SHA-512(identity) || salt || A || B || S_hash)
        uint8_t id_hash[64];
        if(nerd_sha512_one((const uint8_t*)IDENTITY, sizeof(IDENTITY) - 1, id_hash) != 0) goto done;
        nerd_chunk_t m1c[6] = {
            {xorv, 64},
            {id_hash, 64},
            {salt, salt_len},
            {A_bytes, A_len},
            {serverB, B_len},
            {out->S_hash, 64}};
        if(nerd_sha512(m1c, 6, out->M1) != 0) goto done;

        // M2 = SHA-512(A || M1 || S_hash)
        nerd_chunk_t m2c[3] = {{A_bytes, A_len}, {out->M1, 64}, {out->S_hash, 64}};
        if(nerd_sha512(m2c, 3, out->M2) != 0) goto done;
    }

    memcpy(out->A, A_bytes, A_len);
    out->A_len = A_len;
    ret = 0;

done:
    mbedtls_mpi_free(&N);
    mbedtls_mpi_free(&g);
    mbedtls_mpi_free(&B);
    mbedtls_mpi_free(&a);
    mbedtls_mpi_free(&A);
    mbedtls_mpi_free(&k);
    mbedtls_mpi_free(&u);
    mbedtls_mpi_free(&x);
    mbedtls_mpi_free(&gxN);
    mbedtls_mpi_free(&kg);
    mbedtls_mpi_free(&base);
    mbedtls_mpi_free(&expo);
    mbedtls_mpi_free(&S);
    mbedtls_mpi_free(&tmp);
    return ret;
}
