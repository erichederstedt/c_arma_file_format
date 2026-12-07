/*
raP: binarised configs.

ArmA (Arma 1-3):
    "\0raP", u32 0, u32 8, u32 enum_offset
    root body at offset 16
    body:  parent asciiz, compact count, entries, u32 offset just past the body's whole subtree
    entry: u8 type
        0 class:   name asciiz, u32 offset of the class body
        1 value:   u8 subtype, name asciiz, value (0 string, 1 f32, 2 i32, 4 variable, 6 i64)
        2 array:   name asciiz, array
        3 extern:  name asciiz
        4 delete:  name asciiz
        5 array+=: u32 flags, name asciiz, array (the engine appends when flags & 1; 2 removes (-=); other bits
                   are arbitrary, and without bit 0 it is a plain array)
    array: compact count, then per element u8 type and value (3 = nested array)
    at enum_offset (if not 0): u32 count, then (name asciiz, i32 value)

OFP / Cold War Assault (worked out from CWA's BIN\CONFIG.BIN and BIN\RESOURCE.BIN):
    "\0raP", u32 4
    root: name, then its body
    body: parent asciiz (not via the table), compact count, entries (class bodies follow inline)
    entry types 0 (class: name, body), 1 (value: subtype, name, value), 2 (array: name, array)
    names and string values go through a string table that grows while reading: a compact index, and when the
    index equals the table size the string follows inline as asciiz and is added to the table.
    after the root: u32 count, then (name asciiz, i32 value) enums.

OFP: Elite (Xbox) uses the ArmA layout with an optional 20-byte authentication signature after the magic (its
key is not public, so it is kept as stored).

Either may be LZSS-compressed as a whole, which shows as the magic starting at byte 1 instead of 0.
*/

#include "arma/config.h"

#include <string.h>

bool cfg_is_rap(const uint8_t* data, size_t size)
{
    return size >= 8 && memcmp(data, CFG_RAP_MAGIC, 4) == 0;
}

bool cfg_is_compressed_rap(const uint8_t* data, size_t size)
{
    return size >= 9 && memcmp(data + 1, CFG_RAP_MAGIC, 4) == 0 && !cfg_is_rap(data, size);
}

// ---- ArmA ----

static Arma_Error read_arma_array(Reader* r, int depth, Arena* arena, Cfg_Value* out);

static Arma_Error read_arma_value(Reader* r, uint8_t sub, int depth, Arena* arena, Cfg_Value* v)
{
    memset(v, 0, sizeof(*v));
    switch (sub)
    {
    case 0: *v = cfg_string(read_cstring(r)); return ARMA_OK;
    case 1: *v = cfg_float(read_f32(r)); return ARMA_OK;
    case 2: *v = cfg_int(read_i32(r)); return ARMA_OK;
    case 3: return read_arma_array(r, depth, arena, v);
    case 4:
        v->type = CFG_VARIABLE;
        v->as.str = read_cstring(r);
        return ARMA_OK;
    case 6: *v = cfg_int64(read_i64(r)); return ARMA_OK;
    }
    return ARMA_ERR_INVALID_DATA;
}

static Arma_Error read_arma_array(Reader* r, int depth, Arena* arena, Cfg_Value* out)
{
    memset(out, 0, sizeof(*out));
    if (depth > CFG_MAX_DEPTH) return ARMA_ERR_INVALID_DATA;
    size_t n = reader_check_count(r, (int64_t)read_compact_int(r), 2);
    out->type = CFG_ARRAY;
    out->as.array.items = ARENA_ARRAY(arena, Cfg_Value, n);
    out->as.array.count = n;
    for (size_t i = 0; i < n; i++)
    {
        uint8_t t = read_u8(r);
        TRY(read_arma_value(r, t, depth + 1, arena, &out->as.array.items[i]));
        if (r->err != ARMA_OK) return r->err;
    }
    return r->err;
}

