#include "nerd_session.h"

#include <stdlib.h>
#include <string.h>

#include "nerd_buf.h"
#include "nerd_crypto.h"
#include "nerd_frame.h"
#include "nerd_opack.h"
#include "nerd_srp.h"
#include "nerd_tlv8.h"

#define NERD_MAX_FRAME 4096
#define NERD_NODES 160
#define NERD_UIDS 160

// Pair-Setup-Encrypt constants (for the optional M4 tag-5 payload).
static const uint8_t PS_ENCRYPT_SALT[] = "Pair-Setup-Encrypt-Salt";
static const uint8_t PS_ENCRYPT_INFO[] = "Pair-Setup-Encrypt-Info";
static const uint8_t PS_MSG04_NONCE[12] =
    {0, 0, 0, 0, 0x50, 0x53, 0x2d, 0x4d, 0x73, 0x67, 0x30, 0x34}; // "...PS-Msg04"
static const char CLIENT_ENCRYPT[] = "ClientEncrypt-main";
static const char SERVER_ENCRYPT[] = "ServerEncrypt-main";

typedef struct {
    const nerd_io_t* io;

    int32_t xid;
    uint8_t tx_key[NERD_STREAM_KEY_LEN];
    uint8_t rx_key[NERD_STREAM_KEY_LEN];
    uint8_t tx_nonce[NERD_AEAD_NONCE_LEN];
    uint8_t rx_nonce[NERD_AEAD_NONCE_LEN];
    int eacs_sent;

    // frame scratch
    uint8_t frame_hdr[FRAME_HEADER_LEN];
    uint8_t rx_payload[NERD_MAX_FRAME];
    size_t rx_len;
    uint8_t tx_buf[NERD_MAX_FRAME];

    // opack parse pool
    op_node_t nodes[NERD_NODES];
    int uids[NERD_UIDS];
    op_parser_t parser;
} sess_t;

static void slog(sess_t* s, const char* m) {
    if(s->io->log) s->io->log(s->io->ctx, m);
}

static int next_xid(sess_t* s) {
    int32_t n = (s->xid + 1) & 0x7FFFFFFF;
    s->xid = (n == 0) ? 1 : n;
    return s->xid;
}

// Read one frame into s->frame_hdr / s->rx_payload (s->rx_len). Returns 0 ok.
static int read_frame(sess_t* s, uint8_t* out_type) {
    if(s->io->read_exact(s->io->ctx, s->frame_hdr, FRAME_HEADER_LEN) != 0) return -1;
    *out_type = s->frame_hdr[0];
    size_t len = frame_payload_len(s->frame_hdr);
    if(len > NERD_MAX_FRAME) return -1;
    s->rx_len = len;
    if(len > 0) {
        if(s->io->read_exact(s->io->ctx, s->rx_payload, len) != 0) return -1;
    }
    return 0;
}

// --- Pair-Setup I/O ---

// Wrap a TLV blob as OPACK {"_pd": tlv} and send as a PS_NEXT frame.
static int send_pair_setup(sess_t* s, const uint8_t* tlv, size_t tlv_len) {
    uint8_t payload[1024];
    nbuf_t pb;
    nbuf_init(&pb, payload, sizeof(payload));
    opack_emit_map_header(&pb, 1);
    opack_emit_str(&pb, "_pd", 3);
    opack_emit_bytes(&pb, tlv, tlv_len);
    if(!nbuf_ok(&pb)) return -1;

    nbuf_t out;
    nbuf_init(&out, s->tx_buf, sizeof(s->tx_buf));
    uint8_t hdr[FRAME_HEADER_LEN];
    frame_build_header(hdr, FRAME_PS_NEXT, pb.len);
    nbuf_bytes(&out, hdr, FRAME_HEADER_LEN);
    nbuf_bytes(&out, pb.data, pb.len);
    if(!nbuf_ok(&out)) return -1;
    return s->io->write_all(s->io->ctx, out.data, out.len);
}

