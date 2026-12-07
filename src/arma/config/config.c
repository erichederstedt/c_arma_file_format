#include "arma/config.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- loading ----

Arma_Error cfg_load(Arena* arena, const uint8_t* data, size_t size, Config* out)
{
    if (cfg_is_rap(data, size) || cfg_is_compressed_rap(data, size)) return cfg_load_rap(arena, data, size, out);
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, arena);
    return cfg_load_text(&pp, string_view((char*)data, size), SV(""), arena, out);
}

Arma_Error cfg_load_file(Arena* arena, const char* path, Config* out)
{
    memset(out, 0, sizeof(*out));
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    if (cfg_is_rap(data, size) || cfg_is_compressed_rap(data, size)) return cfg_load_rap(arena, data, size, out);
    Cfg_Preprocessor pp;
    cfg_preprocessor_init(&pp, arena);
    pp.resolver = cfg_fs_resolver;
    return cfg_load_text(&pp, string_view((char*)data, size), string_view_s((char*)path), arena, out);
}

Arma_Error cfg_load_text(Cfg_Preprocessor* pp, String_View source, String_View file_name, Arena* arena, Config* out)
{
    memset(out, 0, sizeof(*out));
    String_View text;
    TRY(cfg_preprocess(pp, source, file_name, &text));
    return cfg_parse(arena, text, out, NULL);
}

// ---- the tree ----

Cfg_Class* cfg_new_class(Arena* arena, String_View name, String_View parent, Cfg_Class* outer)
{
    Cfg_Class* c = ARENA_NEW(arena, Cfg_Class);
    c->name = name;
    c->parent = parent;
    c->outer = outer;
    return c;
}

Cfg_Entry* cfg_add_entry(Arena* arena, Cfg_Class* c)
{
    return ARRAY_PUSH(arena, c->entries, c->entry_count, c->entry_cap);
}

Cfg_Entry* cfg_find_entry(const Cfg_Class* c, String_View name)
{
    if (!c) return NULL;
    for (size_t i = 0; i < c->entry_count; i++)
    {
        if (sv_eq_fold(c->entries[i].name, name)) return &c->entries[i];
    }
    return NULL;
}

Cfg_Class* cfg_find_class(const Cfg_Class* c, String_View name)
{
    if (!c) return NULL;
    for (size_t i = 0; i < c->entry_count; i++)
    {
        if (c->entries[i].kind == CFG_ENTRY_CLASS && sv_eq_fold(c->entries[i].name, name)) return c->entries[i].cls;
    }
    return NULL;
}

Cfg_Class* cfg_resolve_parent(const Cfg_Class* c)
{
    if (!c || c->parent.length == 0) return NULL;
    int depth = 0;
    for (const Cfg_Class* scope = c->outer; scope && depth < CFG_MAX_DEPTH; scope = scope->outer)
    {
        depth++;
        // Same scope, but not the class itself (class Foo: Foo refers to the outer scope's Foo).
        for (size_t i = 0; i < scope->entry_count; i++)
        {
            const Cfg_Entry* e = &scope->entries[i];
            if (e->kind == CFG_ENTRY_CLASS && e->cls != c && sv_eq_fold(e->name, c->parent)) return e->cls;
        }
        // Members inherited by the enclosing class.
        Cfg_Class* base = cfg_resolve_parent(scope);
        for (int d = 0; base && d < CFG_MAX_DEPTH; d++)
        {
            Cfg_Class* found = cfg_find_class(base, c->parent);
            if (found && found != c) return found;
            base = cfg_resolve_parent(base);
        }
    }
    return NULL;
}

Cfg_Entry* cfg_get(const Cfg_Class* c, String_View name, Cfg_Class** owner)
{
    const Cfg_Class* cur = c;
    for (int depth = 0; cur && depth < CFG_MAX_DEPTH; depth++)
    {
        Cfg_Entry* e = cfg_find_entry(cur, name);
        if (e)
        {
            if (owner) *owner = (Cfg_Class*)cur;
            return e;
        }
        cur = cfg_resolve_parent(cur);
    }
    if (owner) *owner = NULL;
    return NULL;
}

Cfg_Class* cfg_get_class(const Cfg_Class* c, String_View name)
{
    Cfg_Entry* e = cfg_get(c, name, NULL);
    if (!e || e->kind != CFG_ENTRY_CLASS) return NULL;
    return e->cls;
}

