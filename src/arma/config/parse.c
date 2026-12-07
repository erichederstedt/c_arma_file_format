/*
Parses preprocessed config text.

    file      := { statement }
    statement := "class" NAME [ ":" PARENT ] "{" { statement } "}" ";"
               | "class" NAME ";"
               | "delete" NAME ";"
               | "enum" "{" NAME [ "=" expr ] { "," ... } "}" ";"
               | "__EXEC" "(" assignments ")"
               | NAME "=" value ";"
               | NAME "[" "]" ( "=" | "+=" | "-=" ) array ";"
    value     := "string" | number | __EVAL(expr) | unquoted text up to ';'
    array     := "{" [ (value | array) { "," (value | array) } ] "}"

Unquoted values that are numbers become numbers (i32 if integral and in range, otherwise f32); anything else is
kept as a string, as the binariser does. A missing ';' before '}' is tolerated.
*/

#include "arma/config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Exec_Var
{
    String_View name;
    Cfg_Eval_Value value;
    bool set;
} Exec_Var;

typedef struct Parser
{
    const char* s;
    size_t n;
    size_t i;
    Arena* arena;
    Arena* scratch;
    Cfg_Parse_Info* info;
    bool failed;
    Exec_Var* vars; // set by __EXEC, read by __EVAL, in order of first assignment
    size_t var_count, var_cap;
    Config* cfg;
} Parser;

