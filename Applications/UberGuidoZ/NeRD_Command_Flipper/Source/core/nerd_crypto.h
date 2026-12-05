// nerd_crypto.h - crypto primitives for the NeRD/EACS stack.
//
// Thin wrappers over mbedTLS so the rest of the core never touches mbedTLS
// directly. The same adapter builds on a Linux host (mbedTLS 2.28), on the
// Flipper firmware (bundled mbedTLS) and on ESP-IDF (mbedTLS 3.x). Where the
// 2.x and 3.x APIs diverge, nerd_crypto.c handles it behind these functions.
//
// All byte buffers are caller-owned. Functions return 0 on success, <0 on error.
#ifndef NERD_CRYPTO_H
#define NERD_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#define NERD_SHA512_LEN 64
#define NERD_AEAD_TAG_LEN 16
#define NERD_AEAD_NONCE_LEN 12
#define NERD_STREAM_KEY_LEN 32

// SHA-512 over up to 8 concatenated chunks (empty chunks are skipped).
// out must be NERD_SHA512_LEN bytes.
typedef struct {
    const uint8_t* ptr;
    size_t len;
} nerd_chunk_t;

int nerd_sha512(const nerd_chunk_t* chunks, size_t n_chunks, uint8_t out[NERD_SHA512_LEN]);

// Convenience: SHA-512 of a single buffer.
int nerd_sha512_one(const uint8_t* data, size_t len, uint8_t out[NERD_SHA512_LEN]);

// HKDF-SHA512 extract+expand to 32 bytes. A NULL/empty salt becomes 64 zero
// bytes, matching the Swift/Java port. out must be NERD_STREAM_KEY_LEN bytes.
int nerd_hkdf_sha512(const uint8_t* ikm, size_t ikm_len,
                     const uint8_t* salt, size_t salt_len,
                     const uint8_t* info, size_t info_len,
                     uint8_t out[NERD_STREAM_KEY_LEN]);

// ChaCha20-Poly1305 seal. Writes ciphertext (pt_len bytes) followed by the
// 16-byte tag into out, which must hold pt_len + 16 bytes. Returns 0 on success.
int nerd_chacha_seal(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* pt, size_t pt_len,
                     uint8_t* out /* pt_len + 16 */);

// ChaCha20-Poly1305 open. ct_len includes the trailing 16-byte tag. Writes
// (ct_len - 16) plaintext bytes into out. Returns 0 on success, <0 on auth fail.
int nerd_chacha_open(const uint8_t key[NERD_STREAM_KEY_LEN],
                     const uint8_t nonce[NERD_AEAD_NONCE_LEN],
                     const uint8_t* aad, size_t aad_len,
                     const uint8_t* ct, size_t ct_len,
                     uint8_t* out /* ct_len - 16 */);

// 12-byte little-endian nonce increment (matches Android/Swift incrementNonce).
void nerd_nonce_increment(uint8_t nonce[NERD_AEAD_NONCE_LEN]);

// Cryptographically secure random bytes. Returns 0 on success.
int nerd_random(uint8_t* out, size_t len);

// Constant-time compare. Returns 1 if equal, 0 otherwise.
int nerd_ct_equal(const uint8_t* a, const uint8_t* b, size_t len);

#endif // NERD_CRYPTO_H