Cfg_Entry* cfg_lookup(const Cfg_Class* c, String_View path)
{
    const Cfg_Class* cur = c;
    String_View rest = path;
    for (;;)
    {
        long long i = sv_index_byte(rest, '/');
        String_View part = i < 0 ? rest : sv_slice(rest, 0, (size_t)i);
        Cfg_Entry* e = cfg_get(cur, part, NULL);
        if (!e) return NULL;
        if (i < 0) return e;
        if (e->kind != CFG_ENTRY_CLASS) return NULL;
        cur = e->cls;
        rest = sv_from(rest, (size_t)i + 1);
    }
}

bool cfg_as_string(Cfg_Value v, String_View* out)
{
    if (v.type == CFG_STRING || v.type == CFG_VARIABLE)
    {
        *out = v.as.str;
        return true;
    }
    *out = SV("");
    return false;
}

bool cfg_as_float(Cfg_Value v, float* out)
{
    switch (v.type)
    {
    case CFG_FLOAT: *out = v.as.f; return true;
    case CFG_INT: *out = (float)v.as.i; return true;
    case CFG_INT64: *out = (float)v.as.i64; return true;
    default: *out = 0; return false;
    }
}

bool cfg_as_int(Cfg_Value v, int64_t* out)
{
    switch (v.type)
    {
    case CFG_INT: *out = v.as.i; return true;
    case CFG_INT64: *out = v.as.i64; return true;
    case CFG_FLOAT: *out = (int64_t)v.as.f; return true;
    default: *out = 0; return false;
    }
}

bool cfg_as_array(Cfg_Value v, Cfg_Array* out)
{
    if (v.type == CFG_ARRAY)
    {
        *out = v.as.array;
        return true;
    }
    out->items = NULL;
    out->count = 0;
    return false;
}

Cfg_Value cfg_string(String_View s)
{
    Cfg_Value v;
    v.type = CFG_STRING;
    v.as.str = s;
    return v;
}

Cfg_Value cfg_float(float f)
{
    Cfg_Value v;
    memset(&v, 0, sizeof(v));
    v.type = CFG_FLOAT;
    v.as.f = f;
    return v;
}

Cfg_Value cfg_int(int32_t i)
{
    Cfg_Value v;
    memset(&v, 0, sizeof(v));
    v.type = CFG_INT;
    v.as.i = i;
    return v;
}

Cfg_Value cfg_int64(int64_t i)
{
    Cfg_Value v;
    memset(&v, 0, sizeof(v));
    v.type = CFG_INT64;
    v.as.i64 = i;
    return v;
}

bool cfg_equal_class(const Cfg_Class* a, const Cfg_Class* b, float float_tolerance)
{
    if ((a == NULL) != (b == NULL)) return false;
    if (!a) return true;
    if (!sv_eq_fold(a->parent, b->parent) || a->entry_count != b->entry_count) return false;
    for (size_t i = 0; i < a->entry_count; i++)
    {
        if (!cfg_equal_entry(&a->entries[i], &b->entries[i], float_tolerance)) return false;
    }
    return true;
}

bool cfg_equal_entry(const Cfg_Entry* a, const Cfg_Entry* b, float float_tolerance)
{
    if (a->kind != b->kind || !sv_eq_fold(a->name, b->name)) return false;
    if (a->kind == CFG_ENTRY_CLASS) return cfg_equal_class(a->cls, b->cls, float_tolerance);
    return cfg_equal_value(a->value, b->value, float_tolerance);
}

bool cfg_equal_value(Cfg_Value a, Cfg_Value b, float float_tolerance)
{
    if (a.type != b.type) return false;
    switch (a.type)
    {
    case CFG_NONE: return true;
    case CFG_STRING:
    case CFG_VARIABLE: return sv_eq(a.as.str, b.as.str);
    case CFG_FLOAT:
    {
        float x = a.as.f, y = b.as.f;
        float m = fabsf(x) > fabsf(y) ? fabsf(x) : fabsf(y);
        return x == y || (x != x && y != y) || fabsf(x - y) <= float_tolerance * m;
    }
    case CFG_INT: return a.as.i == b.as.i;
    case CFG_INT64: return a.as.i64 == b.as.i64;
    case CFG_ARRAY:
        if (a.as.array.count != b.as.array.count) return false;
        for (size_t i = 0; i < a.as.array.count; i++)
        {
            if (!cfg_equal_value(a.as.array.items[i], b.as.array.items[i], float_tolerance)) return false;
        }
        return true;
    }
    return false;
}

// ---- printing ----

static void indent(Writer* w, int depth)
{
    for (int i = 0; i < depth; i++) write_u8(w, '\t');
}

static void write_int(Writer* w, long long v)
{
    char buf[32];
    int n = snprintf(buf, sizeof(buf), "%lld", v);
    write_bytes(w, buf, (size_t)n);
}

