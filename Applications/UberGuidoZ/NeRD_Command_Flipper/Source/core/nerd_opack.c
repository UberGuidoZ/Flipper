#include "nerd_opack.h"

#include <string.h>

// ---- Encoder ---------------------------------------------------------------

static void emit_le(nbuf_t* b, uint64_t v, int bytes) {
    for(int i = 0; i < bytes; i++) nbuf_u8(b, (uint8_t)(v >> (i * 8)));
}

void opack_emit_null(nbuf_t* b) {
    nbuf_u8(b, 4);
}

void opack_emit_bool(nbuf_t* b, int v) {
    nbuf_u8(b, v ? 1 : 2);
}

void opack_emit_int(nbuf_t* b, int64_t v) {
    if(v >= -1 && v <= 39) {
        nbuf_u8(b, (uint8_t)(v + 8));
    } else if(v >= -128 && v <= 127) {
        nbuf_u8(b, 48);
        emit_le(b, (uint64_t)v, 1);
    } else if(v >= -32768 && v <= 32767) {
        nbuf_u8(b, 49);
        emit_le(b, (uint64_t)v, 2);
    } else if(v >= -2147483648LL && v <= 2147483647LL) {
        nbuf_u8(b, 50);
        emit_le(b, (uint64_t)v, 4);
    } else {
        nbuf_u8(b, 51);
        emit_le(b, (uint64_t)v, 8);
    }
}

void opack_emit_str(nbuf_t* b, const char* s, size_t len) {
    if(len <= 32) {
        nbuf_u8(b, (uint8_t)(len | 64));
    } else if(len <= 255) {
        nbuf_u8(b, 97);
        emit_le(b, len, 1);
    } else if(len <= 65535) {
        nbuf_u8(b, 98);
        emit_le(b, len, 2);
    } else {
        nbuf_u8(b, 99);
        emit_le(b, len, 4);
    }
    nbuf_bytes(b, (const uint8_t*)s, len);
}

void opack_emit_bytes(nbuf_t* b, const uint8_t* p, size_t len) {
    if(len <= 32) {
        nbuf_u8(b, (uint8_t)(len + 112));
    } else if(len <= 255) {
        nbuf_u8(b, 145);
        emit_le(b, len, 1);
    } else if(len <= 65535) {
        nbuf_u8(b, 146);
        emit_le(b, len, 2);
    } else {
        nbuf_u8(b, 147);
        emit_le(b, len, 4);
    }
    nbuf_bytes(b, p, len);
}

void opack_emit_float(nbuf_t* b, float f) {
    uint32_t bits;
    memcpy(&bits, &f, 4);
    nbuf_u8(b, 53);
    emit_le(b, bits, 4);
}

void opack_emit_double(nbuf_t* b, double d) {
    uint64_t bits;
    memcpy(&bits, &d, 8);
    nbuf_u8(b, 54);
    emit_le(b, bits, 8);
}

void opack_emit_map_header(nbuf_t* b, size_t count) {
    if(count < 15) {
        nbuf_u8(b, (uint8_t)(count | 224));
    } else {
        nbuf_u8(b, 239);
    }
}

void opack_emit_array_header(nbuf_t* b, size_t count) {
    if(count < 15) {
        nbuf_u8(b, (uint8_t)(count | 208));
    } else {
        nbuf_u8(b, 223);
    }
}

void opack_emit_coll_end(nbuf_t* b) {
    nbuf_u8(b, 3);
}

// ---- Parser ----------------------------------------------------------------

static int alloc_node(op_parser_t* p) {
    if(p->node_len >= p->node_cap) {
        p->error = 1;
        return -1;
    }
    int idx = p->node_len++;
    p->nodes[idx].next = -1;
    return idx;
}

static int rd_u8(op_parser_t* p, uint8_t* out) {
    if(p->pos >= p->src_len) {
        p->error = 1;
        return -1;
    }
    *out = p->src[p->pos++];
    return 0;
}

static int rd_unsigned(op_parser_t* p, int n, uint64_t* out) {
    if(p->src_len - p->pos < (size_t)n) {
        p->error = 1;
        return -1;
    }
    uint64_t v = 0;
    for(int i = 0; i < n; i++) v |= (uint64_t)p->src[p->pos + i] << (i * 8);
    p->pos += n;
    *out = v;
    return 0;
}

static int rd_signed(op_parser_t* p, int n, int64_t* out) {
    uint64_t u;
    if(rd_unsigned(p, n, &u) != 0) return -1;
    if(n < 8) {
        uint64_t sign_bit = (uint64_t)1 << (n * 8 - 1);
        if(u & sign_bit) {
            u |= ~(sign_bit * 2 - 1);
        }
    }
    *out = (int64_t)u;
    return 0;
}

static int rd_bytes(op_parser_t* p, size_t n, const uint8_t** pp) {
    if(p->src_len - p->pos < n) {
        p->error = 1;
        return -1;
    }
    *pp = p->src + p->pos;
    p->pos += n;
    return 0;
}

