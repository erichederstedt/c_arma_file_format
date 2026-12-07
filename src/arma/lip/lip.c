#include "arma/lip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// An optionally signed decimal integer, the whole of `s`.
static bool parse_int(String_View s, int64_t* out)
{
    size_t i = 0;
    bool neg = false;
    if (i < s.length && (s.buffer[i] == '+' || s.buffer[i] == '-')) neg = s.buffer[i++] == '-';
    if (i == s.length) return false;
    int64_t v = 0;
    for (; i < s.length; i++)
    {
        char c = s.buffer[i];
        if (c < '0' || c > '9' || v > (INT64_MAX - 9) / 10) return false;
        v = v * 10 + (c - '0');
    }
    *out = neg ? -v : v;
    return true;
}

static bool is_float(String_View s)
{
    char buf[64];
    if (s.length == 0 || s.length >= sizeof(buf)) return false;
    memcpy(buf, s.buffer, s.length);
    buf[s.length] = 0;
    char* end;
    (void)strtod(buf, &end);
    return end == buf + s.length;
}

// "12.345" -> 12345. Up to 3 decimals; more are rejected rather than rounded.
static bool parse_ms(String_View s, int64_t* out)
{
    if (s.length == 0) return false;
    long long dot = sv_index_byte(s, '.');
    String_View whole_s = s, frac_s = SV("");
    if (dot >= 0)
    {
        whole_s = sv_slice(s, 0, (size_t)dot);
        frac_s = sv_from(s, (size_t)dot + 1);
    }
    if (frac_s.length > 3 || whole_s.length == 0) return false;
    int64_t whole;
    if (!parse_int(whole_s, &whole) || whole < 0) return false;
    int64_t frac = 0;
    for (size_t i = 0; i < 3; i++)
    {
        frac *= 10;
        if (i < frac_s.length)
        {
            char c = frac_s.buffer[i];
            if (c < '0' || c > '9') return false;
            frac += c - '0';
        }
    }
    *out = whole * 1000 + frac;
    return true;
}

Arma_Error lip_load(Arena* arena, const uint8_t* data, size_t size, Lip* out)
{
    memset(out, 0, sizeof(*out));
    String_View text = string_view((char*)data, size);
    if (sv_starts_with(text, SV("\xEF\xBB\xBF"))) text = sv_from(text, 3);
    out->crlf = sv_index(text, SV("\r\n")) >= 0;
    bool first = true;
    while (text.length > 0)
    {
        long long nl = sv_index_byte(text, '\n');
        String_View line = nl < 0 ? text : sv_slice(text, 0, (size_t)nl);
        text = nl < 0 ? sv_from(text, text.length) : sv_from(text, (size_t)nl + 1);
        String_View s = sv_trim_space(line);
        if (s.length == 0) continue;
        if (first && sv_starts_with(s, SV("frame")))
        {
            String_View rest = sv_trim_space(sv_from(s, 5));
            if (!sv_starts_with(rest, SV("="))) return ARMA_ERR_INVALID_DATA;
            out->frame = sv_trim_space(sv_from(rest, 1));
            if (!is_float(out->frame)) return ARMA_ERR_INVALID_DATA;
            first = false;
            continue;
        }
        first = false;
        long long comma = sv_index_byte(s, ',');
        if (comma < 0) return ARMA_ERR_INVALID_DATA;
        int64_t ms, v;
        if (!parse_ms(sv_trim_space(sv_slice(s, 0, (size_t)comma)), &ms)) return ARMA_ERR_INVALID_DATA;
        if (!parse_int(sv_trim_space(sv_from(s, (size_t)comma + 1)), &v) || v < LIP_END) return ARMA_ERR_INVALID_DATA;
        if (out->key_count > 0 && ms < out->keys[out->key_count - 1].time_ms) return ARMA_ERR_INVALID_DATA;
        Lip_Key* k = ARRAY_PUSH(arena, out->keys, out->key_count, out->key_cap);
        k->time_ms = ms;
        k->value = v;
    }
    return ARMA_OK;
}

Arma_Error lip_load_file(Arena* arena, const char* path, Lip* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return lip_load(arena, data, size, out);
}

Arma_Error lip_save(const Lip* l, Arena* arena, uint8_t** out, size_t* size)
{
    Writer w = writer_make(arena, 16 + 12 * l->key_count);
    const char* nl = l->crlf ? "\r\n" : "\n";
    if (l->frame.length)
    {
        write_str(&w, "frame = ");
        write_sv(&w, l->frame);
        write_str(&w, nl);
    }
    for (size_t i = 0; i < l->key_count; i++)
    {
        const Lip_Key* k = &l->keys[i];
        if (k->time_ms < 0) return ARMA_ERR_INVALID_DATA;
        char buf[64];
        int n = snprintf(buf, sizeof(buf), "%lld.%03lld, %lld%s", (long long)(k->time_ms / 1000),
                         (long long)(k->time_ms % 1000), (long long)k->value, nl);
        write_bytes(&w, buf, (size_t)n);
    }
    *out = w.buf;
    *size = w.len;
    return ARMA_OK;
}

int64_t lip_value_at(const Lip* l, double seconds)
{
    int64_t ms = (int64_t)(seconds * 1000 + 0.5);
    int64_t value = 0;
    for (size_t i = 0; i < l->key_count; i++)
    {
        if (l->keys[i].time_ms > ms) break;
        value = l->keys[i].value;
    }
    return value;
}

double lip_duration(const Lip* l)
{
    if (l->key_count == 0) return 0;
    return (double)l->keys[l->key_count - 1].time_ms / 1000;
}
