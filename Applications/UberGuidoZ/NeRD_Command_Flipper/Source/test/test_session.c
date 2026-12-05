// test_session.c — drives nerd_session.c end-to-end against an in-process mock
// "recovery device" that implements the server side (SRP M1..M4, then the
// encrypted BasicConfig and the osrEventID EACS event). Exercises framing, TLV
// extraction, the M4 verify path, HKDF key derivation, ChaCha stream I/O and
// the terminal EACS success branch — all the plumbing the vector test doesn't.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/bignum.h>

#include "nerd_buf.h"
#include "nerd_crypto.h"
#include "nerd_frame.h"
#include "nerd_opack.h"
#include "nerd_tlv8.h"
#include "nerd_session.h"

static int failures = 0;

// ---- simple byte FIFO -------------------------------------------------------
typedef struct {
    uint8_t d[32768];
    size_t r, w;
} fifo_t;
static void fifo_write(fifo_t* f, const uint8_t* p, size_t n) {
    memcpy(f->d + f->w, p, n);
    f->w += n;
}
static size_t fifo_avail(fifo_t* f) {
    return f->w - f->r;
}
static int fifo_read(fifo_t* f, uint8_t* out, size_t n) {
    if(fifo_avail(f) < n) return -1;
    memcpy(out, f->d + f->r, n);
    f->r += n;
    return 0;
}

// ---- mock server state ------------------------------------------------------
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
static const uint8_t G_BYTE[1] = {5};
static const char PIN[] = "123456";

typedef enum { PH_WAIT_M1, PH_WAIT_M3, PH_WAIT_CFG, PH_WAIT_CMD, PH_DONE } phase_t;

typedef struct {
    fifo_t c2s; // client -> server
    fifo_t s2c; // server -> client
    phase_t phase;
    uint8_t salt[16];
    mbedtls_mpi N, g, b, B, v;
    uint8_t S_hash[64];
    uint8_t tx_key[32], rx_key[32];
    uint8_t tx_nonce[12], rx_nonce[12]; // server perspective
    int keys_ready;
} server_t;

static void pad384(const uint8_t* in, size_t len, uint8_t out[384]) {
    memset(out, 0, 384);
    memcpy(out + (384 - len), in, len);
}
static void mpi_min(const mbedtls_mpi* X, uint8_t* out, size_t* len) {
    size_t n = mbedtls_mpi_size(X);
    mbedtls_mpi_write_binary(X, out, n);
    *len = n;
}

// Build server M2 (salt + B) given v already computed.
static void server_send_m2(server_t* s) {
    // k = SHA512(N || pad(g)) mod N
    uint8_t N_bytes[384], padG[384], hash[64];
    mbedtls_mpi_write_binary(&s->N, N_bytes, 384);
    pad384(G_BYTE, 1, padG);
    nerd_chunk_t kc[2] = {{N_bytes, 384}, {padG, 384}};
    nerd_sha512(kc, 2, hash);
    mbedtls_mpi k;
    mbedtls_mpi_init(&k);
    mbedtls_mpi_read_binary(&k, hash, 64);
    mbedtls_mpi_mod_mpi(&k, &k, &s->N);

    // b random, B = (k*v + g^b) mod N
    uint8_t rnd[32];
    nerd_random(rnd, 32);
    mbedtls_mpi_read_binary(&s->b, rnd, 32);
    mbedtls_mpi gb, kv, Bv;
    mbedtls_mpi_init(&gb);
    mbedtls_mpi_init(&kv);
    mbedtls_mpi_init(&Bv);
    mbedtls_mpi_exp_mod(&gb, &s->g, &s->b, &s->N, NULL);
    mbedtls_mpi_mul_mpi(&kv, &k, &s->v);
    mbedtls_mpi_mod_mpi(&kv, &kv, &s->N);
    mbedtls_mpi_add_mpi(&Bv, &kv, &gb);
    mbedtls_mpi_mod_mpi(&s->B, &Bv, &s->N);

    uint8_t Bbytes[384];
    size_t Blen;
    mpi_min(&s->B, Bbytes, &Blen);

    uint8_t tlv[512];
    nbuf_t t;
    nbuf_init(&t, tlv, sizeof(tlv));
    nbuf_u8(&t, 6);
    nbuf_u8(&t, 1);
    nbuf_u8(&t, 2); // state=2
    tlv8_write(&t, 2, s->salt, sizeof(s->salt));
    tlv8_write(&t, 3, Bbytes, Blen);

    uint8_t pd[600];
    nbuf_t p;
    nbuf_init(&p, pd, sizeof(pd));
    opack_emit_map_header(&p, 1);
    opack_emit_str(&p, "_pd", 3);
    opack_emit_bytes(&p, t.data, t.len);

    uint8_t hdr[4];
    frame_build_header(hdr, FRAME_PS_NEXT, p.len);
    fifo_write(&s->s2c, hdr, 4);
    fifo_write(&s->s2c, p.data, p.len);

    mbedtls_mpi_free(&k);
    mbedtls_mpi_free(&gb);
    mbedtls_mpi_free(&kv);
    mbedtls_mpi_free(&Bv);
}

