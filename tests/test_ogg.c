#include "arma_test.h"

#include <math.h>

// ---- synthetic ----

typedef struct Packet_Ref
{
    const uint8_t* data;
    size_t size;
} Packet_Ref;

// One page; `packets` are laced into it (each must end on this page unless `open_last`).
static void page(Writer* b, uint32_t serial, uint32_t seq, uint8_t flags, int64_t granule, const Packet_Ref* packets, size_t count,
                 bool open_last)
{
    uint8_t lacing[255];
    size_t nl = 0;
    for (size_t i = 0; i < count; i++)
    {
        size_t n = packets[i].size;
        while (n >= 255)
        {
            lacing[nl++] = 255;
            n -= 255;
        }
        if (!(open_last && i == count - 1)) lacing[nl++] = (uint8_t)n;
    }
    size_t start = b->len;
    write_str(b, "OggS");
    write_u8(b, 0);
    write_u8(b, flags);
    write_u64(b, (uint64_t)granule);
    write_u32(b, serial);
    write_u32(b, seq);
    write_u32(b, 0);
    write_u8(b, (uint8_t)nl);
    write_bytes(b, lacing, nl);
    for (size_t i = 0; i < count; i++) write_bytes(b, packets[i].data, packets[i].size);
    uint32_t crc = ogg_page_crc(b->buf + start, b->len - start);
    memcpy(b->buf + start + 22, &crc, 4);
}

static Packet_Ref vorbis_id(uint8_t channels, uint32_t rate)
{
    uint8_t* id = (uint8_t*)arena_alloc(TEST_ARENA, 30);
    memcpy(id, "\x01vorbis", 7);
    id[11] = channels;
    memcpy(id + 12, &rate, 4);
    id[20] = 0x00;
    id[21] = 0xF4;
    id[22] = 0x01; // nominal 128000
    id[29] = 1;
    Packet_Ref p = {id, 30};
    return p;
}

TEST_CASE(test_demux)
{
    static const char comments[] = "\x03vorbis\x04\x00\x00\x00test\x02\x00\x00\x00\x0b\x00\x00\x00TITLE=Hello\x05\x00\x00\x00" "A=b=c";
    uint8_t* big = (uint8_t*)arena_alloc(TEST_ARENA, 600);
    Writer b = writer_make(TEST_ARENA, 2048);
    Packet_Ref p0[] = {vorbis_id(2, 44100)};
    page(&b, 7, 0, OGG_FLAG_FIRST, 0, p0, 1, false);
    // the comment packet, then a 600-byte packet whose first 255-byte segment ends this page
    Packet_Ref p1[] = {{(const uint8_t*)comments, sizeof(comments) - 1}, {big, 255}};
    page(&b, 7, 1, 0, -1, p1, 2, true);
    Packet_Ref p2[] = {{big + 255, 345}};
    page(&b, 7, 2, OGG_FLAG_CONTINUED | OGG_FLAG_LAST, 4410, p2, 1, false);
    Ogg o;
    TEST_ASSERT(ogg_load(TEST_ARENA, b.buf, b.len, &o) == ARMA_OK);
    TEST_EXPECT_UINT(o.pages, 3);
    TEST_EXPECT_UINT(o.stream_count, 1);
    Ogg_Stream* s = &o.streams[0];
    TEST_EXPECT_INT(s->codec, OGG_CODEC_VORBIS);
    TEST_EXPECT(!s->header_errors);
    TEST_EXPECT_INT(s->vorbis.channels, 2);
    TEST_EXPECT_INT(s->vorbis.sample_rate, 44100);
    TEST_EXPECT_INT(s->vorbis.bitrate_nominal, 128000);
    TEST_EXPECT_UINT(s->packet_count, 3);
    TEST_EXPECT_INT(s->last_granule, 4410);
    TEST_EXPECT(ogg_duration(s) == 0.1);
    TEST_EXPECT_STR(s->vendor, "test");
    TEST_EXPECT_STR(ogg_comment(s, SV("title")), "Hello");
    TEST_EXPECT_STR(ogg_comment(s, SV("A")), "b=c");
    TEST_EXPECT_STR(ogg_comment(s, SV("none")), "");
    TEST_EXPECT(ogg_find_stream(&o, OGG_CODEC_THEORA) == NULL);
    TEST_PASS();
}

