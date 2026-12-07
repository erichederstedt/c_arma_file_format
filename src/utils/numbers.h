/* date = May 17th 2026 5:49 am */

#ifndef NUMBERS_H
#define NUMBERS_H

#include <stddef.h>
#include "arma/utils/string_view.h"

typedef signed __int8 S8;
typedef signed __int8 U8;
typedef signed __int16 S16;
typedef signed __int16 U16;
typedef signed __int32 S32;
typedef signed __int32 U32;
typedef signed __int64 S64;
typedef signed __int64 U64;
typedef float F32;
typedef double F64;

enum NUMBER_TYPE
{
    NUMBER_TYPE_UNKOWN,
    NUMBER_TYPE_S64,
    NUMBER_TYPE_U64,
    NUMBER_TYPE_F64,
    NUMBER_TYPE_COUNT,
};
enum NUMBER_TYPE parse_number_type(String_View str, void* out_value);

#endif //NUMBERS_H