static Arma_Error read_arma_body(Reader* r, Cfg_Class* c, int depth, Arena* arena)
{
    if (depth > CFG_MAX_DEPTH) return ARMA_ERR_INVALID_DATA;
    c->parent = read_cstring(r);
    size_t n = reader_check_count(r, (int64_t)read_compact_int(r), 2);
    ARRAY_RESERVE(arena, c->entries, c->entry_cap, n);
    for (size_t k = 0; k < n; k++)
    {
        if (r->err != ARMA_OK) break;
        Cfg_Entry e;
        memset(&e, 0, sizeof(e));
        uint8_t t = read_u8(r);
        switch (t)
        {
        case 0:
        {
            e.kind = CFG_ENTRY_CLASS;
            e.name = read_cstring(r);
            size_t offset = read_u32(r);
            if (r->err != ARMA_OK) break;
            e.cls = cfg_new_class(arena, e.name, SV(""), c);
            size_t back = r->pos;
            reader_seek(r, offset);
            TRY(read_arma_body(r, e.cls, depth + 1, arena));
            reader_seek(r, back);
            break;
        }
        case 1:
        {
            e.kind = CFG_ENTRY_VALUE;
            uint8_t sub = read_u8(r);
            e.name = read_cstring(r);
            TRY(read_arma_value(r, sub, depth, arena, &e.value));
            break;
        }
        case 2:
            e.kind = CFG_ENTRY_ARRAY;
            e.name = read_cstring(r);
            TRY(read_arma_array(r, depth, arena, &e.value));
            break;
        case 3:
            e.kind = CFG_ENTRY_EXTERN;
            e.name = read_cstring(r);
            break;
        case 4:
            e.kind = CFG_ENTRY_DELETE;
            e.name = read_cstring(r);
            break;
        case 5:
        {
            uint32_t flags = read_u32(r);
            if (flags & 1) e.kind = CFG_ENTRY_ARRAY_APPEND;
            else if (flags == 2) e.kind = CFG_ENTRY_ARRAY_REMOVE;
            else e.kind = CFG_ENTRY_ARRAY;
            if (flags != 1 && flags != 2) e.rap_flags = flags;
            e.name = read_cstring(r);
            TRY(read_arma_array(r, depth, arena, &e.value));
            break;
        }
        default: return ARMA_ERR_INVALID_DATA;
        }
        *cfg_add_entry(arena, c) = e;
    }
    return r->err;
}

// Some game files store a larger enum count than they hold (3den.pbo's config.bin says 24, has 14), so reading
// stops at the end of the data like the engine does.
static Arma_Error read_enums(Reader* r, Config* cfg, Arena* arena, bool optional)
{
    // OFP files may end right after the classes, without the count.
    if (optional && reader_at_end(r))
    {
        cfg->rap_enum_count = -1;
        return ARMA_OK;
    }
    uint32_t n = read_u32(r);
    cfg->rap_enum_count = n;
    if (r->err != ARMA_OK) return r->err;
    for (uint32_t i = 0; i < n; i++)
    {
        if (reader_at_end(r)) break;
        String_View name = read_cstring(r);
        int32_t value = read_i32(r);
        if (r->err != ARMA_OK) return r->err;
        Cfg_Enum* e = ARRAY_PUSH(arena, cfg->enums, cfg->enum_count, cfg->enum_cap);
        e->name = name;
        e->value = value;
    }
    return ARMA_OK;
}

static Arma_Error read_rap_arma(Reader* r, Arena* arena, Config* cfg)
{
    cfg->source = CFG_SOURCE_RAP;
    size_t enum_offset = read_u32(r);
    cfg->root = cfg_new_class(arena, SV(""), SV(""), NULL);
    TRY(read_arma_body(r, cfg->root, 0, arena));
    if (r->err != ARMA_OK) return r->err;
    if (enum_offset != 0)
    {
        reader_seek(r, enum_offset);
        TRY(read_enums(r, cfg, arena, false));
    }
    return ARMA_OK;
}

// ---- OFP ----

typedef struct Ofp_State
{
    Reader* r;
    String_View* table;
    size_t count, cap;
    Arena* table_arena;
    Arena* arena;
} Ofp_State;

static Arma_Error ofp_name(Ofp_State* s, String_View* name)
{
    size_t i = read_compact_int(s->r);
    if (s->r->err != ARMA_OK) return s->r->err;
    if (i < s->count)
    {
        *name = s->table[i];
        return ARMA_OK;
    }
    if (i > s->count) return ARMA_ERR_INVALID_DATA;
    String_View str = read_cstring(s->r);
    if (s->r->err != ARMA_OK) return s->r->err;
    *ARRAY_PUSH(s->table_arena, s->table, s->count, s->cap) = str;
    *name = str;
    return ARMA_OK;
}

static Arma_Error read_ofp_array(Ofp_State* s, int depth, Cfg_Value* out);

static Arma_Error read_ofp_value(Ofp_State* s, uint8_t sub, int depth, Cfg_Value* v)
{
    memset(v, 0, sizeof(*v));
    switch (sub)
    {
    case 0:
    {
        String_View str;
        TRY(ofp_name(s, &str));
        *v = cfg_string(str);
        return ARMA_OK;
    }
    case 1: *v = cfg_float(read_f32(s->r)); return ARMA_OK;
    case 2: *v = cfg_int(read_i32(s->r)); return ARMA_OK;
    case 3: return read_ofp_array(s, depth, v);
    }
    return ARMA_ERR_INVALID_DATA;
}

