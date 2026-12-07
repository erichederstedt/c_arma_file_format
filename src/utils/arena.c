#include "arma/utils/arena.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARENA_ALIGN 16
#define ARENA_DEFAULT_BLOCK (64 * 1024)

struct Arena_Block
{
    Arena_Block* next;
    Arena_Block* prev;
    size_t size;    // bytes of data after the header
    size_t used;
    int dedicated;  // holds one big allocation
    int pad;
};

// The header is padded to the alignment so the data after it stays aligned.
#define BLOCK_HEADER ((sizeof(Arena_Block) + ARENA_ALIGN - 1) & ~(size_t)(ARENA_ALIGN - 1))
#define BLOCK_DATA(b) ((uint8_t*)(b) + BLOCK_HEADER)

static void arena_out_of_memory(size_t size)
{
    fprintf(stderr, "arena: out of memory allocating %zu bytes\n", size);
    abort();
}

static size_t align_up(size_t n)
{
    return (n + ARENA_ALIGN - 1) & ~(size_t)(ARENA_ALIGN - 1);
}

static Arena_Block* block_new(Arena* arena, size_t size, int dedicated)
{
    Arena_Block* b = (Arena_Block*)malloc(BLOCK_HEADER + size);
    if (!b) arena_out_of_memory(size);
    b->size = size;
    b->used = 0;
    b->dedicated = dedicated;
    b->prev = NULL;
    b->next = arena->first;
    if (arena->first) arena->first->prev = b;
    arena->first = b;
    arena->total += size;
    return b;
}

void* arena_alloc_raw(Arena* arena, size_t size)
{
    if (arena->block_size == 0) arena->block_size = ARENA_DEFAULT_BLOCK;
    size_t n = align_up(size ? size : 1);
    if (n > arena->block_size / 4)
    {
        Arena_Block* b = block_new(arena, n, 1);
        b->used = n;
        return BLOCK_DATA(b);
    }
    Arena_Block* cur = arena->current;
    if (!cur || cur->size - cur->used < n)
    {
        cur = block_new(arena, arena->block_size, 0);
        arena->current = cur;
    }
    void* p = BLOCK_DATA(cur) + cur->used;
    cur->used += n;
    return p;
}

void* arena_alloc(Arena* arena, size_t size)
{
    void* p = arena_alloc_raw(arena, size);
    memset(p, 0, size ? size : 1);
    return p;
}

// The block whose data starts at `p`, if `p` is a dedicated allocation.
static Arena_Block* dedicated_block_of(Arena* arena, void* p)
{
    for (Arena_Block* b = arena->first; b; b = b->next)
    {
        if (b->dedicated && BLOCK_DATA(b) == (uint8_t*)p) return b;
    }
    return NULL;
}

void* arena_realloc(Arena* arena, void* old, size_t old_size, size_t new_size)
{
    if (!old) return arena_alloc(arena, new_size);
    if (new_size <= old_size) return old;
    if (arena->block_size == 0) arena->block_size = ARENA_DEFAULT_BLOCK;

    // The last allocation of the current block grows in place while the block has room.
    Arena_Block* cur = arena->current;
    if (cur && (uint8_t*)old + align_up(old_size) == BLOCK_DATA(cur) + cur->used)
    {
        size_t extra = align_up(new_size) - align_up(old_size);
        if (cur->size - cur->used >= extra)
        {
            cur->used += extra;
            memset((uint8_t*)old + old_size, 0, new_size - old_size);
            return old;
        }
    }

    // A dedicated block is reallocated as a whole.
    Arena_Block* b = align_up(old_size) > arena->block_size / 4 ? dedicated_block_of(arena, old) : NULL;
    if (b)
    {
        size_t n = align_up(new_size);
        Arena_Block* nb = (Arena_Block*)realloc(b, BLOCK_HEADER + n);
        if (!nb) arena_out_of_memory(new_size);
        arena->total += n - nb->size;
        nb->size = n;
        nb->used = n;
        if (nb->prev) nb->prev->next = nb; else arena->first = nb;
        if (nb->next) nb->next->prev = nb;
        memset(BLOCK_DATA(nb) + old_size, 0, new_size - old_size);
        return BLOCK_DATA(nb);
    }

    void* p = arena_alloc_raw(arena, new_size);
    memcpy(p, old, old_size);
    memset((uint8_t*)p + old_size, 0, new_size - old_size);
    return p;
}

void arena_grow(Arena* arena, void** data, size_t* cap, size_t needed, size_t elem_size)
{
    if (needed <= *cap) return;
    size_t new_cap = *cap ? *cap * 2 : 8;
    if (new_cap < needed) new_cap = needed;
    *data = arena_realloc(arena, *data, *cap * elem_size, new_cap * elem_size);
    *cap = new_cap;
}

void* arena_copy(Arena* arena, const void* data, size_t size)
{
    void* p = arena_alloc_raw(arena, size);
    if (size) memcpy(p, data, size);
    return p;
}

char* arena_strndup(Arena* arena, const char* s, size_t length)
{
    char* p = (char*)arena_alloc_raw(arena, length + 1);
    if (length) memcpy(p, s, length);
    p[length] = 0;
    return p;
}

char* arena_strdup(Arena* arena, const char* s)
{
    return arena_strndup(arena, s, strlen(s));
}

char* arena_printf(Arena* arena, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (n < 0) n = 0;
    char* p = (char*)arena_alloc_raw(arena, (size_t)n + 1);
    va_start(args, format);
    vsnprintf(p, (size_t)n + 1, format, args);
    va_end(args);
    return p;
}

void arena_clear(Arena* arena)
{
    // Keep one ordinary block (the current one), free the rest.
    Arena_Block* keep = arena->current;
    Arena_Block* b = arena->first;
    while (b)
    {
        Arena_Block* next = b->next;
        if (b != keep) free(b);
        b = next;
    }
    arena->first = keep;
    arena->total = 0;
    if (keep)
    {
        keep->next = keep->prev = NULL;
        keep->used = 0;
        arena->total = keep->size;
    }
}

void arena_free(Arena* arena)
{
    Arena_Block* b = arena->first;
    while (b)
    {
        Arena_Block* next = b->next;
        free(b);
        b = next;
    }
    arena->first = arena->current = NULL;
    arena->total = 0;
}
