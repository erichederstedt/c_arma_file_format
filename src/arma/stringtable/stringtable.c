#include "stringtable_internal.h"

#include "utils/utf8.h"

Arma_Error stringtable_load(Arena* arena, const uint8_t* data, size_t size, Stringtable* out)
{
    String_View text = string_view((char*)data, size);
    if (sv_starts_with(text, SV("\xEF\xBB\xBF"))) text = sv_from(text, 3);
    String_View t = text;
    while (t.length && (t.buffer[0] == ' ' || t.buffer[0] == '\t' || t.buffer[0] == '\r' || t.buffer[0] == '\n' ||
                        t.buffer[0] == '\v' || t.buffer[0] == '\f'))
        t = sv_from(t, 1);
    if (t.length && t.buffer[0] == '<') return stringtable_load_xml(arena, text, out);
    return stringtable_load_csv(arena, text, out);
}

Arma_Error stringtable_load_file(Arena* arena, const char* path, Stringtable* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return stringtable_load(arena, data, size, out);
}

static char ascii_lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

Stringtable_Key* stringtable_find(const Stringtable* st, String_View id)
{
    char buf[256];
    char* lower = id.length <= sizeof(buf) ? buf : arena_alloc_raw(st->arena, id.length);
    for (size_t i = 0; i < id.length; i++) lower[i] = ascii_lower(id.buffer[i]);
    size_t i;
    if (!str_map_get(&st->index, string_view(lower, id.length), &i)) return NULL;
    return &st->keys[i];
}

bool stringtable_text(const Stringtable_Key* k, String_View language, String_View* out)
{
    for (size_t i = 0; i < k->translation_count; i++)
    {
        const Stringtable_Translation* t = &k->translations[i];
        if (t->text.length && sv_eq_fold(t->language, language))
        {
            *out = t->text;
            return true;
        }
    }
    *out = SV("");
    return false;
}

bool stringtable_get(const Stringtable* st, String_View id, String_View language, String_View* out)
{
    *out = SV("");
    if (id.length && id.buffer[0] == '$') id = sv_from(id, 1);
    Stringtable_Key* k = stringtable_find(st, id);
    if (!k) return false;
    if (stringtable_text(k, language, out)) return true;
    if (st->source == STRINGTABLE_CSV)
    {
        if (k->translation_count > 0 && k->translations[0].text.length)
        {
            *out = k->translations[0].text;
            return true;
        }
        return false;
    }
    if (stringtable_text(k, SV("Original"), out)) return true;
    return stringtable_text(k, SV("English"), out);
}

void stringtable_init(Stringtable* st, Arena* arena, Stringtable_Source source)
{
    memset(st, 0, sizeof(*st));
    st->arena = arena;
    st->source = source;
    st->index.arena = arena;
}

void stringtable_add_key(Stringtable* st, const Stringtable_Key* k)
{
    *ARRAY_PUSH(st->arena, st->keys, st->key_count, st->key_cap) = *k;
    if (k->comment || k->id.length == 0) return;
    char* lower = arena_alloc_raw(st->arena, k->id.length);
    for (size_t i = 0; i < k->id.length; i++) lower[i] = ascii_lower(k->id.buffer[i]);
    String_View key = string_view(lower, k->id.length);
    size_t existing;
    if (!str_map_get(&st->index, key, &existing)) str_map_set(&st->index, key, st->key_count - 1);
}

void stringtable_add_language(Stringtable* st, String_View name)
{
    for (size_t i = 0; i < st->language_count; i++)
        if (sv_eq(st->languages[i], name)) return;
    *ARRAY_PUSH(st->arena, st->languages, st->language_count, st->language_cap) = name;
}

// ---- code pages ----

