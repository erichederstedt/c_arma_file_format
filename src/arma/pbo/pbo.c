#include "arma/pbo.h"

#include "utils/fs.h"
#include "utils/sha1.h"

#include <stdlib.h>
#include <string.h>

static Pbo_Entry read_entry_header(Reader* r)
{
    Pbo_Entry e = {0};
    e.name = read_cstring(r);
    e.method = read_u32(r);
    e.original_size = read_u32(r);
    e.reserved = read_u32(r);
    e.timestamp = read_u32(r);
    e.data_size = read_u32(r);
    return e;
}

// After the properties of an EBO the header is ciphertext; a real entry name is printable text.
static bool looks_encrypted(const Reader* r)
{
    for (size_t i = r->pos; i < r->len; i++)
    {
        uint8_t c = r->data[i];
        if (c == 0) return false; // a (possibly empty) name terminated cleanly
        if (c < 0x20 || c >= 0x7f) return true;
        if (i - r->pos > 1024) return true;
    }
    return true;
}

static char normalize_char(char c)
{
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    if (c == '/') return '\\';
    return c;
}

String_View pbo_normalize_path(Arena* arena, String_View path)
{
    char* b = (char*)arena_alloc_raw(arena, path.length + 1);
    for (size_t i = 0; i < path.length; i++) b[i] = normalize_char(path.buffer[i]);
    b[path.length] = 0;
    return string_view(b, path.length);
}

static int lookup_compare(const void* a, const void* b)
{
    const Pbo_Lookup* x = (const Pbo_Lookup*)a;
    const Pbo_Lookup* y = (const Pbo_Lookup*)b;
    int c = sv_compare(x->key, y->key);
    if (c != 0) return c;
    return x->index < y->index ? -1 : x->index > y->index;
}

static void build_lookup(Arena* arena, Pbo* p)
{
    if (p->entry_count == 0) return;
    Pbo_Lookup* all = ARENA_ARRAY(arena, Pbo_Lookup, p->entry_count);
    for (size_t i = 0; i < p->entry_count; i++)
    {
        all[i].key = pbo_normalize_path(arena, p->entries[i].name);
        all[i].index = i;
    }
    qsort(all, p->entry_count, sizeof(*all), lookup_compare);
    // Duplicate names exist in the wild; the first one wins, like the game.
    size_t n = 0;
    for (size_t i = 0; i < p->entry_count; i++)
    {
        if (n > 0 && sv_eq(all[n - 1].key, all[i].key)) continue;
        all[n++] = all[i];
    }
    p->lookup = all;
    p->lookup_count = n;
}

Arma_Error pbo_load(Arena* arena, uint8_t* data, size_t size, Pbo* out)
{
    memset(out, 0, sizeof(*out));
    Pbo p = {0};
    p.data = data;
    p.size = size;
    size_t property_cap = 0, entry_cap = 0;

    Reader r = reader_make(data, size);
    bool first = true;
    for (;;)
    {
        Pbo_Entry e = read_entry_header(&r);
        if (r.err != ARMA_OK) return r.err;
        if (e.name.length == 0)
        {
            if (first && e.method == PBO_METHOD_PRODUCT)
            {
                p.product_entry = e;
                p.has_product_entry = true;
                for (;;)
                {
                    String_View key = read_cstring(&r);
                    if (r.err != ARMA_OK) return r.err;
                    if (key.length == 0) break;
                    String_View value = read_cstring(&r);
                    if (r.err != ARMA_OK) return r.err;
                    Pbo_Property* prop = ARRAY_PUSH(arena, p.properties, p.property_count, property_cap);
                    prop->key = key;
                    prop->value = value;
                }
                first = false;
                if (looks_encrypted(&r))
                {
                    p.encrypted = true;
                    p.header_size = r.pos;
                    *out = p;
                    return ARMA_OK;
                }
                continue;
            }
            p.terminator = e;
            break;
        }
        first = false;
        *ARRAY_PUSH(arena, p.entries, p.entry_count, entry_cap) = e;
    }
    p.header_size = r.pos;

    // Data follows the header in entry order.
    size_t pos = p.header_size;
    for (size_t i = 0; i < p.entry_count; i++)
    {
        p.entries[i].data_offset = pos;
        pos += p.entries[i].data_size;
    }
    if (pos > size)
    {
        if (p.property_count > 0)
        {
            p.encrypted = true;
            p.entry_count = 0;
            *out = p;
            return ARMA_OK;
        }
        return ARMA_ERR_UNEXPECTED_EOF;
    }
    p.data_end = pos;

    // Arma PBOs: 0 byte then 20-byte SHA1. OFP: Elite: 0 byte then a u32 checksum.
    if (size - pos >= 21 && data[pos] == 0)
    {
        memcpy(p.hash, data + pos + 1, 20);
        p.has_hash = true;
    }
    else if (size - pos == 5 && data[pos] == 0)
    {
        p.has_elite_checksum = true;
        p.elite_checksum = (uint32_t)data[pos + 1] | (uint32_t)data[pos + 2] << 8 | (uint32_t)data[pos + 3] << 16 |
                           (uint32_t)data[pos + 4] << 24;
    }

    // An EBO whose ciphertext happens to parse as an empty header: the entries do not account for the file.
    if (p.property_count > 0 && size != pos && size != pos + 21 && size != pos + 5)
    {
        p.encrypted = true;
        p.has_hash = false;
        p.entry_count = 0;
        *out = p;
        return ARMA_OK;
    }

    build_lookup(arena, &p);
    *out = p;
    return ARMA_OK;
}

