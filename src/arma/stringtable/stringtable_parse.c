#include "stringtable_internal.h"

#include "utils/utf8.h"

// ---- XML ----

typedef enum Token_Kind
{
    TOK_EOF,
    TOK_TEXT,
    TOK_START,
    TOK_END,
    TOK_EMPTY, // <x/>
} Token_Kind;

typedef struct Token
{
    Token_Kind kind;
    String_View name;
    String_View attribs; // raw attribute text of a start tag
} Token;

typedef struct Xml_Parser
{
    String_View text;
    size_t pos;
} Xml_Parser;

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool has_prefix(String_View s, const char* p)
{
    return sv_starts_with(s, string_view_s((char*)p));
}

// Index of the '>' closing a tag, skipping quoted attribute values; -1 if none.
static long long tag_end(String_View s)
{
    char quote = 0;
    for (size_t i = 1; i < s.length; i++)
    {
        char c = s.buffer[i];
        if (quote)
        {
            if (c == quote) quote = 0;
        }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '>') return (long long)i;
    }
    return -1;
}

static Arma_Error skip_past(Xml_Parser* p, const char* terminator)
{
    long long i = sv_index(sv_from(p->text, p->pos), string_view_s((char*)terminator));
    if (i < 0) return ARMA_ERR_INVALID_DATA;
    p->pos += (size_t)i + strlen(terminator);
    return ARMA_OK;
}

static Arma_Error next_token(Xml_Parser* p, Token* tok)
{
    memset(tok, 0, sizeof(*tok));
    for (;;)
    {
        if (p->pos >= p->text.length)
        {
            tok->kind = TOK_EOF;
            return ARMA_OK;
        }
        String_View rest = sv_from(p->text, p->pos);
        if (rest.buffer[0] != '<')
        {
            long long i = sv_index_byte(rest, '<');
            size_t n = i < 0 ? rest.length : (size_t)i;
            p->pos += n;
            tok->kind = TOK_TEXT;
            tok->name = sv_slice(rest, 0, n);
            return ARMA_OK;
        }
        if (has_prefix(rest, "<?"))
        {
            TRY(skip_past(p, "?>"));
            continue;
        }
        if (has_prefix(rest, "<!--"))
        {
            TRY(skip_past(p, "-->"));
            continue;
        }
        if (has_prefix(rest, "<![CDATA["))
        {
            TRY(skip_past(p, "]]>"));
            continue;
        }
        if (has_prefix(rest, "<!"))
        {
            TRY(skip_past(p, ">"));
            continue;
        }
        long long end = tag_end(rest);
        if (end < 0) return ARMA_ERR_INVALID_DATA;
        String_View inner = sv_slice(rest, 1, (size_t)end);
        p->pos += (size_t)end + 1;
        Token_Kind kind = TOK_START;
        if (inner.length && inner.buffer[0] == '/')
        {
            kind = TOK_END;
            inner = sv_from(inner, 1);
        }
        else if (inner.length && inner.buffer[inner.length - 1] == '/')
        {
            kind = TOK_EMPTY;
            inner = sv_slice(inner, 0, inner.length - 1);
        }
        size_t n = 0;
        while (n < inner.length && !is_space(inner.buffer[n])) n++;
        if (n == 0) return ARMA_ERR_INVALID_DATA;
        tok->kind = kind;
        tok->name = sv_slice(inner, 0, n);
        tok->attribs = sv_from(inner, n);
        return ARMA_OK;
    }
}