// Generated from Python codecs: bytes 0x80..0xFF of Windows code pages. 0 marks an unmapped byte.
static const uint16_t CP1250[128] = {
    0x20AC, 0x0000, 0x201A, 0x0000, 0x201E, 0x2026, 0x2020, 0x2021, 0x0000, 0x2030, 0x0160, 0x2039, 0x015A, 0x0164,
    0x017D, 0x0179, 0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x0000, 0x2122, 0x0161, 0x203A,
    0x015B, 0x0165, 0x017E, 0x017A, 0x00A0, 0x02C7, 0x02D8, 0x0141, 0x00A4, 0x0104, 0x00A6, 0x00A7, 0x00A8, 0x00A9,
    0x015E, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x017B, 0x00B0, 0x00B1, 0x02DB, 0x0142, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x0105, 0x015F, 0x00BB, 0x013D, 0x02DD, 0x013E, 0x017C, 0x0154, 0x00C1, 0x00C2, 0x0102, 0x00C4, 0x0139,
    0x0106, 0x00C7, 0x010C, 0x00C9, 0x0118, 0x00CB, 0x011A, 0x00CD, 0x00CE, 0x010E, 0x0110, 0x0143, 0x0147, 0x00D3,
    0x00D4, 0x0150, 0x00D6, 0x00D7, 0x0158, 0x016E, 0x00DA, 0x0170, 0x00DC, 0x00DD, 0x0162, 0x00DF, 0x0155, 0x00E1,
    0x00E2, 0x0103, 0x00E4, 0x013A, 0x0107, 0x00E7, 0x010D, 0x00E9, 0x0119, 0x00EB, 0x011B, 0x00ED, 0x00EE, 0x010F,
    0x0111, 0x0144, 0x0148, 0x00F3, 0x00F4, 0x0151, 0x00F6, 0x00F7, 0x0159, 0x016F, 0x00FA, 0x0171, 0x00FC, 0x00FD,
    0x0163, 0x02D9,
};

static const uint16_t CP1251[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C,
    0x040B, 0x040F, 0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x0000, 0x2122, 0x0459, 0x203A,
    0x045A, 0x045C, 0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9,
    0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, 0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415,
    0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x0420, 0x0421, 0x0422, 0x0423,
    0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F, 0x0430, 0x0431,
    0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
    0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, 0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D,
    0x044E, 0x044F,
};

static const uint16_t CP1252[128] = {
    0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0000,
    0x017D, 0x0000, 0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
    0x0153, 0x0000, 0x017E, 0x0178, 0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7, 0x00A8, 0x00A9,
    0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF, 0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF, 0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5,
    0x00C6, 0x00C7, 0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF, 0x00D0, 0x00D1, 0x00D2, 0x00D3,
    0x00D4, 0x00D5, 0x00D6, 0x00D7, 0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF, 0x00E0, 0x00E1,
    0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7, 0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD,
    0x00FE, 0x00FF,
};

static const uint16_t* codepage_table(Stringtable_Codepage cp)
{
    switch (cp)
    {
    case STRINGTABLE_CP1250: return CP1250;
    case STRINGTABLE_CP1251: return CP1251;
    default: return CP1252;
    }
}

Stringtable_Codepage stringtable_codepage_for(String_View language)
{
    static const char* CP1250_LANGS[] = {"czech", "polish", "hungarian", "slovak"};
    static const char* CP1251_LANGS[] = {"russian", "ukrainian", "bulgarian"};
    for (int i = 0; i < 4; i++)
        if (sv_eq_fold(language, string_view_s((char*)CP1250_LANGS[i]))) return STRINGTABLE_CP1250;
    for (int i = 0; i < 3; i++)
        if (sv_eq_fold(language, string_view_s((char*)CP1251_LANGS[i]))) return STRINGTABLE_CP1251;
    return STRINGTABLE_CP1252;
}

String_View stringtable_legacy_to_utf8(String_View s, Stringtable_Codepage cp, Arena* arena)
{
    bool ascii = true;
    for (size_t i = 0; i < s.length; i++)
    {
        if ((unsigned char)s.buffer[i] >= 0x80)
        {
            ascii = false;
            break;
        }
    }
    if (ascii) return s;
    const uint16_t* table = codepage_table(cp);
    char* out = arena_alloc_raw(arena, s.length * 3);
    size_t n = 0;
    for (size_t i = 0; i < s.length; i++)
    {
        unsigned char c = (unsigned char)s.buffer[i];
        if (c < 0x80) out[n++] = (char)c;
        else
        {
            uint32_t r = table[c - 0x80];
            n += utf8_encode(r ? r : UTF8_RUNE_ERROR, out + n);
        }
    }
    return string_view(out, n);
}

String_View stringtable_utf8_to_legacy(String_View s, Stringtable_Codepage cp, Arena* arena)
{
    const uint16_t* table = codepage_table(cp);
    char* out = arena_alloc_raw(arena, s.length + 1);
    size_t n = 0, i = 0;
    while (i < s.length)
    {
        uint32_t r;
        i += utf8_decode(s.buffer + i, s.length - i, &r);
        if (r < 0x80)
        {
            out[n++] = (char)r;
            continue;
        }
        char c = '?';
        for (int k = 0; k < 128; k++)
        {
            if (table[k] && table[k] == r)
            {
                c = (char)(0x80 + k);
                break;
            }
        }
        out[n++] = c;
    }
    return string_view(out, n);
}