static void uid_append(op_parser_t* p, int node) {
    if(p->uid_len >= p->uid_cap) {
        p->error = 1;
        return;
    }
    p->uids[p->uid_len++] = node;
}

// Forward.
static int parse_value(op_parser_t* p);

// Reads a length according to the small/1/2/4 byte scheme shared by strings
// and byte arrays. `small_max` is the inclusive tag below which len = tag-base.
static int read_lenclass(op_parser_t* p, uint8_t tag, uint8_t small_max, uint8_t base,
                         uint8_t t1, uint8_t t2, uint8_t t4, size_t* out) {
    uint64_t u;
    if(tag <= small_max) {
        *out = (size_t)(tag - base);
        return 0;
    } else if(tag == t1) {
        if(rd_unsigned(p, 1, &u)) return -1;
    } else if(tag == t2) {
        if(rd_unsigned(p, 2, &u)) return -1;
    } else if(tag == t4) {
        if(rd_unsigned(p, 4, &u)) return -1;
    } else {
        if(rd_unsigned(p, 8, &u)) return -1;
    }
    *out = (size_t)u;
    return 0;
}

static int parse_value(op_parser_t* p) {
    uint8_t tag;
    if(rd_u8(p, &tag)) return -1;

    if(tag == 1 || tag == 2) {
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_BOOL;
        p->nodes[n].v.b = (tag == 1) ? 1 : 0;
        return n;
    }
    if(tag == 4) {
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_NULL;
        return n;
    }
    if(tag >= 7 && tag <= 47) {
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_INT;
        p->nodes[n].v.i = (int64_t)tag - 8;
        return n; // small ints are NOT interned
    }
    if(tag == 48 || tag == 49 || tag == 50 || tag == 51) {
        int bytes = (tag == 48) ? 1 : (tag == 49) ? 2 : (tag == 50) ? 4 : 8;
        int64_t v;
        if(rd_signed(p, bytes, &v)) return -1;
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_INT;
        p->nodes[n].v.i = v;
        uid_append(p, n);
        return n;
    }
    if(tag == 53) {
        uint64_t u;
        if(rd_unsigned(p, 4, &u)) return -1;
        uint32_t bits = (uint32_t)u;
        float f;
        memcpy(&f, &bits, 4);
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_FLOAT;
        p->nodes[n].v.d = (double)f;
        uid_append(p, n);
        return n;
    }
    if(tag == 54) {
        uint64_t u;
        if(rd_unsigned(p, 8, &u)) return -1;
        double d;
        memcpy(&d, &u, 8);
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_DOUBLE;
        p->nodes[n].v.d = d;
        uid_append(p, n);
        return n;
    }
    if(tag >= 64 && tag <= 100) {
        size_t len;
        if(read_lenclass(p, tag, 96, 64, 97, 98, 99, &len)) return -1;
        const uint8_t* ptr;
        if(rd_bytes(p, len, &ptr)) return -1;
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_STR;
        p->nodes[n].v.s.p = ptr;
        p->nodes[n].v.s.len = len;
        if(len > 0) uid_append(p, n); // non-empty strings interned
        return n;
    }
    if(tag >= 112 && tag <= 148) {
        size_t len;
        if(read_lenclass(p, tag, 144, 112, 145, 146, 147, &len)) return -1;
        const uint8_t* ptr;
        if(rd_bytes(p, len, &ptr)) return -1;
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_BYTES;
        p->nodes[n].v.s.p = ptr;
        p->nodes[n].v.s.len = len;
        if(len >= 2) uid_append(p, n); // bytes of len>=2 interned
        return n;
    }
    if(tag >= 160 && tag <= 196) {
        size_t idx;
        uint64_t u;
        if(tag <= 192) {
            idx = (size_t)(tag - 160);
        } else if(tag == 193) {
            if(rd_unsigned(p, 1, &u)) return -1;
            idx = (size_t)u;
        } else if(tag == 194) {
            if(rd_unsigned(p, 2, &u)) return -1;
            idx = (size_t)u;
        } else if(tag == 195) {
            if(rd_unsigned(p, 3, &u)) return -1;
            idx = (size_t)u;
        } else {
            if(rd_unsigned(p, 4, &u)) return -1;
            idx = (size_t)u;
        }
        if((int)idx >= p->uid_len) {
            p->error = 1;
            return -1;
        }
        // Resolve to a fresh copy of the interned scalar (own `next`).
        int src = p->uids[idx];
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = p->nodes[src].type;
        p->nodes[n].v = p->nodes[src].v;
        return n;
    }
    if(tag >= 208 && tag <= 223) {
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_ARRAY;
        p->nodes[n].v.coll.first_child = -1;
        p->nodes[n].v.coll.count = 0;
        int prev = -1;
        if(tag < 223) {
            int count = (int)(tag - 208);
            for(int i = 0; i < count; i++) {
                int c = parse_value(p);
                if(c < 0) return -1;
                if(prev < 0)
                    p->nodes[n].v.coll.first_child = c;
                else
                    p->nodes[prev].next = c;
                prev = c;
                p->nodes[n].v.coll.count++;
            }
        } else {
            while(p->pos < p->src_len && p->src[p->pos] != 3) {
                int c = parse_value(p);
                if(c < 0) return -1;
                if(prev < 0)
                    p->nodes[n].v.coll.first_child = c;
                else
                    p->nodes[prev].next = c;
                prev = c;
                p->nodes[n].v.coll.count++;
            }
            uint8_t term;
            if(rd_u8(p, &term)) return -1; // consume 0x03
        }
        return n;
    }
    if(tag >= 224 && tag <= 239) {
        int n = alloc_node(p);
        if(n < 0) return -1;
        p->nodes[n].type = OP_MAP;
        p->nodes[n].v.coll.first_child = -1;
        p->nodes[n].v.coll.count = 0;
        int prev = -1;
        // children stored as flat k,v,k,v sibling list; count = entry count.
        if(tag < 239) {
            int count = (int)(tag - 224);
            for(int i = 0; i < count; i++) {
                int k = parse_value(p);
                if(k < 0) return -1;
                int val = parse_value(p);
                if(val < 0) return -1;
                if(prev < 0)
                    p->nodes[n].v.coll.first_child = k;
                else
                    p->nodes[prev].next = k;
                p->nodes[k].next = val;
                prev = val;
                p->nodes[n].v.coll.count++;
            }
        } else {
            while(p->pos < p->src_len && p->src[p->pos] != 3) {
                int k = parse_value(p);
                if(k < 0) return -1;
                int val = parse_value(p);
                if(val < 0) return -1;
                if(prev < 0)
                    p->nodes[n].v.coll.first_child = k;
                else
                    p->nodes[prev].next = k;
                p->nodes[k].next = val;
                prev = val;
                p->nodes[n].v.coll.count++;
            }
            uint8_t term;
            if(rd_u8(p, &term)) return -1;
        }
        return n;
    }

    p->error = 1; // unknown tag
    return -1;
}

