// nerd_frame.h — 4-byte frame header: type (1 byte) + 24-bit big-endian length.
// Matches Android FrameIO / the Swift Frame.swift.
#ifndef NERD_FRAME_H
#define NERD_FRAME_H

#include <stddef.h>
#include <stdint.h>

enum {
    FRAME_INVALID = 0,
    FRAME_NOOP = 1,
    FRAME_PS_START = 2,
    FRAME_PS_NEXT = 3,
    FRAME_U_OPACK = 4,
    FRAME_E_OPACK = 5,
    FRAME_PV_START = 6,
    FRAME_PV_NEXT = 7,
    FRAME_PS_CONFIG = 8,
};

#define FRAME_HEADER_LEN 4
#define FRAME_MAX_PAYLOAD 0xFFFFFF

// Writes the 4-byte header into out[0..3]. length must be <= FRAME_MAX_PAYLOAD.
void frame_build_header(uint8_t out[FRAME_HEADER_LEN], uint8_t type, size_t length);

// Parses a 24-bit big-endian length out of a header.
size_t frame_payload_len(const uint8_t hdr[FRAME_HEADER_LEN]);

#endif // NERD_FRAME_H
