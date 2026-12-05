#include "nerd_tlv8.h"

void tlv8_write(nbuf_t* b, uint8_t tag, const uint8_t* data, size_t len) {
    if(len == 0) {
        nbuf_u8(b, tag);
        nbuf_u8(b, 0);
        return;
    }
    size_t pos = 0;
    while(pos < len) {
        size_t chunk = len - pos;
        if(chunk > 255) chunk = 255;
        nbuf_u8(b, tag);
        nbuf_u8(b, (uint8_t)chunk);
        nbuf_bytes(b, data + pos, chunk);
        pos += chunk;
    }
}

int tlv8_get(const uint8_t* pd, size_t pd_len, uint8_t tag, uint8_t* out, size_t out_cap) {
    size_t pos = 0;
    size_t written = 0;
    int found = 0;
    while(pos < pd_len) {
        if(pd_len - pos < 2) return -2; // truncated header
        uint8_t t = pd[pos];
        size_t l = pd[pos + 1];
        pos += 2;
        if(l > pd_len - pos) return -2; // truncated value
        if(t == tag) {
            found = 1;
            if(written + l > out_cap) return -2;
            for(size_t i = 0; i < l; i++) out[written + i] = pd[pos + i];
            written += l;
        }
        pos += l;
    }
    if(!found) return -1;
    return (int)written;
}

int tlv8_has(const uint8_t* pd, size_t pd_len, uint8_t tag) {
    size_t pos = 0;
    while(pos < pd_len) {
        if(pd_len - pos < 2) return 0;
        uint8_t t = pd[pos];
        size_t l = pd[pos + 1];
        pos += 2;
        if(l > pd_len - pos) return 0;
        if(t == tag) return 1;
        pos += l;
    }
    return 0;
}