// Decodes entities and unwraps CDATA sections. Returns `s` itself when there is nothing to decode.
static String_View decode(String_View s, Arena* arena)
{
    if (sv_index_byte(s, '&') < 0 && sv_index(s, SV("<![CDATA[")) < 0) return s;
    Writer b = writer_make(arena, s.length);
    size_t i = 0;
    while (i < s.length)
    {
        char c = s.buffer[i];
        if (c == '<' && has_prefix(sv_from(s, i), "<![CDATA["))
        {
            long long k = sv_index(sv_from(s, i + 9), SV("]]>"));
            size_t kk = k < 0 ? s.length - i - 9 : (size_t)k;
            write_sv(&b, sv_slice(s, i + 9, i + 9 + kk));
            i += 9 + kk + 3;
            continue;
        }
        if (c == '&')
        {
            size_t lim = i + 12 < s.length ? i + 12 : s.length;
            long long end = sv_index_byte(sv_slice(s, i, lim), ';');
            if (end > 1)
            {
                String_View ent = sv_slice(s, i + 1, i + (size_t)end);
                long long r = -1;
                if (sv_eq_c(ent, "lt")) r = '<';
                else if (sv_eq_c(ent, "gt")) r = '>';
                else if (sv_eq_c(ent, "amp")) r = '&';
                else if (sv_eq_c(ent, "quot")) r = '"';
                else if (sv_eq_c(ent, "apos")) r = '\'';
                else if (ent.length > 1 && ent.buffer[0] == '#')
                {
                    String_View num = sv_from(ent, 1);
                    int base = 10;
                    if (num.buffer[0] == 'x' || num.buffer[0] == 'X')
                    {
                        num = sv_from(num, 1);
                        base = 16;
                    }
                    long long v = 0;
                    bool ok = num.length > 0;
                    for (size_t d = 0; d < num.length && ok; d++)
                    {
                        char ch = num.buffer[d];
                        int digit = ch >= '0' && ch <= '9'   ? ch - '0'
                                    : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
                                    : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                                             : 99;
                        if (digit >= base) ok = false;
                        else v = v * base + digit;
                        if (v > 0x10FFFF) ok = false;
                    }
                    if (ok) r = v;
                }
                if (r >= 0)
                {
                    char enc[4];
                    write_bytes(&b, enc, utf8_encode((uint32_t)r, enc));
                    i += (size_t)end + 1;
                    continue;
                }
            }
        }
        write_u8(&b, (uint8_t)c);
        i++;
    }
    return string_view((char*)b.buf, b.len);
}

// The content up to the matching `</name>`, with entities decoded and CDATA unwrapped.
static Arma_Error language_content(Xml_Parser* p, String_View name, Arena* arena, String_View* out)
{
    size_t start = p->pos;
    int depth = 1;
    size_t i = p->pos;
    while (i < p->text.length)
    {
        long long j = sv_index_byte(sv_from(p->text, i), '<');
        if (j < 0) break;
        i += (size_t)j;
        String_View rest = sv_from(p->text, i);
        if (has_prefix(rest, "<![CDATA["))
        {
            long long k = sv_index(rest, SV("]]>"));
            if (k < 0) return ARMA_ERR_INVALID_DATA;
            i += (size_t)k + 3;
            continue;
        }
        if (has_prefix(rest, "<!--"))
        {
            long long k = sv_index(rest, SV("-->"));
            if (k < 0) return ARMA_ERR_INVALID_DATA;
            i += (size_t)k + 3;
            continue;
        }
        long long end = tag_end(rest);
        if (end < 0) break;
        String_View tag = sv_slice(rest, 1, (size_t)end);
        bool closing = tag.length && tag.buffer[0] == '/';
        if (closing) tag = sv_from(tag, 1);
        String_View tag_name = tag;
        for (size_t n = 0; n < tag.length; n++)
        {
            if (is_space(tag.buffer[n]) || tag.buffer[n] == '/')
            {
                tag_name = sv_slice(tag, 0, n);
                break;
            }
        }
        if (sv_eq_fold(tag_name, name))
        {
            if (closing)
            {
                if (--depth == 0)
                {
                    p->pos = i + (size_t)end + 1;
                    *out = decode(sv_slice(p->text, start, i), arena);
                    return ARMA_OK;
                }
            }
            else if (!(tag.length && tag.buffer[tag.length - 1] == '/')) depth++;
        }
        i += (size_t)end + 1;
    }
    return ARMA_ERR_INVALID_DATA;
}

static Arma_Error attribute(const Token* tok, const char* name, Arena* arena, String_View* out)
{
    *out = SV("");
    String_View s = tok->attribs;
    size_t i = 0;
    while (i < s.length)
    {
        while (i < s.length && is_space(s.buffer[i])) i++;
        size_t begin = i;
        while (i < s.length && s.buffer[i] != '=' && !is_space(s.buffer[i])) i++;
        String_View attr = sv_slice(s, begin, i);
        while (i < s.length && is_space(s.buffer[i])) i++;
        if (i >= s.length || s.buffer[i] != '=')
        {
            if (attr.length == 0) break;
            continue;
        }
        i++;
        while (i < s.length && is_space(s.buffer[i])) i++;
        if (i >= s.length) break;
        char quote = s.buffer[i];
        String_View v;
        if (quote == '"' || quote == '\'')
        {
            long long end = sv_index_byte(sv_from(s, i + 1), quote);
            if (end < 0) return ARMA_ERR_INVALID_DATA;
            v = sv_slice(s, i + 1, i + 1 + (size_t)end);
            i += (size_t)end + 2;
        }
        else
        {
            size_t vb = i;
            while (i < s.length && !is_space(s.buffer[i])) i++;
            v = sv_slice(s, vb, i);
        }
        if (sv_eq_fold(attr, string_view_s((char*)name)))
        {
            *out = decode(v, arena);
            return ARMA_OK;
        }
    }
    return ARMA_OK;
}

