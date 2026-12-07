/* date = November 30th 2023 7:43 pm */

#ifndef CSTRING_H
#define CSTRING_H

int str_equal(char* str1, char* str2);
int str_equal_l(char* str1, char* str2, size_t length);
int str_compare(char* str1, char* str2); // TODO(Eric): Implement
void str_copy(char* destination, char* source); // NOTE(Eric): Does not length check destination.
void str_copy_l(char* destination, char* source, size_t length);
void str_append(char* destination, char* source);

size_t str_length(char* str);
char* str_duplicate(char* str);

// NOTE(Eric): This uses AVX instructions to copy faster. 
void mem_copy(void* destination, void* source, size_t bytes);

#endif //CSTRING_H
