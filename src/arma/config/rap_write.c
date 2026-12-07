/*
Writing raP (layouts in rap.c).

ArmA: every class body is written after the body that contains it, each class's whole subtree before its next
sibling's, which is the order BI's tools use. A body ends with a u32: the offset just past its subtree (the
root's is the enum table's offset). The enum table always follows the last body. Parent names from text are
written as the class they resolve to is spelled, as CfgConvert does. A config read from a raP file is written
back with the same bytes.

OFP: class bodies are inline and names go through the growing string table: the first use of a name writes its
new index and the string, later uses only the index.
*/

#include "arma/config.h"

#include <string.h>

// ---- ArmA ----

static bool arma_subtype(Cfg_Value v, uint8_t* sub)
{
    switch (v.type)
    {
    case CFG_STRING: *sub = 0; return true;
    case CFG_FLOAT: *sub = 1; return true;
    case CFG_INT: *sub = 2; return true;
    case CFG_ARRAY: *sub = 3; return true;
    case CFG_VARIABLE: *sub = 4; return true;
    case CFG_INT64: *sub = 6; return true;
    default: return false;
    }
}

static void write_arma_scalar(Writer* w, Cfg_Value v)
{
    switch (v.type)
    {
    case CFG_STRING:
    case CFG_VARIABLE: write_cstring(w, v.as.str); break;
    case CFG_FLOAT: write_f32(w, v.as.f); break;
    case CFG_INT: write_i32(w, v.as.i); break;
    case CFG_INT64: write_u64(w, (uint64_t)v.as.i64); break;
    default: break;
    }
}

static Arma_Error write_arma_array(Writer* w, Cfg_Value v)
{
    if (v.type != CFG_ARRAY) return ARMA_ERR_INVALID_DATA;
    write_compact_int(w, (uint32_t)v.as.array.count);
    for (size_t i = 0; i < v.as.array.count; i++)
    {
        Cfg_Value x = v.as.array.items[i];
        uint8_t sub;
        if (!arma_subtype(x, &sub)) return ARMA_ERR_INVALID_DATA;
        write_u8(w, sub);
        if (sub == 3) TRY(write_arma_array(w, x));
        else write_arma_scalar(w, x);
    }
    return ARMA_OK;
}

// The parent's name as the class (or extern declaration) it refers to spells it.
static String_View parent_spelling(const Cfg_Class* c)
{
    Cfg_Class* base = cfg_resolve_parent(c);
    if (base) return base->name;
    for (const Cfg_Class* scope = c->outer; scope; scope = scope->outer)
    {
        for (size_t i = 0; i < scope->entry_count; i++)
        {
            const Cfg_Entry* e = &scope->entries[i];
            if (e->kind == CFG_ENTRY_EXTERN && sv_eq_fold(e->name, c->parent)) return e->name;
        }
    }
    return c->parent;
}