static bool is_ident_start(char c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool is_ident_char(char c)
{
    return is_ident_start(c) || (c >= '0' && c <= '9');
}

static void fail(Parser* p, const char* msg)
{
    if (p->failed) return;
    p->failed = true;
    if (p->info)
    {
        size_t end = p->i < p->n ? p->i : p->n;
        int line = 1;
        for (size_t k = 0; k < end; k++) line += p->s[k] == '\n';
        p->info->line = line;
        p->info->message = msg;
    }
}

// Whether only spaces and control bytes come before `i` on its line.
static bool at_line_start(const char* s, size_t i)
{
    while (i > 0 && s[i - 1] != '\n')
    {
        if ((uint8_t)s[i - 1] > ' ') return false;
        i--;
    }
    return true;
}

static void skip_space(Parser* p)
{
    while (p->i < p->n)
    {
        uint8_t c = (uint8_t)p->s[p->i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0xEF || c == 0xBB || c == 0xBF)
        {
            // (the UTF-8 BOM bytes only ever appear at the start of included files)
            p->i++;
            continue;
        }
        if (c < ' ' && at_line_start(p->s, p->i))
        {
            // CfgConvert skips control bytes before the first text of a line (a stray 0x01 ends some Arma 2
            // sample rvmats); after text on the same line they are an error, as here.
            p->i++;
            continue;
        }
        break;
    }
}

static char peek(Parser* p)
{
    skip_space(p);
    return p->i < p->n ? p->s[p->i] : 0;
}

static bool expect(Parser* p, char c)
{
    if (peek(p) != c)
    {
        fail(p, "unexpected character");
        return false;
    }
    p->i++;
    return true;
}

static String_View ident(Parser* p)
{
    skip_space(p);
    size_t start = p->i;
    while (p->i < p->n && is_ident_char(p->s[p->i])) p->i++;
    if (p->i == start) fail(p, "expected a name");
    return string_view((char*)p->s + start, p->i - start);
}

static void end_statement(Parser* p)
{
    size_t start = p->i;
    char c = peek(p);
    if (c == ';')
    {
        p->i++;
    }
    else if (c != '}' && c != 0 && !memchr(p->s + start, '\n', p->i - start))
    {
        // A line break also ends a statement: the game accepts `face = "Face21"` without ';'.
        fail(p, "expected ';'");
    }
}

// ---- values ----

static bool is_hex_digits(String_View s)
{
    if (s.length == 0) return false;
    for (size_t i = 0; i < s.length; i++)
    {
        char c = s.buffer[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

static bool is_digits(String_View s)
{
    if (s.length == 0) return false;
    for (size_t i = 0; i < s.length; i++)
    {
        if (s.buffer[i] < '0' || s.buffer[i] > '9') return false;
    }
    return true;
}

// [+-] digits [. digits] [e [+-] digits], with at least one digit before the exponent.
static bool is_decimal(String_View s)
{
    size_t i = 0, n = s.length;
    const char* b = s.buffer;
    if (i < n && (b[i] == '+' || b[i] == '-')) i++;
    int digits = 0;
    while (i < n && b[i] >= '0' && b[i] <= '9')
    {
        i++;
        digits++;
    }
    if (i < n && b[i] == '.')
    {
        i++;
        while (i < n && b[i] >= '0' && b[i] <= '9')
        {
            i++;
            digits++;
        }
    }
    if (digits == 0) return false;
    if (i < n && (b[i] == 'e' || b[i] == 'E'))
    {
        i++;
        if (i < n && (b[i] == '+' || b[i] == '-')) i++;
        int exp_digits = 0;
        while (i < n && b[i] >= '0' && b[i] <= '9')
        {
            i++;
            exp_digits++;
        }
        if (exp_digits == 0) return false;
    }
    return i == n;
}

// Parses digits of `base` into a u64; false on overflow (the value is then undefined).
static bool parse_u64(String_View s, unsigned base, uint64_t* out)
{
    uint64_t v = 0;
    for (size_t i = 0; i < s.length; i++)
    {
        char c = s.buffer[i];
        unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0') : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10) : (unsigned)(c - 'A' + 10);
        if (v > (UINT64_MAX - d) / base) return false;
        v = v * base + d;
    }
    *out = v;
    return true;
}

// strtod of a String_View (the whole text must be a number).
static bool parse_f64(String_View s, double* out)
{
    char buf[512];
    if (s.length == 0 || s.length >= sizeof(buf)) return false;
    memcpy(buf, s.buffer, s.length);
    buf[s.length] = 0;
    char* end;
    *out = strtod(buf, &end);
    return end == buf + s.length;
}

Cfg_Value cfg_classify(String_View raw, bool in_array)
{
    if (raw.length == 0) return cfg_string(raw);
    if (raw.length > 2 && (raw.buffer[0] == 'd' || raw.buffer[0] == 'D') && (raw.buffer[1] == 'b' || raw.buffer[1] == 'B'))
    {
        double db;
        String_View rest = sv_from(raw, 2);
        if (parse_f64(rest, &db) && is_decimal(rest))
        {
            // Matches the binariser bit for bit: exp(db * 0.05f * ln 10) in double precision.
            return cfg_float((float)exp(db * (double)0.05f * log(10.0)));
        }
    }

    String_View s = raw;
    bool neg = false;
    if (s.buffer[0] == '-' || s.buffer[0] == '+')
    {
        neg = s.buffer[0] == '-';
        s = sv_from(s, 1);
    }
    if (s.length == 0) return cfg_string(raw);

    int64_t integer = 0;
    bool is_int = false, is_hex = false;
    if (s.length > 2 && s.buffer[0] == '0' && (s.buffer[1] == 'x' || s.buffer[1] == 'X'))
    {
        String_View digits = sv_from(s, 2);
        if (is_hex_digits(digits))
        {
            // Past 64 bits CfgConvert saturates to all ones (-1).
            uint64_t v;
            if (!parse_u64(digits, 16, &v)) v = UINT64_MAX;
            integer = (int64_t)v;
            is_int = is_hex = true;
        }
    }
    else if (is_digits(s))
    {
        uint64_t v;
        bool ok = parse_u64(s, 10, &v);
        if (in_array && (!ok || v > (uint64_t)INT32_MAX + 1))
        {
            // Large integers in arrays are floats of their value.
            double f;
            if (parse_f64(raw, &f)) return cfg_float((float)f);
        }
        // Outside arrays CfgConvert saturates to the i64 range.
        if (!ok) v = UINT64_MAX;
        if (neg && v > (uint64_t)INT64_MAX) return cfg_int64(INT64_MIN);
        if (!neg && v > (uint64_t)INT64_MAX) return cfg_int64(INT64_MAX);
        integer = (int64_t)v;
        is_int = true;
    }
    if (is_int)
    {
        // Hex values that fit in 32 bits wrap around into i32 (0xFFFF0001 is -65535).
        if (is_hex && integer >= 0 && integer <= (int64_t)UINT32_MAX) integer = (int64_t)(int32_t)(uint32_t)integer;
        if (neg) integer = (int64_t)(0 - (uint64_t)integer);
        if (integer >= INT32_MIN && integer <= INT32_MAX) return cfg_int((int32_t)integer);
        return in_array ? cfg_float((float)integer) : cfg_int64(integer);
    }

    if (is_decimal(raw))
    {
        double v;
        if (parse_f64(raw, &v)) return cfg_float((float)v);
    }
    return cfg_string(raw);
}

static Exec_Var* find_var(Parser* p, String_View name)
{
    for (size_t i = 0; i < p->var_count; i++)
    {
        if (sv_eq(p->vars[i].name, name)) return &p->vars[i];
    }
    return NULL;
}

static bool lookup_var(void* user, String_View name, Cfg_Eval_Value* out)
{
    Parser* p = (Parser*)user;
    // Undefined variables are nil in SQF, and arithmetic on nil gives NaN.
    Exec_Var* v = find_var(p, name);
    if (v && v->set)
    {
        *out = v->value;
        return true;
    }
    memset(out, 0, sizeof(*out));
    out->number = (double)NAN;
    return true;
}

static String_View replace_all(Arena* arena, String_View s, String_View old, String_View with)
{
    Writer w = writer_make(arena, s.length + 1);
    size_t i = 0;
    while (i < s.length)
    {
        if (old.length > 0 && s.length - i >= old.length && memcmp(s.buffer + i, old.buffer, old.length) == 0)
        {
            write_sv(&w, with);
            i += old.length;
        }
        else
        {
            write_u8(&w, (uint8_t)s.buffer[i++]);
        }
    }
    return string_view((char*)(w.buf ? w.buf : (uint8_t*)""), w.len);
}

static String_View trim_blanks(String_View s)
{
    while (s.length > 0 && (s.buffer[0] == ' ' || s.buffer[0] == '\t')) s = sv_from(s, 1);
    while (s.length > 0 && (s.buffer[s.length - 1] == ' ' || s.buffer[s.length - 1] == '\t')) s.length--;
    return s;
}

// Parses a value up to its terminator (';' for properties, ',' or '}' in arrays).
static Cfg_Value parse_string(Parser* p);

static Cfg_Value parse_scalar(Parser* p, bool in_array)
{
    char ch = peek(p);
    if (ch == '"') return parse_string(p);
    // Unquoted text up to the terminator. Commas inside parentheses do not end an array element.
    size_t start = p->i;
    int depth = 0;
    while (p->i < p->n)
    {
        char c = p->s[p->i];
        if (c == '(') depth++;
        else if (c == ')') depth--;
        else if (c == ';' || c == '\n' || c == '\r') break;
        else if (c == ',' && in_array && depth <= 0) break;
        else if (c == '}' && depth <= 0) break;
        p->i++;
    }
    String_View raw = trim_blanks(string_view((char*)p->s + start, p->i - start));

    // A value starting with __EVAL is evaluated as a whole: `__EVAL(a) + 0.16` is one expression.
    if (sv_starts_with(raw, SV("__EVAL")))
    {
        String_View expr = replace_all(p->scratch, raw, SV("__EVAL"), SV(""));
        Cfg_Eval_Value v;
        if (!cfg_eval_expression(expr, lookup_var, p, p->scratch, &v))
        {
            // Needs the game's script engine (localize, getVariable ...): keep the expression as text.
            return cfg_string(raw);
        }
        if (v.is_string)
        {
            return cfg_string(string_view(arena_strndup(p->arena, v.str.buffer ? v.str.buffer : "", v.str.length), v.str.length));
        }
        if (v.number != v.number) return cfg_string(SV("scalar NaN")); // what SQF's str gives for NaN
        // The result goes through SQF's number formatting (6 significant digits) before it is stored.
        char buf[64];
        int len = snprintf(buf, sizeof(buf), "%.6g", v.number);
        Cfg_Value c = cfg_classify(string_view(buf, (size_t)len), in_array);
        if (c.type == CFG_STRING) c.as.str = string_view(arena_strndup(p->arena, buf, (size_t)len), (size_t)len);
        return c;
    }
    return cfg_classify(raw, in_array);
}

// One double-quoted piece at the cursor, with "" unescaped.
static bool string_piece(Parser* p, String_View* out)
{
    p->i++;
    size_t start = p->i;
    bool has_escape = false;
    while (p->i < p->n)
    {
        if (p->s[p->i] == '"')
        {
            if (p->i + 1 < p->n && p->s[p->i + 1] == '"')
            {
                has_escape = true;
                p->i += 2;
                continue;
            }
            break;
        }
        p->i++;
    }
    if (p->i >= p->n)
    {
        fail(p, "unterminated string");
        return false;
    }
    String_View raw = string_view((char*)p->s + start, p->i - start);
    p->i++;
    *out = has_escape ? replace_all(p->arena, raw, SV("\"\""), SV("\"")) : raw;
    return true;
}

// Is the next thing `\n "`, the continuation of a multi-line string?
static bool continues_with_newline(Parser* p)
{
    size_t j = p->i;
    while (j < p->n && (p->s[j] == ' ' || p->s[j] == '\t')) j++;
    if (j + 1 >= p->n || p->s[j] != '\\' || p->s[j + 1] != 'n') return false;
    j += 2;
    while (j < p->n && (p->s[j] == ' ' || p->s[j] == '\t' || p->s[j] == '\r' || p->s[j] == '\n')) j++;
    return j < p->n && p->s[j] == '"';
}

static Cfg_Value parse_string(Parser* p)
{
    Cfg_Value none;
    memset(&none, 0, sizeof(none));
    String_View first;
    if (!string_piece(p, &first)) return none;
    // Eden's multi-line strings: `"line 1" \n "line 2"` joins the pieces with a line break.
    if (!continues_with_newline(p)) return cfg_string(first);
    Writer b = writer_make(p->arena, first.length + 64);
    write_sv(&b, first);
    while (continues_with_newline(p))
    {
        skip_space(p);
        p->i += 2; // the \n
        skip_space(p);
        String_View piece;
        if (!string_piece(p, &piece)) return none;
        write_u8(&b, '\n');
        write_sv(&b, piece);
    }
    return cfg_string(string_view((char*)b.buf, b.len));
}

static Cfg_Value parse_array(Parser* p, int depth)
{
    Cfg_Value v;
    memset(&v, 0, sizeof(v));
    if (depth > CFG_MAX_DEPTH)
    {
        fail(p, "arrays nested too deep");
        return v;
    }
    v.type = CFG_ARRAY;
    p->i++; // '{'
    size_t cap = 0;
    while (!p->failed)
    {
        char ch = peek(p);
        if (ch == '}')
        {
            p->i++;
            break;
        }
        if (ch == 0)
        {
            fail(p, "missing '}' in array");
            break;
        }
        Cfg_Value item = ch == '{' ? parse_array(p, depth + 1) : parse_scalar(p, true);
        *ARRAY_PUSH(p->arena, v.as.array.items, v.as.array.count, cap) = item;
        ch = peek(p);
        if (ch == ',' || ch == ';')
        {
            // Some shipped missions separate array items with ';' (OFP campaigns) or forget a '}' before it;
            // treating it like ',' handles both.
            p->i++;
        }
        else if (ch != '}')
        {
            fail(p, "expected ',' or '}'");
        }
    }
    return v;
}

// Returns the text between the '(' at the cursor and its matching ')', and moves past it.
static String_View paren_content(Parser* p)
{
    skip_space(p);
    if (p->i >= p->n || p->s[p->i] != '(')
    {
        fail(p, "expected '('");
        return SV("");
    }
    int depth = 0;
    size_t start = p->i + 1;
    while (p->i < p->n)
    {
        char c = p->s[p->i];
        if (c == '"' || c == '\'')
        {
            p->i++;
            while (p->i < p->n && p->s[p->i] != c) p->i++;
        }
        else if (c == '(')
        {
            depth++;
        }
        else if (c == ')')
        {
            depth--;
            if (depth == 0)
            {
                String_View content = string_view((char*)p->s + start, p->i - start);
                p->i++;
                return content;
            }
        }
        p->i++;
    }
    fail(p, "missing ')'");
    return SV("");
}

// __EXEC(a = 1; b = a + 2)
static void parse_exec(Parser* p)
{
    String_View body = paren_content(p);
    for (;;)
    {
        long long semi = sv_index_byte(body, ';');
        String_View stmt = semi < 0 ? body : sv_slice(body, 0, (size_t)semi);
        long long eq = sv_index_byte(stmt, '=');
        if (eq >= 0)
        {
            String_View name = sv_trim_space(sv_slice(stmt, 0, (size_t)eq));
            Cfg_Eval_Value v;
            Exec_Var* var = find_var(p, name);
            if (!cfg_eval_expression(sv_from(stmt, (size_t)eq + 1), lookup_var, p, p->scratch, &v))
            {
                // Needs the game's script engine: the variable stays undefined (nil, so NaN in arithmetic).
                if (var) var->set = false;
            }
            else
            {
                if (!var)
                {
                    var = ARRAY_PUSH(p->scratch, p->vars, p->var_count, p->var_cap);
                    var->name = name;
                }
                var->value = v;
                var->set = true;
            }
        }
        if (semi < 0) break;
        body = sv_from(body, (size_t)semi + 1);
    }
    if (peek(p) == ';') p->i++;
}

static void parse_enum(Parser* p)
{
    Config* cfg = p->cfg;
    if (peek(p) != '{') ident(p); // named enum: the name is not stored
    if (!expect(p, '{')) return;
    int32_t next = 0;
    while (!p->failed)
    {
        if (peek(p) == '}')
        {
            p->i++;
            break;
        }
        String_View name = ident(p);
        if (peek(p) == '=')
        {
            p->i++;
            size_t start = p->i;
            while (p->i < p->n && p->s[p->i] != ',' && p->s[p->i] != '}') p->i++;
            Cfg_Eval_Value v;
            if (!cfg_eval_expression(string_view((char*)p->s + start, p->i - start), NULL, NULL, p->scratch, &v))
            {
                fail(p, "bad enum value");
                return;
            }
            next = (int32_t)v.number;
        }
        Cfg_Enum* e = ARRAY_PUSH(p->arena, cfg->enums, cfg->enum_count, cfg->enum_cap);
        e->name = name;
        e->value = next;
        next++;
        if (peek(p) == ',') p->i++;
    }
    end_statement(p);
}

static void parse_body(Parser* p, Cfg_Class* c, bool top, int depth)
{
    if (depth > CFG_MAX_DEPTH)
    {
        fail(p, "classes nested too deep");
        return;
    }
    while (!p->failed)
    {
        char ch = peek(p);
        if (ch == 0)
        {
            if (!top) fail(p, "missing '}'");
            return;
        }
        if (ch == '}')
        {
            p->i++;
            // Unbalanced braces in shipped missions: the game ignores a stray '}' at the top level.
            if (top) continue;
            if (peek(p) == ';') p->i++;
            return;
        }
        if (ch == ';')
        {
            p->i++;
            continue;
        }
        String_View name = ident(p);
        if (p->failed) return;
        if (sv_eq(name, SV("class")))
        {
            String_View cname = ident(p);
            if (peek(p) == ';')
            {
                p->i++;
                Cfg_Entry* e = cfg_add_entry(p->arena, c);
                e->kind = CFG_ENTRY_EXTERN;
                e->name = cname;
                continue;
            }
            String_View parent = SV("");
            if (peek(p) == ':')
            {
                p->i++;
                parent = ident(p);
            }
            if (!expect(p, '{')) return;
            Cfg_Class* child = cfg_new_class(p->arena, cname, parent, c);
            Cfg_Entry* e = cfg_add_entry(p->arena, c);
            e->kind = CFG_ENTRY_CLASS;
            e->name = cname;
            e->cls = child;
            parse_body(p, child, false, depth + 1);
        }
        else if (sv_eq(name, SV("delete")))
        {
            String_View dname = ident(p);
            Cfg_Entry* e = cfg_add_entry(p->arena, c);
            e->kind = CFG_ENTRY_DELETE;
            e->name = dname;
            end_statement(p);
        }
        else if (sv_eq(name, SV("enum")))
        {
            parse_enum(p);
        }
        else if (sv_eq(name, SV("__EXEC")))
        {
            parse_exec(p);
        }
        else if (peek(p) == '[')
        {
            p->i++;
            if (!expect(p, ']')) return;
            Cfg_Entry_Kind kind = CFG_ENTRY_ARRAY;
            char op = peek(p);
            if (op == '+')
            {
                p->i++;
                kind = CFG_ENTRY_ARRAY_APPEND;
            }
            else if (op == '-')
            {
                p->i++;
                kind = CFG_ENTRY_ARRAY_REMOVE;
            }
            if (!expect(p, '=')) return;
            if (peek(p) != '{')
            {
                fail(p, "expected '{'");
                return;
            }
            Cfg_Value v = parse_array(p, depth);
            Cfg_Entry* e = cfg_add_entry(p->arena, c);
            e->kind = kind;
            e->name = name;
            e->value = v;
            end_statement(p);
        }
        else
        {
            if (!expect(p, '=')) return;
            Cfg_Value v = parse_scalar(p, false);
            Cfg_Entry* e = cfg_add_entry(p->arena, c);
            e->kind = CFG_ENTRY_VALUE;
            e->name = name;
            e->value = v;
            end_statement(p);
        }
    }
}

Arma_Error cfg_parse(Arena* arena, String_View text, Config* out, Cfg_Parse_Info* info)
{
    memset(out, 0, sizeof(*out));
    Config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.source = CFG_SOURCE_TEXT;
    cfg.root = cfg_new_class(arena, SV(""), SV(""), NULL);
    Arena scratch = {0};
    Parser p;
    memset(&p, 0, sizeof(p));
    p.s = text.buffer ? text.buffer : "";
    p.n = text.length;
    p.arena = arena;
    p.scratch = &scratch;
    p.info = info;
    p.cfg = &cfg;
    parse_body(&p, cfg.root, true, 0);
    if (p.failed)
    {
        arena_free(&scratch);
        return ARMA_ERR_INVALID_DATA;
    }
    // Like CfgConvert, the numeric local (`_name`) variables __EXEC leaves behind join the enums, rounded to
    // integers: that is how they appear in binarised configs. Global ones are dropped.
    for (size_t i = 0; i < p.var_count; i++)
    {
        Exec_Var* v = &p.vars[i];
        if (!v->set || v->value.is_string || !sv_starts_with(v->name, SV("_"))) continue;
        bool exists = false;
        for (size_t k = 0; k < cfg.enum_count; k++) exists = exists || sv_eq_fold(cfg.enums[k].name, v->name);
        if (exists) continue;
        Cfg_Enum* e = ARRAY_PUSH(arena, cfg.enums, cfg.enum_count, cfg.enum_cap);
        e->name = string_view(arena_strndup(arena, v->name.buffer, v->name.length), v->name.length);
        e->value = (int32_t)round(v->value.number);
    }
    arena_free(&scratch);
    *out = cfg;
    return ARMA_OK;
}
