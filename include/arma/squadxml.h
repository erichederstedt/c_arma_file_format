/*
squad.xml: a squad's details and members, hosted on the web and fetched by game servers (the profile's
"squad URL"). XML:

    <?xml version="1.0"?>
    <!DOCTYPE squad SYSTEM "squad.dtd">
    <?xml-stylesheet href="squad.xsl" type="text/xsl"?>
    <squad nick="TAG">
        <name>..</name> <email>..</email> <web>..</web> <picture>logo.paa</picture> <title>..</title>
        <member id="player UID" nick="..">
            <name>..</name> <email>..</email> <icq>..</icq> <remark>..</remark>
        </member>
    </squad>

Text fields are limited to 64 characters, and the squad nick should be plain letters, digits and spaces: see
`squadxml_validate`, which reports these as warnings (the files load regardless).

Parsed with yxml (MIT, external/yxml.c): entities are decoded, element text is trimmed of surrounding whitespace.
*/

#ifndef ARMA_SQUADXML_H
#define ARMA_SQUADXML_H

#include "arma/common.h"

#define SQUADXML_MAX_FIELD_LEN 64

typedef struct Squadxml_Member
{
    String_View id; // the player's UID
    String_View nick;
    String_View name;
    String_View email;
    String_View icq;
    String_View remark;
} Squadxml_Member;

typedef struct Squadxml
{
    String_View nick; // the tag shown with members' names
    String_View name;
    String_View email;
    String_View web;
    String_View picture; // a .paa next to the squad.xml
    String_View title;   // shown on vehicles crewed by the squad
    Squadxml_Member* members;
    size_t member_count, member_cap;
} Squadxml;

// ARMA_ERR_INVALID_DATA for malformed XML, ARMA_ERR_BAD_MAGIC when the root is not <squad>.
Arma_Error squadxml_load(Arena* arena, const uint8_t* data, size_t size, Squadxml* out);
Arma_Error squadxml_load_file(Arena* arena, const char* path, Squadxml* out);
// Writes the file with the header from the wiki (doctype and stylesheet), tab-indented, CRLF.
Arma_Error squadxml_save(const Squadxml* s, Arena* arena, uint8_t** out, size_t* size);

typedef struct Squadxml_Warning
{
    String_View field; // "squad.nick", "member[2].email" ...
    String_View message;
} Squadxml_Warning;

// The wiki's rules: fields of at most 64 characters, a plain squad nick, a .paa picture, numeric member IDs.
Squadxml_Warning* squadxml_validate(const Squadxml* s, Arena* arena, size_t* count);

#endif // ARMA_SQUADXML_H