// Read frames (skipping NoOp/PS_Config), require PS_Next, parse the OPACK
// wrapper, extract "_pd" TLV into tlv_out, verify state tag == expected_state.
// Returns _pd length on success, <0 on error.
static int read_pair_setup_tlv(sess_t* s, int expected_state, uint8_t* tlv_out, size_t tlv_cap) {
    uint8_t type;
    for(;;) {
        if(read_frame(s, &type) != 0) return -1;
        if(type == FRAME_NOOP || type == FRAME_PS_CONFIG) continue;
        break;
    }
    if(type != FRAME_PS_NEXT) return -1;

    int root = opack_parse(
        s->rx_payload, s->rx_len, s->nodes, NERD_NODES, s->uids, NERD_UIDS, &s->parser);
    if(root < 0 || opack_type(&s->parser, root) != OP_MAP) return -1;
    if(opack_map_get_str(&s->parser, root, "_ec") >= 0 ||
       opack_map_get_str(&s->parser, root, "_em") >= 0)
        return -1; // peer error
    int pd = opack_map_get_str(&s->parser, root, "_pd");
    const uint8_t* pdp;
    size_t pdl;
    if(!opack_as_bytes(&s->parser, pd, &pdp, &pdl)) return -1;

    // Error tag present?
    if(tlv8_has(pdp, pdl, TLV_ERROR)) {
        uint8_t e[4];
        int en = tlv8_get(pdp, pdl, TLV_ERROR, e, sizeof(e));
        if(en >= 1 && e[0] != 0) return -1;
    }
    // State must match.
    uint8_t st[4];
    int sn = tlv8_get(pdp, pdl, TLV_STATE, st, sizeof(st));
    if(sn != 1 || st[0] != (uint8_t)expected_state) return -1;

    // Hand back the full TLV blob for the caller to pull fields from.
    if(pdl > tlv_cap) return -1;
    memcpy(tlv_out, pdp, pdl);
    return (int)pdl;
}

// --- Encrypted stream I/O ---

// Seal an already-encoded OPACK plaintext and send as an E_OPACK frame.
static int send_encrypted(sess_t* s, const uint8_t* plaintext, size_t pt_len) {
    uint8_t hdr[FRAME_HEADER_LEN];
    frame_build_header(hdr, FRAME_E_OPACK, pt_len + NERD_AEAD_TAG_LEN);

    nbuf_t out;
    nbuf_init(&out, s->tx_buf, sizeof(s->tx_buf));
    nbuf_bytes(&out, hdr, FRAME_HEADER_LEN);
    if(!nbuf_ok(&out)) return -1;
    if(out.len + pt_len + NERD_AEAD_TAG_LEN > out.cap) return -1;

    // Seal directly into the output buffer after the header. AAD is the header.
    if(nerd_chacha_seal(s->tx_key, s->tx_nonce, hdr, FRAME_HEADER_LEN, plaintext, pt_len,
                        out.data + out.len) != 0)
        return -1;
    out.len += pt_len + NERD_AEAD_TAG_LEN;
    nerd_nonce_increment(s->tx_nonce);
    return s->io->write_all(s->io->ctx, out.data, out.len);
}

// Read frames until an E_OPACK arrives, decrypt (AAD = frame header), parse the
// OPACK map. Returns the root map node index, or -1 on error. Decrypted bytes
// are written into dec_out (must hold NERD_MAX_FRAME).
static int read_encrypted_map(sess_t* s, uint8_t* dec_out) {
    uint8_t type;
    for(;;) {
        if(read_frame(s, &type) != 0) return -1;
        if(type == FRAME_E_OPACK) break;
    }
    if(s->rx_len < NERD_AEAD_TAG_LEN) return -1;
    size_t pt_len = s->rx_len - NERD_AEAD_TAG_LEN;
    if(nerd_chacha_open(s->rx_key, s->rx_nonce, s->frame_hdr, FRAME_HEADER_LEN, s->rx_payload,
                        s->rx_len, dec_out) != 0)
        return -1;
    nerd_nonce_increment(s->rx_nonce);

    int root = opack_parse(dec_out, pt_len, s->nodes, NERD_NODES, s->uids, NERD_UIDS, &s->parser);
    if(root < 0 || opack_type(&s->parser, root) != OP_MAP) return -1;
    return root;
}

