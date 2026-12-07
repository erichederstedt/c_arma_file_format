#include "utils/utf8.h"

size_t utf8_decode(const char* str, size_t n, uint32_t* rune)
{
    const unsigned char* s = (const unsigned char*)str;
    if (n == 0)
    {
        *rune = UTF8_RUNE_ERROR;
        return 0;
    }
    unsigned char c = s[0];
    if (c < 0x80)
    {
        *rune = c;
        return 1;
    }
    size_t len;
    uint32_t r, min;
    if (c >= 0xC2 && c <= 0xDF)
    {
        len = 2;
        r = c & 0x1F;
        min = 0x80;
    }
    else if (c >= 0xE0 && c <= 0xEF)
    {
        len = 3;
        r = c & 0x0F;
        min = 0x800;
    }
    else if (c >= 0xF0 && c <= 0xF4)
    {
        len = 4;
        r = c & 0x07;
        min = 0x10000;
    }
    else
    {
        *rune = UTF8_RUNE_ERROR;
        return 1;
    }
    if (n < len)
    {
        *rune = UTF8_RUNE_ERROR;
        return 1;
    }
    for (size_t i = 1; i < len; i++)
    {
        if ((s[i] & 0xC0) != 0x80)
        {
            *rune = UTF8_RUNE_ERROR;
            return 1;
        }
        r = r << 6 | (s[i] & 0x3F);
    }
    if (r < min || r > 0x10FFFF || (r >= 0xD800 && r <= 0xDFFF))
    {
        *rune = UTF8_RUNE_ERROR;
        return 1;
    }
    *rune = r;
    return len;
}

bool utf8_valid(const char* s, size_t n)
{
    size_t i = 0;
    while (i < n)
    {
        if ((unsigned char)s[i] < 0x80)
        {
            i++;
            continue;
        }
        uint32_t r;
        size_t len = utf8_decode(s + i, n - i, &r);
        // A real U+FFFD is 3 bytes long; an error is 1.
        if (r == UTF8_RUNE_ERROR && len == 1) return false;
        i += len;
    }
    return true;
}

size_t utf8_encode(uint32_t r, char out[4])
{
    if ((r >= 0xD800 && r <= 0xDFFF) || r > 0x10FFFF) r = UTF8_RUNE_ERROR;
    if (r < 0x80)
    {
        out[0] = (char)r;
        return 1;
    }
    if (r < 0x800)
    {
        out[0] = (char)(0xC0 | r >> 6);
        out[1] = (char)(0x80 | (r & 0x3F));
        return 2;
    }
    if (r < 0x10000)
    {
        out[0] = (char)(0xE0 | r >> 12);
        out[1] = (char)(0x80 | ((r >> 6) & 0x3F));
        out[2] = (char)(0x80 | (r & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | r >> 18);
    out[1] = (char)(0x80 | ((r >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((r >> 6) & 0x3F));
    out[3] = (char)(0x80 | (r & 0x3F));
    return 4;
}
