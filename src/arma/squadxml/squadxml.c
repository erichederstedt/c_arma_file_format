#include "arma/squadxml.h"

#include <stdio.h>
#include <string.h>

#include "utils/utf8.h"
#include "yxml.h"

// A growing byte buffer in an arena.
typedef struct Text
{
    char* buf;
    size_t len, cap;
} Text;

static void text_append(Arena* arena, Text* t, const char* s, size_t n)
{
    if (t->len + n > t->cap)
    {
        size_t cap = t->cap ? t->cap * 2 : 64;
        while (cap < t->len + n) cap *= 2;
        t->buf = arena_realloc(arena, t->buf, t->cap, cap);
        t->cap = cap;
    }
    memcpy(t->buf + t->len, s, n);
    t->len += n;
}

static String_View text_value(Text* t)
{
    return sv_trim_space(string_view(t->buf, t->len));
}

#define MAX_DEPTH 3 // squad > member > field

Arma_Error squadxml_load(Arena* arena, const uint8_t* data, size_t size, Squadxml* out)
{
    memset(out, 0, sizeof(*out));
    yxml_t x;
    size_t stack_size = 4096;
    yxml_init(&x, arena_alloc(arena, stack_size), stack_size);

    int depth = 0;
    bool bad_root = false;
    char names[MAX_DEPTH + 1][16]; // element names by depth (1-based); longer names are cut, and match nothing
    Text text[MAX_DEPTH + 1];      // direct text of the element at each depth
    Text attr = {0};
    char attr_name[8];
    Squadxml_Member* member = NULL;
    memset(text, 0, sizeof(text));

    for (size_t i = 0; i < size; i++)
    {
        yxml_ret_t r = yxml_parse(&x, data[i]);
        if (r < 0) return ARMA_ERR_INVALID_DATA;
        switch (r)
        {
        case YXML_ELEMSTART:
            depth++;
            if (depth <= MAX_DEPTH)
            {
                size_t n = strlen(x.elem);
                if (n < sizeof(names[0])) memcpy(names[depth], x.elem, n + 1);
                else names[depth][0] = 0;
                memset(&text[depth], 0, sizeof(Text));
            }
            if (depth == 1 && strcmp(x.elem, "squad") != 0) bad_root = true;
            if (depth == 2 && strcmp(x.elem, "member") == 0)
                member = ARRAY_PUSH(arena, out->members, out->member_count, out->member_cap);
            break;
        case YXML_CONTENT:
            if (depth <= MAX_DEPTH) text_append(arena, &text[depth], x.data, strlen(x.data));
            break;
        case YXML_ATTRSTART:
        {
            size_t n = strlen(x.attr);
            if (n >= sizeof(attr_name)) n = 0;
            memcpy(attr_name, x.attr, n);
            attr_name[n] = 0;
            memset(&attr, 0, sizeof(attr));
            break;
        }
        case YXML_ATTRVAL:
            text_append(arena, &attr, x.data, strlen(x.data));
            break;
        case YXML_ATTREND:
        {
            String_View v = string_view(attr.buf, attr.len);
            if (!attr.buf) v = SV("");
            if (depth == 1 && strcmp(attr_name, "nick") == 0) out->nick = v;
            if (depth == 2 && member && strcmp(names[2], "member") == 0)
            {
                if (strcmp(attr_name, "id") == 0) member->id = v;
                if (strcmp(attr_name, "nick") == 0) member->nick = v;
            }
            break;
        }
        case YXML_ELEMEND:
            if (!bad_root && depth == 2)
            {
                const char* n = names[2];
                String_View v = text_value(&text[2]);
                if (strcmp(n, "name") == 0) out->name = v;
                else if (strcmp(n, "email") == 0) out->email = v;
                else if (strcmp(n, "web") == 0) out->web = v;
                else if (strcmp(n, "picture") == 0) out->picture = v;
                else if (strcmp(n, "title") == 0) out->title = v;
                else if (strcmp(n, "member") == 0) member = NULL;
            }
            else if (!bad_root && depth == 3 && member && strcmp(names[2], "member") == 0)
            {
                const char* n = names[3];
                String_View v = text_value(&text[3]);
                if (strcmp(n, "name") == 0) member->name = v;
                else if (strcmp(n, "email") == 0) member->email = v;
                else if (strcmp(n, "icq") == 0) member->icq = v;
                else if (strcmp(n, "remark") == 0) member->remark = v;
            }
            depth--;
            break;
        default:
            break;
        }
    }
    if (yxml_eof(&x) != YXML_OK) return ARMA_ERR_INVALID_DATA;
    if (bad_root) return ARMA_ERR_BAD_MAGIC;
    // Fields that were absent or empty: "" rather than a NULL buffer.
    String_View* fields[] = {&out->nick, &out->name, &out->email, &out->web, &out->picture, &out->title};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        if (!fields[i]->buffer) *fields[i] = SV("");
    for (size_t m = 0; m < out->member_count; m++)
    {
        Squadxml_Member* mm = &out->members[m];
        String_View* mf[] = {&mm->id, &mm->nick, &mm->name, &mm->email, &mm->icq, &mm->remark};
        for (size_t i = 0; i < sizeof(mf) / sizeof(mf[0]); i++)
            if (!mf[i]->buffer) *mf[i] = SV("");
    }
    return ARMA_OK;
}