// Given client's A + M1, compute S_hash, verify M1, send M4, derive keys.
static int server_handle_m3(server_t* s, const uint8_t* A, size_t Alen, const uint8_t* M1c) {
    uint8_t N_bytes[384];
    mbedtls_mpi_write_binary(&s->N, N_bytes, 384);

    mbedtls_mpi A_mpi;
    mbedtls_mpi_init(&A_mpi);
    mbedtls_mpi_read_binary(&A_mpi, A, Alen);

    // u = SHA512(pad(A) || pad(B))
    uint8_t padA[384], padB[384], Bbytes[384], hash[64];
    size_t Blen;
    mpi_min(&s->B, Bbytes, &Blen);
    pad384(A, Alen, padA);
    pad384(Bbytes, Blen, padB);
    nerd_chunk_t uc[2] = {{padA, 384}, {padB, 384}};
    nerd_sha512(uc, 2, hash);
    mbedtls_mpi u;
    mbedtls_mpi_init(&u);
    mbedtls_mpi_read_binary(&u, hash, 64);

    // S = (A * v^u)^b mod N
    mbedtls_mpi vu, Av, S;
    mbedtls_mpi_init(&vu);
    mbedtls_mpi_init(&Av);
    mbedtls_mpi_init(&S);
    mbedtls_mpi_exp_mod(&vu, &s->v, &u, &s->N, NULL);
    mbedtls_mpi_mul_mpi(&Av, &A_mpi, &vu);
    mbedtls_mpi_mod_mpi(&Av, &Av, &s->N);
    mbedtls_mpi_exp_mod(&S, &Av, &s->b, &s->N, NULL);
    uint8_t Sbytes[384];
    size_t Slen;
    mpi_min(&S, Sbytes, &Slen);
    nerd_sha512_one(Sbytes, Slen, s->S_hash);

    // Expected M1 = SHA512(xor || SHA512(id) || salt || A || B || S_hash)
    uint8_t N_hash[64], g_hash[64], xorv[64], id_hash[64], M1_exp[64];
    nerd_sha512_one(N_bytes, 384, N_hash);
    nerd_sha512_one(G_BYTE, 1, g_hash);
    for(int i = 0; i < 64; i++) xorv[i] = N_hash[i] ^ g_hash[i];
    nerd_sha512_one((const uint8_t*)"Pair-Setup", 10, id_hash);
    nerd_chunk_t m1c[6] = {{xorv, 64},        {id_hash, 64}, {s->salt, 16},
                           {A, Alen},         {Bbytes, Blen}, {s->S_hash, 64}};
    nerd_sha512(m1c, 6, M1_exp);
    int m1_ok = (memcmp(M1_exp, M1c, 64) == 0);

    // M2 = SHA512(A || M1 || S_hash)
    uint8_t M2[64];
    nerd_chunk_t m2c[3] = {{A, Alen}, {M1_exp, 64}, {s->S_hash, 64}};
    nerd_sha512(m2c, 3, M2);

    // Send M4 {state=4, proof=M2}
    uint8_t tlv[128];
    nbuf_t t;
    nbuf_init(&t, tlv, sizeof(tlv));
    nbuf_u8(&t, 6);
    nbuf_u8(&t, 1);
    nbuf_u8(&t, 4);
    tlv8_write(&t, 4, M2, 64);
    uint8_t pd[200];
    nbuf_t p;
    nbuf_init(&p, pd, sizeof(pd));
    opack_emit_map_header(&p, 1);
    opack_emit_str(&p, "_pd", 3);
    opack_emit_bytes(&p, t.data, t.len);
    uint8_t hdr[4];
    frame_build_header(hdr, FRAME_PS_NEXT, p.len);
    fifo_write(&s->s2c, hdr, 4);
    fifo_write(&s->s2c, p.data, p.len);

    // Derive keys (server perspective: tx=ServerEncrypt, rx=ClientEncrypt).
    nerd_hkdf_sha512(s->S_hash, 64, NULL, 0, (const uint8_t*)"ServerEncrypt-main", 18, s->tx_key);
    nerd_hkdf_sha512(s->S_hash, 64, NULL, 0, (const uint8_t*)"ClientEncrypt-main", 18, s->rx_key);
    memset(s->tx_nonce, 0, 12);
    memset(s->rx_nonce, 0, 12);
    s->keys_ready = 1;

    mbedtls_mpi_free(&A_mpi);
    mbedtls_mpi_free(&u);
    mbedtls_mpi_free(&vu);
    mbedtls_mpi_free(&Av);
    mbedtls_mpi_free(&S);
    return m1_ok;
}

