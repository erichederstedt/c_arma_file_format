/* Shared by the stringtable sources. */

#ifndef ARMA_STRINGTABLE_INTERNAL_H
#define ARMA_STRINGTABLE_INTERNAL_H

#include "arma/stringtable.h"

#include <string.h>

void stringtable_init(Stringtable* st, Arena* arena, Stringtable_Source source);
// Appends a key and indexes its ID (the first key with an ID wins).
void stringtable_add_key(Stringtable* st, const Stringtable_Key* k);
// Adds a language name if it is not there yet.
void stringtable_add_language(Stringtable* st, String_View name);

#endif // ARMA_STRINGTABLE_INTERNAL_H