static void print_entries(const Cfg_Class* c, Writer* w, int depth)
{
    for (size_t i = 0; i < c->entry_count; i++)
    {
        const Cfg_Entry* e = &c->entries[i];
        indent(w, depth);
        switch (e->kind)
        {
        case CFG_ENTRY_CLASS:
            write_str(w, "class ");
            write_sv(w, e->name);
            if (e->cls->parent.length > 0)
            {
                write_str(w, ": ");
                write_sv(w, e->cls->parent);
            }
            write_u8(w, '\n');
            indent(w, depth);
            write_str(w, "{\n");
            print_entries(e->cls, w, depth + 1);
            indent(w, depth);
            write_str(w, "};\n");
            break;
        case CFG_ENTRY_EXTERN:
            write_str(w, "class ");
            write_sv(w, e->name);
            write_str(w, ";\n");
            break;
        case CFG_ENTRY_DELETE:
            write_str(w, "delete ");
            write_sv(w, e->name);
            write_str(w, ";\n");
            break;
        case CFG_ENTRY_VALUE:
            write_sv(w, e->name);
            write_str(w, " = ");
            cfg_print_value(e->value, w);
            write_str(w, ";\n");
            break;
        case CFG_ENTRY_ARRAY:
        case CFG_ENTRY_ARRAY_APPEND:
        case CFG_ENTRY_ARRAY_REMOVE:
            write_sv(w, e->name);
            write_str(w, e->kind == CFG_ENTRY_ARRAY ? "[] = " : e->kind == CFG_ENTRY_ARRAY_APPEND ? "[] += " : "[] -= ");
            cfg_print_value(e->value, w);
            write_str(w, ";\n");
            break;
        }
    }
}

void cfg_print(const Config* cfg, Writer* w)
{
    if (cfg->enum_count > 0)
    {
        write_str(w, "enum\n{\n");
        bool first = true;
        for (size_t i = 0; i < cfg->enum_count; i++)
        {
            // CWA's CONFIG.BIN has an enum with an empty name, which text cannot express.
            if (cfg->enums[i].name.length == 0) continue;
            if (!first) write_str(w, ",\n");
            write_u8(w, '\t');
            write_sv(w, cfg->enums[i].name);
            write_str(w, " = ");
            write_int(w, cfg->enums[i].value);
            first = false;
        }
        write_str(w, "\n};\n");
    }
    if (cfg->root) print_entries(cfg->root, w, 0);
}

String_View cfg_to_text(const Config* cfg, Arena* arena)
{
    Writer w = writer_make(arena, 4096);
    cfg_print(cfg, &w);
    write_u8(&w, 0);
    return string_view((char*)w.buf, w.len - 1);
}

void cfg_print_value(Cfg_Value v, Writer* w)
{
    switch (v.type)
    {
    case CFG_STRING:
        write_u8(w, '"');
        for (size_t i = 0; i < v.as.str.length; i++)
        {
            if (v.as.str.buffer[i] == '"') write_u8(w, '"');
            write_u8(w, (uint8_t)v.as.str.buffer[i]);
        }
        write_u8(w, '"');
        break;
    case CFG_VARIABLE: write_sv(w, v.as.str); break;
    case CFG_FLOAT: cfg_print_float(v.as.f, w); break;
    case CFG_INT: write_int(w, v.as.i); break;
    case CFG_INT64: write_int(w, v.as.i64); break;
    case CFG_ARRAY:
        write_u8(w, '{');
        for (size_t i = 0; i < v.as.array.count; i++)
        {
            if (i > 0) write_str(w, ", ");
            cfg_print_value(v.as.array.items[i], w);
        }
        write_u8(w, '}');
        break;
    case CFG_NONE: write_str(w, "\"\""); break;
    }
}

void cfg_print_float(float f, Writer* w)
{
    char buf[48];
    size_t n = cfg_format_float_shortest(f, buf);
    write_bytes(w, buf, n);
    bool has = false;
    for (size_t i = 0; i < n; i++)
    {
        char c = buf[i];
        if (c == '.' || c == 'e' || c == 'E' || c == 'i' || c == 'n') has = true;
    }
    if (!has) write_str(w, ".0");
}

