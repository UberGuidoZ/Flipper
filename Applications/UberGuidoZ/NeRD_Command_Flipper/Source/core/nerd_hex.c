#include "nerd_hex.h"

#include <string.h>

static const char HEXD[] = "0123456789abcdef";

void nerd_hex_encode(const uint8_t* in, size_t len, char* out) {
    for(size_t i = 0; i < len; i++) {
        out[2 * i] = HEXD[(in[i] >> 4) & 0xf];
        out[2 * i + 1] = HEXD[in[i] & 0xf];
    }
    out[2 * len] = '\0';
}

static int hexval(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int nerd_hex_decode(const char* hex, uint8_t* out, size_t cap) {
    size_t n = strlen(hex);
    if(n % 2 != 0) return -1;
    size_t bytes = n / 2;
    if(bytes > cap) return -1;
    for(size_t i = 0; i < bytes; i++) {
        int hi = hexval(hex[2 * i]);
        int lo = hexval(hex[2 * i + 1]);
        if(hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return (int)bytes;
}
