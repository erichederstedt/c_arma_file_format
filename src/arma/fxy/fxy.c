#include "arma/fxy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int compare_index(const void* a, const void* b)
{
    const Fxy_Index_Entry* x = (const Fxy_Index_Entry*)a;
    const Fxy_Index_Entry* y = (const Fxy_Index_Entry*)b;
    if (x->code != y->code) return x->code < y->code ? -1 : 1;
    return x->glyph < y->glyph ? -1 : x->glyph > y->glyph ? 1 : 0;
}

void fxy_rebuild_index(Fxy_Font* f)
{
    f->index = ARENA_ARRAY(f->arena, Fxy_Index_Entry, f->glyph_count + 1);
    for (size_t i = 0; i < f->glyph_count; i++)
    {
        f->index[i].code = f->glyphs[i].code;
        f->index[i].glyph = i;
    }
    qsort(f->index, f->glyph_count, sizeof(Fxy_Index_Entry), compare_index);
    // Keep the first glyph of each code.
    size_t n = 0;
    for (size_t i = 0; i < f->glyph_count; i++)
    {
        if (n > 0 && f->index[n - 1].code == f->index[i].code) continue;
        f->index[n++] = f->index[i];
    }
    f->index_count = n;
}

static Fxy_Glyph* push_glyph(Fxy_Font* f)
{
    return ARRAY_PUSH(f->arena, f->glyphs, f->glyph_count, f->glyph_cap);
}

Arma_Error fxy_load(Arena* arena, const uint8_t* data, size_t size, Fxy_Font* out)
{
    memset(out, 0, sizeof(*out));
    Fxy_Font f;
    memset(&f, 0, sizeof(f));
    f.arena = arena;
    Reader r = reader_make((uint8_t*)data, size);

    if (!reader_peek_magic(&r, "BIFo"))
    {
        f.version = FXY_OFP;
        if (size == 0 || size % 12 != 0) return ARMA_ERR_BAD_MAGIC;
        ARRAY_RESERVE(arena, f.glyphs, f.glyph_cap, size / 12);
        while (!reader_at_end(&r))
        {
            Fxy_Glyph g;
            memset(&g, 0, sizeof(g));
            g.code = (uint32_t)read_u16(&r) + FXY_CODE_BASE;
            g.page = read_u16(&r);
            g.x = read_u16(&r);
            g.y = read_u16(&r);
            g.width = read_u16(&r);
            g.height = read_u16(&r);
            g.advance = g.width;
            if (g.page == 0 || g.page > 255 || (f.glyph_count > 0 && g.code <= f.glyphs[f.glyph_count - 1].code))
            {
                return ARMA_ERR_BAD_MAGIC;
            }
            *push_glyph(&f) = g;
        }
        TRY(r.err);
        fxy_rebuild_index(&f);
        *out = f;
        return ARMA_OK;
    }

    reader_skip(&r, 4);
    uint32_t version = read_u32(&r);
    TRY(r.err);
    if (version == FXY_VERSION_1)
    {
        f.version = FXY_V1;
        if (reader_remaining(&r) % 14 != 0) return ARMA_ERR_UNEXPECTED_EOF;
        ARRAY_RESERVE(arena, f.glyphs, f.glyph_cap, reader_remaining(&r) / 14);
        while (!reader_at_end(&r))
        {
            Fxy_Glyph* g = push_glyph(&f);
            g->code = (uint32_t)read_u16(&r) + FXY_CODE_BASE;
            g->page = read_u16(&r);
            g->x = read_u16(&r);
            g->y = read_u16(&r);
            g->width = read_u16(&r);
            g->height = read_u16(&r);
            g->advance = read_u16(&r);
        }
    }
    else if (version == FXY_VERSION_2)
    {
        f.version = FXY_V2;
        while (!reader_at_end(&r))
        {
            Fxy_Page p;
            memset(&p, 0, sizeof(p));
            p.page = read_u16(&r);
            p.height = read_i32(&r);
            p.ascent = read_i32(&r);
            p.first_kerning = f.kerning_count;
            p.kerning_count = read_count(&r, 8);
            TRY(r.err);
            for (size_t i = 0; i < p.kerning_count; i++)
            {
                Fxy_Kerning* k = ARRAY_PUSH(arena, f.kerning, f.kerning_count, f.kerning_cap);
                k->first = read_u16(&r);
                k->second = read_u16(&r);
                k->amount = read_i32(&r);
            }
            p.first_glyph = f.glyph_count;
            p.glyph_count = read_count(&r, 22);
            TRY(r.err);
            for (size_t i = 0; i < p.glyph_count; i++)
            {
                Fxy_Glyph* g = push_glyph(&f);
                g->code = read_u16(&r);
                g->page = p.page;
                g->x = read_u16(&r);
                g->y = read_u16(&r);
                g->width = read_u16(&r);
                g->height = read_u16(&r);
                g->x_offset = read_i32(&r);
                g->y_offset = read_i32(&r);
                g->advance = read_i32(&r);
            }
            TRY(r.err);
            *ARRAY_PUSH(arena, f.pages, f.page_count, f.page_cap) = p;
        }
    }
    else
    {
        return ARMA_ERR_UNSUPPORTED_VERSION;
    }
    TRY(r.err);
    fxy_rebuild_index(&f);
    *out = f;
    return ARMA_OK;
}

