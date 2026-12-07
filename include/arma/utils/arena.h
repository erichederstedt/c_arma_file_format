/* Arena allocator: everything a loaded file owns comes from one arena and goes with one `arena_free`. */

#ifndef ARENA_H
#define ARENA_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct Arena_Block Arena_Block;

/*
Allocations come from blocks of `block_size` bytes (64 KiB if 0). An allocation bigger than a quarter of a block
gets a block of its own, so that `arena_realloc` can grow it in place (big buffers, growing arrays) instead of
copying. Memory is returned zeroed (`arena_alloc_raw` skips that) and aligned to 16 bytes.

A zero `Arena` is ready to use. Allocation failures abort: callers do not check for NULL.
*/
typedef struct Arena
{
    Arena_Block* current; // the block small allocations come from
    Arena_Block* first;   // all blocks, linked through `next`
    size_t block_size;
    size_t total;         // bytes requested from the system
} Arena;

void* arena_alloc(Arena* arena, size_t size);
void* arena_alloc_raw(Arena* arena, size_t size);

// Grows (or shrinks) an allocation, keeping its contents. `old` may be NULL. New bytes are zeroed.
void* arena_realloc(Arena* arena, void* old, size_t old_size, size_t new_size);

void* arena_copy(Arena* arena, const void* data, size_t size);
char* arena_strndup(Arena* arena, const char* s, size_t length); // NUL-terminated copy
char* arena_strdup(Arena* arena, const char* s);
char* arena_printf(Arena* arena, const char* format, ...);

// Frees everything but the first block, which is kept for reuse.
void arena_clear(Arena* arena);
// Frees everything.
void arena_free(Arena* arena);

#define ARENA_NEW(arena, T) ((T*)arena_alloc((arena), sizeof(T)))
#define ARENA_ARRAY(arena, T, n) ((T*)arena_alloc((arena), sizeof(T) * (size_t)(n)))

/*
Growable arrays: a pointer, a count and a capacity, all plain variables or fields.

    Thing* items = NULL; size_t count = 0, cap = 0;
    *ARRAY_PUSH(arena, items, count, cap) = thing;   // the new slot is zeroed

`arena_grow` makes room for `needed` elements, at least doubling the capacity.
*/
void arena_grow(Arena* arena, void** data, size_t* cap, size_t needed, size_t elem_size);

#define ARRAY_RESERVE(arena, data, cap, needed) \
    arena_grow((arena), (void**)&(data), &(cap), (needed), sizeof(*(data)))
#define ARRAY_PUSH(arena, data, count, cap) \
    (ARRAY_RESERVE(arena, data, cap, (count) + 1), memset(&(data)[(count)], 0, sizeof(*(data))), &(data)[(count)++])

#endif // ARENA_H
