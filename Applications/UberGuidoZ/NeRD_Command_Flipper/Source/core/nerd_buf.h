// nerd_buf.h - tiny append-only byte buffer over caller-provided storage.
// No heap. Every append is bounds-checked; on overflow the buffer latches an
// error flag and further appends are no-ops, so a single check at the end
// catches truncation.
#ifndef NERD_BUF_H
#define NERD_BUF_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint8_t* data;
    size_t len;
    size_t cap;
    int overflow; // set once an append would exceed cap
} nbuf_t;

static inline void nbuf_init(nbuf_t* b, uint8_t* storage, size_t cap) {
    b->data = storage;
    b->len = 0;
    b->cap = cap;
    b->overflow = 0;
}

static inline int nbuf_ok(const nbuf_t* b) {
    return b->overflow == 0;
}

static inline void nbuf_u8(nbuf_t* b, uint8_t v) {
    if(b->len + 1 > b->cap) {
        b->overflow = 1;
        return;
    }
    b->data[b->len++] = v;
}

static inline void nbuf_bytes(nbuf_t* b, const uint8_t* p, size_t n) {
    if(n == 0) return;
    if(b->len + n > b->cap) {
        b->overflow = 1;
        return;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

#endif // NERD_BUF_H