static Arma_Error read_ofp_array(Ofp_State* s, int depth, Cfg_Value* out)
{
    memset(out, 0, sizeof(*out));
    if (depth > CFG_MAX_DEPTH) return ARMA_ERR_INVALID_DATA;
    size_t n = reader_check_count(s->r, (int64_t)read_compact_int(s->r), 2);
    out->type = CFG_ARRAY;
    out->as.array.items = ARENA_ARRAY(s->arena, Cfg_Value, n);
    out->as.array.count = n;
    for (size_t i = 0; i < n; i++)
    {
        uint8_t t = read_u8(s->r);
        TRY(read_ofp_value(s, t, depth + 1, &out->as.array.items[i]));
    }
    return s->r->err;
}

static Arma_Error read_ofp_body(Ofp_State* s, Cfg_Class* c, int depth)
{
    if (depth > CFG_MAX_DEPTH) return ARMA_ERR_INVALID_DATA;
    Reader* r = s->r;
    c->parent = read_cstring(r);
    size_t n = reader_check_count(r, (int64_t)read_compact_int(r), 2);
    ARRAY_RESERVE(s->arena, c->entries, c->entry_cap, n);
    for (size_t k = 0; k < n; k++)
    {
        Cfg_Entry e;
        memset(&e, 0, sizeof(e));
        uint8_t t = read_u8(r);
        if (r->err != ARMA_OK) return r->err;
        switch (t)
        {
        case 0:
            e.kind = CFG_ENTRY_CLASS;
            TRY(ofp_name(s, &e.name));
            e.cls = cfg_new_class(s->arena, e.name, SV(""), c);
            TRY(read_ofp_body(s, e.cls, depth + 1));
            break;
        case 1:
        {
            e.kind = CFG_ENTRY_VALUE;
            uint8_t sub = read_u8(r);
            TRY(ofp_name(s, &e.name));
            TRY(read_ofp_value(s, sub, depth, &e.value));
            break;
        }
        case 2:
            e.kind = CFG_ENTRY_ARRAY;
            TRY(ofp_name(s, &e.name));
            TRY(read_ofp_array(s, depth, &e.value));
            break;
        default: return ARMA_ERR_INVALID_DATA;
        }
        *cfg_add_entry(s->arena, c) = e;
    }
    return r->err;
}

static Arma_Error read_rap_ofp(Reader* r, Arena* arena, Config* cfg)
{
    cfg->source = CFG_SOURCE_RAP_OFP;
    Arena scratch = {0};
    Ofp_State s;
    memset(&s, 0, sizeof(s));
    s.r = r;
    s.table_arena = &scratch;
    s.arena = arena;
    String_View root_name;
    Arma_Error err = ofp_name(&s, &root_name);
    if (err == ARMA_OK)
    {
        cfg->root = cfg_new_class(arena, root_name, SV(""), NULL);
        err = read_ofp_body(&s, cfg->root, 0);
    }
    if (err == ARMA_OK) err = read_enums(r, cfg, arena, true);
    arena_free(&scratch);
    return err;
}

Arma_Error cfg_load_rap(Arena* arena, const uint8_t* data, size_t size, Config* out)
{
    memset(out, 0, sizeof(*out));
    if (cfg_is_compressed_rap(data, size))
    {
        uint8_t* unpacked;
        size_t unpacked_size;
        TRY(lzss_decompress_unknown_size(arena, data, size, LZSS_CHECKSUM_UNSIGNED, &unpacked, &unpacked_size));
        data = unpacked;
        size = unpacked_size;
    }
    if (!cfg_is_rap(data, size)) return ARMA_ERR_BAD_MAGIC;
    Reader r = reader_make((uint8_t*)data, size);
    reader_skip(&r, 4);
    uint32_t v = read_u32(&r);
    Config cfg;
    memset(&cfg, 0, sizeof(cfg));
    if (v == 0)
    {
        if (read_u32(&r) != 8) return ARMA_ERR_UNSUPPORTED_VERSION;
        TRY(read_rap_arma(&r, arena, &cfg));
        *out = cfg;
        return ARMA_OK;
    }
    if (v == 4)
    {
        TRY(read_rap_ofp(&r, arena, &cfg));
        *out = cfg;
        return ARMA_OK;
    }
    // Elite: a 20-byte signature, then the ArmA header.
    if (size >= 36 && memcmp(data + 24, "\0\0\0\0\x08\0\0\0", 8) == 0)
    {
        reader_seek(&r, 32);
        TRY(read_rap_arma(&r, arena, &cfg));
        memcpy(cfg.rap_signature, data + 4, 20);
        cfg.has_rap_signature = true;
        *out = cfg;
        return ARMA_OK;
    }
    return ARMA_ERR_UNSUPPORTED_VERSION;
}
