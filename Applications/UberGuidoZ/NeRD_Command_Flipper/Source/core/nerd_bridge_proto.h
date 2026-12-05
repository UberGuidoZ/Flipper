// nerd_bridge_proto.h - wire protocol between the Flipper app and the external
// BLE bridge module (ESP32 etc.) over a single UART.
//
// Shared by BOTH sides. The Flipper runs the brains (nerd-core); the bridge is
// a transparent BLE-L2CAP <-> UART relay: it scans for recovery devices,
// connects, opens L2CAP PSM 0x82, and shuttles raw channel bytes. All NeRD /
// SRP / OPACK / crypto lives on the Flipper - the bridge never parses it.
//
// Packet framing (length-prefixed, resync on magic, CRC8 for integrity):
//
//   0xA5 0x5A        magic
//   type             1 byte  (see enum below)
//   len              2 bytes little-endian: payload length (0..NBP_MAX_PAYLOAD)
//   payload          len bytes
//   crc8             1 byte, poly 0x07 over [type][len_lo][len_hi][payload]
//
// Direction is by convention (types < 0x80 are Flipper->bridge commands,
// types >= 0x80 are bridge->Flipper events). Either side resynchronizes by
// scanning for the magic and validating CRC.
#ifndef NERD_BRIDGE_PROTO_H
#define NERD_BRIDGE_PROTO_H

#include <stddef.h>
#include <stdint.h>

#define NBP_MAGIC0 0xA5
#define NBP_MAGIC1 0x5A
#define NBP_HEADER_LEN 5 // magic(2) + type(1) + len(2)
#define NBP_MAX_PAYLOAD 2048
#define NBP_L2CAP_PSM 0x82

// Flipper -> bridge commands.
enum {
    NBP_CMD_PING = 0x01,       // -> EVT_PONG
    NBP_CMD_SCAN_START = 0x02, // begin scanning for recovery devices
    NBP_CMD_SCAN_STOP = 0x03,
    NBP_CMD_CONNECT = 0x04,    // payload: [addr_type:1][addr:6] -> connect + open L2CAP 0x82
    NBP_CMD_DISCONNECT = 0x05, //
    NBP_CMD_L2CAP_TX = 0x06,   // payload: raw L2CAP bytes to write to the device
    NBP_CMD_RESET = 0x07,      // reset BLE state
};

// Bridge -> Flipper events.
enum {
    NBP_EVT_PONG = 0x81,         // payload: ascii info/version string
    NBP_EVT_DEVICE = 0x82,       // discovered device (see layout below)
    NBP_EVT_CONNECTED = 0x83,    // L2CAP open, ready to shuttle bytes
    NBP_EVT_DISCONNECTED = 0x84, // payload: [reason:1]
    NBP_EVT_L2CAP_RX = 0x85,     // payload: raw L2CAP bytes received from device
    NBP_EVT_STATUS = 0x86,       // payload: ascii status line (for the log)
    NBP_EVT_ERROR = 0x87,        // payload: [code:1] + ascii message
};

// EVT_DEVICE payload layout:
//   [addr_type:1][addr:6 big-endian][rssi:1 int8][name_len:1][name:name_len]
// addr_type + addr are echoed back verbatim in CMD_CONNECT.

// ---- CRC8 (poly 0x07, init 0x00) ----
static inline uint8_t nbp_crc8(const uint8_t* p, size_t n) {
    uint8_t c = 0x00;
    for(size_t i = 0; i < n; i++) {
        c ^= p[i];
        for(int b = 0; b < 8; b++) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
    }
    return c;
}

