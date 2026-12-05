#include "nerd_frame.h"

void frame_build_header(uint8_t out[FRAME_HEADER_LEN], uint8_t type, size_t length) {
    out[0] = type;
    out[1] = (uint8_t)((length >> 16) & 0xff);
    out[2] = (uint8_t)((length >> 8) & 0xff);
    out[3] = (uint8_t)(length & 0xff);
}

size_t frame_payload_len(const uint8_t hdr[FRAME_HEADER_LEN]) {
    return ((size_t)hdr[1] << 16) | ((size_t)hdr[2] << 8) | (size_t)hdr[3];
}