TEST_CASE(test_theora)
{
    uint8_t id[42] = {0};
    memcpy(id, "\x80theora", 7);
    id[7] = 3;
    id[8] = 2;
    id[9] = 1;
    id[11] = 40; // 640 wide
    id[13] = 23; // 368 high
    id[15] = 0x02;
    id[16] = 0x80; // picture 640
    id[18] = 0x01;
    id[19] = 0x68; // picture 360
    id[21] = 4;
    id[25] = 25; // 25/1 fps
    id[29] = 1;
    id[32] = 1;
    id[35] = 1;
    id[40] = 0x0C;
    id[41] = 0xC0; // quality 3, shift 6, pixel format 0
    Writer b = writer_make(TEST_ARENA, 256);
    Packet_Ref p0[] = {{id, 42}};
    page(&b, 1, 0, OGG_FLAG_FIRST, 0, p0, 1, false);
    static const uint8_t not_comment[1] = {0x81};
    Packet_Ref p1[] = {{not_comment, 1}};
    page(&b, 1, 1, OGG_FLAG_LAST, (9 << 6) | 5, p1, 1, false); // keyframe 9, 5 frames after: 14 frames
    Ogg o;
    TEST_ASSERT(ogg_load(TEST_ARENA, b.buf, b.len, &o) == ARMA_OK);
    Ogg_Stream* s = ogg_find_stream(&o, OGG_CODEC_THEORA);
    TEST_ASSERT(s != NULL);
    Ogg_Theora_Info* th = &s->theora;
    TEST_EXPECT(th->frame_width == 640 && th->frame_height == 368 && th->picture_width == 640 && th->picture_height == 360);
    TEST_EXPECT_INT(th->picture_y, 4);
    TEST_EXPECT_INT(th->quality, 3);
    TEST_EXPECT_INT(th->keyframe_granule_shift, 6);
    TEST_EXPECT_INT(th->pixel_format, OGG_THEORA_YUV420);
    TEST_EXPECT_INT(ogg_frame_count(s), 14);
    TEST_EXPECT(ogg_duration(s) == 14.0 / 25);
    TEST_EXPECT(s->header_errors); // the second packet is not a comment header
    TEST_PASS();
}

TEST_CASE(test_errors)
{
    Ogg o;
    TEST_EXPECT_ERR(ogg_load(TEST_ARENA, (const uint8_t*)"RIFF....", 8, &o), ARMA_ERR_BAD_MAGIC);
    Writer b = writer_make(TEST_ARENA, 256);
    Packet_Ref p0[] = {vorbis_id(1, 8000)};
    page(&b, 1, 0, OGG_FLAG_FIRST, 0, p0, 1, false);
    TEST_EXPECT_ERR(ogg_load(TEST_ARENA, b.buf, b.len - 1, &o), ARMA_ERR_UNEXPECTED_EOF);
    uint8_t* bad = (uint8_t*)arena_copy(TEST_ARENA, b.buf, b.len);
    bad[b.len - 1] ^= 1;
    TEST_EXPECT_ERR(ogg_load(TEST_ARENA, bad, b.len, &o), ARMA_ERR_CHECKSUM_MISMATCH);
    uint8_t* junk = (uint8_t*)arena_alloc(TEST_ARENA, b.len + 30);
    memcpy(junk, b.buf, b.len);
    TEST_EXPECT_ERR(ogg_load(TEST_ARENA, junk, b.len + 30, &o), ARMA_ERR_INVALID_DATA);
    int16_t* samples;
    size_t frames;
    int ch, rate;
    TEST_EXPECT_ERR(ogg_decode_vorbis((const uint8_t*)"OggS not really", 15, TEST_ARENA, &samples, &frames, &ch, &rate),
                    ARMA_ERR_INVALID_DATA);
    TEST_PASS();
}

// ---- real data ----