// Build a full packet into out (must hold NBP_HEADER_LEN + payload_len + 1).
// Returns total bytes written, or 0 on overflow / bad length.
static inline size_t nbp_build(uint8_t type, const uint8_t* payload, size_t payload_len,
                               uint8_t* out, size_t out_cap) {
    if(payload_len > NBP_MAX_PAYLOAD) return 0;
    size_t total = NBP_HEADER_LEN + payload_len + 1;
    if(out_cap < total) return 0;
    out[0] = NBP_MAGIC0;
    out[1] = NBP_MAGIC1;
    out[2] = type;
    out[3] = (uint8_t)(payload_len & 0xff);
    out[4] = (uint8_t)((payload_len >> 8) & 0xff);
    for(size_t i = 0; i < payload_len; i++) out[NBP_HEADER_LEN + i] = payload[i];
    // CRC covers type + len + payload (not the magic).
    out[total - 1] = nbp_crc8(out + 2, payload_len + 3);
    return total;
}

// ---- Incremental parser (byte-at-a-time, no heap) ----
typedef struct {
    uint8_t type;
    uint16_t len;
    uint8_t payload[NBP_MAX_PAYLOAD];
} nbp_packet_t;

typedef enum {
    NBP_P_MAGIC0,
    NBP_P_MAGIC1,
    NBP_P_TYPE,
    NBP_P_LEN0,
    NBP_P_LEN1,
    NBP_P_PAYLOAD,
    NBP_P_CRC,
} nbp_pstate_t;

typedef struct {
    nbp_pstate_t state;
    nbp_packet_t pkt;
    uint16_t got; // payload bytes received so far
} nbp_parser_t;

static inline void nbp_parser_init(nbp_parser_t* p) {
    p->state = NBP_P_MAGIC0;
    p->got = 0;
}

// Feed one byte. Returns 1 when a complete, CRC-valid packet is in p->pkt;
// 0 otherwise. On a bad magic/CRC it resynchronizes silently.
static inline int nbp_parser_push(nbp_parser_t* p, uint8_t b) {
    switch(p->state) {
    case NBP_P_MAGIC0:
        if(b == NBP_MAGIC0) p->state = NBP_P_MAGIC1;
        return 0;
    case NBP_P_MAGIC1:
        p->state = (b == NBP_MAGIC1) ? NBP_P_TYPE : NBP_P_MAGIC0;
        if(b == NBP_MAGIC0) p->state = NBP_P_MAGIC1; // handle 0xA5 0xA5 ...
        return 0;
    case NBP_P_TYPE:
        p->pkt.type = b;
        p->state = NBP_P_LEN0;
        return 0;
    case NBP_P_LEN0:
        p->pkt.len = b;
        p->state = NBP_P_LEN1;
        return 0;
    case NBP_P_LEN1:
        p->pkt.len |= (uint16_t)b << 8;
        if(p->pkt.len > NBP_MAX_PAYLOAD) {
            p->state = NBP_P_MAGIC0; // bogus length, resync
            return 0;
        }
        p->got = 0;
        p->state = (p->pkt.len == 0) ? NBP_P_CRC : NBP_P_PAYLOAD;
        return 0;
    case NBP_P_PAYLOAD:
        p->pkt.payload[p->got++] = b;
        if(p->got >= p->pkt.len) p->state = NBP_P_CRC;
        return 0;
    case NBP_P_CRC: {
        uint8_t hdr[3] = {p->pkt.type, (uint8_t)(p->pkt.len & 0xff),
                          (uint8_t)((p->pkt.len >> 8) & 0xff)};
        uint8_t c = nbp_crc8(hdr, 3);
        // continue CRC over payload
        uint8_t cc = c;
        for(uint16_t i = 0; i < p->pkt.len; i++) {
            cc ^= p->pkt.payload[i];
            for(int k = 0; k < 8; k++)
                cc = (cc & 0x80) ? (uint8_t)((cc << 1) ^ 0x07) : (uint8_t)(cc << 1);
        }
        p->state = NBP_P_MAGIC0;
        return (cc == b) ? 1 : 0; // drop on CRC mismatch
    }
    }
    p->state = NBP_P_MAGIC0;
    return 0;
}

#endif // NERD_BRIDGE_PROTO_H
