#include "arma/wrp.h"

#include <string.h>

static unsigned log2_ceil(size_t n)
{
    unsigned l = 0;
    while (((size_t)1 << l) < n) l++;
    return l;
}

// The leaf block's shape for an element size: 2 x 2 bytes, 2 x 1 u16 or one u32.
static void leaf_logs(size_t elem_size, unsigned* lx, unsigned* ly)
{
    *lx = elem_size == 4 ? 0 : 1;
    *ly = elem_size == 1 ? 1 : 0;
}

// The side lengths of the square a tree covers.
static void tree_size(size_t size_x, size_t size_y, unsigned lx, unsigned ly, size_t* total_x, size_t* total_y)
{
    int levels_x = ((int)log2_ceil(size_x) - (int)lx + 1) / 2;
    int levels_y = ((int)log2_ceil(size_y) - (int)ly + 1) / 2;
    int levels = levels_x > levels_y ? levels_x : levels_y;
    if (levels < 0) levels = 0;
    *total_x = (size_t)1 << ((unsigned)levels * 2 + lx);
    *total_y = (size_t)1 << ((unsigned)levels * 2 + ly);
}

typedef struct Qt_Reader
{
    Reader* r;
    uint8_t* out;
    size_t elem;
    size_t size_x, size_y;
    unsigned lx, ly;
} Qt_Reader;

static void read_leaf(Qt_Reader* q, size_t x0, size_t y0, size_t w, size_t h)
{
    const uint8_t* b = reader_take(q->r, 4);
    if (!b) return;
    size_t mask_x = ((size_t)1 << q->lx) - 1, mask_y = ((size_t)1 << q->ly) - 1;
    size_t y_end = y0 + h < q->size_y ? y0 + h : q->size_y;
    size_t x_end = x0 + w < q->size_x ? x0 + w : q->size_x;
    for (size_t y = y0; y < y_end; y++)
    {
        uint8_t* row = q->out + y * q->size_x * q->elem;
        for (size_t x = x0; x < x_end; x++)
        {
            size_t i = ((y & mask_y) << q->lx) + (x & mask_x);
            memcpy(row + x * q->elem, b + i * q->elem, q->elem);
        }
    }
}

static void read_node(Qt_Reader* q, size_t x0, size_t y0, size_t w, size_t h, int depth)
{
    Reader* r = q->r;
    if (depth > 16 || w < 4 || h < 4)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return;
    }
    uint16_t mask = read_u16(r);
    size_t cw = w / 4, ch = h / 4;
    for (unsigned i = 0; i < 16; i++)
    {
        if (r->err != ARMA_OK) return;
        size_t cx = x0 + (i & 3) * cw, cy = y0 + (i >> 2) * ch;
        if (mask & (1u << i)) read_node(q, cx, cy, cw, ch, depth + 1);
        else read_leaf(q, cx, cy, cw, ch);
    }
}

void* wrp_read_quad_tree(Reader* r, size_t elem_size, size_t size_x, size_t size_y, Arena* arena)
{
    if (r->err != ARMA_OK) return NULL;
    if (size_x == 0 || size_y == 0 || size_x > (1u << 16) || size_y > (1u << 16))
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return NULL;
    }
    Qt_Reader q = {r, NULL, elem_size, size_x, size_y, 0, 0};
    leaf_logs(elem_size, &q.lx, &q.ly);
    size_t total_x, total_y;
    tree_size(size_x, size_y, q.lx, q.ly, &total_x, &total_y);
    q.out = arena_alloc(arena, size_x * size_y * elem_size);
    if (read_bool(r)) read_node(&q, 0, 0, total_x, total_y, 0);
    else read_leaf(&q, 0, 0, total_x, total_y);
    return r->err == ARMA_OK ? q.out : NULL;
}

static int scan_node(Reader* r, int depth)
{
    if (depth > 12)
    {
        reader_fail(r, ARMA_ERR_INVALID_DATA);
        return depth;
    }
    uint16_t mask = read_u16(r);
    int deepest = depth;
    for (unsigned i = 0; i < 16; i++)
    {
        if (r->err != ARMA_OK) break;
        if (mask & (1u << i))
        {
            int d = scan_node(r, depth + 1);
            if (d > deepest) deepest = d;
        }
        else reader_skip(r, 4);
    }
    return deepest;
}

