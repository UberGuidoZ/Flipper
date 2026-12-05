// nerd_tlv8.h - Pair-Setup TLV8. Values > 255 bytes split into multiple
// same-tag fragments on write; the reader re-joins fragments of a tag.
#ifndef NERD_TLV8_H
#define NERD_TLV8_H

#include <stddef.h>
#include <stdint.h>

#include "nerd_buf.h"

// Pair-Setup TLV tags used by this stack.
enum {
    TLV_METHOD = 0,
    TLV_SALT = 2,
    TLV_PUBLIC_KEY = 3, // SRP A (client) / B (server)
    TLV_PROOF = 4,      // SRP M1 (client) / M2 (server)
    TLV_ENCRYPTED = 5,
    TLV_STATE = 6,
    TLV_ERROR = 7,
    TLV_FLAGS = 19,
};

// Append one TLV entry to b, fragmenting data into 255-byte chunks.
void tlv8_write(nbuf_t* b, uint8_t tag, const uint8_t* data, size_t len);

// Find tag in a TLV blob and copy its (re-joined) value into out.
// Returns value length on success, -1 if tag absent, -2 on malformed TLV or
// if the value does not fit in out_cap.
int tlv8_get(const uint8_t* pd, size_t pd_len, uint8_t tag, uint8_t* out, size_t out_cap);

// Returns 1 if the tag is present, 0 otherwise.
int tlv8_has(const uint8_t* pd, size_t pd_len, uint8_t tag);

#endif // NERD_TLV8_H