// Writes a class body, then the bodies of its classes, patching their offsets.
static Arma_Error write_arma_class(Writer* w, const Cfg_Class* c, bool canonical_parents, Arena* scratch)
{
    // Like BI's tools, the parent is written as the class it resolves to is spelled.
    write_cstring(w, canonical_parents ? parent_spelling(c) : c->parent);
    write_compact_int(w, (uint32_t)c->entry_count);
    size_t* offsets = ARENA_ARRAY(scratch, size_t, c->entry_count + 1);
    size_t offset_count = 0;
    for (size_t i = 0; i < c->entry_count; i++)
    {
        const Cfg_Entry* e = &c->entries[i];
        switch (e->kind)
        {
        case CFG_ENTRY_CLASS:
            write_u8(w, 0);
            write_cstring(w, e->name);
            offsets[offset_count++] = w->len;
            write_u32(w, 0);
            break;
        case CFG_ENTRY_VALUE:
        {
            uint8_t sub;
            if (!arma_subtype(e->value, &sub)) return ARMA_ERR_INVALID_DATA;
            write_u8(w, 1);
            write_u8(w, sub);
            write_cstring(w, e->name);
            write_arma_scalar(w, e->value);
            break;
        }
        case CFG_ENTRY_ARRAY:
            if (e->rap_flags != 0)
            {
                // A type 5 entry whose flags make it a plain array.
                write_u8(w, 5);
                write_u32(w, e->rap_flags);
            }
            else
            {
                write_u8(w, 2);
            }
            write_cstring(w, e->name);
            TRY(write_arma_array(w, e->value));
            break;
        case CFG_ENTRY_EXTERN:
            write_u8(w, 3);
            write_cstring(w, e->name);
            break;
        case CFG_ENTRY_DELETE:
            write_u8(w, 4);
            write_cstring(w, e->name);
            break;
        case CFG_ENTRY_ARRAY_APPEND:
        case CFG_ENTRY_ARRAY_REMOVE:
        {
            write_u8(w, 5);
            bool append = e->kind == CFG_ENTRY_ARRAY_APPEND;
            uint32_t flags = append ? 1 : 2;
            // Stored flags that still mean the same operation.
            if (e->rap_flags != 0 && append == ((e->rap_flags & 1) != 0)) flags = e->rap_flags;
            write_u32(w, flags);
            write_cstring(w, e->name);
            TRY(write_arma_array(w, e->value));
            break;
        }
        }
    }
    // Each body ends with the offset just past its whole subtree (for the root: the enum table).
    size_t end_at = w->len;
    write_u32(w, 0);
    size_t k = 0;
    for (size_t i = 0; i < c->entry_count; i++)
    {
        const Cfg_Entry* e = &c->entries[i];
        if (e->kind != CFG_ENTRY_CLASS) continue;
        if (!e->cls) return ARMA_ERR_INVALID_DATA;
        writer_patch_u32(w, offsets[k++], (uint32_t)w->len);
        TRY(write_arma_class(w, e->cls, canonical_parents, scratch));
    }
    writer_patch_u32(w, end_at, (uint32_t)w->len);
    return ARMA_OK;
}

static Arma_Error write_rap_arma(Writer* w, const Config* cfg, Arena* scratch)
{
    write_bytes(w, CFG_RAP_MAGIC, 4);
    if (cfg->has_rap_signature) write_bytes(w, cfg->rap_signature, 20);
    write_u32(w, 0);
    write_u32(w, 8);
    size_t enum_at = w->len;
    write_u32(w, 0);
    // A binarised config keeps its stored spelling, so that it is rewritten byte for byte.
    TRY(write_arma_class(w, cfg->root, cfg->source == CFG_SOURCE_TEXT, scratch));
    writer_patch_u32(w, enum_at, (uint32_t)w->len);
    int64_t count = (int64_t)cfg->enum_count > cfg->rap_enum_count ? (int64_t)cfg->enum_count : cfg->rap_enum_count;
    write_u32(w, (uint32_t)count);
    for (size_t i = 0; i < cfg->enum_count; i++)
    {
        write_cstring(w, cfg->enums[i].name);
        write_i32(w, cfg->enums[i].value);
    }
    return ARMA_OK;
}

// ---- OFP ----

typedef struct Ofp_Writer
{
    Writer* w;
    Str_Map table;
} Ofp_Writer;

static void ofp_put_name(Ofp_Writer* s, String_View name)
{
    size_t i;
    if (str_map_get(&s->table, name, &i))
    {
        write_compact_int(s->w, (uint32_t)i);
        return;
    }
    i = s->table.count;
    str_map_set(&s->table, name, i);
    write_compact_int(s->w, (uint32_t)i);
    write_cstring(s->w, name);
}

static bool ofp_subtype(Cfg_Value v, uint8_t* sub)
{
    switch (v.type)
    {
    case CFG_STRING: *sub = 0; return true;
    case CFG_FLOAT: *sub = 1; return true;
    case CFG_INT: *sub = 2; return true;
    case CFG_ARRAY: *sub = 3; return true;
    default: return false;
    }
}

static void write_ofp_scalar(Ofp_Writer* s, Cfg_Value v)
{
    switch (v.type)
    {
    case CFG_STRING: ofp_put_name(s, v.as.str); break;
    case CFG_FLOAT: write_f32(s->w, v.as.f); break;
    case CFG_INT: write_i32(s->w, v.as.i); break;
    default: break;
    }
}

