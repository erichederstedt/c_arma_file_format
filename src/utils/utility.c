#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "utils/utility.h"

#include <stdio.h>
#include <stdlib.h>

int load_file_into_memory(char* path, char** memory, size_t* memory_size)
{
    FILE* file = NULL;
    file = fopen(path, "r"); // NOTE(Eric): Might wanna make this rb
    if(!file)
    {
        printf("Error: Failed to load file: %s\n", path);
        return 1;
    }
    
    fseek(file, 0L, SEEK_END);
    size_t file_size = ftell(file);
    fseek(file, 0L, SEEK_SET);
    
    if(memory != NULL)
    {
        *memory = (char*)malloc(file_size+1);
        fread(*memory, file_size, 1, file);
        (*memory)[file_size] = '\0';
    }
    
    if(memory_size != NULL)
    {
        *memory_size = file_size;
    }
    
    fclose(file);
    return 0;
}