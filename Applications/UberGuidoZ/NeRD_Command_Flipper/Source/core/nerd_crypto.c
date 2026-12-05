// nerd_crypto.c — mbedTLS-backed crypto for the NeRD/EACS stack.
//
// Builds against mbedTLS 2.28 (host / older Flipper) and 3.x (ESP-IDF). The
// SHA-512 streaming API renamed its functions between those lines; everything
// else used here has a stable signature.

#include "nerd_crypto.h"

#include <string.h>

#include <mbedtls/version.h>
#include <mbedtls/sha512.h>
#include <mbedtls/chachapoly.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/md.h>

#if MBEDTLS_VERSION_NUMBER >= 0x03000000
#define SHA512_STARTS(ctx, is384) mbedtls_sha512_starts((ctx), (is384))
#define SHA512_UPDATE(ctx, in, n) mbedtls_sha512_update((ctx), (in), (n))
#define SHA512_FINISH(ctx, out) mbedtls_sha512_finish((ctx), (out))
#else
#define SHA512_STARTS(ctx, is384) mbedtls_sha512_starts_ret((ctx), (is384))
#define SHA512_UPDATE(ctx, in, n) mbedtls_sha512_update_ret((ctx), (in), (n))
#define SHA512_FINISH(ctx, out) mbedtls_sha512_finish_ret((ctx), (out))
#endif

int nerd_sha512(const nerd_chunk_t* chunks, size_t n_chunks, uint8_t out[NERD_SHA512_LEN]) {
    mbedtls_sha512_context ctx;
    mbedtls_sha512_init(&ctx);
    int rc = SHA512_STARTS(&ctx, 0); // 0 => SHA-512 (not SHA-384)
    if(rc != 0) goto done;
    for(size_t i = 0; i < n_chunks; i++) {
        if(chunks[i].len == 0 || chunks[i].ptr == NULL) continue;
        rc = SHA512_UPDATE(&ctx, chunks[i].ptr, chunks[i].len);
        if(rc != 0) goto done;
    }
    rc = SHA512_FINISH(&ctx, out);
done:
    mbedtls_sha512_free(&ctx);
    return rc == 0 ? 0 : -1;
}

int nerd_sha512_one(const uint8_t* data, size_t len, uint8_t out[NERD_SHA512_LEN]) {
    nerd_chunk_t c = {data, len};
    return nerd_sha512(&c, 1, out);
}

int nerd_hkdf_sha512(const uint8_t* ikm, size_t ikm_len,
                     const uint8_t* salt, size_t salt_len,
                     const uint8_t* info, size_t info_len,
                     uint8_t out[NERD_STREAM_KEY_LEN]) {
    const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA512);
    if(md == NULL) return -1;

    // A NULL/empty salt is treated as 64 zero bytes (SHA-512 block-independent
    // choice carried over from the Java/Swift port, NOT RFC 5869's all-zero
    // HashLen default). This must match the peer or key derivation diverges.
    uint8_t zero_salt[64];
    if(salt == NULL || salt_len == 0) {
        memset(zero_salt, 0, sizeof(zero_salt));
        salt = zero_salt;
        salt_len = sizeof(zero_salt);
    }

    int rc = mbedtls_hkdf(md, salt, salt_len, ikm, ikm_len, info, info_len,
                          out, NERD_STREAM_KEY_LEN);
    return rc == 0 ? 0 : -1;
}

// Uses the streaming chachapoly API (starts/update_aad/update/finish), which
// has a stable name and signature across mbedTLS 2.28 and 3.x, unlike the
// one-shot helpers whose decrypt was named _auth_decrypt in some builds and
// _decrypt_and_verify in others.
int nerd_chacha_seal(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* pt, size_t pt_len,
                     uint8_t* out) {
    mbedtls_chachapoly_context ctx;
    mbedtls_chachapoly_init(&ctx);
    int rc = mbedtls_chachapoly_setkey(&ctx, key);
    if(rc != 0) goto done;
    rc = mbedtls_chachapoly_starts(&ctx, nonce, MBEDTLS_CHACHAPOLY_ENCRYPT);
    if(rc != 0) goto done;
    if(aad_len) {
        rc = mbedtls_chachapoly_update_aad(&ctx, aad, aad_len);
        if(rc != 0) goto done;
    }
    if(pt_len) {
        rc = mbedtls_chachapoly_update(&ctx, pt_len, pt, out);
        if(rc != 0) goto done;
    }
    rc = mbedtls_chachapoly_finish(&ctx, out + pt_len); // 16-byte tag
done:
    mbedtls_chachapoly_free(&ctx);
    return rc == 0 ? 0 : -1;
}

int nerd_chacha_open(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* ct, size_t ct_len,
                     uint8_t* out) {
    if(ct_len < NERD_AEAD_TAG_LEN) return -1;
    size_t data_len = ct_len - NERD_AEAD_TAG_LEN;
    const uint8_t* tag = ct + data_len;
    uint8_t computed_tag[NERD_AEAD_TAG_LEN];

    mbedtls_chachapoly_context ctx;
    mbedtls_chachapoly_init(&ctx);
    int rc = mbedtls_chachapoly_setkey(&ctx, key);
    if(rc != 0) goto done;
    rc = mbedtls_chachapoly_starts(&ctx, nonce, MBEDTLS_CHACHAPOLY_DECRYPT);
    if(rc != 0) goto done;
    if(aad_len) {
        rc = mbedtls_chachapoly_update_aad(&ctx, aad, aad_len);
        if(rc != 0) goto done;
    }
    if(data_len) {
        rc = mbedtls_chachapoly_update(&ctx, data_len, ct, out);
        if(rc != 0) goto done;
    }
    rc = mbedtls_chachapoly_finish(&ctx, computed_tag);
    if(rc != 0) goto done;
    if(nerd_ct_equal(computed_tag, tag, NERD_AEAD_TAG_LEN) != 1) rc = -1; // auth fail
done:
    mbedtls_chachapoly_free(&ctx);
    return rc == 0 ? 0 : -1;
}

void nerd_nonce_increment(uint8_t nonce[NERD_AEAD_NONCE_LEN]) {
    for(size_t i = 0; i < NERD_AEAD_NONCE_LEN; i++) {
        uint16_t v = (uint16_t)nonce[i] + 1u;
        nonce[i] = (uint8_t)v;
        if((v & 0xff) != 0) break; // no carry out of this byte
    }
}

int nerd_ct_equal(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t d = 0;
    for(size_t i = 0; i < len; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0 ? 1 : 0;
}

// ---- Platform RNG ----------------------------------------------------------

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
// Host / default: mbedTLS entropy + CTR-DRBG.
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
int nerd_random(uint8_t* out, size_t len) {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    static const char* pers = "nerd-eacs";
    int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                   (const unsigned char*)pers, strlen(pers));
    if(rc == 0) rc = mbedtls_ctr_drbg_random(&drbg, out, len);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&entropy);
    return rc == 0 ? 0 : -1;
}
#endif
