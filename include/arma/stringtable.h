/*
Stringtables: localised text keyed by `STR_...` IDs.

    stringtable.xml (Arma 2 and later):
        <Project name="..."><Package name="..."><Container name="...">
            <Key ID="str_x"><Original>..</Original><English>..</English>...</Key>
        Keys may also sit directly in a Package. Language elements are whatever tag names the file uses.

    stringtable.csv (OFP / CWA):
        LANGUAGE,English,French,...   header row (column names)
        STR_X,"text","texte",...      one row per key; RFC 4180 quoting
        COMMENT,...                    comment rows; blank rows separate groups
        Older files are not UTF-8: each column is in its language's Windows code page (see
        `stringtable_codepage_for`).

All texts are UTF-8. A legacy CSV is converted on load and `legacy_encoding` is set so a writer can convert back.
Texts borrow from the loaded bytes unless they had to be decoded.

The XML reader is a small, lenient one for this schema: it handles the prolog, comments, CDATA, entities and
self-closing tags. A language element's content is taken up to its matching end tag, so stray markup inside a
text (e.g. an unescaped `<br/>`) is kept as text.

CSV rows: quoted fields may contain commas, newlines and doubled quotes, and may have spaces before the opening
quote. A field that starts unquoted runs to the next comma or line end and is trimmed of spaces, as the engine
reads it. The engine only looks up IDs starting with STR: any other row (`COMMENT`, `// ...`) is a comment.

Writing: the model keeps keys, texts, packages and innermost containers but not layout, so the output is the same
table, not the same bytes. XML is written the way BI's tools write it: a UTF-8 prolog, then Project > Package >
Container > Key, with tab indentation and one element per language. CSV gets a `LANGUAGE` header with the table's
languages, then one row per key; fields are quoted when they contain a comma, quote, line break or edge spaces. A
table loaded from a legacy (code page) file is written back in its code pages unless `utf8` is set.
*/

#ifndef ARMA_STRINGTABLE_H
#define ARMA_STRINGTABLE_H

#include "arma/common.h"
#include "arma/utils/str_map.h"

typedef enum Stringtable_Source
{
    STRINGTABLE_XML,
    STRINGTABLE_CSV,
} Stringtable_Source;

typedef struct Stringtable_Translation
{
    String_View language;
    String_View text;
} Stringtable_Translation;

typedef struct Stringtable_Key
{
    String_View id;
    String_View package_name; // XML only
    String_View container;    // XML only: innermost Container, "" when the key sits in the Package
    Stringtable_Translation* translations; // in file order; CSV: one per column present in the row, empty or not
    size_t translation_count, translation_cap;
    bool comment; // CSV comment row
} Stringtable_Key;

typedef struct Stringtable
{
    Arena* arena;
    Stringtable_Source source;
    String_View project;    // XML only
    String_View* languages; // CSV: header columns; XML: every language seen, in order of appearance
    size_t language_count, language_cap;
    Stringtable_Key* keys; // in file order
    size_t key_count, key_cap;
    Str_Map index;        // lowercase ID -> index into keys (first one wins)
    bool legacy_encoding; // CSV that was not UTF-8 and was converted
} Stringtable;

Arma_Error stringtable_load(Arena* arena, const uint8_t* data, size_t size, Stringtable* out);
Arma_Error stringtable_load_file(Arena* arena, const char* path, Stringtable* out);
Arma_Error stringtable_load_xml(Arena* arena, String_View text, Stringtable* out);
Arma_Error stringtable_load_csv(Arena* arena, String_View text, Stringtable* out);

// The key with this ID (case-insensitive), or NULL. Comment rows are never found.
Stringtable_Key* stringtable_find(const Stringtable* st, String_View id);
// The text of one language (case-insensitive name). Empty texts count as missing.
bool stringtable_text(const Stringtable_Key* k, String_View language, String_View* out);
/*
Looks a key up the way the game does. XML: the requested language, then `Original`, then `English`. CSV (as OFP
reads it): the requested language, else the first column. `id` may start with `$` (the form used in configs).
*/
bool stringtable_get(const Stringtable* st, String_View id, String_View language, String_View* out);

typedef enum Stringtable_Codepage
{
    STRINGTABLE_CP1250, // central European
    STRINGTABLE_CP1251, // Cyrillic
    STRINGTABLE_CP1252, // western European
} Stringtable_Codepage;

// The code page the legacy (pre-UTF-8) stringtables use for a language column.
Stringtable_Codepage stringtable_codepage_for(String_View language);
// Converts code page text to UTF-8. Returns `s` itself when it is plain ASCII.
String_View stringtable_legacy_to_utf8(String_View s, Stringtable_Codepage cp, Arena* arena);
// Converts UTF-8 to code page text; characters the code page lacks become '?'.
String_View stringtable_utf8_to_legacy(String_View s, Stringtable_Codepage cp, Arena* arena);

// XML or CSV, as the table was loaded (a legacy CSV in its code pages).
Arma_Error stringtable_save(const Stringtable* st, Arena* arena, uint8_t** out, size_t* size);
Arma_Error stringtable_save_xml(const Stringtable* st, Arena* arena, uint8_t** out, size_t* size);
Arma_Error stringtable_save_csv(const Stringtable* st, bool utf8, Arena* arena, uint8_t** out, size_t* size);
/*
Whether two tables hold the same keys: IDs, comment rows, packages, containers and texts, in order. Empty texts are
ignored, as CSV cannot tell them from missing ones. Packages and containers are compared only when both tables are
XML.
*/
bool stringtable_equal(const Stringtable* a, const Stringtable* b);

#endif // ARMA_STRINGTABLE_H
