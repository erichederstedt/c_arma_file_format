#include "arma/utils/str_map.h"

#include <string.h>

static uint32_t str_hash(String_View s)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < s.length; i++)
    {
        h ^= (uint8_t)s.buffer[i];
        h *= 16777619u;
    }
    return h;
}

// The slot holding `key`, or NULL.
static Str_Map_Slot* find_slot(const Str_Map* m, String_View key, uint32_t h)
{
    if (m->cap == 0) return NULL;
    size_t mask = m->cap - 1;
    for (size_t i = h & mask;; i = (i + 1) & mask)
    {
        Str_Map_Slot* s = &m->slots[i];
        if (s->state == 0) return NULL;
        if (s->state == 1 && s->hash == h && sv_eq(s->key, key)) return s;
    }
}

static void insert_new(Str_Map* m, String_View key, uint32_t h, size_t value)
{
    size_t mask = m->cap - 1;
    for (size_t i = h & mask;; i = (i + 1) & mask)
    {
        Str_Map_Slot* s = &m->slots[i];
        if (s->state != 1)
        {
            if (s->state == 0) m->used++;
            s->key = key;
            s->hash = h;
            s->value = value;
            s->state = 1;
            m->count++;
            return;
        }
    }
}

static void rehash(Str_Map* m, size_t cap)
{
    Str_Map_Slot* old = m->slots;
    size_t old_cap = m->cap;
    m->slots = ARENA_ARRAY(m->arena, Str_Map_Slot, cap);
    m->cap = cap;
    m->count = 0;
    m->used = 0;
    for (size_t i = 0; i < old_cap; i++)
    {
        if (old[i].state == 1) insert_new(m, old[i].key, old[i].hash, old[i].value);
    }
}

bool str_map_get(const Str_Map* m, String_View key, size_t* value)
{
    Str_Map_Slot* s = find_slot(m, key, str_hash(key));
    if (!s) return false;
    if (value) *value = s->value;
    return true;
}

void str_map_set(Str_Map* m, String_View key, size_t value)
{
    uint32_t h = str_hash(key);
    Str_Map_Slot* s = find_slot(m, key, h);
    if (s)
    {
        s->value = value;
        return;
    }
    if ((m->used + 1) * 4 > m->cap * 3) rehash(m, m->cap ? (m->count * 2 >= m->cap ? m->cap * 2 : m->cap) : 16);
    String_View copy = string_view(arena_strndup(m->arena, key.buffer ? key.buffer : "", key.length), key.length);
    insert_new(m, copy, h, value);
}

bool str_map_remove(Str_Map* m, String_View key)
{
    Str_Map_Slot* s = find_slot(m, key, str_hash(key));
    if (!s) return false;
    s->state = 2;
    m->count--;
    return true;
}

void str_map_clear(Str_Map* m)
{
    if (m->slots) memset(m->slots, 0, m->cap * sizeof(*m->slots));
    m->count = 0;
    m->used = 0;
}
