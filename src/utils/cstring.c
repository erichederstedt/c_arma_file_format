#include "utils/cstring.h"

#include <malloc.h>
#include <string.h>

int str_equal(char* str1, char* str2)
{
    char* at_1 = str1;
    char* at_2 = str2;
    while(*at_1 != '\0' && *at_2 != '\0')
    {
        if(*at_1 != *at_2)
            return 0;
        
        at_1++;
        at_2++;
    }
    
    if(*at_1 != *at_2) // Incase one ends before the other.
        return 0;
    
    return 1;
}
int str_equal_l(char* str1, char* str2, size_t length)
{
    char* at_1 = str1;
    char* at_2 = str2;
    for(size_t i = 0; i < length && *at_1 != '\0' && *at_2 != '\0'; i++)
    {
        if(*at_1 != *at_2)
            return 0;
        
        at_1++;
        at_2++;
    }
    
    return 1;
}
int str_compare(char* str1, char* str2); // TODO(Eric): Implement
void str_copy(char* destination, char* source)
{
    char* at_dest = destination;
    char* at_src = source;
    
    while(*at_src != '\0')
    {
        *at_dest = *at_src;
        
        at_dest++;
        at_src++;
    }
}
void str_copy_l(char* destination, char* source, size_t length)
{
    char* at_dest = destination;
    char* at_src = source;
    
    for(size_t i = 0; i < length && *at_dest != '\0' && *at_src != '\0'; i++)
    {
        *at_dest = *at_src;
        
        at_dest++;
        at_src++;
    }
}
void str_append(char* destination, char* source)
{
    size_t dest_length = str_length(destination);
    char* at_dest = &destination[dest_length];
    char* at_src = source;
    
    while(*at_src != '\0')
    {
        *at_dest = *at_src;
        
        at_dest++;
        at_src++;
    }
}

size_t str_length(char* str)
{
    char* at = str;
    while(*at != '\0')
        at++;
    
    return (size_t)(at - str);
}
char* str_duplicate(char* str)
{
    size_t length = str_length(str);
    char* new_str = (char*)malloc(sizeof(char) * (length + 1));
    
    mem_copy(new_str, str, length + 1);
    return new_str;
}

#include <immintrin.h>
#include <emmintrin.h>
void mem_copy(void* destination, void* source, size_t bytes)
{
    char* dest = (char*)destination;
    char* src = (char*)source;
    
    while((bytes / 32) > 0)
    {
        _mm256_store_si256((__m256i*)dest, _mm256_load_si256((__m256i*)src));
        bytes -= 32;
        dest += 32;
        src += 32;
    }
    while((bytes / 16) > 0)
    {
        _mm_store_si128((__m128i*)dest, _mm_load_si128((__m128i*)src));
        bytes -= 16;
        dest += 16;
        src += 16;
    }
    while((bytes / 8) > 0)
    {
        *(long long*)dest = *(long long*)src;
        bytes -= 8;
        dest += 8;
        src += 8;
    }
    while((bytes / 4) > 0)
    {
        *(int*)dest = *(int*)src;
        bytes -= 4;
        dest += 4;
        src += 4;
    }
    while((bytes / 2) > 0)
    {
        *(short*)dest = *(short*)src;
        bytes -= 2;
        dest += 2;
        src += 2;
    }
    while(bytes > 0)
    {
        *(char*)dest = *(char*)src;
        bytes -= 1;
        dest += 1;
        src += 1;
    }
}