Arma_Error fxy_load_file(Arena* arena, const char* path, Fxy_Font* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return fxy_load(arena, data, size, out);
}

Fxy_Glyph* fxy_find(const Fxy_Font* f, uint32_t code)
{
    size_t lo = 0, hi = f->index_count;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        if (f->index[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    if (lo < f->index_count && f->index[lo].code == code) return &f->glyphs[f->index[lo].glyph];
    return NULL;
}

int32_t fxy_kerning(const Fxy_Font* f, uint32_t first, uint32_t second)
{
    for (size_t i = 0; i < f->kerning_count; i++)
    {
        if (f->kerning[i].first == first && f->kerning[i].second == second) return f->kerning[i].amount;
    }
    return 0;
}

bool fxy_metrics(const Fxy_Font* f, int32_t* height, int32_t* ascent)
{
    *height = 0;
    *ascent = 0;
    if (f->page_count == 0) return false;
    *height = f->pages[0].height;
    *ascent = f->pages[0].ascent;
    return true;
}

int fxy_page_count(const Fxy_Font* f)
{
    int n = 0;
    for (size_t i = 0; i < f->glyph_count; i++)
    {
        if (f->glyphs[i].page > n) n = f->glyphs[i].page;
    }
    return n;
}

char* fxy_texture_path(Arena* arena, String_View fxy_path, int page)
{
    String_View base = fxy_path;
    if (sv_ends_with_fold(base, SV(".fxy"))) base.length -= 4;
    int n = snprintf(NULL, 0, SV_FMT "-%02d.paa", SV_ARG(base), page);
    char* s = (char*)arena_alloc(arena, (size_t)n + 1);
    snprintf(s, (size_t)n + 1, SV_FMT "-%02d.paa", SV_ARG(base), page);
    return s;
}

// ---- writing ----

Arma_Error fxy_save(const Fxy_Font* f, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 16 + f->glyph_count * 22 + f->kerning_count * 8);
    if (f->version == FXY_OFP || f->version == FXY_V1)
    {
        if (f->version == FXY_V1)
        {
            write_bytes(&w, "BIFo", 4);
            write_u32(&w, FXY_VERSION_1);
        }
        for (size_t i = 0; i < f->glyph_count; i++)
        {
            const Fxy_Glyph* g = &f->glyphs[i];
            if (g->code < FXY_CODE_BASE || g->code - FXY_CODE_BASE > 0xFFFF) return ARMA_ERR_INVALID_DATA;
            write_u16(&w, (uint16_t)(g->code - FXY_CODE_BASE));
            write_u16(&w, g->page);
            write_u16(&w, g->x);
            write_u16(&w, g->y);
            write_u16(&w, g->width);
            write_u16(&w, g->height);
            if (f->version == FXY_V1) write_u16(&w, (uint16_t)g->advance);
        }
    }
    else
    {
        write_bytes(&w, "BIFo", 4);
        write_u32(&w, FXY_VERSION_2);
        size_t glyphs = 0, kernings = 0;
        for (size_t pi = 0; pi < f->page_count; pi++)
        {
            const Fxy_Page* p = &f->pages[pi];
            if (p->first_glyph + p->glyph_count > f->glyph_count || p->first_kerning + p->kerning_count > f->kerning_count)
            {
                return ARMA_ERR_INVALID_DATA;
            }
            write_u16(&w, p->page);
            write_i32(&w, p->height);
            write_i32(&w, p->ascent);
            write_u32(&w, (uint32_t)p->kerning_count);
            for (size_t i = 0; i < p->kerning_count; i++)
            {
                const Fxy_Kerning* k = &f->kerning[p->first_kerning + i];
                write_u16(&w, k->first);
                write_u16(&w, k->second);
                write_i32(&w, k->amount);
            }
            write_u32(&w, (uint32_t)p->glyph_count);
            for (size_t i = 0; i < p->glyph_count; i++)
            {
                const Fxy_Glyph* g = &f->glyphs[p->first_glyph + i];
                if (g->code > 0xFFFF) return ARMA_ERR_INVALID_DATA;
                write_u16(&w, (uint16_t)g->code);
                write_u16(&w, g->x);
                write_u16(&w, g->y);
                write_u16(&w, g->width);
                write_u16(&w, g->height);
                write_i32(&w, g->x_offset);
                write_i32(&w, g->y_offset);
                write_i32(&w, g->advance);
            }
            glyphs += p->glyph_count;
            kernings += p->kerning_count;
        }
        // Every glyph and pair must be on some page.
        if (glyphs != f->glyph_count || kernings != f->kerning_count) return ARMA_ERR_INVALID_DATA;
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

Arma_Error fxy_rebuild_pages(Fxy_Font* f, int32_t height, int32_t ascent)
{
    if (f->glyph_count == 0) return ARMA_ERR_INVALID_DATA;
    // The pages in use, sorted.
    uint16_t* page_list = ARENA_ARRAY(f->arena, uint16_t, f->glyph_count);
    size_t page_n = 0;
    for (size_t i = 0; i < f->glyph_count; i++)
    {
        bool found = false;
        for (size_t k = 0; k < page_n; k++)
        {
            if (page_list[k] == f->glyphs[i].page)
            {
                found = true;
                break;
            }
        }
        if (!found) page_list[page_n++] = f->glyphs[i].page;
    }
    for (size_t i = 1; i < page_n; i++)
    {
        for (size_t j = i; j > 0 && page_list[j] < page_list[j - 1]; j--)
        {
            uint16_t t = page_list[j];
            page_list[j] = page_list[j - 1];
            page_list[j - 1] = t;
        }
    }
    // The page of each kerning pair: that of the first glyph of its first character, else the first page.
    fxy_rebuild_index(f);
    uint16_t* kerning_page = ARENA_ARRAY(f->arena, uint16_t, f->kerning_count + 1);
    for (size_t i = 0; i < f->kerning_count; i++)
    {
        Fxy_Glyph* g = fxy_find(f, f->kerning[i].first);
        kerning_page[i] = g ? g->page : page_list[0];
    }
    Fxy_Glyph* glyphs = ARENA_ARRAY(f->arena, Fxy_Glyph, f->glyph_count);
    Fxy_Kerning* kerning = ARENA_ARRAY(f->arena, Fxy_Kerning, f->kerning_count + 1);
    size_t gn = 0, kn = 0;
    f->page_count = 0;
    for (size_t pi = 0; pi < page_n; pi++)
    {
        uint16_t page = page_list[pi];
        Fxy_Page p;
        memset(&p, 0, sizeof(p));
        p.page = page;
        p.height = height;
        p.ascent = ascent;
        p.first_glyph = gn;
        p.first_kerning = kn;
        for (size_t i = 0; i < f->glyph_count; i++)
        {
            if (f->glyphs[i].page == page) glyphs[gn++] = f->glyphs[i];
        }
        for (size_t i = 0; i < f->kerning_count; i++)
        {
            if (kerning_page[i] == page) kerning[kn++] = f->kerning[i];
        }
        p.glyph_count = gn - p.first_glyph;
        p.kerning_count = kn - p.first_kerning;
        *ARRAY_PUSH(f->arena, f->pages, f->page_count, f->page_cap) = p;
    }
    memcpy(f->glyphs, glyphs, sizeof(Fxy_Glyph) * f->glyph_count);
    if (f->kerning_count) memcpy(f->kerning, kerning, sizeof(Fxy_Kerning) * f->kerning_count);
    f->version = FXY_V2;
    fxy_rebuild_index(f);
    return ARMA_OK;
}
