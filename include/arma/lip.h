/*
.lip: lip-sync timings for a speech sound (same name, e.g. `v01.ogg` -> `v01.lip`), written by WAVToLIP.
Plain text:

    frame = 0.040        optional: the frame step WAVToLIP used
    0.000, 0             time in seconds (3 decimals), mouth shape 0..7 (an index into the head's
    0.080, 2             "Lipsync" >> "vizem" animations)
    ...
    11.080, -1           the end of the sound

Times are kept in milliseconds so that files come back as they were. Blank lines are skipped; CRLF and LF are
both read, and the line ending is kept for writing.
*/

#ifndef ARMA_LIP_H
#define ARMA_LIP_H

#include "arma/common.h"

#define LIP_END (-1) // the value of the last key

typedef struct Lip_Key
{
    int64_t time_ms;
    int64_t value; // 0..7, LIP_END on the last key
} Lip_Key;

typedef struct Lip
{
    String_View frame; // the text after "frame = " ("0.040"); empty when the line is absent
    Lip_Key* keys;
    size_t key_count, key_cap;
    bool crlf;
} Lip;

// Strings stay borrowed from `data`.
Arma_Error lip_load(Arena* arena, const uint8_t* data, size_t size, Lip* out);
Arma_Error lip_load_file(Arena* arena, const char* path, Lip* out);
// Writes the file as WAVToLIP does: "frame = ..." (when set), then "s.mmm, value" lines.
Arma_Error lip_save(const Lip* l, Arena* arena, uint8_t** out, size_t* size);
// The mouth shape at a time (seconds): the last key at or before it; LIP_END after the end, 0 before the start.
int64_t lip_value_at(const Lip* l, double seconds);
// The time of the END key (the sound's length) in seconds, or of the last key when there is none.
double lip_duration(const Lip* l);

#endif // ARMA_LIP_H
