#include "arma/pbo.h"

#include "utils/sha1.h"

#include <string.h>

static void write_entry_header(Writer* w, const Pbo_Entry* e)
{
    write_cstring(w, e->name);
    write_u32(w, e->method);
    write_u32(w, e->original_size);
    write_u32(w, e->reserved);
    write_u32(w, e->timestamp);
    write_u32(w, e->data_size);
}

static void write_properties(Writer* w, const Pbo_Property* props, size_t count)
{
    for (size_t i = 0; i < count; i++)
    {
        write_cstring(w, props[i].key);
        write_cstring(w, props[i].value);
    }
    write_u8(w, 0);
}

// Appends the 0 byte and the SHA1 of everything written so far.
static void finish_hash(Writer* w)
{
    uint8_t digest[SHA1_DIGEST_SIZE];
    sha1(w->buf, w->len, digest);
    write_u8(w, 0);
    write_bytes(w, digest, sizeof(digest));
}

static void write_header(const Pbo* p, Writer* w)
{
    if (p->has_product_entry)
    {
        write_entry_header(w, &p->product_entry);
        write_properties(w, p->properties, p->property_count);
    }
    for (size_t i = 0; i < p->entry_count; i++) write_entry_header(w, &p->entries[i]);
    write_entry_header(w, &p->terminator);
}

Arma_Error pbo_write_header(const Pbo* p, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, p->header_size);
    write_header(p, &w);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error pbo_save(const Pbo* p, Arena* arena, uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    if (p->encrypted) return ARMA_ERR_ENCRYPTED;
    size_t total = p->header_size + 21;
    for (size_t i = 0; i < p->entry_count; i++) total += p->entries[i].data_size;
    Writer w = writer_make(arena, total);
    write_header(p, &w);
    for (size_t i = 0; i < p->entry_count; i++) write_bytes(&w, pbo_entry_bytes(p, &p->entries[i]), p->entries[i].data_size);
    if (p->has_hash)
    {
        finish_hash(&w);
    }
    else if (p->has_elite_checksum)
    {
        write_u8(&w, 0);
        write_u32(&w, p->elite_checksum);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error pbo_pack(const Pbo_Pack_File* files, size_t count, const Pbo_Pack_Options* options, Arena* arena,
                    uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    Pbo_Pack_Options none = {0};
    if (!options) options = &none;
    Arena scratch = {0};
    const uint8_t** stored = ARENA_ARRAY(&scratch, const uint8_t*, count + 1);
    size_t* stored_size = ARENA_ARRAY(&scratch, size_t, count + 1);
    size_t total = 64;
    for (size_t i = 0; i < count; i++)
    {
        const Pbo_Pack_File* f = &files[i];
        if (f->name.length == 0 || memchr(f->name.buffer, 0, f->name.length))
        {
            arena_free(&scratch);
            return ARMA_ERR_INVALID_DATA;
        }
        stored[i] = f->data;
        stored_size[i] = f->size;
        if (f->compress && f->size > 0)
        {
            uint8_t* packed;
            size_t packed_size;
            lzss_compress(&scratch, f->data, f->size, LZSS_CHECKSUM_UNSIGNED, &packed, &packed_size);
            // Kept only when smaller: equal sizes would read as stored data.
            if (packed_size < f->size)
            {
                stored[i] = packed;
                stored_size[i] = packed_size;
            }
        }
        total += f->name.length + 21 + stored_size[i];
    }
    for (size_t i = 0; i < options->property_count; i++)
    {
        total += options->properties[i].key.length + options->properties[i].value.length + 2;
    }

    Writer w = writer_make(arena, total + 21);
    if (options->property_count > 0)
    {
        Pbo_Entry product = {0};
        product.method = PBO_METHOD_PRODUCT;
        write_entry_header(&w, &product);
        write_properties(&w, options->properties, options->property_count);
    }
    for (size_t i = 0; i < count; i++)
    {
        Pbo_Entry e = {0};
        e.name = files[i].name;
        e.timestamp = files[i].timestamp;
        e.data_size = (uint32_t)stored_size[i];
        if (stored_size[i] != files[i].size)
        {
            e.method = PBO_METHOD_COMPRESSED;
            e.original_size = (uint32_t)files[i].size;
        }
        write_entry_header(&w, &e);
    }
    Pbo_Entry terminator = {0};
    write_entry_header(&w, &terminator);
    for (size_t i = 0; i < count; i++) write_bytes(&w, stored[i], stored_size[i]);
    if (options->hash) finish_hash(&w);
    arena_free(&scratch);
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}
