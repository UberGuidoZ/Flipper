// nerd_hex.h — lowercase hex encode/decode (debug + test vectors).
#ifndef NERD_HEX_H
#define NERD_HEX_H

#include <stddef.h>
#include <stdint.h>

// Writes 2*len lowercase hex chars plus a NUL into out (needs 2*len+1 bytes).
void nerd_hex_encode(const uint8_t* in, size_t len, char* out);

// Decodes hex string (even length, no separators) into out (cap bytes).
// Returns number of bytes written, or -1 on malformed input / overflow.
int nerd_hex_decode(const char* hex, uint8_t* out, size_t cap);

#endif // NERD_HEX_H