// Decrypt a client E_OPACK frame (hdr+body already read) into pt.
static int server_decrypt(server_t* s, const uint8_t hdr[4], const uint8_t* body, size_t blen,
                          uint8_t* pt, size_t* ptlen) {
    if(blen < 16) return -1;
    if(nerd_chacha_open(s->rx_key, s->rx_nonce, hdr, 4, body, blen, pt) != 0) return -1;
    nerd_nonce_increment(s->rx_nonce);
    *ptlen = blen - 16;
    return 0;
}
static void server_encrypt_send(server_t* s, const uint8_t* pt, size_t ptlen) {
    uint8_t hdr[4];
    frame_build_header(hdr, FRAME_E_OPACK, ptlen + 16);
    uint8_t ct[2048];
    nerd_chacha_seal(s->tx_key, s->tx_nonce, hdr, 4, pt, ptlen, ct);
    nerd_nonce_increment(s->tx_nonce);
    fifo_write(&s->s2c, hdr, 4);
    fifo_write(&s->s2c, ct, ptlen + 16);
}

// Process whatever complete client frame is waiting in c2s, advancing state.
static int server_step(server_t* s) {
    if(fifo_avail(&s->c2s) < 4) return 0; // nothing to do
    uint8_t hdr[4];
    // peek header without consuming until we know full frame present
    memcpy(hdr, s->c2s.d + s->c2s.r, 4);
    size_t len = frame_payload_len(hdr);
    if(fifo_avail(&s->c2s) < 4 + len) return 0;
    fifo_read(&s->c2s, hdr, 4);
    uint8_t body[2048];
    if(len) fifo_read(&s->c2s, body, len);

    if(s->phase == PH_WAIT_M1) {
        server_send_m2(s);
        s->phase = PH_WAIT_M3;
        return 1;
    }
    if(s->phase == PH_WAIT_M3) {
        // parse OPACK {"_pd":tlv}; extract A (tag3), M1 (tag4)
        op_node_t nodes[64];
        int uids[64];
        op_parser_t p;
        int root = opack_parse(body, len, nodes, 64, uids, 64, &p);
        int pd = opack_map_get_str(&p, root, "_pd");
        const uint8_t* pdp;
        size_t pdl;
        opack_as_bytes(&p, pd, &pdp, &pdl);
        uint8_t A[384], M1[64];
        int Alen = tlv8_get(pdp, pdl, 3, A, sizeof(A));
        int M1len = tlv8_get(pdp, pdl, 4, M1, sizeof(M1));
        if(Alen <= 0 || M1len != 64) {
            failures++;
            printf("FAIL: server could not parse M3 (Alen=%d M1len=%d)\n", Alen, M1len);
            return 1;
        }
        if(!server_handle_m3(s, A, Alen, M1)) {
            failures++;
            printf("FAIL: server rejected client M1 (SRP mismatch)\n");
        }
        s->phase = PH_WAIT_CFG;
        return 1;
    }
    if(s->phase == PH_WAIT_CFG) {
        uint8_t pt[2048];
        size_t ptlen;
        if(server_decrypt(s, hdr, body, len, pt, &ptlen) != 0) {
            failures++;
            printf("FAIL: server could not decrypt _bsCf\n");
            return 1;
        }
        op_node_t nodes[128];
        int uids[128];
        op_parser_t p;
        int root = opack_parse(pt, ptlen, nodes, 128, uids, 128, &p);
        int64_t x1 = 0;
        opack_as_int(&p, opack_map_get_int(&p, root, 4), &x1);
        // reply: {1:3, 2:config, 4:x1}
        uint8_t out[256];
        nbuf_t b;
        nbuf_init(&b, out, sizeof(out));
        opack_emit_map_header(&b, 3);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 3);
        opack_emit_int(&b, 2);
        opack_emit_map_header(&b, 5);
        opack_emit_str(&b, "NeRDIntent", 10);
        opack_emit_str(&b, "NeRDIntentRecoveryMenu", 22);
        opack_emit_str(&b, "NeRDSupportsMessaging", 21);
        opack_emit_bool(&b, 1);
        opack_emit_str(&b, "NeRDSupportsOOBMessaging", 24);
        opack_emit_bool(&b, 1);
        opack_emit_str(&b, "NeRDVersionKey", 14);
        opack_emit_int(&b, 2);
        opack_emit_str(&b, "NeRDSupportsEACS", 16);
        opack_emit_bool(&b, 0);
        opack_emit_int(&b, 4);
        opack_emit_int(&b, x1);
        server_encrypt_send(s, b.data, b.len);
        s->phase = PH_WAIT_CMD;
        return 1;
    }
    if(s->phase == PH_WAIT_CMD) {
        uint8_t pt[2048];
        size_t ptlen;
        if(server_decrypt(s, hdr, body, len, pt, &ptlen) != 0) {
            failures++;
            printf("FAIL: server could not decrypt EACS command\n");
            return 1;
        }
        op_node_t nodes[128];
        int uids[128];
        op_parser_t p;
        int root = opack_parse(pt, ptlen, nodes, 128, uids, 128, &p);
        int64_t x2 = 0;
        opack_as_int(&p, opack_map_get_int(&p, root, 4), &x2);
        // reply event: {1:1, 2:{NeRDState:"NeRDStateEACSSuccess"}, 3:"osrEventID", 4:x2}
        uint8_t out[256];
        nbuf_t b;
        nbuf_init(&b, out, sizeof(out));
        opack_emit_map_header(&b, 4);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 2);
        opack_emit_map_header(&b, 1);
        opack_emit_str(&b, "NeRDState", 9);
        opack_emit_str(&b, "NeRDStateEACSSuccess", 20);
        opack_emit_int(&b, 3);
        opack_emit_str(&b, "osrEventID", 10);
        opack_emit_int(&b, 4);
        opack_emit_int(&b, x2);
        server_encrypt_send(s, b.data, b.len);
        s->phase = PH_DONE;
        return 1;
    }
    return 0;
}

