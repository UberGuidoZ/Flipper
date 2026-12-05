// test_vectors.c — replicates NeRDCommandEACS `--selftest` against the C core.
// SRP A/M1/M2/S_hash must match the original repo's vectors byte-for-byte.

#include <stdio.h>
#include <string.h>

#include <mbedtls/version.h>
#include <mbedtls/sha256.h>

#include "nerd_buf.h"
#include "nerd_crypto.h"
#include "nerd_hex.h"
#include "nerd_opack.h"
#include "nerd_srp.h"
#include "nerd_tlv8.h"
#include "nerd_bridge_proto.h"

static int failures = 0;

static void okmsg(const char* s) {
    printf("ok  %s\n", s);
}
static void failmsg(const char* s) {
    printf("FAIL: %s\n", s);
    failures++;
}

static void sha256(const uint8_t* in, size_t len, uint8_t out[32]) {
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    mbedtls_sha256(in, len, out, 0);
#else
    mbedtls_sha256_ret(in, len, out, 0);
#endif
}

static void test_opack(void) {
    uint8_t storage[256];
    nbuf_t b;
    nbuf_init(&b, storage, sizeof(storage));
    // {"NeRDVersionKey":2, "NeRDSupportsMessaging":true,
    //  "NeRDSupportsOOBMessaging":true, -1:99, "payload":[1,2,3,4,5]}
    opack_emit_map_header(&b, 5);
    opack_emit_str(&b, "NeRDVersionKey", 14);
    opack_emit_int(&b, 2);
    opack_emit_str(&b, "NeRDSupportsMessaging", 21);
    opack_emit_bool(&b, 1);
    opack_emit_str(&b, "NeRDSupportsOOBMessaging", 24);
    opack_emit_bool(&b, 1);
    opack_emit_int(&b, -1);
    opack_emit_int(&b, 99);
    opack_emit_str(&b, "payload", 7);
    {
        uint8_t pl[5] = {1, 2, 3, 4, 5};
        opack_emit_bytes(&b, pl, 5);
    }
    if(!nbuf_ok(&b)) {
        failmsg("opack encode overflow");
        return;
    }

    op_node_t nodes[64];
    int uids[64];
    op_parser_t p;
    int root = opack_parse(b.data, b.len, nodes, 64, uids, 64, &p);
    if(root < 0 || opack_type(&p, root) != OP_MAP) {
        failmsg("opack parse");
        return;
    }
    int64_t iv;
    int bv;
    const uint8_t* sp;
    size_t sl;
    if(!opack_as_int(&p, opack_map_get_str(&p, root, "NeRDVersionKey"), &iv) || iv != 2) {
        failmsg("opack NeRDVersionKey");
        return;
    }
    if(!opack_as_bool(&p, opack_map_get_str(&p, root, "NeRDSupportsMessaging"), &bv) || bv != 1) {
        failmsg("opack bool");
        return;
    }
    if(!opack_as_int(&p, opack_map_get_int(&p, root, -1), &iv) || iv != 99) {
        failmsg("opack negative int");
        return;
    }
    if(!opack_as_bytes(&p, opack_map_get_str(&p, root, "payload"), &sp, &sl) || sl != 5 ||
       sp[0] != 1 || sp[4] != 5) {
        failmsg("opack bytes");
        return;
    }
    okmsg("opack round-trip");
}

static void test_tlv8(void) {
    // Round-trip a value > 255 bytes (forces fragmentation).
    uint8_t big[400];
    for(int i = 0; i < 400; i++) big[i] = (uint8_t)(i & 0xff);
    uint8_t storage[512];
    nbuf_t b;
    nbuf_init(&b, storage, sizeof(storage));
    tlv8_write(&b, 6, (const uint8_t[]){3}, 1); // state=3
    tlv8_write(&b, 3, big, 400);                // public key, fragmented
    if(!nbuf_ok(&b)) {
        failmsg("tlv8 encode overflow");
        return;
    }
    uint8_t out[512];
    int n = tlv8_get(b.data, b.len, 3, out, sizeof(out));
    if(n != 400 || memcmp(out, big, 400) != 0) {
        failmsg("tlv8 fragment rejoin");
        return;
    }
    uint8_t st[4];
    int sn = tlv8_get(b.data, b.len, 6, st, sizeof(st));
    if(sn != 1 || st[0] != 3) {
        failmsg("tlv8 state");
        return;
    }
    okmsg("tlv8 fragment round-trip");
}