Arma_Error stringtable_load_xml(Arena* arena, String_View text, Stringtable* out)
{
    Stringtable* st = out;
    stringtable_init(st, arena, STRINGTABLE_XML);
    Xml_Parser p = {text, 0};
    String_View package_name = SV("");
    String_View* containers = NULL;
    size_t container_count = 0, container_cap = 0;
    bool in_key = false;
    Stringtable_Key key;
    memset(&key, 0, sizeof(key));

    for (;;)
    {
        Token tok;
        TRY(next_token(&p, &tok));
        switch (tok.kind)
        {
        case TOK_EOF:
            if (in_key || container_count > 0) return ARMA_ERR_INVALID_DATA;
            return ARMA_OK;
        case TOK_TEXT: // whitespace between elements
            break;
        case TOK_START:
        case TOK_EMPTY:
            if (in_key)
            {
                // A language element.
                String_View lang = tok.name;
                stringtable_add_language(st, lang);
                String_View content = SV("");
                if (tok.kind == TOK_START) TRY(language_content(&p, tok.name, arena, &content));
                Stringtable_Translation* t = ARRAY_PUSH(arena, key.translations, key.translation_count, key.translation_cap);
                t->language = lang;
                t->text = content;
            }
            else if (sv_eq_fold(tok.name, SV("Key")))
            {
                memset(&key, 0, sizeof(key));
                TRY(attribute(&tok, "ID", arena, &key.id));
                key.package_name = package_name;
                key.container = container_count > 0 ? containers[container_count - 1] : SV("");
                in_key = tok.kind == TOK_START;
                if (!in_key) stringtable_add_key(st, &key);
            }
            else if (sv_eq_fold(tok.name, SV("Container")))
            {
                if (tok.kind == TOK_START)
                {
                    String_View name;
                    TRY(attribute(&tok, "name", arena, &name));
                    *ARRAY_PUSH(arena, containers, container_count, container_cap) = name;
                }
            }
            else if (sv_eq_fold(tok.name, SV("Package")))
            {
                TRY(attribute(&tok, "name", arena, &package_name));
            }
            else if (sv_eq_fold(tok.name, SV("Project")))
            {
                TRY(attribute(&tok, "name", arena, &st->project));
            }
            break;
        case TOK_END:
            if (in_key && sv_eq_fold(tok.name, SV("Key")))
            {
                stringtable_add_key(st, &key);
                in_key = false;
            }
            else if (sv_eq_fold(tok.name, SV("Container")))
            {
                if (container_count > 0) container_count--;
            }
            else if (sv_eq_fold(tok.name, SV("Package")))
            {
                package_name = SV("");
            }
            break;
        }
    }
}

// ---- CSV ----

static bool is_csv_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

static String_View trim_space(String_View s)
{
    while (s.length && is_csv_space(s.buffer[0])) s = sv_from(s, 1);
    while (s.length && is_csv_space(s.buffer[s.length - 1])) s.length--;
    return s;
}

static String_View trim_blank(String_View s) // ' ' and '\t'
{
    while (s.length && (s.buffer[0] == ' ' || s.buffer[0] == '\t')) s = sv_from(s, 1);
    while (s.length && (s.buffer[s.length - 1] == ' ' || s.buffer[s.length - 1] == '\t')) s.length--;
    return s;
}

typedef struct Row
{
    String_View* fields;
    size_t count, cap;
} Row;