Arma_Error pbo_open(Arena* arena, const char* path, Pbo* out)
{
    memset(out, 0, sizeof(*out));
    uint8_t* data;
    size_t size;
    unsigned long e = fs_map_file(path, &data, &size);
    if (e == 2 || e == 3) return ARMA_ERR_NOT_FOUND; // ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND
    if (e != 0) return ARMA_ERR_IO;
    Arma_Error err = pbo_load(arena, data, size, out);
    if (err != ARMA_OK)
    {
        fs_unmap_file(data);
        memset(out, 0, sizeof(*out));
        return err;
    }
    out->mapped = true;
    return ARMA_OK;
}

void pbo_close(Pbo* p)
{
    if (p->mapped) fs_unmap_file(p->data);
    memset(p, 0, sizeof(*p));
}

bool pbo_property(const Pbo* p, const char* key, String_View* value)
{
    String_View k = string_view_s((char*)key);
    for (size_t i = 0; i < p->property_count; i++)
    {
        if (sv_eq_fold(p->properties[i].key, k))
        {
            if (value) *value = p->properties[i].value;
            return true;
        }
    }
    if (value) *value = SV_NULL;
    return false;
}

String_View pbo_prefix(const Pbo* p)
{
    String_View v;
    pbo_property(p, "prefix", &v);
    return v;
}

Pbo_Entry* pbo_find_normalized(const Pbo* p, String_View key)
{
    size_t lo = 0, hi = p->lookup_count;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        int c = sv_compare(p->lookup[mid].key, key);
        if (c == 0) return &p->entries[p->lookup[mid].index];
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

// Normalises into `buf` when it fits, else into a malloc'd buffer the caller frees (returned in `heap`).
static String_View normalize_temp(String_View s, char* buf, size_t cap, char** heap)
{
    char* b = buf;
    *heap = NULL;
    if (s.length > cap)
    {
        b = *heap = (char*)malloc(s.length);
        if (!b) abort();
    }
    for (size_t i = 0; i < s.length; i++) b[i] = normalize_char(s.buffer[i]);
    return string_view(b, s.length);
}

Pbo_Entry* pbo_find(const Pbo* p, String_View path)
{
    char buf[512], pbuf[256];
    char *heap, *pheap;
    String_View key = normalize_temp(path, buf, sizeof(buf), &heap);
    while (key.length > 0 && key.buffer[0] == '\\') key = sv_from(key, 1);
    Pbo_Entry* e = pbo_find_normalized(p, key);
    if (!e)
    {
        String_View pre = normalize_temp(pbo_prefix(p), pbuf, sizeof(pbuf), &pheap);
        while (pre.length > 0 && pre.buffer[0] == '\\') pre = sv_from(pre, 1);
        while (pre.length > 0 && pre.buffer[pre.length - 1] == '\\') pre.length--;
        if (pre.length > 0 && key.length > pre.length && sv_starts_with(key, pre) && key.buffer[pre.length] == '\\')
        {
            e = pbo_find_normalized(p, sv_from(key, pre.length + 1));
        }
        free(pheap);
    }
    free(heap);
    return e;
}

bool pbo_is_compressed(const Pbo_Entry* e)
{
    return e->method == PBO_METHOD_COMPRESSED && e->data_size > 0 && e->original_size != e->data_size;
}

uint8_t* pbo_entry_bytes(const Pbo* p, const Pbo_Entry* e)
{
    return p->data + e->data_offset;
}

Arma_Error pbo_read_entry(const Pbo* p, const Pbo_Entry* e, Arena* arena, uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    if (p->encrypted || e->method == PBO_METHOD_ENCRYPTED) return ARMA_ERR_ENCRYPTED;
    uint8_t* raw = pbo_entry_bytes(p, e);
    if (pbo_is_compressed(e))
    {
        size_t consumed;
        TRY(lzss_decompress(arena, raw, e->data_size, e->original_size, LZSS_CHECKSUM_UNSIGNED, out, &consumed));
        *size = e->original_size;
        return ARMA_OK;
    }
    *out = (uint8_t*)arena_copy(arena, raw, e->data_size);
    *size = e->data_size;
    return ARMA_OK;
}

Arma_Error pbo_read_file(const Pbo* p, String_View path, Arena* arena, uint8_t** out, size_t* size)
{
    *out = NULL;
    *size = 0;
    Pbo_Entry* e = pbo_find(p, path);
    if (!e) return ARMA_ERR_NOT_FOUND;
    return pbo_read_entry(p, e, arena, out, size);
}

bool pbo_verify_hash(const Pbo* p)
{
    if (!p->has_hash) return false;
    uint8_t digest[SHA1_DIGEST_SIZE];
    sha1(p->data, p->data_end, digest);
    return memcmp(digest, p->hash, 20) == 0;
}
