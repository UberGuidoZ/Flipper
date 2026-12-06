#include "nerd_srp.h"

#include <stdlib.h>
#include <string.h>

#include "nerd_bn.h"
#include "nerd_crypto.h"

// RFC 5054 3072-bit prime N (big-endian hex), g = 5, identity = "Pair-Setup".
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

typedef struct {
    bn_t N, g, B, a, A, k, u, x, gx, kg, base, expo, S, t, ux;
    bn_mont_t mont;
} srp_work;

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
    if(salt_len == 0 || B_len == 0 || B_len > SRP_MAX_PUBLIC) return -1;

    int ret = -1;
    srp_work* w = (srp_work*)malloc(sizeof(srp_work));
    if(!w) return -1;

    uint8_t N_bytes[384];
    uint8_t padA[384], padB[384], padG[384];
    uint8_t hash[64];
    uint8_t A_bytes[SRP_MAX_PUBLIC];
    size_t A_len = 0;

    if(bn_from_hex(&w->N, N_HEX) != 0) goto done;
    if(bn_to_bytes_fixed(&w->N, N_bytes, sizeof(N_bytes)) != 0) goto done;
    bn_set_u32(&w->g, 5);
    if(bn_mont_init(&w->mont, &w->N) != 0) goto done;

    // B from wire; require 0 < B < N.
    if(bn_from_bytes(&w->B, serverB, B_len) != 0) goto done;
    if(bn_is_zero(&w->B) || bn_cmp(&w->B, &w->N) >= 0) goto done;

    // a = random(32) + 3072
    {
        uint8_t rnd[32];
        if(a_rand)
            memcpy(rnd, a_rand, 32);
        else if(nerd_random(rnd, sizeof(rnd)) != 0)
            goto done;
        if(bn_from_bytes(&w->a, rnd, sizeof(rnd)) != 0) goto done;
        bn_t c;
        bn_set_u32(&c, 3072);
        bn_add(&w->a, &w->a, &c);
    }

    // A = g^a mod N
    bn_modexp(&w->A, &w->g, &w->a, &w->mont);
    if(bn_is_zero(&w->A)) goto done;
    if(bn_to_bytes_min(&w->A, A_bytes, sizeof(A_bytes), &A_len) != 0) goto done;

    // k = SHA-512(N || pad384(g))   (512-bit, < N, so no reduction needed)
    if(pad384(G_BYTE, sizeof(G_BYTE), padG) != 0) goto done;
    {
        nerd_chunk_t c[2] = {{N_bytes, sizeof(N_bytes)}, {padG, 384}};
        nerd_sha512(c, 2, hash);
    }
    if(bn_from_bytes(&w->k, hash, 64) != 0) goto done;
    if(bn_is_zero(&w->k)) goto done;

    // u = SHA-512(pad384(A) || pad384(B))
    if(pad384(A_bytes, A_len, padA) != 0) goto done;
    if(pad384(serverB, B_len, padB) != 0) goto done;
    {
        nerd_chunk_t c[2] = {{padA, 384}, {padB, 384}};
        nerd_sha512(c, 2, hash);
    }
    if(bn_from_bytes(&w->u, hash, 64) != 0) goto done;
    if(bn_is_zero(&w->u)) goto done;

    // x = SHA-512(salt || SHA-512(identity || ":" || pin))
    {
        uint8_t inner[64];
        uint8_t colon = 0x3a;
        nerd_chunk_t ic[3] = {{(const uint8_t*)IDENTITY, sizeof(IDENTITY) - 1},
                              {&colon, 1},
                              {(const uint8_t*)pin, pin_len}};
        nerd_sha512(ic, 3, inner);
        nerd_chunk_t xc[2] = {{salt, salt_len}, {inner, 64}};
        nerd_sha512(xc, 2, hash);
    }
    if(bn_from_bytes(&w->x, hash, 64) != 0) goto done;

    // S = (B - k * g^x)^(a + u*x) mod N
    bn_modexp(&w->gx, &w->g, &w->x, &w->mont); // g^x mod N
    bn_modmul(&w->kg, &w->k, &w->gx, &w->mont); // (k * g^x) mod N
    bn_add(&w->t, &w->B, &w->N);                // B + N
    bn_sub(&w->t, &w->t, &w->kg);               // B + N - kg  (in [1, 2N))
    if(bn_cmp(&w->t, &w->N) >= 0)
        bn_sub(&w->base, &w->t, &w->N);
    else
        bn_copy(&w->base, &w->t);
    bn_mul(&w->ux, &w->u, &w->x);   // u*x (full, not reduced)
    bn_add(&w->expo, &w->ux, &w->a); // a + u*x
    bn_modexp(&w->S, &w->base, &w->expo, &w->mont);

    // S_hash = SHA-512(minimal S)
    {
        uint8_t S_bytes[SRP_MAX_PUBLIC];
        size_t S_len;
        if(bn_to_bytes_min(&w->S, S_bytes, sizeof(S_bytes), &S_len) != 0) goto done;
        nerd_sha512_one(S_bytes, S_len, out->S_hash);
    }

    // xor = SHA-512(N) ^ SHA-512(g)
    {
        uint8_t N_hash[64], g_hash[64], xorv[64], id_hash[64];
        nerd_sha512_one(N_bytes, sizeof(N_bytes), N_hash);
        nerd_sha512_one(G_BYTE, sizeof(G_BYTE), g_hash);
        for(int i = 0; i < 64; i++) xorv[i] = (uint8_t)(N_hash[i] ^ g_hash[i]);
        nerd_sha512_one((const uint8_t*)IDENTITY, sizeof(IDENTITY) - 1, id_hash);

        // M1 = SHA-512(xor || SHA-512(id) || salt || A || B || S_hash)
        nerd_chunk_t m1c[6] = {{xorv, 64},   {id_hash, 64},  {salt, salt_len},
                               {A_bytes, A_len}, {serverB, B_len}, {out->S_hash, 64}};
        nerd_sha512(m1c, 6, out->M1);

        // M2 = SHA-512(A || M1 || S_hash)
        nerd_chunk_t m2c[3] = {{A_bytes, A_len}, {out->M1, 64}, {out->S_hash, 64}};
        nerd_sha512(m2c, 3, out->M2);
    }

    memcpy(out->A, A_bytes, A_len);
    out->A_len = A_len;
    ret = 0;

done:
    free(w);
    return ret;
}