static Arma_Error write_ofp_array(Ofp_Writer* s, Cfg_Value v)
{
    if (v.type != CFG_ARRAY) return ARMA_ERR_INVALID_DATA;
    write_compact_int(s->w, (uint32_t)v.as.array.count);
    for (size_t i = 0; i < v.as.array.count; i++)
    {
        Cfg_Value x = v.as.array.items[i];
        uint8_t sub;
        if (!ofp_subtype(x, &sub)) return ARMA_ERR_UNSUPPORTED_FEATURE;
        write_u8(s->w, sub);
        if (sub == 3) TRY(write_ofp_array(s, x));
        else write_ofp_scalar(s, x);
    }
    return ARMA_OK;
}

static Arma_Error write_ofp_class(Ofp_Writer* s, const Cfg_Class* c)
{
    Writer* w = s->w;
    write_cstring(w, c->parent);
    write_compact_int(w, (uint32_t)c->entry_count);
    for (size_t i = 0; i < c->entry_count; i++)
    {
        const Cfg_Entry* e = &c->entries[i];
        switch (e->kind)
        {
        case CFG_ENTRY_CLASS:
            if (!e->cls) return ARMA_ERR_INVALID_DATA;
            write_u8(w, 0);
            ofp_put_name(s, e->name);
            TRY(write_ofp_class(s, e->cls));
            break;
        case CFG_ENTRY_VALUE:
        {
            uint8_t sub;
            if (!ofp_subtype(e->value, &sub)) return ARMA_ERR_UNSUPPORTED_FEATURE; // i64 and expressions are ArmA-only
            write_u8(w, 1);
            write_u8(w, sub);
            ofp_put_name(s, e->name);
            write_ofp_scalar(s, e->value);
            break;
        }
        case CFG_ENTRY_ARRAY:
            write_u8(w, 2);
            ofp_put_name(s, e->name);
            TRY(write_ofp_array(s, e->value));
            break;
        default: return ARMA_ERR_UNSUPPORTED_FEATURE; // OFP raP has no extern, delete or += entries
        }
    }
    return ARMA_OK;
}

static Arma_Error write_rap_ofp(Writer* w, const Config* cfg, Arena* scratch)
{
    Ofp_Writer s;
    memset(&s, 0, sizeof(s));
    s.w = w;
    s.table.arena = scratch;
    write_bytes(w, CFG_RAP_MAGIC, 4);
    write_u32(w, 4);
    ofp_put_name(&s, cfg->root->name);
    TRY(write_ofp_class(&s, cfg->root));
    if (cfg->rap_enum_count < 0 && cfg->enum_count == 0) return ARMA_OK; // stored without the count
    int64_t count = (int64_t)cfg->enum_count > cfg->rap_enum_count ? (int64_t)cfg->enum_count : cfg->rap_enum_count;
    write_u32(w, (uint32_t)count);
    for (size_t i = 0; i < cfg->enum_count; i++)
    {
        write_cstring(w, cfg->enums[i].name);
        write_i32(w, cfg->enums[i].value);
    }
    return ARMA_OK;
}

Arma_Error cfg_write_rap(const Config* cfg, const Cfg_Rap_Options* options, Arena* arena, uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    Cfg_Rap_Options none = {0};
    if (!options) options = &none;
    if (!cfg->root) return ARMA_ERR_INVALID_DATA;
    Arena scratch = {0};
    Writer w = writer_make(options->compressed ? &scratch : arena, 4096);
    Arma_Error err = options->ofp ? write_rap_ofp(&w, cfg, &scratch) : write_rap_arma(&w, cfg, &scratch);
    if (err == ARMA_OK)
    {
        if (options->compressed)
        {
            lzss_compress(arena, w.buf, w.len, LZSS_CHECKSUM_UNSIGNED, out, size);
        }
        else
        {
            *out = w.buf;
            *size = w.len;
        }
    }
    arena_free(&scratch);
    return err;
}
