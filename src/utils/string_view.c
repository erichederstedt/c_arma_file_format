#include "arma/utils/string_view.h"
#include <string.h>
#include <math.h>
#include <errno.h>
#include <limits.h>

String_View string_view(char* buffer, size_t length)
{
    return (String_View){ buffer, length };
}
String_View string_view_s(char* buffer)
{
    return (String_View){ buffer, strlen(buffer) };
}

#define ISSPACE(c) ((c) == ' ' || (c) == '\t' || (c) == '\n' || (c) == '\r' || (c) == '\f' || (c) == '\v')
#define ISDIGIT(c) ((c) >= '0' && (c) <= '9')
#define ISALPHA(c) (((c) >= 'A' && (c) <= 'Z') || ((c) >= 'a' && (c) <= 'z'))
#define ISUPPER(c) ((c) >= 'A' && (c) <= 'Z')
#ifndef ULLONG_MAX
#define ULLONG_MAX (~(long long)0) /* 0xFFFFFFFFFFFFFFFF */
#endif
#ifndef LLONG_MAX
#define LLONG_MAX ((long long)(ULLONG_MAX >> 1)) /* 0x7FFFFFFFFFFFFFFF */
#endif
#ifndef LLONG_MIN
#define LLONG_MIN (~LLONG_MAX) /* 0x8000000000000000 */
#endif
long long string_view_to_long_long(String_View string_view, int base)
{
    register const char *s = string_view.buffer;
    register const char *end = s + string_view.length;
	register unsigned long long acc;
	register int c;
	register unsigned long long cutoff;
	register int neg = 0, any, cutlim;

	/*
	 * Skip white space and pick up leading +/- sign if any.
	 * If base is 0, allow 0x for hex and 0 for octal, else
	 * assume decimal; if base is already 16, allow 0x.
	 */
	do {
        if (s >= end) return 0;  // nothing but whitespace
        c = *s++;
    } while (ISSPACE(c));
	if (c == '-') {
		neg = 1;
        if (s >= end) return 0;
		c = *s++;
	} else if (c == '+')
	{
		if (s >= end) return 0;
		c = *s++;
	}
	if ((base == 0 || base == 16) && c == '0' && (*s == 'x' || *s == 'X')) {
        if (s + 1 >= end) return 0;
		c = s[1];
		s += 2;
		base = 16;
	}
	if (base == 0)
		base = c == '0' ? 8 : 10;

	/*
	 * Compute the cutoff value between legal numbers and illegal
	 * numbers.  That is the largest legal value, divided by the
	 * base.  An input number that is greater than this value, if
	 * followed by a legal input character, is too big.  One that
	 * is equal to this value may be valid or not; the limit
	 * between valid and invalid numbers is then based on the last
	 * digit.  For instance, if the range for longs is
	 * [-2147483648..2147483647] and the input base is 10,
	 * cutoff will be set to 214748364 and cutlim to either
	 * 7 (neg==0) or 8 (neg==1), meaning that if we have accumulated
	 * a value > 214748364, or equal but the next digit is > 7 (or 8),
	 * the number is too big, and we will return a range error.
	 *
	 * Set any if any `digits' consumed; make it negative to indicate
	 * overflow.
	 */
	cutoff = neg ? (unsigned long long)LLONG_MAX + 1 : (unsigned long long)LLONG_MAX;
	cutlim = (int)(cutoff % (unsigned long long)base);
	cutoff /= (unsigned long long)base;
	for (acc = 0, any = 0;;) {
		if (ISDIGIT(c))
			c -= '0';
		else if (ISALPHA(c))
			c -= ISUPPER(c) ? 'A' - 10 : 'a' - 10;
		else
			break;
		if (c >= base)
			break;
		if (any < 0 || acc > cutoff || (acc == cutoff && c > cutlim))
			any = -1;
		else {
			any = 1;
			acc *= (unsigned long long)base;
			acc += (unsigned long long)c;
		}

        if (s >= end)
            break;
        c = *s++;
	}
	if (any < 0) {
		errno = ERANGE;
		return neg ? LLONG_MIN : LLONG_MAX;
	}
	if (neg)
		return acc == (unsigned long long)LLONG_MAX + 1 ? LLONG_MIN : -(long long)acc;
	return (long long)acc;
}

double string_view_to_double(String_View sv)
{
    const char *s = sv.buffer;
    const char *end = s + sv.length;
    int neg = 0;

    // Skip whitespace
    while (s < end && ISSPACE(*s))
        ++s;

    if (s >= end)
        return 0.0;

    // Sign
    if (*s == '-') {
        neg = 1;
        ++s;
    } else if (*s == '+') {
        ++s;
    }

    if (s >= end)
        return 0.0;

    // INF / INFINITY
    if (s + 3 <= end
        && (s[0] == 'i' || s[0] == 'I')
        && (s[1] == 'n' || s[1] == 'N')
        && (s[2] == 'f' || s[2] == 'F'))
    {
        // Don't need to distinguish INF vs INFINITY for the return value
        double result = INFINITY;
        return neg ? -result : result;
    }

    // NAN
    if (s + 3 <= end
        && (s[0] == 'n' || s[0] == 'N')
        && (s[1] == 'a' || s[1] == 'A')
        && (s[2] == 'n' || s[2] == 'N'))
    {
        return NAN;  // NaN (sign is irrelevant)
    }

    // Integer part
    double a = 0.0;
    if (s >= end || (!ISDIGIT(*s) && *s != '.'))
        return 0.0;

    while (s < end && ISDIGIT(*s)) {
        a = a * 10.0 + (*s - '0');
        ++s;
    }

    // Fractional part
    int e = 0;
    if (s < end && *s == '.') {
        ++s;
        while (s < end && ISDIGIT(*s)) {
            a = a * 10.0 + (*s - '0');
            e = e - 1;
            ++s;
        }
    }

    // Exponent
    if (s < end && (*s == 'e' || *s == 'E')) {
        ++s;
        int sign = 1;
        int i = 0;
        if (s < end && *s == '+') {
            ++s;
        } else if (s < end && *s == '-') {
            ++s;
            sign = -1;
        }
        while (s < end && ISDIGIT(*s)) {
            i = i * 10 + (*s - '0');
            ++s;
        }
        e += i * sign;
    }

    while (e > 0) { a *= 10.0; e--; }
    while (e < 0) { a *= 0.1;  e++; }

    return neg ? -a : a;
}