uint8_t* wrp_read_quad_tree_natural(Reader* r, Arena* arena, size_t* side)
{
    *side = 0;
    if (r->err != ARMA_OK) return NULL;
    size_t start = r->pos;
    int depth = 0;
    if (read_bool(r)) depth = scan_node(r, 1);
    if (r->err != ARMA_OK) return NULL;
    r->pos = start;
    size_t s = (size_t)2 << (2 * depth);
    uint8_t* out = wrp_read_quad_tree(r, 1, s, s, arena);
    if (out) *side = s;
    return out;
}

// ---- writing ----

typedef struct Qt_Writer
{
    Writer* w;
    const uint8_t* grid;
    size_t elem;
    size_t size_x, size_y;
    uint32_t pad;
    unsigned lx, ly;
} Qt_Writer;

static uint32_t qt_at(const Qt_Writer* q, size_t x, size_t y)
{
    if (x >= q->size_x || y >= q->size_y) return q->pad;
    const uint8_t* p = q->grid + (y * q->size_x + x) * q->elem;
    switch (q->elem)
    {
    case 1: return p[0];
    case 2: return (uint32_t)p[0] | (uint32_t)p[1] << 8;
    default: return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    }
}

// Whether the block at (x0, y0) repeats over the whole region.
static bool uniform(const Qt_Writer* q, size_t x0, size_t y0, size_t w, size_t h)
{
    size_t mask_x = ((size_t)1 << q->lx) - 1, mask_y = ((size_t)1 << q->ly) - 1;
    for (size_t y = y0; y < y0 + h; y++)
    {
        for (size_t x = x0; x < x0 + w; x++)
        {
            if (qt_at(q, x, y) != qt_at(q, x0 + (x & mask_x), y0 + (y & mask_y))) return false;
        }
    }
    return true;
}

static void write_qt_leaf(const Qt_Writer* q, size_t x0, size_t y0)
{
    size_t n = 4 / q->elem;
    size_t bw = (size_t)1 << q->lx;
    for (size_t i = 0; i < n; i++)
    {
        uint32_t v = qt_at(q, x0 + i % bw, y0 + i / bw);
        switch (q->elem)
        {
        case 1: write_u8(q->w, (uint8_t)v); break;
        case 2: write_u16(q->w, (uint16_t)v); break;
        default: write_u32(q->w, v); break;
        }
    }
}

static void write_qt_node(const Qt_Writer* q, size_t x0, size_t y0, size_t w, size_t h)
{
    size_t cw = w / 4, ch = h / 4;
    bool leaf[16];
    uint16_t mask = 0;
    for (unsigned i = 0; i < 16; i++)
    {
        leaf[i] = uniform(q, x0 + (i & 3) * cw, y0 + (i >> 2) * ch, cw, ch);
        if (!leaf[i]) mask |= (uint16_t)(1u << i);
    }
    write_u16(q->w, mask);
    for (unsigned i = 0; i < 16; i++)
    {
        size_t cx = x0 + (i & 3) * cw, cy = y0 + (i >> 2) * ch;
        if (leaf[i]) write_qt_leaf(q, cx, cy);
        else write_qt_node(q, cx, cy, cw, ch);
    }
}

Arma_Error wrp_write_quad_tree(Writer* w, const void* grid, size_t elem_size, size_t size_x, size_t size_y, uint32_t pad)
{
    if (size_x == 0 || size_y == 0 || (elem_size != 1 && elem_size != 2 && elem_size != 4) || (!grid && size_x * size_y))
        return ARMA_ERR_INVALID_DATA;
    Qt_Writer q = {w, grid, elem_size, size_x, size_y, 0, 0, 0};
    // The pad as an element of this size.
    q.pad = elem_size == 4 ? pad : pad & ((1u << (8 * elem_size)) - 1);
    leaf_logs(elem_size, &q.lx, &q.ly);
    size_t total_x, total_y;
    tree_size(size_x, size_y, q.lx, q.ly, &total_x, &total_y);
    if (uniform(&q, 0, 0, total_x, total_y))
    {
        write_bool(w, false);
        write_qt_leaf(&q, 0, 0);
    }
    else
    {
        write_bool(w, true);
        write_qt_node(&q, 0, 0, total_x, total_y);
    }
    return ARMA_OK;
}