static void test_srp(void) {
    uint8_t salt[16];
    nerd_hex_decode("0102030405060708090a0b0c0d0e0f10", salt, sizeof(salt));
    uint8_t B[384];
    memset(B, 0x11, sizeof(B));
    uint8_t aRand[32];
    memset(aRand, 0xaa, sizeof(aRand));

    srp_result_t r;
    if(srp_compute_ex(salt, sizeof(salt), B, sizeof(B), "123456", 6, aRand, &r) != 0) {
        failmsg("srp compute returned error");
        return;
    }

    uint8_t ahash[32];
    sha256(r.A, r.A_len, ahash);
    char hex[129];
    nerd_hex_encode(ahash, 32, hex);
    if(strcmp(hex, "af0d7c2966d030f6d78c40304423365540d8b28193c761b87b0e0655d59fa5fe") != 0) {
        char m[200];
        snprintf(m, sizeof(m), "SRP A hash: %s", hex);
        failmsg(m);
        return;
    }

    const char* expM1 =
        "20462632c9264f5b6373312d1f46051f64d49ab6a3e0e2a4361c70f47c5dd2bd"
        "d828a4c0b0aa57e3cd8699193c6cd5b49479f7a811a7e517fd0b61c6addfef1b";
    const char* expM2 =
        "bc5d4ddf16ce029ee44d8677f0c28118ee6046206a12080417db8e04f9aa5bfa"
        "72141e30dd05d4c5f95802aa4ecac6a52b267452d82df13dbefe4d7530cc4814";
    const char* expSh =
        "d51d49a75a1aa2002325aa0bcce9abddeecf5cebbfd67be7d05f5409c9fd9ad3"
        "17c4c06a11de8c714602e8f31e05ac6650ee1e188e84b773130e498d7d0239f4";

    char m1[129], m2[129], sh[129];
    nerd_hex_encode(r.M1, 64, m1);
    nerd_hex_encode(r.M2, 64, m2);
    nerd_hex_encode(r.S_hash, 64, sh);
    if(strcmp(m1, expM1) != 0) {
        char m[200];
        snprintf(m, sizeof(m), "SRP M1: %s", m1);
        failmsg(m);
        return;
    }
    if(strcmp(m2, expM2) != 0) {
        failmsg("SRP M2 mismatch");
        return;
    }
    if(strcmp(sh, expSh) != 0) {
        failmsg("SRP S_hash mismatch");
        return;
    }
    okmsg("SRP 3072-bit vector");
}

static void test_chacha(void) {
    uint8_t key[32];
    memset(key, 0x42, sizeof(key));
    uint8_t nonce[12];
    memset(nonce, 0x55, sizeof(nonce));
    uint8_t aad[4] = {1, 2, 3, 4};
    const char* ptext = "hello world payload";
    size_t ptlen = strlen(ptext);

    uint8_t ct[64];
    if(nerd_chacha_seal(key, nonce, aad, sizeof(aad), (const uint8_t*)ptext, ptlen, ct) != 0) {
        failmsg("chacha seal");
        return;
    }
    uint8_t rt[64];
    if(nerd_chacha_open(key, nonce, aad, sizeof(aad), ct, ptlen + 16, rt) != 0) {
        failmsg("chacha open");
        return;
    }
    if(memcmp(rt, ptext, ptlen) != 0) {
        failmsg("chacha round-trip mismatch");
        return;
    }
    // Tamper detection.
    ct[0] ^= 0x01;
    if(nerd_chacha_open(key, nonce, aad, sizeof(aad), ct, ptlen + 16, rt) == 0) {
        failmsg("chacha accepted tampered ciphertext");
        return;
    }
    okmsg("chacha20-poly1305 seal/open + tamper");
}

static void test_hkdf(void) {
    const char* ikm = "hello world payload";
    uint8_t out[32];
    if(nerd_hkdf_sha512((const uint8_t*)ikm, strlen(ikm), NULL, 0, (const uint8_t*)"test", 4, out) !=
       0) {
        failmsg("hkdf");
        return;
    }
    char hex[65];
    nerd_hex_encode(out, 32, hex);
    printf("ok  hkdf-sha512 (len 32)  %s\n", hex);
}

static void test_nonce(void) {
    uint8_t n[12] = {0xff, 0xff, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    nerd_nonce_increment(n);
    if(n[0] != 0x00 || n[1] != 0x00 || n[2] != 0x01) {
        failmsg("nonce increment carry");
        return;
    }
    okmsg("nonce increment (little-endian carry)");
}

static void test_bridge(void) {
    // Build a packet with a representative L2CAP payload, parse it back.
    uint8_t payload[300];
    for(int i = 0; i < 300; i++) payload[i] = (uint8_t)(i * 7 + 1);
    uint8_t pkt[NBP_HEADER_LEN + 300 + 1];
    size_t n = nbp_build(NBP_CMD_L2CAP_TX, payload, sizeof(payload), pkt, sizeof(pkt));
    if(n == 0) {
        failmsg("bridge build");
        return;
    }
    nbp_parser_t p;
    nbp_parser_init(&p);
    int done = 0;
    // Prepend junk + a false magic to exercise resync.
    uint8_t junk[3] = {0x00, 0xA5, 0x11};
    for(size_t i = 0; i < sizeof(junk); i++) nbp_parser_push(&p, junk[i]);
    for(size_t i = 0; i < n; i++) done |= nbp_parser_push(&p, pkt[i]);
    if(!done || p.pkt.type != NBP_CMD_L2CAP_TX || p.pkt.len != 300 ||
       memcmp(p.pkt.payload, payload, 300) != 0) {
        failmsg("bridge parse round-trip");
        return;
    }
    // Corrupt one byte -> CRC must reject.
    pkt[NBP_HEADER_LEN + 10] ^= 0xff;
    nbp_parser_init(&p);
    done = 0;
    for(size_t i = 0; i < n; i++) done |= nbp_parser_push(&p, pkt[i]);
    if(done) {
        failmsg("bridge accepted corrupted packet");
        return;
    }
    okmsg("bridge framing round-trip + CRC reject");
}

int main(void) {
    printf("nerd-core self-test (mbedTLS %s)\n\n", MBEDTLS_VERSION_STRING);
    test_opack();
    test_tlv8();
    test_srp();
    test_chacha();
    test_hkdf();
    test_nonce();
    test_bridge();
    printf("\n");
    if(failures == 0) {
        printf("all tests passed.\n");
        return 0;
    }
    printf("%d test(s) FAILED.\n", failures);
    return 1;
}