int string_view_is_integer(String_View sv, int base)
{
	#if 0
    const char *s = sv.buffer;
    const char *end = s + sv.length;

    while (s < end && ISSPACE(*s)) ++s;
    if (s < end && (*s == '+' || *s == '-')) ++s;
    if (s >= end || !ISDIGIT(*s)) return 0;
    while (s < end && ISDIGIT(*s)) ++s;
    while (s < end && ISSPACE(*s)) ++s;
    return s == end;
	#else
	const char *s = sv.buffer;
    const char *end = s + sv.length;

    while (s < end && ISSPACE(*s)) ++s;
    if (s < end && (*s == '+' || *s == '-')) ++s;

    // Handle 0x prefix
    if ((base == 0 || base == 16) && s + 1 < end && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (base == 0) base = 16;
    } else if (base == 0) {
        base = (s < end && *s == '0') ? 8 : 10;
    }

    if (s >= end) return 0;

    // Check that there's at least one valid digit and nothing invalid after
    int found_digit = 0;
    while (s < end) {
        int c = *s;
        int val;
        if (ISDIGIT(c))       val = c - '0';
        else if (ISUPPER(c))  val = c - 'A' + 10;
        else if (ISALPHA(c))  val = c - 'a' + 10;
        else break;

        if (val >= base) break;
        found_digit = 1;
        ++s;
    }

    while (s < end && ISSPACE(*s)) ++s;
    return found_digit && (s == end);
	#endif
}

String_View sv_slice(String_View sv, size_t start, size_t end)
{
    if (end > sv.length) end = sv.length;
    if (start > end) start = end;
    return string_view(sv.buffer + start, end - start);
}

String_View sv_from(String_View sv, size_t start)
{
    return sv_slice(sv, start, sv.length);
}

int sv_eq(String_View a, String_View b)
{
    return a.length == b.length && (a.length == 0 || memcmp(a.buffer, b.buffer, a.length) == 0);
}

int sv_eq_c(String_View a, const char* b)
{
    return sv_eq(a, string_view((char*)b, strlen(b)));
}

char sv_lower_char(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

int sv_eq_fold(String_View a, String_View b)
{
    if (a.length != b.length) return 0;
    for (size_t i = 0; i < a.length; i++)
    {
        if (sv_lower_char(a.buffer[i]) != sv_lower_char(b.buffer[i])) return 0;
    }
    return 1;
}

int sv_starts_with(String_View sv, String_View prefix)
{
    return sv.length >= prefix.length && sv_eq(sv_slice(sv, 0, prefix.length), prefix);
}

int sv_ends_with(String_View sv, String_View suffix)
{
    return sv.length >= suffix.length && sv_eq(sv_from(sv, sv.length - suffix.length), suffix);
}

int sv_starts_with_fold(String_View sv, String_View prefix)
{
    return sv.length >= prefix.length && sv_eq_fold(sv_slice(sv, 0, prefix.length), prefix);
}

int sv_ends_with_fold(String_View sv, String_View suffix)
{
    return sv.length >= suffix.length && sv_eq_fold(sv_from(sv, sv.length - suffix.length), suffix);
}

long long sv_index_byte(String_View sv, char c)
{
    for (size_t i = 0; i < sv.length; i++)
    {
        if (sv.buffer[i] == c) return (long long)i;
    }
    return -1;
}

long long sv_last_index_byte(String_View sv, char c)
{
    for (size_t i = sv.length; i > 0; i--)
    {
        if (sv.buffer[i - 1] == c) return (long long)(i - 1);
    }
    return -1;
}

long long sv_index(String_View sv, String_View needle)
{
    if (needle.length == 0) return 0;
    if (needle.length > sv.length) return -1;
    for (size_t i = 0; i + needle.length <= sv.length; i++)
    {
        if (memcmp(sv.buffer + i, needle.buffer, needle.length) == 0) return (long long)i;
    }
    return -1;
}

static int sv_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

String_View sv_trim_space(String_View sv)
{
    size_t start = 0, end = sv.length;
    while (start < end && sv_is_space(sv.buffer[start])) start++;
    while (end > start && sv_is_space(sv.buffer[end - 1])) end--;
    return sv_slice(sv, start, end);
}

int sv_compare(String_View a, String_View b)
{
    size_t n = a.length < b.length ? a.length : b.length;
    int c = n ? memcmp(a.buffer, b.buffer, n) : 0;
    if (c != 0) return c;
    return a.length < b.length ? -1 : (a.length > b.length ? 1 : 0);
}
