#include "stringtable_internal.h"

Arma_Error stringtable_save(const Stringtable* st, Arena* arena, uint8_t** out, size_t* size)
{
    if (st->source == STRINGTABLE_CSV) return stringtable_save_csv(st, !st->legacy_encoding, arena, out, size);
    return stringtable_save_xml(st, arena, out, size);
}

static void xml_escape(Writer* b, String_View s, bool attribute)
{
    for (size_t i = 0; i < s.length; i++)
    {
        switch (s.buffer[i])
        {
        case '&': write_str(b, "&amp;"); break;
        case '<': write_str(b, "&lt;"); break;
        case '>': write_str(b, "&gt;"); break;
        case '"': write_str(b, attribute ? "&quot;" : "\""); break;
        default: write_u8(b, (uint8_t)s.buffer[i]); break;
        }
    }
}

Arma_Error stringtable_save_xml(const Stringtable* st, Arena* arena, uint8_t** out, size_t* size)
{
    Writer b = writer_make(arena, 4096);
    write_str(&b, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
    write_str(&b, "<Project name=\"");
    xml_escape(&b, st->project, true);
    write_str(&b, "\">\n");
    bool in_package = false, in_container = false;
    String_View package_name = SV(""), container = SV("");
    for (size_t i = 0; i < st->key_count; i++)
    {
        const Stringtable_Key* k = &st->keys[i];
        if (k->comment) continue;
        if (!in_package || !sv_eq(k->package_name, package_name))
        {
            if (in_container) write_str(&b, "\t\t</Container>\n");
            if (in_package) write_str(&b, "\t</Package>\n");
            write_str(&b, "\t<Package name=\"");
            xml_escape(&b, k->package_name, true);
            write_str(&b, "\">\n");
            in_package = true;
            in_container = false;
            package_name = k->package_name;
            container = SV("");
        }
        if (in_container && !sv_eq(k->container, container))
        {
            write_str(&b, "\t\t</Container>\n");
            in_container = false;
        }
        if (!in_container && k->container.length)
        {
            write_str(&b, "\t\t<Container name=\"");
            xml_escape(&b, k->container, true);
            write_str(&b, "\">\n");
            in_container = true;
        }
        container = k->container;
        const char* indent = in_container ? "\t\t\t" : "\t\t";
        write_str(&b, indent);
        write_str(&b, "<Key ID=\"");
        xml_escape(&b, k->id, true);
        write_str(&b, "\">\n");
        for (size_t t = 0; t < k->translation_count; t++)
        {
            const Stringtable_Translation* tr = &k->translations[t];
            write_str(&b, indent);
            write_str(&b, "\t<");
            write_sv(&b, tr->language);
            write_u8(&b, '>');
            xml_escape(&b, tr->text, false);
            write_str(&b, "</");
            write_sv(&b, tr->language);
            write_str(&b, ">\n");
        }
        write_str(&b, indent);
        write_str(&b, "</Key>\n");
    }
    if (in_container) write_str(&b, "\t\t</Container>\n");
    if (in_package) write_str(&b, "\t</Package>\n");
    write_str(&b, "</Project>\n");
    *out = b.buf;
    *size = b.len;
    return ARMA_OK;
}

static void csv_field(Writer* b, String_View s)
{
    bool quote = s.length > 0 && (s.buffer[0] == ' ' || s.buffer[0] == '"' || s.buffer[s.length - 1] == ' ');
    for (size_t i = 0; i < s.length && !quote; i++)
    {
        char c = s.buffer[i];
        if (c == ',' || c == '"' || c == '\n' || c == '\r') quote = true;
    }
    if (!quote)
    {
        write_sv(b, s);
        return;
    }
    write_u8(b, '"');
    for (size_t i = 0; i < s.length; i++)
    {
        if (s.buffer[i] == '"') write_u8(b, '"');
        write_u8(b, (uint8_t)s.buffer[i]);
    }
    write_u8(b, '"');
}

static size_t count_of(const String_View* names, size_t n, String_View name)
{
    size_t c = 0;
    for (size_t i = 0; i < n; i++)
        if (sv_eq(names[i], name)) c++;
    return c;
}

Arma_Error stringtable_save_csv(const Stringtable* st, bool utf8, Arena* arena, uint8_t** out, size_t* size)
{
    Writer b = writer_make(arena, 4096);
    write_str(&b, "LANGUAGE");
    for (size_t i = 0; i < st->language_count; i++)
    {
        write_u8(&b, ',');
        csv_field(&b, st->languages[i]);
    }
    write_str(&b, "\r\n");
    for (size_t ki = 0; ki < st->key_count; ki++)
    {
        const Stringtable_Key* k = &st->keys[ki];
        csv_field(&b, k->id); // any ID not starting with STR is a comment row, an empty one too
        // Texts loaded from CSV are in column order, which matters when column names repeat (several blank ones
        // are common); otherwise a text is found by its language.
        size_t next = 0;
        for (size_t li = 0; li < st->language_count; li++)
        {
            String_View l = st->languages[li];
            write_u8(&b, ',');
            String_View s = SV("");
            if (next < k->translation_count && sv_eq(k->translations[next].language, l))
            {
                s = k->translations[next].text;
                next++;
            }
            else if (count_of(st->languages, st->language_count, l) == 1)
            {
                for (size_t t = 0; t < k->translation_count; t++)
                {
                    if (sv_eq(k->translations[t].language, l))
                    {
                        s = k->translations[t].text;
                        break;
                    }
                }
            }
            if (!utf8) s = stringtable_utf8_to_legacy(s, stringtable_codepage_for(l), arena);
            csv_field(&b, s);
        }
        write_str(&b, "\r\n");
    }
    *out = b.buf;
    *size = b.len;
    return ARMA_OK;
}

static bool same_texts(const Stringtable_Key* x, const Stringtable_Key* y)
{
    // Repeated language names (blank CSV columns) are matched by their occurrence.
    for (size_t i = 0; i < x->translation_count; i++)
    {
        const Stringtable_Translation* t = &x->translations[i];
        if (t->text.length == 0) continue;
        size_t nth = 0;
        for (size_t u = 0; u < i; u++)
            if (sv_eq(x->translations[u].language, t->language)) nth++;
        bool found = false;
        for (size_t u = 0; u < y->translation_count; u++)
        {
            if (!sv_eq(y->translations[u].language, t->language)) continue;
            if (nth == 0)
            {
                found = sv_eq(y->translations[u].text, t->text);
                break;
            }
            nth--;
        }
        if (!found) return false;
    }
    return true;
}

bool stringtable_equal(const Stringtable* a, const Stringtable* b)
{
    if (a->key_count != b->key_count) return false;
    bool both_xml = a->source == STRINGTABLE_XML && b->source == STRINGTABLE_XML;
    for (size_t i = 0; i < a->key_count; i++)
    {
        const Stringtable_Key *x = &a->keys[i], *y = &b->keys[i];
        if (!sv_eq(x->id, y->id) || x->comment != y->comment) return false;
        if (both_xml && (!sv_eq(x->package_name, y->package_name) || !sv_eq(x->container, y->container))) return false;
        if (!same_texts(x, y) || !same_texts(y, x)) return false;
    }
    return true;
}