TEST_CASE(test_arma3_ogv)
{
    uint8_t* data;
    size_t size;
    READ_FROM_PBO(DATA_ROOT_ARMA3, "Addons\\map_altis_scenes_f.pbo", "a3\\map_altis_scenes_f\\Video\\previewVideo.ogv", data, size);
    Ogg o;
    TEST_ASSERT(ogg_load(TEST_ARENA, data, size, &o) == ARMA_OK);
    TEST_EXPECT_UINT(o.stream_count, 2);
    Ogg_Stream* v = ogg_find_stream(&o, OGG_CODEC_THEORA);
    TEST_ASSERT(v != NULL);
    TEST_EXPECT(v->theora.version[0] == 3 && v->theora.version[1] == 2 && v->theora.version[2] == 1);
    TEST_EXPECT(v->theora.picture_width == 1024 && v->theora.picture_height == 1024);
    TEST_EXPECT(v->theora.fps_numerator == 30 && v->theora.fps_denominator == 1);
    TEST_EXPECT_INT(ogg_frame_count(v), 300);
    TEST_EXPECT_UINT(v->packet_count - 3, 300); // one packet per frame after the 3 headers
    TEST_EXPECT_STR(ogg_comment(v, SV("encoder")), "Lavc57.18.100 libtheora");
    Ogg_Stream* a = ogg_find_stream(&o, OGG_CODEC_VORBIS);
    TEST_ASSERT(a != NULL);
    TEST_EXPECT(a->vorbis.channels == 2 && a->vorbis.sample_rate == 48000);
    TEST_EXPECT_INT(a->last_granule, 482304);
    TEST_EXPECT(fabs(ogg_duration(a) - 10.048) < 1e-9);
    TEST_PASS();
}

TEST_CASE(test_cwa_ogg)
{
    uint8_t* data;
    size_t size;
    {
        READ_FROM_PBO(DATA_ROOT_CWA, "Missions\\Resistance\\R02Laser.Noe.pbo", "Sound\\R02r01.ogg", data, size);
        Ogg o;
        TEST_ASSERT(ogg_load(TEST_ARENA, data, size, &o) == ARMA_OK);
        Ogg_Stream* s = &o.streams[0];
        TEST_EXPECT_STR(s->vendor, "Xiphophorus libVorbis I 20011217");
        TEST_EXPECT_INT(s->last_granule, 79103);
        int16_t* samples;
        size_t frames;
        int ch, rate;
        TEST_EXPECT_ERR(ogg_decode_vorbis(data, size, TEST_ARENA, &samples, &frames, &ch, &rate), ARMA_OK);
        TEST_EXPECT(ch == 1 && rate == 22050);
        // The last granule (79103) trims the decoded audio (stb gives 79104 frames).
        TEST_EXPECT_UINT(frames, 79103);
        int peak = 0;
        for (size_t i = 0; i < frames * (size_t)ch; i++)
        {
            int v = samples[i] < 0 ? -samples[i] : samples[i];
            if (v > peak) peak = v;
        }
        TEST_EXPECT(peak > 1000); // real audio, not silence
    }
    {
        // Floor 0: headers read, decoding is not supported by stb_vorbis.
        READ_FROM_PBO(DATA_ROOT_CWA, "Campaigns\\1985.pbo", "DtaExt\\Sound\\l01.ogg", data, size);
        Ogg o;
        TEST_ASSERT(ogg_load(TEST_ARENA, data, size, &o) == ARMA_OK);
        TEST_EXPECT_INT(o.streams[0].vorbis.sample_rate, 22050);
        TEST_EXPECT_INT(o.streams[0].last_granule, 80192);
        int16_t* samples;
        size_t frames;
        int ch, rate;
        TEST_EXPECT_ERR(ogg_decode_vorbis(data, size, TEST_ARENA, &samples, &frames, &ch, &rate), ARMA_ERR_UNSUPPORTED_FEATURE);
    }
    TEST_PASS();
}

TEST_SUITE(test_demux, test_theora, test_errors, test_arma3_ogv, test_cwa_ogg)