/*
Reads one RFC 4180 row starting at `pos` and returns where the next row starts. Quoted fields may contain commas,
newlines and doubled quotes, and may have spaces before the opening quote. A field that starts unquoted runs to the
next comma or line end and is trimmed of spaces, as the engine reads it.
*/
static size_t read_row(String_View text, size_t start, Row* row, Arena* arena)
{
    const char* t = text.buffer;
    size_t len = text.length;
    size_t pos = start;
    for (;;)
    {
        String_View field;
        size_t lead = pos;
        while (lead < len && (t[lead] == ' ' || t[lead] == '\t')) lead++;
        if (lead < len && t[lead] == '"')
        {
            pos = lead + 1;
            size_t begin = pos;
            bool escaped = false;
            while (pos < len) // an unterminated quote takes the rest, as a lenient reader would
            {
                if (t[pos] == '"')
                {
                    if (pos + 1 < len && t[pos + 1] == '"')
                    {
                        escaped = true;
                        pos += 2;
                        continue;
                    }
                    break;
                }
                pos++;
            }
            size_t end = pos < len ? pos : len;
            field = sv_slice(text, begin, end);
            if (escaped)
            {
                char* buf = arena_alloc_raw(arena, field.length);
                size_t n = 0;
                for (size_t i = 0; i < field.length; i++)
                {
                    buf[n++] = field.buffer[i];
                    if (field.buffer[i] == '"' && i + 1 < field.length && field.buffer[i + 1] == '"') i++;
                }
                field = string_view(buf, n);
            }
            if (pos < len) pos++; // closing quote
            // Anything but spaces between the closing quote and the separator is kept, as Excel does.
            size_t tail = pos;
            while (pos < len && t[pos] != ',' && t[pos] != '\n' && t[pos] != '\r') pos++;
            String_View rest = sv_slice(text, tail, pos);
            while (rest.length && (rest.buffer[rest.length - 1] == ' ' || rest.buffer[rest.length - 1] == '\t')) rest.length--;
            if (rest.length)
            {
                char* buf = arena_alloc_raw(arena, field.length + rest.length);
                memcpy(buf, field.buffer, field.length);
                memcpy(buf + field.length, rest.buffer, rest.length);
                field = string_view(buf, field.length + rest.length);
            }
        }
        else
        {
            size_t begin = pos;
            while (pos < len && t[pos] != ',' && t[pos] != '\n' && t[pos] != '\r') pos++;
            field = trim_blank(sv_slice(text, begin, pos));
        }
        *ARRAY_PUSH(arena, row->fields, row->count, row->cap) = field;

        if (pos >= len) return pos;
        switch (t[pos])
        {
        case ',':
            pos++;
            if (pos >= len)
            {
                *ARRAY_PUSH(arena, row->fields, row->count, row->cap) = SV("");
                return pos;
            }
            break;
        case '\r':
            pos++;
            if (pos < len && t[pos] == '\n') pos++;
            return pos;
        case '\n':
            return pos + 1;
        }
    }
}

Arma_Error stringtable_load_csv(Arena* arena, String_View text, Stringtable* out)
{
    Stringtable* st = out;
    stringtable_init(st, arena, STRINGTABLE_CSV);
    st->legacy_encoding = !utf8_valid(text.buffer, text.length);

    size_t pos = 0;
    Row row = {0};
    bool header_seen = false;
    Stringtable_Codepage* codepages = NULL;
    size_t codepage_count = 0, codepage_cap = 0;

    while (pos < text.length)
    {
        row.count = 0;
        pos = read_row(text, pos, &row, arena);
        bool blank = true;
        for (size_t i = 0; i < row.count && blank; i++)
            if (trim_space(row.fields[i]).length) blank = false;
        if (blank) continue;

        if (!header_seen)
        {
            // The header row is usually `LANGUAGE,...`; without one the first row names the columns anyway.
            header_seen = true;
            for (size_t i = 1; i < row.count; i++)
            {
                String_View lang = trim_space(row.fields[i]);
                *ARRAY_PUSH(arena, st->languages, st->language_count, st->language_cap) = lang;
                *ARRAY_PUSH(arena, codepages, codepage_count, codepage_cap) = stringtable_codepage_for(lang);
            }
            if (sv_eq_fold(trim_space(row.fields[0]), SV("LANGUAGE"))) continue;
        }

        // The engine only looks up IDs starting with STR: any other row (`COMMENT`, `// ...`) is a comment.
        Stringtable_Key k;
        memset(&k, 0, sizeof(k));
        k.id = trim_space(row.fields[0]);
        k.comment = k.id.length < 3 || !sv_eq_fold(sv_slice(k.id, 0, 3), SV("STR"));
        // Every column is kept, empty ones too, so that a text's column is known when names repeat.
        for (size_t i = 1; i < row.count; i++)
        {
            if (i - 1 >= st->language_count) continue;
            String_View s = row.fields[i];
            if (st->legacy_encoding) s = stringtable_legacy_to_utf8(s, codepages[i - 1], arena);
            Stringtable_Translation* t = ARRAY_PUSH(arena, k.translations, k.translation_count, k.translation_cap);
            t->language = st->languages[i - 1];
            t->text = s;
        }
        stringtable_add_key(st, &k);
    }
    return ARMA_OK;
}
