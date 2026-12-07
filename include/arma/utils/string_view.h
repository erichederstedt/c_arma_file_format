/* date = October 9th 2023 7:15 pm */

#ifndef STRING_VIEW_H
#define STRING_VIEW_H

#include <stddef.h>

typedef struct String_View
{
    char* buffer;
    size_t length;
} String_View;
String_View string_view(char* buffer, size_t length);
String_View string_view_s(char* buffer);

long long string_view_to_long_long(String_View string_view, int base);
double string_view_to_double(String_View string_view);
int string_view_is_integer(String_View sv, int base);

// Helpers used by the library. A view of NULL with length 0 is the empty string.
#define SV(literal) string_view((char*)(literal), sizeof(literal) - 1)
#define SV_NULL string_view(NULL, 0)
#define SV_FMT "%.*s"
#define SV_ARG(sv) (int)(sv).length, (sv).buffer

String_View sv_slice(String_View sv, size_t start, size_t end); // [start, end), clamped
String_View sv_from(String_View sv, size_t start);               // [start, length), clamped
int sv_eq(String_View a, String_View b);
int sv_eq_c(String_View a, const char* b);
int sv_eq_fold(String_View a, String_View b);                    // ASCII case-insensitive
int sv_starts_with(String_View sv, String_View prefix);
int sv_ends_with(String_View sv, String_View suffix);
int sv_starts_with_fold(String_View sv, String_View prefix);
int sv_ends_with_fold(String_View sv, String_View suffix);
long long sv_index_byte(String_View sv, char c);                 // -1 when absent
long long sv_last_index_byte(String_View sv, char c);
long long sv_index(String_View sv, String_View needle);          // -1 when absent
String_View sv_trim_space(String_View sv);                       // ' ', '\t', '\r', '\n'
int sv_compare(String_View a, String_View b);                    // byte order, like strcmp
char sv_lower_char(char c);

#endif //STRING_VIEW_H
