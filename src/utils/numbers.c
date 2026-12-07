#include "utils/numbers.h"
#include <stdio.h>
#include <stdlib.h>
#include <memory.h>
#include <stdint.h>
#include <errno.h>
#include <float.h>
#include <limits.h>

enum NUMBER_TYPE parse_number_type(String_View str, void* out_value)
{
    if (string_view_is_integer(str, 0))
    {
        int64_t s64 = string_view_to_long_long(str, 0);
        if (out_value)
            memcpy(out_value, &s64, sizeof(s64));
        if (s64 >= INT64_MIN && s64 <= INT64_MAX)
            return NUMBER_TYPE_S64;
        if ((uint64_t)s64 <= UINT64_MAX)
            return NUMBER_TYPE_U64;
    }
    else
    {
        double f64 = string_view_to_double(str);
        if (out_value)
            memcpy(out_value, &f64, sizeof(f64));
        if (f64 >= -DBL_MAX && f64 <= DBL_MAX)
            return NUMBER_TYPE_F64;
    }
    
    // If we get here, the input string is not a valid number
    fprintf(stderr, "Invalid number format: %.*s\n", (int)str.length, str.buffer);
    // assert if == true
    return NUMBER_TYPE_UNKOWN;
}
