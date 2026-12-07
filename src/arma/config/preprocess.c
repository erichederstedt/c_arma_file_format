#include "arma/config.h"

#include "arma/pbo.h"
#include "utils/fs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_INCLUDE_DEPTH 32
#define CFG_PI 3.14159265358979323846

// ---- helpers ----

static bool is_ident_start(char c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_ident_char(char c)
{
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static bool in_set(char c, const char* set)
{
    for (; *set; set++)
    {
        if (*set == c) return true;
    }
    return false;
}

static String_View trim_left_set(String_View s, const char* set)
{
    while (s.length > 0 && in_set(s.buffer[0], set)) s = sv_from(s, 1);
    return s;
}

static String_View trim_right_set(String_View s, const char* set)
{
    while (s.length > 0 && in_set(s.buffer[s.length - 1], set)) s.length--;
    return s;
}

static String_View trim_set(String_View s, const char* set)
{
    return trim_right_set(trim_left_set(s, set), set);
}

static String_View first_ident(String_View s)
{
    size_t i = 0;
    while (i < s.length && is_ident_char(s.buffer[i])) i++;
    return sv_slice(s, 0, i);
}

static String_View sv_dup(Arena* arena, String_View s)
{
    return string_view(arena_strndup(arena, s.buffer ? s.buffer : "", s.length), s.length);
}

static String_View writer_sv(const Writer* w)
{
    return string_view((char*)(w->buf ? w->buf : (uint8_t*)""), w->len);
}

static void write_int(Writer* w, long long v)
{
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", v);
    write_bytes(w, buf, (size_t)n);
}

// ---- text decoding ----

static void write_utf8(Writer* w, uint32_t r)
{
    if (r >= 0xD800 && r <= 0xDFFF) r = 0xFFFD; // a lone surrogate
    if (r < 0x80)
    {
        write_u8(w, (uint8_t)r);
    }
    else if (r < 0x800)
    {
        write_u8(w, (uint8_t)(0xC0 | (r >> 6)));
        write_u8(w, (uint8_t)(0x80 | (r & 0x3F)));
    }
    else if (r < 0x10000)
    {
        write_u8(w, (uint8_t)(0xE0 | (r >> 12)));
        write_u8(w, (uint8_t)(0x80 | ((r >> 6) & 0x3F)));
        write_u8(w, (uint8_t)(0x80 | (r & 0x3F)));
    }
    else
    {
        write_u8(w, (uint8_t)(0xF0 | (r >> 18)));
        write_u8(w, (uint8_t)(0x80 | ((r >> 12) & 0x3F)));
        write_u8(w, (uint8_t)(0x80 | ((r >> 6) & 0x3F)));
        write_u8(w, (uint8_t)(0x80 | (r & 0x3F)));
    }
}

String_View cfg_decode_text(Arena* arena, const uint8_t* data, size_t size)
{
    String_View s = string_view((char*)(data ? data : (const uint8_t*)""), size);
    if (size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
    {
        s = sv_from(s, 3);
    }
    else if (size >= 2 && ((data[0] == 0xFF && data[1] == 0xFE) || (data[0] == 0xFE && data[1] == 0xFF)))
    {
        bool big = data[0] == 0xFE;
        size_t n = (size - 2) / 2;
        Writer w = writer_make(arena, n + 1);
        for (size_t i = 0; i < n; i++)
        {
            uint8_t lo = data[2 + i * 2], hi = data[3 + i * 2];
            uint32_t u = big ? (uint32_t)lo << 8 | hi : (uint32_t)hi << 8 | lo;
            if (u >= 0xD800 && u < 0xDC00 && i + 1 < n)
            {
                uint8_t lo2 = data[4 + i * 2], hi2 = data[5 + i * 2];
                uint32_t u2 = big ? (uint32_t)lo2 << 8 | hi2 : (uint32_t)hi2 << 8 | lo2;
                if (u2 >= 0xDC00 && u2 < 0xE000)
                {
                    write_utf8(&w, ((u - 0xD800) << 10) + (u2 - 0xDC00) + 0x10000);
                    i++;
                    continue;
                }
            }
            write_utf8(&w, u);
        }
        s = writer_sv(&w);
    }
    // 0 bytes are dropped wherever they are, as CfgConvert does.
    if (s.length > 0 && memchr(s.buffer, 0, s.length))
    {
        char* b = (char*)arena_alloc_raw(arena, s.length + 1);
        size_t o = 0;
        for (size_t i = 0; i < s.length; i++)
        {
            if (s.buffer[i] != 0) b[o++] = s.buffer[i];
        }
        b[o] = 0;
        s = string_view(b, o);
    }
    return s;
}

// ---- setup ----

static void parse_define(Cfg_Preprocessor* pp, String_View arg)
{
    String_View name = first_ident(arg);
    if (name.length == 0) return;
    String_View rest = sv_from(arg, name.length);
    Cfg_Macro m;
    memset(&m, 0, sizeof(m));
    if (rest.length > 0 && rest.buffer[0] == '(')
    {
        long long close = sv_index_byte(rest, ')');
        if (close < 0) return;
        size_t cap = 0;
        String_View list = sv_slice(rest, 1, (size_t)close);
        for (;;)
        {
            long long comma = sv_index_byte(list, ',');
            String_View p = trim_set(comma < 0 ? list : sv_slice(list, 0, (size_t)comma), " \t");
            if (p.length > 0) *ARRAY_PUSH(pp->arena, m.params, m.param_count, cap) = sv_dup(pp->arena, p);
            if (comma < 0) break;
            list = sv_from(list, (size_t)comma + 1);
        }
        m.function_like = true;
        rest = sv_from(rest, (size_t)close + 1);
    }
    // CfgConvert drops all whitespace before the body of a macro with arguments, but only spaces before the
    // body of an object-like macro (`#define<tab>A<tab>1` keeps the tab).
    String_View body = m.function_like ? trim_left_set(rest, " \t") : trim_left_set(rest, " ");
    // Trailing whitespace is kept too: it shows up inside unquoted values (`1<tab>+<tab>4`).
    m.body = sv_dup(pp->arena, trim_right_set(body, "\r"));

    size_t index;
    if (str_map_get(&pp->defines, name, &index))
    {
        pp->macros[index] = m;
    }
    else
    {
        *ARRAY_PUSH(pp->arena, pp->macros, pp->macro_count, pp->macro_cap) = m;
        str_map_set(&pp->defines, name, pp->macro_count - 1);
    }
}

static const Cfg_Macro* find_macro(const Cfg_Preprocessor* pp, String_View name)
{
    size_t index;
    if (!str_map_get(&pp->defines, name, &index)) return NULL;
    return &pp->macros[index];
}

void cfg_preprocessor_init(Cfg_Preprocessor* pp, Arena* arena)
{
    memset(pp, 0, sizeof(*pp));
    pp->arena = arena;
    pp->defines.arena = arena;
    cfg_define(pp, "__ARMA__", "1");
    cfg_define(pp, "__ARMA3__", "1");
}

void cfg_define(Cfg_Preprocessor* pp, const char* name, const char* body)
{
    char* text = arena_printf(pp->arena, "%s %s", name, body);
    parse_define(pp, string_view_s(text));
}

void cfg_add_include_dir(Cfg_Preprocessor* pp, const char* dir)
{
    *ARRAY_PUSH(pp->arena, pp->include_dirs, pp->include_dir_count, pp->include_dir_cap) = arena_strdup(pp->arena, dir);
}

// ---- resolvers ----

/*
Cleans a Windows path the way Odin's filepath.join does: '/' becomes '\', "." and ".." elements are resolved
lexically, doubled separators collapse, and an empty result is ".".
*/
static String_View clean_path(Arena* arena, String_View path)
{
    char* p = arena_strndup(arena, path.buffer, path.length);
    for (size_t i = 0; i < path.length; i++) if (p[i] == '/') p[i] = '\\';
    String_View s = string_view(p, path.length);
    size_t vol = 0;
    if (s.length >= 2 && s.buffer[1] == ':') vol = 2;
    bool rooted = s.length > vol && s.buffer[vol] == '\\';

    String_View* parts = NULL;
    size_t count = 0, cap = 0, fixed = 0; // `fixed`: leading ".." elements of a relative path
    String_View rest = sv_from(s, vol);
    while (rest.length > 0)
    {
        long long at = sv_index_byte(rest, '\\');
        String_View part = at < 0 ? rest : sv_slice(rest, 0, (size_t)at);
        rest = at < 0 ? SV("") : sv_from(rest, (size_t)at + 1);
        if (part.length == 0 || sv_eq(part, SV("."))) continue;
        if (sv_eq(part, SV("..")))
        {
            if (count > fixed) count--;
            else if (!rooted)
            {
                *ARRAY_PUSH(arena, parts, count, cap) = part;
                fixed = count;
            }
            continue;
        }
        *ARRAY_PUSH(arena, parts, count, cap) = part;
    }
    Writer w = writer_make(arena, path.length + 2);
    write_bytes(&w, s.buffer, vol);
    if (rooted) write_u8(&w, '\\');
    for (size_t i = 0; i < count; i++)
    {
        if (i > 0) write_u8(&w, '\\');
        write_sv(&w, parts[i]);
    }
    if (w.len == 0) write_u8(&w, '.');
    write_u8(&w, 0);
    return string_view((char*)w.buf, w.len - 1);
}

static bool try_file(Arena* arena, String_View path, String_View* contents)
{
    char* p = arena_strndup(arena, path.buffer, path.length);
    if (!fs_is_file(p)) return false;
    uint8_t* data;
    size_t size;
    if (arma_read_file(arena, p, &data, &size) != ARMA_OK) return false;
    *contents = cfg_decode_text(arena, data, size);
    return true;
}

bool cfg_fs_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                     String_View* contents)
{
    char* incp = arena_strndup(arena, include.buffer, include.length);
    for (size_t i = 0; i < include.length; i++) if (incp[i] == '/') incp[i] = '\\';
    String_View inc = string_view(incp, include.length);
    if (inc.length >= 2 && inc.buffer[1] == ':')
    {
        *path = inc;
        return try_file(arena, inc, contents);
    }
    if (!(inc.length > 0 && inc.buffer[0] == '\\') && from.length > 0)
    {
        String_View dir = fs_dir(from);
        if (dir.length == 0) dir = SV(".");
        Writer w = writer_make(arena, dir.length + inc.length + 2);
        write_sv(&w, dir);
        write_u8(&w, '\\');
        write_sv(&w, inc);
        String_View p = clean_path(arena, writer_sv(&w));
        if (try_file(arena, p, contents))
        {
            *path = p;
            return true;
        }
    }
    for (size_t i = 0; i < pp->include_dir_count; i++)
    {
        Writer w = writer_make(arena, 256);
        write_str(&w, pp->include_dirs[i]);
        write_u8(&w, '\\');
        write_sv(&w, trim_left_set(inc, "\\"));
        String_View p = clean_path(arena, writer_sv(&w));
        if (try_file(arena, p, contents))
        {
            *path = p;
            return true;
        }
    }
    *path = SV("");
    return false;
}

bool cfg_vfs_resolver(Cfg_Preprocessor* pp, String_View include, String_View from, Arena* arena, String_View* path,
                      String_View* contents)
{
    Vfs* v = (Vfs*)pp->user_data;
    *path = SV("");
    if (!v) return false;
    String_View p = pbo_join_game_path(arena, include, from);
    uint8_t* data;
    size_t size;
    if (vfs_read(v, p, arena, &data, &size) != ARMA_OK) return false;
    *path = p;
    *contents = cfg_decode_text(arena, data, size);
    return true;
}

// ---- preprocessing ----

typedef struct Cond
{
    bool active;    // this branch is being emitted
    bool parent_on; // the enclosing branch is being emitted
    bool seen_else;
} Cond;

static Arma_Error fail_at(Cfg_Preprocessor* pp, String_View file, int line, Arma_Error e)
{
    if (pp->error_line == 0)
    {
        pp->error_line = line;
        pp->error_file = sv_dup(pp->arena, file);
    }
    return e;
}

static String_View include_path(String_View arg)
{
    if (arg.length >= 2 && (arg.buffer[0] == '"' || arg.buffer[0] == '<'))
    {
        char close = arg.buffer[0] == '"' ? '"' : '>';
        long long end = sv_index_byte(sv_from(arg, 1), close);
        if (end >= 0) return sv_slice(arg, 1, 1 + (size_t)end);
    }
    return SV("");
}

// Removes // and /* */ comments outside double-quoted strings, keeping line breaks.
static String_View strip_comments(Arena* arena, String_View src)
{
    Writer w = writer_make(arena, src.length + 1);
    const char* s = src.buffer;
    size_t n = src.length, i = 0;
    while (i < n)
    {
        char c = s[i];
        if (c == '"')
        {
            // Copy the string; "" is an escaped quote. Unterminated strings end at the line end.
            size_t j = i + 1;
            while (j < n)
            {
                if (s[j] == '"')
                {
                    if (j + 1 < n && s[j + 1] == '"')
                    {
                        j += 2;
                        continue;
                    }
                    j++;
                    break;
                }
                if (s[j] == '\n') break;
                j++;
            }
            write_bytes(&w, s + i, j - i);
            i = j;
        }
        else if (c == '/' && i + 1 < n && s[i + 1] == '/')
        {
            while (i < n && s[i] != '\n') i++;
        }
        else if (c == '/' && i + 1 < n && s[i + 1] == '*')
        {
            i += 2;
            while (i < n && !(s[i] == '*' && i + 1 < n && s[i + 1] == '/'))
            {
                if (s[i] == '\n') write_u8(&w, '\n');
                i++;
            }
            i += 2;
        }
        else
        {
            write_u8(&w, (uint8_t)c);
            i++;
        }
    }
    return writer_sv(&w);
}

// ---- macro expansion ----

typedef struct Expand_Ctx
{
    Cfg_Preprocessor* pp;
    String_View file;
    int line;
    String_View* disabled; // macros currently being expanded (no recursion)
    size_t disabled_count, disabled_cap;
} Expand_Ctx;

static bool is_disabled(const Expand_Ctx* ctx, String_View name)
{
    for (size_t i = 0; i < ctx->disabled_count; i++)
    {
        if (sv_eq(ctx->disabled[i], name)) return true;
    }
    return false;
}

static size_t skip_dquote(String_View text, size_t start)
{
    size_t j = start + 1;
    while (j < text.length)
    {
        if (text.buffer[j] == '"')
        {
            if (j + 1 < text.length && text.buffer[j + 1] == '"')
            {
                j += 2;
                continue;
            }
            return j + 1;
        }
        j++;
    }
    return j;
}

// Splits `(a, b(c, d), "e,f")` at top-level commas. `text[open]` is the '('.
static bool split_args(Arena* arena, String_View text, size_t open, String_View** args, size_t* count, size_t* end)
{
    size_t cap = 0;
    *args = NULL;
    *count = 0;
    int depth = 0;
    size_t start = open + 1, i = open + 1;
    while (i < text.length)
    {
        char c = text.buffer[i];
        if (c == '"')
        {
            i = skip_dquote(text, i);
            continue;
        }
        if (c == '(')
        {
            depth++;
        }
        else if (c == ')')
        {
            if (depth == 0)
            {
                *ARRAY_PUSH(arena, *args, *count, cap) = sv_slice(text, start, i);
                *end = i + 1;
                return true;
            }
            depth--;
        }
        else if (c == ',' && depth == 0)
        {
            *ARRAY_PUSH(arena, *args, *count, cap) = sv_slice(text, start, i);
            start = i + 1;
        }
        i++;
    }
    return false;
}

static long long param_index(const Cfg_Macro* m, String_View name)
{
    for (size_t i = 0; i < m->param_count; i++)
    {
        if (sv_eq(m->params[i], name)) return (long long)i;
    }
    return -1;
}

// Replaces parameters in a macro body, handles `#param` and `##`.
static String_View substitute(Arena* arena, const Cfg_Macro* m, const String_View* args, size_t arg_count)
{
    Writer b = writer_make(arena, m->body.length + 64);
    String_View body = m->body;
    size_t i = 0;
    while (i < body.length)
    {
        char c = body.buffer[i];
        if (c == '"')
        {
            size_t j = skip_dquote(body, i);
            write_bytes(&b, body.buffer + i, j - i);
            i = j;
        }
        else if (c == '#' && i + 1 < body.length && body.buffer[i + 1] == '#')
        {
            i += 2; // glue: drop the operator
        }
        else if (c == '#')
        {
            // Stringize the following parameter; a lone '#' is dropped.
            size_t j = i + 1;
            while (j < body.length && (body.buffer[j] == ' ' || body.buffer[j] == '\t')) j++;
            size_t k = j;
            while (k < body.length && is_ident_char(body.buffer[k])) k++;
            long long pi = param_index(m, sv_slice(body, j, k));
            if (k > j && pi >= 0)
            {
                write_u8(&b, '"');
                if ((size_t)pi < arg_count) write_sv(&b, args[pi]);
                write_u8(&b, '"');
                i = k;
            }
            else
            {
                i++;
            }
        }
        else if (is_ident_start(c))
        {
            size_t j = i;
            while (j < body.length && is_ident_char(body.buffer[j])) j++;
            String_View word = sv_slice(body, i, j);
            long long pi = param_index(m, word);
            if (pi >= 0)
            {
                if ((size_t)pi < arg_count) write_sv(&b, args[pi]);
            }
            else
            {
                write_sv(&b, word);
            }
            i = j;
        }
        else if (c >= '0' && c <= '9')
        {
            size_t j = i;
            while (j < body.length && is_ident_char(body.buffer[j])) j++;
            write_bytes(&b, body.buffer + i, j - i);
            i = j;
        }
        else
        {
            write_u8(&b, (uint8_t)c);
            i++;
        }
    }
    return writer_sv(&b);
}

// Expands macros in `text`, writing the result to `out`.
static void expand(Expand_Ctx* ctx, String_View text, Writer* out)
{
    Arena* scratch = ctx->pp->scratch;
    size_t i = 0;
    while (i < text.length)
    {
        char c = text.buffer[i];
        if (c == '"')
        {
            size_t j = skip_dquote(text, i);
            write_bytes(out, text.buffer + i, j - i);
            i = j;
            continue;
        }
        if (c >= '0' && c <= '9')
        {
            // Numbers like 1e5 or 0x1F are not identifiers.
            size_t j = i;
            while (j < text.length && is_ident_char(text.buffer[j])) j++;
            write_bytes(out, text.buffer + i, j - i);
            i = j;
            continue;
        }
        if (!is_ident_start(c))
        {
            write_u8(out, (uint8_t)c);
            i++;
            continue;
        }
        size_t j = i;
        while (j < text.length && is_ident_char(text.buffer[j])) j++;
        String_View name = sv_slice(text, i, j);
        i = j;

        if (sv_eq(name, SV("__LINE__")))
        {
            write_int(out, ctx->line);
            continue;
        }
        if (sv_eq(name, SV("__FILE__")))
        {
            write_sv(out, ctx->file);
            continue;
        }
        if (sv_eq(name, SV("__COUNTER__")))
        {
            write_int(out, ctx->pp->counter++);
            continue;
        }

        const Cfg_Macro* mp = find_macro(ctx->pp, name);
        if (!mp || is_disabled(ctx, name))
        {
            write_sv(out, name);
            continue;
        }
        Cfg_Macro m = *mp;

        if (!m.function_like)
        {
            *ARRAY_PUSH(scratch, ctx->disabled, ctx->disabled_count, ctx->disabled_cap) = name;
            expand(ctx, m.body, out);
            ctx->disabled_count--;
            continue;
        }

        // Function-like: needs `(` (after optional spaces), otherwise it is a plain word.
        size_t k = i;
        while (k < text.length && (text.buffer[k] == ' ' || text.buffer[k] == '\t')) k++;
        if (k >= text.length || text.buffer[k] != '(')
        {
            write_sv(out, name);
            continue;
        }
        String_View* args;
        size_t arg_count, end;
        if (!split_args(scratch, text, k, &args, &arg_count, &end))
        {
            write_sv(out, name);
            continue;
        }
        i = end;

        // A call with the wrong number of arguments expands to nothing, like CfgConvert does.
        size_t n = arg_count;
        if (n == 1 && m.param_count == 0 && sv_trim_space(args[0]).length == 0) n = 0;
        if (n != m.param_count) continue;

        // Arguments are expanded before substitution. Whitespace inside them is kept.
        String_View* expanded = ARENA_ARRAY(scratch, String_View, arg_count + 1);
        for (size_t a = 0; a < arg_count; a++)
        {
            Writer b = writer_make(scratch, args[a].length + 16);
            expand(ctx, args[a], &b);
            expanded[a] = writer_sv(&b);
        }
        String_View substituted = substitute(scratch, &m, expanded, arg_count);

        *ARRAY_PUSH(scratch, ctx->disabled, ctx->disabled_count, ctx->disabled_cap) = name;
        expand(ctx, substituted, out);
        ctx->disabled_count--;
    }
}

static void expand_line(Cfg_Preprocessor* pp, String_View line, String_View file, int line_no, Writer* out)
{
    Expand_Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.pp = pp;
    ctx.file = file;
    ctx.line = line_no;
    expand(&ctx, line, out);
}

// ---- #if ----

static double eval_if(Cfg_Preprocessor* pp, String_View expr, String_View file, int line)
{
    Arena* scratch = pp->scratch;
    // `defined(X)` and `__has_include("x")` are resolved before expansion.
    Writer b = writer_make(scratch, expr.length + 16);
    size_t i = 0;
    while (i < expr.length)
    {
        String_View rest = sv_from(expr, i);
        bool is_def = sv_starts_with(rest, SV("defined"));
        if (is_def || sv_starts_with(rest, SV("__has_include")))
        {
            size_t j = i + (is_def ? 7 : 13);
            while (j < expr.length && expr.buffer[j] == ' ') j++;
            bool paren = j < expr.length && expr.buffer[j] == '(';
            if (paren) j++;
            while (j < expr.length && expr.buffer[j] == ' ') j++;
            size_t k = j;
            if (is_def)
            {
                while (k < expr.length && is_ident_char(expr.buffer[k])) k++;
                write_str(&b, find_macro(pp, sv_slice(expr, j, k)) ? "1" : "0");
            }
            else
            {
                while (k < expr.length && expr.buffer[k] != ')') k++;
                String_View inc = include_path(trim_set(sv_slice(expr, j, k), " "));
                bool found = false;
                if (pp->resolver && inc.length > 0)
                {
                    String_View p, contents;
                    found = pp->resolver(pp, inc, file, scratch, &p, &contents);
                }
                write_str(&b, found ? "1" : "0");
            }
            if (paren)
            {
                while (k < expr.length && expr.buffer[k] != ')') k++;
                k++;
            }
            i = k;
            continue;
        }
        write_u8(&b, (uint8_t)expr.buffer[i]);
        i++;
    }
    Writer out = writer_make(scratch, b.len + 16);
    Expand_Ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.pp = pp;
    ctx.file = file;
    ctx.line = line;
    expand(&ctx, writer_sv(&b), &out);
    Cfg_Eval_Value v;
    cfg_eval_expression(writer_sv(&out), NULL, NULL, scratch, &v);
    return v.number;
}

static Arma_Error preprocess_into(Cfg_Preprocessor* pp, String_View source, String_View file_name, Writer* out)
{
    if (pp->depth >= MAX_INCLUDE_DEPTH) return ARMA_ERR_INVALID_DATA;
    pp->depth++;
    Arena* scratch = pp->scratch;
    Arma_Error result = ARMA_OK;

    String_View text = strip_comments(scratch, cfg_decode_text(scratch, (const uint8_t*)source.buffer, source.length));
    Cond* conds = NULL;
    size_t cond_count = 0, cond_cap = 0;
    int line_no = 0;

    String_View rest = text;
    while (rest.length > 0)
    {
        // Take one logical line: a backslash at the end of a line continues it.
        int nl_count = 0;
        Writer b = writer_make(scratch, 128);
        for (;;)
        {
            long long i = sv_index_byte(rest, '\n');
            String_View seg = i < 0 ? rest : sv_slice(rest, 0, (size_t)i);
            rest = i < 0 ? SV("") : sv_from(rest, (size_t)i + 1);
            nl_count++;
            seg = trim_right_set(seg, "\r");
            String_View trimmed = trim_right_set(seg, " \t");
            if (trimmed.length > 0 && trimmed.buffer[trimmed.length - 1] == '\\' && rest.length > 0)
            {
                write_bytes(&b, trimmed.buffer, trimmed.length - 1);
                continue;
            }
            write_sv(&b, seg);
            break;
        }
        String_View line = writer_sv(&b);
        line_no += nl_count;
        bool on = cond_count == 0 || conds[cond_count - 1].active;

        String_View trimmed = trim_left_set(line, " \t");
        if (trimmed.length > 0 && trimmed.buffer[0] == '#')
        {
            String_View directive = trim_left_set(sv_from(trimmed, 1), " \t");
            String_View name = first_ident(directive);
            // Only leading whitespace: a #define body keeps its trailing tabs.
            String_View arg = trim_left_set(sv_from(directive, name.length), " \t");

            if (sv_eq(name, SV("ifdef")) || sv_eq(name, SV("ifndef")))
            {
                bool defined = find_macro(pp, first_ident(arg)) != NULL;
                bool cond = sv_eq(name, SV("ifdef")) ? defined : !defined;
                Cond* c = ARRAY_PUSH(scratch, conds, cond_count, cond_cap);
                c->active = on && cond;
                c->parent_on = on;
            }
            else if (sv_eq(name, SV("if")))
            {
                bool val = false;
                if (on) val = eval_if(pp, arg, file_name, line_no) != 0;
                Cond* c = ARRAY_PUSH(scratch, conds, cond_count, cond_cap);
                c->active = on && val;
                c->parent_on = on;
            }
            else if (sv_eq(name, SV("else")))
            {
                if (cond_count == 0 || conds[cond_count - 1].seen_else)
                {
                    result = fail_at(pp, file_name, line_no, ARMA_ERR_INVALID_DATA);
                    goto done;
                }
                Cond* c = &conds[cond_count - 1];
                c->seen_else = true;
                c->active = c->parent_on && !c->active;
            }
            else if (sv_eq(name, SV("endif")))
            {
                if (cond_count == 0)
                {
                    result = fail_at(pp, file_name, line_no, ARMA_ERR_INVALID_DATA);
                    goto done;
                }
                cond_count--;
            }
            else if (on)
            {
                if (sv_eq(name, SV("define")))
                {
                    parse_define(pp, arg);
                }
                else if (sv_eq(name, SV("undef")))
                {
                    str_map_remove(&pp->defines, first_ident(arg));
                }
                else if (sv_eq(name, SV("include")))
                {
                    String_View inc = include_path(arg);
                    if (!pp->resolver || inc.length == 0)
                    {
                        result = fail_at(pp, file_name, line_no, ARMA_ERR_INVALID_DATA);
                        goto done;
                    }
                    String_View path, contents;
                    if (!pp->resolver(pp, inc, file_name, scratch, &path, &contents))
                    {
                        result = fail_at(pp, file_name, line_no, ARMA_ERR_NOT_FOUND);
                        goto done;
                    }
                    result = preprocess_into(pp, contents, path, out);
                    if (result != ARMA_OK) goto done;
                    write_u8(out, '\n');
                }
                // Unknown directives (#line, #pragma ...) are ignored, like the game does.
            }
            // Keep line numbers stable for directives.
            for (int k = 0; k < nl_count - 1; k++) write_u8(out, '\n');
            if (!sv_eq(name, SV("include"))) write_u8(out, '\n');
            continue;
        }

        if (on) expand_line(pp, line, file_name, line_no, out);
        for (int k = 0; k < nl_count - 1; k++) write_u8(out, '\n');
        write_u8(out, '\n');
    }
    if (cond_count != 0) result = fail_at(pp, file_name, line_no, ARMA_ERR_INVALID_DATA);
done:
    pp->depth--;
    return result;
}

Arma_Error cfg_preprocess(Cfg_Preprocessor* pp, String_View source, String_View file_name, String_View* result)
{
    *result = SV("");
    Arena local = {0};
    bool own_scratch = pp->scratch == NULL;
    if (own_scratch) pp->scratch = &local;
    Writer out = writer_make(pp->arena, source.length + source.length / 4 + 16);
    Arma_Error err = preprocess_into(pp, source, file_name, &out);
    if (own_scratch)
    {
        arena_free(&local);
        pp->scratch = NULL;
    }
    if (err != ARMA_OK) return err;
    write_u8(&out, 0);
    *result = string_view((char*)out.buf, out.len - 1);
    return ARMA_OK;
}

// ---- expressions ----

typedef struct Eval_State
{
    String_View s;
    size_t i;
    Cfg_Eval_Lookup lookup;
    void* user;
    bool ok;
    Arena* arena;
} Eval_State;

static Cfg_Eval_Value eval_or(Eval_State* st);

static void skip_ws(Eval_State* st)
{
    while (st->i < st->s.length && in_set(st->s.buffer[st->i], " \t\n\r")) st->i++;
}

static bool accept(Eval_State* st, const char* op)
{
    skip_ws(st);
    size_t n = strlen(op);
    if (st->s.length - st->i >= n && memcmp(st->s.buffer + st->i, op, n) == 0)
    {
        st->i += n;
        return true;
    }
    return false;
}

static bool accept_word(Eval_State* st, const char* word)
{
    skip_ws(st);
    size_t n = strlen(word);
    String_View rest = sv_from(st->s, st->i);
    if (rest.length < n || !sv_eq_fold(sv_slice(rest, 0, n), string_view((char*)word, n))) return false;
    if (rest.length > n && is_ident_char(rest.buffer[n])) return false;
    st->i += n;
    return true;
}

// SQF numbers are f32: every intermediate result is rounded to f32.
static Cfg_Eval_Value num(double v)
{
    Cfg_Eval_Value r;
    memset(&r, 0, sizeof(r));
    r.number = (double)(float)v;
    return r;
}

static bool truthy(Cfg_Eval_Value v)
{
    return v.is_string ? v.str.length > 0 : v.number != 0;
}

static Cfg_Eval_Value eval_unary(Eval_State* st);

static Cfg_Eval_Value eval_primary(Eval_State* st)
{
    Cfg_Eval_Value none;
    memset(&none, 0, sizeof(none));
    skip_ws(st);
    if (st->i >= st->s.length)
    {
        st->ok = false;
        return none;
    }
    const char* s = st->s.buffer;
    size_t n = st->s.length;
    char c = s[st->i];
    if (c == '(')
    {
        st->i++;
        Cfg_Eval_Value v = eval_or(st);
        if (!accept(st, ")")) st->ok = false;
        return v;
    }
    if (c == '"' || c == '\'')
    {
        size_t j = st->i + 1;
        Writer b = writer_make(st->arena, 32);
        while (j < n)
        {
            if (s[j] == c)
            {
                if (j + 1 < n && s[j + 1] == c)
                {
                    write_u8(&b, (uint8_t)c);
                    j += 2;
                    continue;
                }
                break;
            }
            write_u8(&b, (uint8_t)s[j]);
            j++;
        }
        st->i = j + 1;
        Cfg_Eval_Value v = none;
        v.str = writer_sv(&b);
        v.is_string = true;
        return v;
    }
    if ((c >= '0' && c <= '9') || c == '.')
    {
        size_t j = st->i;
        if (c == '0' && j + 1 < n && (s[j + 1] == 'x' || s[j + 1] == 'X'))
        {
            j += 2;
            while (j < n && is_ident_char(s[j])) j++;
            char buf[64];
            size_t len = j - st->i - 2 < sizeof(buf) - 1 ? j - st->i - 2 : sizeof(buf) - 1;
            memcpy(buf, s + st->i + 2, len);
            buf[len] = 0;
            long long v = strtoll(buf, NULL, 16);
            st->i = j;
            return num((double)v);
        }
        while (j < n && ((s[j] >= '0' && s[j] <= '9') || s[j] == '.')) j++;
        if (j < n && (s[j] == 'e' || s[j] == 'E'))
        {
            j++;
            if (j < n && (s[j] == '+' || s[j] == '-')) j++;
            while (j < n && s[j] >= '0' && s[j] <= '9') j++;
        }
        char buf[128];
        size_t len = j - st->i < sizeof(buf) - 1 ? j - st->i : sizeof(buf) - 1;
        memcpy(buf, s + st->i, len);
        buf[len] = 0;
        char* end;
        double v = strtod(buf, &end);
        if (end != buf + len || len == 0)
        {
            st->ok = false;
            v = 0;
        }
        st->i = j;
        return num(v);
    }
    if (is_ident_start(c))
    {
        size_t j = st->i;
        while (j < n && is_ident_char(s[j])) j++;
        String_View name = sv_slice(st->s, st->i, j);
        st->i = j;
        if (st->lookup)
        {
            Cfg_Eval_Value v;
            if (st->lookup(st->user, name, &v)) return v;
        }
        return num(0);
    }
    st->ok = false;
    return none;
}

static double rad(double deg)
{
    return (double)((float)deg * (float)(CFG_PI / 180));
}

static Cfg_Eval_Value eval_unary(Eval_State* st)
{
    const double DEG = CFG_PI / 180;
    if (accept(st, "!")) return num(truthy(eval_unary(st)) ? 0 : 1);
    if (accept(st, "-")) return num(-eval_unary(st).number);
    if (accept(st, "+")) return eval_unary(st);
    // SQF unary commands; trigonometry is in degrees. Angles are converted to radians in f32 (as SQF does), the
    // function itself runs in double.
    if (accept_word(st, "sin")) return num(sin(rad(eval_unary(st).number)));
    if (accept_word(st, "cos")) return num(cos(rad(eval_unary(st).number)));
    if (accept_word(st, "tan")) return num(tan(rad(eval_unary(st).number)));
    if (accept_word(st, "asin")) return num(asin(eval_unary(st).number) / DEG);
    if (accept_word(st, "acos")) return num(acos(eval_unary(st).number) / DEG);
    if (accept_word(st, "atan")) return num(atan(eval_unary(st).number) / DEG);
    if (accept_word(st, "sqrt")) return num(sqrt(eval_unary(st).number));
    if (accept_word(st, "abs")) return num(fabs(eval_unary(st).number));
    if (accept_word(st, "floor")) return num(floor(eval_unary(st).number));
    if (accept_word(st, "ceil")) return num(ceil(eval_unary(st).number));
    if (accept_word(st, "round")) return num(round(eval_unary(st).number));
    if (accept_word(st, "ln")) return num(log(eval_unary(st).number));
    if (accept_word(st, "log")) return num(log10(eval_unary(st).number));
    if (accept_word(st, "exp")) return num(exp(eval_unary(st).number));
    if (accept_word(st, "rad")) return num(eval_unary(st).number * DEG);
    if (accept_word(st, "deg")) return num(eval_unary(st).number / DEG);
    return eval_primary(st);
}

static Cfg_Eval_Value eval_pow(Eval_State* st)
{
    Cfg_Eval_Value l = eval_unary(st);
    while (accept(st, "^"))
    {
        Cfg_Eval_Value r = eval_unary(st);
        l = num(pow(l.number, r.number));
    }
    return l;
}

static double eval_fmod(double a, double b)
{
    return b != 0 ? a - b * (double)(long long)(a / b) : 0;
}

static Cfg_Eval_Value eval_mul(Eval_State* st)
{
    Cfg_Eval_Value l = eval_pow(st);
    for (;;)
    {
        if (accept(st, "*")) l = num(l.number * eval_pow(st).number);
        else if (accept(st, "/")) l = num(l.number / eval_pow(st).number);
        else if (accept(st, "%") || accept_word(st, "mod")) l = num(eval_fmod(l.number, eval_pow(st).number));
        else if (accept_word(st, "atan2")) l = num(atan2(l.number, eval_pow(st).number) * 180 / CFG_PI);
        else return l;
    }
}

static Cfg_Eval_Value eval_add(Eval_State* st)
{
    Cfg_Eval_Value l = eval_mul(st);
    for (;;)
    {
        if (accept(st, "+"))
        {
            Cfg_Eval_Value r = eval_mul(st);
            if (l.is_string || r.is_string)
            {
                Writer b = writer_make(st->arena, l.str.length + r.str.length + 1);
                write_sv(&b, l.str);
                write_sv(&b, r.str);
                memset(&l, 0, sizeof(l));
                l.str = writer_sv(&b);
                l.is_string = true;
            }
            else
            {
                l = num(l.number + r.number);
            }
        }
        else if (accept(st, "-"))
        {
            l = num(l.number - eval_mul(st).number);
        }
        else if (accept_word(st, "min"))
        {
            double r = eval_mul(st).number;
            l = num(l.number < r ? l.number : r);
        }
        else if (accept_word(st, "max"))
        {
            double r = eval_mul(st).number;
            l = num(l.number > r ? l.number : r);
        }
        else
        {
            return l;
        }
    }
}

static bool same(Cfg_Eval_Value a, Cfg_Eval_Value b)
{
    return a.number == b.number && sv_eq(a.str, b.str);
}

static Cfg_Eval_Value eval_cmp(Eval_State* st)
{
    Cfg_Eval_Value l = eval_add(st);
    for (;;)
    {
        if (accept(st, "==")) l = num(same(l, eval_add(st)) ? 1 : 0);
        else if (accept(st, "!=")) l = num(same(l, eval_add(st)) ? 0 : 1);
        else if (accept(st, "<=")) l = num(l.number <= eval_add(st).number ? 1 : 0);
        else if (accept(st, ">=")) l = num(l.number >= eval_add(st).number ? 1 : 0);
        else if (accept(st, "<")) l = num(l.number < eval_add(st).number ? 1 : 0);
        else if (accept(st, ">")) l = num(l.number > eval_add(st).number ? 1 : 0);
        else return l;
    }
}

static Cfg_Eval_Value eval_and(Eval_State* st)
{
    Cfg_Eval_Value l = eval_cmp(st);
    while (accept(st, "&&"))
    {
        Cfg_Eval_Value r = eval_cmp(st);
        l = num(truthy(l) && truthy(r) ? 1 : 0);
    }
    return l;
}

static Cfg_Eval_Value eval_or(Eval_State* st)
{
    Cfg_Eval_Value l = eval_and(st);
    while (accept(st, "||"))
    {
        Cfg_Eval_Value r = eval_and(st);
        l = num(truthy(l) || truthy(r) ? 1 : 0);
    }
    return l;
}

bool cfg_eval_expression(String_View s, Cfg_Eval_Lookup lookup, void* user, Arena* arena, Cfg_Eval_Value* out)
{
    Eval_State st;
    st.s = s;
    st.i = 0;
    st.lookup = lookup;
    st.user = user;
    st.ok = true;
    st.arena = arena;
    *out = eval_or(&st);
    skip_ws(&st);
    if (st.i != st.s.length) st.ok = false;
    return st.ok;
}