static int config_is_valid(sess_t* s, int content) {
    op_parser_t* p = &s->parser;
    if(!opack_str_eq(p, opack_map_get_str(p, content, "NeRDIntent"), "NeRDIntentRecoveryMenu"))
        return 0;
    int bv;
    if(!opack_as_bool(p, opack_map_get_str(p, content, "NeRDSupportsMessaging"), &bv) || bv != 1)
        return 0;
    if(!opack_as_bool(p, opack_map_get_str(p, content, "NeRDSupportsOOBMessaging"), &bv) || bv != 1)
        return 0;
    int64_t iv;
    if(!opack_as_int(p, opack_map_get_str(p, content, "NeRDVersionKey"), &iv) || iv != 2) return 0;
    if(!opack_as_bool(p, opack_map_get_str(p, content, "NeRDSupportsEACS"), &bv) || bv != 0)
        return 0;
    return 1;
}

static void finish(nerd_result_t* out, nerd_result_code_t code, int eacs_sent, const char* msg) {
    out->code = code;
    out->eacs_sent = eacs_sent;
    strncpy(out->message, msg, sizeof(out->message) - 1);
    out->message[sizeof(out->message) - 1] = '\0';
}

void nerd_session_run(const nerd_io_t* io, nerd_result_t* out) {
    sess_t* s = (sess_t*)calloc(1, sizeof(sess_t));
    if(!s) {
        finish(out, NERD_RESULT_FAILURE, 0, "out of memory");
        return;
    }
    s->io = io;

    // Random non-zero xid.
    uint32_t seed = 0;
    nerd_random((uint8_t*)&seed, sizeof(seed));
    int32_t masked = (int32_t)(seed & 0x7FFFFFFF);
    s->xid = (masked == 0) ? 1 : masked;

    uint8_t* dec = (uint8_t*)malloc(NERD_MAX_FRAME);
    uint8_t* tlv = (uint8_t*)malloc(NERD_MAX_FRAME);
    srp_result_t* srp = (srp_result_t*)malloc(sizeof(srp_result_t));
    if(!dec || !tlv || !srp) {
        finish(out, NERD_RESULT_FAILURE, 0, "out of memory");
        goto cleanup;
    }

    // ---- M1 ----  method=0, state=1, flags=0x10
    {
        uint8_t m1[9] = {0, 1, 0, 6, 1, 1, 19, 1, 16};
        slog(s, "p1 >");
        if(send_pair_setup(s, m1, sizeof(m1)) != 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "send M1 failed");
            goto cleanup;
        }
    }

    // ---- M2 ----  expect salt (tag2) + server B (tag3)
    uint8_t salt[64];
    int salt_len;
    uint8_t serverB[SRP_MAX_PUBLIC];
    int B_len;
    {
        int tlen = read_pair_setup_tlv(s, 2, tlv, NERD_MAX_FRAME);
        if(tlen < 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "M2 error");
            goto cleanup;
        }
        salt_len = tlv8_get(tlv, tlen, TLV_SALT, salt, sizeof(salt));
        B_len = tlv8_get(tlv, tlen, TLV_PUBLIC_KEY, serverB, sizeof(serverB));
        if(salt_len <= 0 || B_len <= 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "M2 missing salt/B");
            goto cleanup;
        }
    }
    slog(s, "p2 < target shows 6-digit code");

    // ---- PIN + SRP ----
    char pin[16];
    if(io->get_pin(io->ctx, pin, sizeof(pin)) != 0) {
        finish(out, NERD_RESULT_FAILURE, 0, "cancelled");
        goto cleanup;
    }
    slog(s, "kx");
    if(srp_compute(salt, salt_len, serverB, B_len, pin, strlen(pin), srp) != 0) {
        finish(out, NERD_RESULT_FAILURE, 0, "SRP failed");
        goto cleanup;
    }

    // ---- M3 ----  state=3, tag3=A, tag4=M1
    {
        uint8_t m3[8 + SRP_MAX_PUBLIC + 8 + SRP_HASH_LEN + 8];
        nbuf_t b;
        nbuf_init(&b, m3, sizeof(m3));
        nbuf_u8(&b, 6);
        nbuf_u8(&b, 1);
        nbuf_u8(&b, 3); // state=3
        tlv8_write(&b, TLV_PUBLIC_KEY, srp->A, srp->A_len);
        tlv8_write(&b, TLV_PROOF, srp->M1, SRP_HASH_LEN);
        if(!nbuf_ok(&b)) {
            finish(out, NERD_RESULT_FAILURE, 0, "M3 build failed");
            goto cleanup;
        }
        slog(s, "p3 >");
        if(send_pair_setup(s, b.data, b.len) != 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "send M3 failed");
            goto cleanup;
        }
    }

    // ---- M4 ----  expect state=4, server proof tag4 == M2
    {
        int tlen = read_pair_setup_tlv(s, 4, tlv, NERD_MAX_FRAME);
        if(tlen < 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "M4 error");
            goto cleanup;
        }
        uint8_t proof[SRP_HASH_LEN];
        int pn = tlv8_get(tlv, tlen, TLV_PROOF, proof, sizeof(proof));
        if(pn != SRP_HASH_LEN || nerd_ct_equal(proof, srp->M2, SRP_HASH_LEN) != 1) {
            finish(out, NERD_RESULT_FAILURE, 0, "M4 verify failed");
            goto cleanup;
        }
        // Optional encrypted tag 5 — decrypt but don't require it.
        if(tlv8_has(tlv, tlen, TLV_ENCRYPTED)) {
            uint8_t extra[256];
            int xn = tlv8_get(tlv, tlen, TLV_ENCRYPTED, extra, sizeof(extra));
            if(xn >= NERD_AEAD_TAG_LEN) {
                uint8_t dkey[NERD_STREAM_KEY_LEN];
                if(nerd_hkdf_sha512(srp->S_hash, SRP_HASH_LEN, PS_ENCRYPT_SALT,
                                    sizeof(PS_ENCRYPT_SALT) - 1, PS_ENCRYPT_INFO,
                                    sizeof(PS_ENCRYPT_INFO) - 1, dkey) == 0) {
                    uint8_t tmp[256];
                    (void)nerd_chacha_open(dkey, PS_MSG04_NONCE, NULL, 0, extra, xn, tmp);
                }
            }
        }
    }
    slog(s, "p4 verified");

    // ---- Derive stream keys ----
    if(nerd_hkdf_sha512(srp->S_hash, SRP_HASH_LEN, NULL, 0, (const uint8_t*)CLIENT_ENCRYPT,
                        sizeof(CLIENT_ENCRYPT) - 1, s->tx_key) != 0 ||
       nerd_hkdf_sha512(srp->S_hash, SRP_HASH_LEN, NULL, 0, (const uint8_t*)SERVER_ENCRYPT,
                        sizeof(SERVER_ENCRYPT) - 1, s->rx_key) != 0) {
        finish(out, NERD_RESULT_FAILURE, 0, "key derivation failed");
        goto cleanup;
    }
    memset(s->tx_nonce, 0, sizeof(s->tx_nonce));
    memset(s->rx_nonce, 0, sizeof(s->rx_nonce));
    slog(s, "stream up");

    // ---- BasicConfig (_bsCf) ----
    int x1 = next_xid(s);
    {
        uint8_t pt[128];
        nbuf_t b;
        nbuf_init(&b, pt, sizeof(pt));
        opack_emit_map_header(&b, 4);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 2);
        opack_emit_int(&b, 2);
        opack_emit_map_header(&b, 3); // caps
        opack_emit_str(&b, "NeRDVersionKey", 14);
        opack_emit_int(&b, 2);
        opack_emit_str(&b, "NeRDSupportsMessaging", 21);
        opack_emit_bool(&b, 1);
        opack_emit_str(&b, "NeRDSupportsOOBMessaging", 24);
        opack_emit_bool(&b, 1);
        opack_emit_int(&b, 3);
        opack_emit_str(&b, "_bsCf", 5);
        opack_emit_int(&b, 4);
        opack_emit_int(&b, x1);
        if(!nbuf_ok(&b)) {
            finish(out, NERD_RESULT_FAILURE, 0, "cfg build failed");
            goto cleanup;
        }
        slog(s, "cfg >");
        if(send_encrypted(s, b.data, b.len) != 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "send cfg failed");
            goto cleanup;
        }
    }

    // Read config matching xid==x1 and type==3.
    for(;;) {
        int root = read_encrypted_map(s, dec);
        if(root < 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "cfg read failed");
            goto cleanup;
        }
        int64_t mt;
        if(!opack_as_int(&s->parser, opack_map_get_int(&s->parser, root, 1), &mt) || mt != 3)
            continue;
        int64_t rxid;
        if(!opack_as_int(&s->parser, opack_map_get_int(&s->parser, root, 4), &rxid) ||
           rxid != x1)
            continue;
        if(opack_map_get_str(&s->parser, root, "_ec") >= 0 ||
           opack_map_get_str(&s->parser, root, "_em") >= 0) {
            finish(out, NERD_RESULT_FAILURE, 0, "cfg error");
            goto cleanup;
        }
        int content = opack_map_get_int(&s->parser, root, 2);
        slog(s, "cfg <");
        if(!config_is_valid(s, content)) {
            finish(out, NERD_RESULT_FAILURE, 0, "target not eligible");
            goto cleanup;
        }
        break;
    }

    // ---- NeRDCommandEACS ---- (point of no return)
    s->eacs_sent = 1;
    int x2 = next_xid(s);
    {
        uint8_t pt[96];
        nbuf_t b;
        nbuf_init(&b, pt, sizeof(pt));
        opack_emit_map_header(&b, 4);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 1);
        opack_emit_int(&b, 2);
        opack_emit_map_header(&b, 1); // cmd
        opack_emit_str(&b, "NeRDCommand", 11);
        opack_emit_str(&b, "NeRDCommandEACS", 15);
        opack_emit_int(&b, 3);
        opack_emit_str(&b, "osrEventID", 10);
        opack_emit_int(&b, 4);
        opack_emit_int(&b, x2);
        if(!nbuf_ok(&b)) {
            finish(out, NERD_RESULT_FAILURE, 1, "cmd build failed");
            goto cleanup;
        }
        slog(s, "cmd >");
        if(send_encrypted(s, b.data, b.len) != 0) {
            finish(out, NERD_RESULT_FAILURE, 1,
                   "send cmd failed (outcome uncertain; do not retry)");
            goto cleanup;
        }
    }
    slog(s, "awaiting ack");

    // Loop until an osrEventID event carries a terminal NeRDState.
    for(;;) {
        int root = read_encrypted_map(s, dec);
        if(root < 0) {
            finish(out, NERD_RESULT_FAILURE, 1,
                   "session failed (command already sent - outcome uncertain; do not retry)");
            goto cleanup;
        }
        int64_t mt;
        if(!opack_as_int(&s->parser, opack_map_get_int(&s->parser, root, 1), &mt) || mt != 1)
            continue;
        if(!opack_str_eq(&s->parser, opack_map_get_int(&s->parser, root, 3), "osrEventID"))
            continue;
        int content = opack_map_get_int(&s->parser, root, 2);
        if(content < 0 || opack_type(&s->parser, content) != OP_MAP) continue;
        int state = opack_map_get_str(&s->parser, content, "NeRDState");
        if(state < 0) continue;
        if(opack_str_eq(&s->parser, state, "NeRDStateEACSSuccess")) {
            slog(s, "device ack: ok");
            finish(out, NERD_RESULT_SUCCESS, 1,
                   "device marked for erase. watch for reboot & wipe.");
            goto cleanup;
        } else if(opack_str_eq(&s->parser, state, "NeRDStateEACSFailed")) {
            finish(out, NERD_RESULT_FAILURE, 1, "device rejected command");
            goto cleanup;
        } else {
            finish(out, NERD_RESULT_FAILURE, 1, "device returned unexpected state");
            goto cleanup;
        }
    }

cleanup:
    if(dec) free(dec);
    if(tlv) free(tlv);
    if(srp) free(srp);
    free(s);
}