// ---- IO callbacks binding the session to the mock server --------------------
static int io_read(void* ctx, uint8_t* buf, size_t n) {
    server_t* s = (server_t*)ctx;
    int guard = 0;
    while(fifo_avail(&s->s2c) < n) {
        if(!server_step(s)) {
            if(++guard > 4) return -1; // no progress
        } else {
            guard = 0;
        }
        if(s->phase == PH_DONE && fifo_avail(&s->s2c) < n) {
            // allow draining remaining bytes
            if(fifo_avail(&s->s2c) < n) {
                if(!server_step(s)) return (fifo_avail(&s->s2c) >= n) ? 0 : -1;
            }
        }
    }
    return fifo_read(&s->s2c, buf, n);
}
static int io_write(void* ctx, const uint8_t* buf, size_t n) {
    server_t* s = (server_t*)ctx;
    fifo_write(&s->c2s, buf, n);
    return 0;
}
static int io_pin(void* ctx, char* pin, size_t cap) {
    (void)ctx;
    strncpy(pin, PIN, cap - 1);
    pin[cap - 1] = '\0';
    return 0;
}
static void io_log(void* ctx, const char* msg) {
    (void)ctx;
    printf("    [session] %s\n", msg);
}

int main(void) {
    server_t* s = calloc(1, sizeof(server_t));
    s->phase = PH_WAIT_M1;
    for(int i = 0; i < 16; i++) s->salt[i] = (uint8_t)(0x30 + i);

    mbedtls_mpi_init(&s->N);
    mbedtls_mpi_init(&s->g);
    mbedtls_mpi_init(&s->b);
    mbedtls_mpi_init(&s->B);
    mbedtls_mpi_init(&s->v);
    mbedtls_mpi_read_string(&s->N, 16, N_HEX);
    mbedtls_mpi_lset(&s->g, 5);

    // v = g^x mod N, x = SHA512(salt || SHA512("Pair-Setup"||":"||pin))
    uint8_t inner[64], xh[64];
    uint8_t colon = 0x3a;
    nerd_chunk_t ic[3] = {{(const uint8_t*)"Pair-Setup", 10}, {&colon, 1}, {(const uint8_t*)PIN, 6}};
    nerd_sha512(ic, 3, inner);
    nerd_chunk_t xc[2] = {{s->salt, 16}, {inner, 64}};
    nerd_sha512(xc, 2, xh);
    mbedtls_mpi x;
    mbedtls_mpi_init(&x);
    mbedtls_mpi_read_binary(&x, xh, 64);
    mbedtls_mpi_exp_mod(&s->v, &s->g, &x, &s->N, NULL);
    mbedtls_mpi_free(&x);

    nerd_io_t io = {io_read, io_write, io_pin, io_log, s};
    nerd_result_t res;
    printf("session loopback test (full M1..M4 + _bsCf + EACS)\n\n");
    nerd_session_run(&io, &res);

    printf("\nresult: %s (eacs_sent=%d): %s\n",
           res.code == NERD_RESULT_SUCCESS ? "SUCCESS" : "FAILURE", res.eacs_sent, res.message);

    if(res.code != NERD_RESULT_SUCCESS) {
        printf("FAIL: expected terminal EACS success\n");
        failures++;
    }
    if(failures == 0)
        printf("\nsession loopback passed.\n");
    else
        printf("\n%d failure(s).\n", failures);

    mbedtls_mpi_free(&s->N);
    mbedtls_mpi_free(&s->g);
    mbedtls_mpi_free(&s->b);
    mbedtls_mpi_free(&s->B);
    mbedtls_mpi_free(&s->v);
    free(s);
    return failures ? 1 : 0;
}