int opack_parse(const uint8_t* data, size_t len,
                op_node_t* node_pool, int node_cap,
                int* uid_pool, int uid_cap,
                op_parser_t* out) {
    out->nodes = node_pool;
    out->node_cap = node_cap;
    out->node_len = 0;
    out->uids = uid_pool;
    out->uid_cap = uid_cap;
    out->uid_len = 0;
    out->src = data;
    out->src_len = len;
    out->pos = 0;
    out->error = 0;
    int root = parse_value(out);
    if(out->error) return -1;
    return root;
}

// ---- Accessors -------------------------------------------------------------

op_type_t opack_type(const op_parser_t* p, int node) {
    return p->nodes[node].type;
}

int opack_as_int(const op_parser_t* p, int node, int64_t* out) {
    if(node < 0 || p->nodes[node].type != OP_INT) return 0;
    *out = p->nodes[node].v.i;
    return 1;
}

int opack_as_bool(const op_parser_t* p, int node, int* out) {
    if(node < 0 || p->nodes[node].type != OP_BOOL) return 0;
    *out = p->nodes[node].v.b;
    return 1;
}

int opack_as_str(const op_parser_t* p, int node, const uint8_t** pp, size_t* plen) {
    if(node < 0 || p->nodes[node].type != OP_STR) return 0;
    *pp = p->nodes[node].v.s.p;
    *plen = p->nodes[node].v.s.len;
    return 1;
}

int opack_as_bytes(const op_parser_t* p, int node, const uint8_t** pp, size_t* plen) {
    if(node < 0 || p->nodes[node].type != OP_BYTES) return 0;
    *pp = p->nodes[node].v.s.p;
    *plen = p->nodes[node].v.s.len;
    return 1;
}

int opack_str_eq(const op_parser_t* p, int node, const char* s) {
    if(node < 0 || p->nodes[node].type != OP_STR) return 0;
    size_t sl = strlen(s);
    if(p->nodes[node].v.s.len != sl) return 0;
    return memcmp(p->nodes[node].v.s.p, s, sl) == 0 ? 1 : 0;
}

int opack_map_get_str(const op_parser_t* p, int map_node, const char* key) {
    if(map_node < 0 || p->nodes[map_node].type != OP_MAP) return -1;
    int k = p->nodes[map_node].v.coll.first_child;
    while(k >= 0) {
        int val = p->nodes[k].next;
        if(val < 0) break;
        if(opack_str_eq(p, k, key)) return val;
        k = p->nodes[val].next;
    }
    return -1;
}

int opack_map_get_int(const op_parser_t* p, int map_node, int64_t key) {
    if(map_node < 0 || p->nodes[map_node].type != OP_MAP) return -1;
    int k = p->nodes[map_node].v.coll.first_child;
    while(k >= 0) {
        int val = p->nodes[k].next;
        if(val < 0) break;
        if(p->nodes[k].type == OP_INT && p->nodes[k].v.i == key) return val;
        k = p->nodes[val].next;
    }
    return -1;
}
