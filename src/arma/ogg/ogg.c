#include "arma/ogg.h"

#include <string.h>

static uint32_t le32(const uint8_t* b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static uint64_t le64(const uint8_t* b)
{
    return (uint64_t)le32(b) | (uint64_t)le32(b + 4) << 32;
}

static uint16_t be16(const uint8_t* b)
{
    return (uint16_t)(b[0] << 8 | b[1]);
}

static uint32_t be24(const uint8_t* b)
{
    return (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | (uint32_t)b[2];
}

static uint32_t be32(const uint8_t* b)
{
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | (uint32_t)b[3];
}

static uint32_t crc_table[256];
static bool crc_ready;

uint32_t ogg_page_crc(const uint8_t* page, size_t size)
{
    if (!crc_ready)
    {
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t r = i << 24;
            for (int k = 0; k < 8; k++) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
            crc_table[i] = r;
        }
        crc_ready = true;
    }
    uint32_t crc = 0;
    for (size_t i = 0; i < size; i++)
    {
        uint8_t v = (i < 22 || i >= 26) ? page[i] : 0;
        crc = (crc << 8) ^ crc_table[(uint8_t)(crc >> 24) ^ v];
    }
    return crc;
}

typedef struct Packet
{
    uint8_t* data;
    size_t size;
} Packet;

// Per stream while demuxing: the packet being assembled and the first header packets.
typedef struct Pending
{
    uint8_t* partial;
    size_t partial_len, partial_cap;
    Packet headers[3];
    size_t header_count;
} Pending;

// Vorbis comment block (shared by Theora): u32 vendor length + vendor, u32 count, count * (u32 len + text).
static void parse_comments(Arena* arena, Ogg_Stream* s, const uint8_t* b, size_t size)
{
    Reader r = reader_make((uint8_t*)b, size);
    size_t n = read_u32(&r);
    const uint8_t* vendor = reader_take(&r, n);
    size_t count = read_count(&r, 4);
    if (r.err != ARMA_OK)
    {
        s->header_errors = true;
        return;
    }
    s->vendor = string_view(arena_strndup(arena, (const char*)vendor, n), n);
    s->comments = ARENA_ARRAY(arena, String_View, count);
    s->comment_count = count;
    for (size_t i = 0; i < count; i++)
    {
        size_t l = read_u32(&r);
        const uint8_t* c = reader_take(&r, l);
        s->comments[i] = c ? string_view(arena_strndup(arena, (const char*)c, l), l) : SV_NULL;
    }
    if (r.err != ARMA_OK) s->header_errors = true;
}

static void parse_headers(Arena* arena, Ogg_Stream* s, const Packet* headers, size_t count)
{
    if (count == 0) return;
    const uint8_t* id = headers[0].data;
    size_t n = headers[0].size;
    if (n >= 7 && id[0] == 1 && memcmp(id + 1, "vorbis", 6) == 0)
    {
        s->codec = OGG_CODEC_VORBIS;
        if (n < 30)
        {
            s->header_errors = true;
            return;
        }
        s->vorbis.version = le32(id + 7);
        s->vorbis.channels = id[11];
        s->vorbis.sample_rate = (int)le32(id + 12);
        s->vorbis.bitrate_max = (int32_t)le32(id + 16);
        s->vorbis.bitrate_nominal = (int32_t)le32(id + 20);
        s->vorbis.bitrate_minimum = (int32_t)le32(id + 24);
        if (count > 1)
        {
            const uint8_t* c = headers[1].data;
            if (headers[1].size >= 7 && c[0] == 3 && memcmp(c + 1, "vorbis", 6) == 0)
                parse_comments(arena, s, c + 7, headers[1].size - 7);
            else s->header_errors = true;
        }
    }
    else if (n >= 7 && id[0] == 0x80 && memcmp(id + 1, "theora", 6) == 0)
    {
        s->codec = OGG_CODEC_THEORA;
        if (n < 42)
        {
            s->header_errors = true;
            return;
        }
        Ogg_Theora_Info* t = &s->theora;
        t->version[0] = id[7];
        t->version[1] = id[8];
        t->version[2] = id[9];
        t->frame_width = be16(id + 10) * 16;
        t->frame_height = be16(id + 12) * 16;
        t->picture_width = (int)be24(id + 14);
        t->picture_height = (int)be24(id + 17);
        t->picture_x = id[20];
        t->picture_y = id[21];
        t->fps_numerator = be32(id + 22);
        t->fps_denominator = be32(id + 26);
        t->aspect_numerator = be24(id + 30);
        t->aspect_denominator = be24(id + 33);
        t->color_space = id[36];
        t->nominal_bitrate = be24(id + 37);
        // 6 bits quality, 5 bits keyframe granule shift, 2 bits pixel format, 3 reserved
        uint16_t bits = (uint16_t)(id[40] << 8 | id[41]);
        t->quality = (uint8_t)(bits >> 10);
        t->keyframe_granule_shift = (uint8_t)((bits >> 5) & 31);
        t->pixel_format = (Ogg_Theora_Pixel_Format)((bits >> 3) & 3);
        if (count > 1)
        {
            const uint8_t* c = headers[1].data;
            if (headers[1].size >= 7 && c[0] == 0x81 && memcmp(c + 1, "theora", 6) == 0)
                parse_comments(arena, s, c + 7, headers[1].size - 7);
            else s->header_errors = true;
        }
    }
    else if (n >= 8 && memcmp(id, "OpusHead", 8) == 0)
    {
        s->codec = OGG_CODEC_OPUS;
    }
    else if (n >= 8 && memcmp(id, "fishead\0", 8) == 0)
    {
        s->codec = OGG_CODEC_SKELETON;
    }
}

Arma_Error ogg_load(Arena* arena, const uint8_t* data, size_t size, Ogg* out)
{
    memset(out, 0, sizeof(*out));
    if (size < 4 || memcmp(data, "OggS", 4) != 0) return ARMA_ERR_BAD_MAGIC;
    Ogg o;
    memset(&o, 0, sizeof(o));
    Arena scratch = {0};
    Pending* pending = NULL; // parallel to o.streams
    size_t pending_count = 0, pending_cap = 0;
    Arma_Error err = ARMA_OK;
    size_t pos = 0;
    while (pos < size)
    {
        if (size - pos < 27)
        {
            err = ARMA_ERR_UNEXPECTED_EOF;
            break;
        }
        const uint8_t* h = data + pos;
        size_t left = size - pos;
        if (memcmp(h, "OggS", 4) != 0)
        {
            err = ARMA_ERR_INVALID_DATA;
            break;
        }
        if (h[4] != 0)
        {
            err = ARMA_ERR_UNSUPPORTED_VERSION;
            break;
        }
        uint8_t flags = h[5];
        int64_t granule = (int64_t)le64(h + 6);
        uint32_t serial = le32(h + 14);
        uint32_t crc = le32(h + 22);
        size_t nseg = h[26];
        if (left < 27 + nseg)
        {
            err = ARMA_ERR_UNEXPECTED_EOF;
            break;
        }
        const uint8_t* lacing = h + 27;
        size_t body_size = 0;
        for (size_t i = 0; i < nseg; i++) body_size += lacing[i];
        size_t page_size = 27 + nseg + body_size;
        if (left < page_size)
        {
            err = ARMA_ERR_UNEXPECTED_EOF;
            break;
        }
        if (ogg_page_crc(h, page_size) != crc)
        {
            err = ARMA_ERR_CHECKSUM_MISMATCH;
            break;
        }
        o.pages++;

        size_t si = o.stream_count;
        for (size_t i = 0; i < o.stream_count; i++)
        {
            if (o.streams[i].serial == serial)
            {
                si = i;
                break;
            }
        }
        if (si == o.stream_count)
        {
            Ogg_Stream* ns = ARRAY_PUSH(arena, o.streams, o.stream_count, o.stream_cap);
            ns->serial = serial;
            ns->last_granule = -1;
            ARRAY_PUSH(&scratch, pending, pending_count, pending_cap);
        }
        Ogg_Stream* s = &o.streams[si];
        Pending* p = &pending[si];
        s->page_count++;
        if (granule != -1) s->last_granule = granule;
        if (!(flags & OGG_FLAG_CONTINUED)) p->partial_len = 0;

        const uint8_t* body = h + 27 + nseg;
        size_t off = 0;
        for (size_t i = 0; i < nseg; i++)
        {
            size_t l = lacing[i];
            if (p->header_count < 3)
            {
                ARRAY_RESERVE(&scratch, p->partial, p->partial_cap, p->partial_len + l + 1);
                memcpy(p->partial + p->partial_len, body + off, l);
                p->partial_len += l;
            }
            off += l;
            if (l < 255)
            {
                s->packet_count++;
                if (p->header_count < 3)
                {
                    Packet* pk = &p->headers[p->header_count++];
                    pk->data = (uint8_t*)arena_copy(&scratch, p->partial, p->partial_len);
                    pk->size = p->partial_len;
                }
                p->partial_len = 0;
            }
        }
        pos += page_size;
    }
    if (err == ARMA_OK)
    {
        for (size_t i = 0; i < o.stream_count; i++) parse_headers(arena, &o.streams[i], pending[i].headers, pending[i].header_count);
        *out = o;
    }
    arena_free(&scratch);
    return err;
}

Arma_Error ogg_load_file(Arena* arena, const char* path, Ogg* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return ogg_load(arena, data, size, out);
}

Ogg_Stream* ogg_find_stream(const Ogg* o, Ogg_Codec codec)
{
    for (size_t i = 0; i < o->stream_count; i++)
    {
        if (o->streams[i].codec == codec) return &o->streams[i];
    }
    return NULL;
}

double ogg_duration(const Ogg_Stream* s)
{
    switch (s->codec)
    {
    case OGG_CODEC_VORBIS:
        if (s->vorbis.sample_rate > 0 && s->last_granule > 0) return (double)s->last_granule / (double)s->vorbis.sample_rate;
        break;
    case OGG_CODEC_THEORA:
        if (s->theora.fps_numerator > 0)
            return (double)ogg_frame_count(s) * (double)s->theora.fps_denominator / (double)s->theora.fps_numerator;
        break;
    default: break;
    }
    return 0;
}

int64_t ogg_frame_count(const Ogg_Stream* s)
{
    if (s->codec != OGG_CODEC_THEORA || s->last_granule < 0) return 0;
    unsigned shift = s->theora.keyframe_granule_shift;
    uint64_t g = (uint64_t)s->last_granule;
    int64_t n = (int64_t)((g >> shift) + (g & (((uint64_t)1 << shift) - 1)));
    const uint8_t* v = s->theora.version;
    if (v[0] == 3 && v[1] == 2 && v[2] == 0) n++;
    return n;
}

String_View ogg_comment(const Ogg_Stream* s, String_View key)
{
    for (size_t i = 0; i < s->comment_count; i++)
    {
        String_View c = s->comments[i];
        long long eq = sv_index_byte(c, '=');
        if (eq >= 0 && sv_eq_fold(sv_slice(c, 0, (size_t)eq), key)) return sv_from(c, (size_t)eq + 1);
    }
    return SV_NULL;
}
