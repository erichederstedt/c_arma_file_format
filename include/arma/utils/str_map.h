/*
A hash map from strings to `size_t`, in an arena (open addressing, linear probing). Keys are copied in.

    Str_Map m = {0};
    m.arena = &arena;
    str_map_set(&m, SV("name"), 3);
    size_t v;
    if (str_map_get(&m, SV("name"), &v)) ...
    str_map_remove(&m, SV("name"));
*/

#ifndef STR_MAP_H
#define STR_MAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "arma/utils/arena.h"
#include "arma/utils/string_view.h"

typedef struct Str_Map_Slot
{
    String_View key;
    size_t value;
    uint32_t hash;
    uint8_t state; // 0 empty, 1 used, 2 removed
} Str_Map_Slot;

typedef struct Str_Map
{
    Arena* arena;
    Str_Map_Slot* slots;
    size_t cap;   // a power of two, or 0
    size_t count; // live keys
    size_t used;  // live and removed slots
} Str_Map;

bool str_map_get(const Str_Map* m, String_View key, size_t* value);
// Inserts or replaces.
void str_map_set(Str_Map* m, String_View key, size_t value);
bool str_map_remove(Str_Map* m, String_View key);
void str_map_clear(Str_Map* m);

#endif // STR_MAP_H
