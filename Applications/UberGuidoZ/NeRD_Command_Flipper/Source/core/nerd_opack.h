// nerd_opack.h — OPACK encoder + bounded recursive-descent parser.
//
// Faithful port of OpackSerializer.java / OpackParser.java (via the Swift
// port). Maps are ordered. The parser reproduces the UID interning table
// (tags 0xA0..0xC4 back-reference earlier scalars) so device replies that use
// back-references decode correctly.
//
// No heap: the parser fills a caller-provided node pool. Node string/bytes
// values point into the source buffer, which must outlive the parse.
#ifndef NERD_OPACK_H
#define NERD_OPACK_H

#include <stddef.h>
#include <stdint.h>

#include "nerd_buf.h"

// ---- Encoder (primitive emitters, matching OPACK.swift exactly) ----
void opack_emit_null(nbuf_t* b);
void opack_emit_bool(nbuf_t* b, int v);
void opack_emit_int(nbuf_t* b, int64_t v);
void opack_emit_str(nbuf_t* b, const char* s, size_t len);
void opack_emit_bytes(nbuf_t* b, const uint8_t* p, size_t len);
void opack_emit_float(nbuf_t* b, float f);
void opack_emit_double(nbuf_t* b, double d);
// Map/array with <15 entries: emit header only. With >=15: emit header, the
// entries, then opack_emit_coll_end(). count is entries (map) / elements (array).
void opack_emit_map_header(nbuf_t* b, size_t count);
void opack_emit_array_header(nbuf_t* b, size_t count);
void opack_emit_coll_end(nbuf_t* b);

// ---- Parser ----
typedef enum {
    OP_NULL,
    OP_BOOL,
    OP_INT,
    OP_FLOAT,
    OP_DOUBLE,
    OP_STR,
    OP_BYTES,
    OP_ARRAY,
    OP_MAP,
} op_type_t;

typedef struct {
    op_type_t type;
    union {
        int64_t i;
        double d; // float stored here too
        int b;
        struct {
            const uint8_t* p;
            size_t len;
        } s; // str / bytes -> into source buffer
        struct {
            int first_child; // index of first child node, -1 if empty
            int count;       // map: entry count; array: element count
        } coll;              // map children are a flat k,v,k,v,... sibling list
    } v;
    int next; // next sibling index within a collection, -1 if last
} op_node_t;

typedef struct {
    op_node_t* nodes;
    int node_cap;
    int node_len;
    int* uids;   // node indices of interned scalars, in encounter order
    int uid_cap;
    int uid_len;
    const uint8_t* src;
    size_t src_len;
    size_t pos;
    int error;
} op_parser_t;

// Parse one top-level value. Returns the root node index, or -1 on error
// (malformed input, pool/uid overflow). Nodes/uids storage is caller-provided.
int opack_parse(const uint8_t* data, size_t len,
                op_node_t* node_pool, int node_cap,
                int* uid_pool, int uid_cap,
                op_parser_t* out_parser);

// Accessors (all take the parser + a node index).
op_type_t opack_type(const op_parser_t* p, int node);
int opack_as_int(const op_parser_t* p, int node, int64_t* out);  // 1 ok, 0 type mismatch
int opack_as_bool(const op_parser_t* p, int node, int* out);
// For OP_STR / OP_BYTES: sets *pp and *plen into source buffer.
int opack_as_str(const op_parser_t* p, int node, const uint8_t** pp, size_t* plen);
int opack_as_bytes(const op_parser_t* p, int node, const uint8_t** pp, size_t* plen);
// 1 if node is an OP_STR equal to the NUL-terminated s.
int opack_str_eq(const op_parser_t* p, int node, const char* s);

// Map lookups: return the value node index, or -1 if absent / not a map.
int opack_map_get_str(const op_parser_t* p, int map_node, const char* key);
int opack_map_get_int(const op_parser_t* p, int map_node, int64_t key);

#endif // NERD_OPACK_H