Arma_Error squadxml_load_file(Arena* arena, const char* path, Squadxml* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return squadxml_load(arena, data, size, out);
}

static void escape(Writer* w, String_View s, bool attribute)
{
    for (size_t i = 0; i < s.length; i++)
    {
        char c = s.buffer[i];
        switch (c)
        {
        case '&': write_str(w, "&amp;"); break;
        case '<': write_str(w, "&lt;"); break;
        case '>': write_str(w, "&gt;"); break;
        case '"':
            if (attribute) write_str(w, "&quot;");
            else write_u8(w, (uint8_t)c);
            break;
        default: write_u8(w, (uint8_t)c); break;
        }
    }
}

static void element(Writer* w, int depth, const char* name, String_View value)
{
    for (int i = 0; i < depth; i++) write_u8(w, '\t');
    write_u8(w, '<');
    write_str(w, name);
    write_u8(w, '>');
    escape(w, value, false);
    write_str(w, "</");
    write_str(w, name);
    write_str(w, ">\r\n");
}

Arma_Error squadxml_save(const Squadxml* s, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 512 + 256 * s->member_count);
    write_str(&w, "<?xml version=\"1.0\"?>\r\n");
    write_str(&w, "<!DOCTYPE squad SYSTEM \"squad.dtd\">\r\n");
    write_str(&w, "<?xml-stylesheet href=\"squad.xsl\" type=\"text/xsl\"?>\r\n");
    write_str(&w, "<squad nick=\"");
    escape(&w, s->nick, true);
    write_str(&w, "\">\r\n");
    element(&w, 1, "name", s->name);
    element(&w, 1, "email", s->email);
    element(&w, 1, "web", s->web);
    element(&w, 1, "picture", s->picture);
    element(&w, 1, "title", s->title);
    for (size_t i = 0; i < s->member_count; i++)
    {
        const Squadxml_Member* m = &s->members[i];
        write_str(&w, "\t<member id=\"");
        escape(&w, m->id, true);
        write_str(&w, "\" nick=\"");
        escape(&w, m->nick, true);
        write_str(&w, "\">\r\n");
        element(&w, 2, "name", m->name);
        element(&w, 2, "email", m->email);
        element(&w, 2, "icq", m->icq);
        element(&w, 2, "remark", m->remark);
        write_str(&w, "\t</member>\r\n");
    }
    write_str(&w, "</squad>\r\n");
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

// Code points, an invalid byte counting as one.
static size_t rune_count(String_View s)
{
    size_t n = 0;
    for (size_t i = 0; i < s.length; n++)
    {
        uint32_t r;
        size_t k = utf8_decode(s.buffer + i, s.length - i, &r);
        i += k ? k : 1;
    }
    return n;
}

typedef struct Warnings
{
    Arena* arena;
    Squadxml_Warning* items;
    size_t count, cap;
} Warnings;

static void warn(Warnings* ws, String_View field, String_View message)
{
    Squadxml_Warning* w = ARRAY_PUSH(ws->arena, ws->items, ws->count, ws->cap);
    w->field = field;
    w->message = message;
}

static void check_len(Warnings* ws, String_View field, String_View value)
{
    if (rune_count(value) > SQUADXML_MAX_FIELD_LEN)
        warn(ws, field, string_view_s(arena_printf(ws->arena, "longer than %d characters", SQUADXML_MAX_FIELD_LEN)));
}

static String_View member_field(Arena* arena, size_t i, const char* field)
{
    return string_view_s(arena_printf(arena, "member[%zu].%s", i, field));
}

Squadxml_Warning* squadxml_validate(const Squadxml* s, Arena* arena, size_t* count)
{
    Warnings ws = {arena, NULL, 0, 0};
    check_len(&ws, SV("squad.nick"), s->nick);
    check_len(&ws, SV("squad.name"), s->name);
    check_len(&ws, SV("squad.email"), s->email);
    check_len(&ws, SV("squad.web"), s->web);
    check_len(&ws, SV("squad.picture"), s->picture);
    check_len(&ws, SV("squad.title"), s->title);
    for (size_t i = 0; i < s->nick.length; i++)
    {
        char c = s->nick.buffer[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' '))
        {
            warn(&ws, SV("squad.nick"), SV("only letters, digits and spaces are safe"));
            break;
        }
    }
    if (s->picture.length && !sv_ends_with_fold(s->picture, SV(".paa")))
        warn(&ws, SV("squad.picture"), SV("should be a .paa"));
    for (size_t i = 0; i < s->member_count; i++)
    {
        const Squadxml_Member* m = &s->members[i];
        check_len(&ws, member_field(arena, i, "nick"), m->nick);
        check_len(&ws, member_field(arena, i, "name"), m->name);
        check_len(&ws, member_field(arena, i, "email"), m->email);
        check_len(&ws, member_field(arena, i, "icq"), m->icq);
        check_len(&ws, member_field(arena, i, "remark"), m->remark);
        bool numeric = m->id.length > 0;
        for (size_t k = 0; k < m->id.length; k++)
            if (m->id.buffer[k] < '0' || m->id.buffer[k] > '9') numeric = false;
        if (!numeric) warn(&ws, member_field(arena, i, "id"), SV("should be the player's numeric UID"));
    }
    *count = ws.count;
    return ws.items;
}