/*
Shortest digits: the fewest significant digits whose decimal reads back (strtof, round-half-even) as `f`.
At each length both decimals around `f` are tried, the nearer first, which is how Odin's (Go's) shortest
float printing chooses. `digits` gets the digits without a point, `*point` the decimal point position
(value = 0.digits * 10^point). Returns the digit count.
*/
static int shortest_digits(float f, char* digits, int* point)
{
    for (int n = 1; n <= 9; n++)
    {
        char buf[48];
        snprintf(buf, sizeof(buf), "%.*e", n - 1, (double)f);
        // buf: d[.ddd]e[+-]xx
        char d[16];
        int count = 0;
        const char* p = buf;
        while (*p && *p != 'e')
        {
            if (*p >= '0' && *p <= '9') d[count++] = *p;
            p++;
        }
        int exp10 = atoi(p + 1);
        if (strtof(buf, NULL) == f)
        {
            memcpy(digits, d, (size_t)count);
            *point = exp10 + 1;
            return count;
        }
        // The neighbour on the other side of f, one unit in the last digit away.
        double nearest = strtod(buf, NULL);
        int up = nearest < (double)f;
        char nd[16];
        memcpy(nd, d, (size_t)count);
        int nexp = exp10;
        if (up)
        {
            int i = count - 1;
            while (i >= 0 && nd[i] == '9') nd[i--] = '0';
            if (i >= 0) nd[i]++;
            else
            {
                nd[0] = '1';
                for (int k = 1; k < count; k++) nd[k] = '0';
                nexp++;
            }
        }
        else
        {
            int i = count - 1;
            while (i >= 0 && nd[i] == '0') nd[i--] = '9';
            if (i >= 0) nd[i]--;
            if (nd[0] == '0')
            {
                // 1.00e5 - 1 unit = 9.99e4 (one digit fewer would be needed: keep n digits).
                for (int k = 0; k < count; k++) nd[k] = '9';
                nexp--;
            }
        }
        char alt[48];
        int len = 0;
        alt[len++] = nd[0];
        if (count > 1)
        {
            alt[len++] = '.';
            for (int k = 1; k < count; k++) alt[len++] = nd[k];
        }
        snprintf(alt + len, sizeof(alt) - (size_t)len, "e%d", nexp);
        if (strtof(alt, NULL) == f)
        {
            memcpy(digits, nd, (size_t)count);
            *point = nexp + 1;
            return count;
        }
    }
    // Not reached: 9 significant digits always identify a float.
    char buf[48];
    snprintf(buf, sizeof(buf), "%.8e", (double)f);
    int count = 0;
    const char* p = buf;
    while (*p && *p != 'e')
    {
        if (*p >= '0' && *p <= '9') digits[count++] = *p;
        p++;
    }
    *point = atoi(p + 1) + 1;
    return count;
}

size_t cfg_format_float_shortest(float f, char* buf)
{
    size_t o = 0;
    if (f != f)
    {
        memcpy(buf, "NaN", 4);
        return 3;
    }
    bool neg = signbit(f) != 0;
    if (isinf(f))
    {
        const char* s = neg ? "-Inf" : "Inf";
        strcpy(buf, s);
        return strlen(s);
    }
    if (neg) buf[o++] = '-';
    if (f == 0)
    {
        buf[o++] = '0';
        buf[o] = 0;
        return o;
    }
    char d[16];
    int point;
    int count = shortest_digits(fabsf(f), d, &point);
    while (count > 1 && d[count - 1] == '0') count--;

    int exp = point - 1;
    if (exp < -4 || exp >= 6)
    {
        // d.ddde±xx
        buf[o++] = d[0];
        if (count > 1)
        {
            buf[o++] = '.';
            for (int i = 1; i < count; i++) buf[o++] = d[i];
        }
        buf[o++] = 'e';
        buf[o++] = exp < 0 ? '-' : '+';
        if (exp < 0) exp = -exp;
        if (exp < 10)
        {
            buf[o++] = '0';
            buf[o++] = (char)('0' + exp);
        }
        else if (exp < 100)
        {
            buf[o++] = (char)('0' + exp / 10);
            buf[o++] = (char)('0' + exp % 10);
        }
        else
        {
            buf[o++] = (char)('0' + exp / 100);
            buf[o++] = (char)('0' + exp / 10 % 10);
            buf[o++] = (char)('0' + exp % 10);
        }
    }
    else
    {
        // Integer part, then count - point decimals.
        if (point > 0)
        {
            for (int i = 0; i < point; i++) buf[o++] = i < count ? d[i] : '0';
        }
        else
        {
            buf[o++] = '0';
        }
        int prec = count - point;
        if (prec > 0)
        {
            buf[o++] = '.';
            for (int i = 0; i < prec; i++)
            {
                int k = point + i;
                buf[o++] = k >= 0 && k < count ? d[k] : '0';
            }
        }
    }
    buf[o] = 0;
    return o;
}
