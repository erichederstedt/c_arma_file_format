#include "wrp_internal.h"

Arma_Error wrp_load(Arena* arena, const uint8_t* data, size_t size, Wrp* out)
{
    memset(out, 0, sizeof(*out));
    Wrp_Wvr8_Kind kind;
    if (wrp_wvr8_kind(data, size, &kind))
    {
        out->kind = WRP_WVR8_FAMILY;
        return wrp_load_wvr8(arena, data, size, &out->wvr8);
    }
    if (size >= 4 && memcmp(data, "4WVR", 4) == 0)
    {
        out->kind = WRP_WVR4;
        return wrp_load_wvr4(arena, data, size, &out->wvr4);
    }
    if (size >= 4 && memcmp(data, "1WVR", 4) == 0)
    {
        out->kind = WRP_WVR1;
        return wrp_load_wvr1(arena, data, size, &out->wvr1);
    }
    out->kind = WRP_OPRW;
    return wrp_load_oprw(arena, data, size, &out->oprw);
}

Arma_Error wrp_load_file(Arena* arena, const char* path, Wrp* out)
{
    uint8_t* data;
    size_t size;
    TRY(arma_read_file(arena, path, &data, &size));
    return wrp_load(arena, data, size, out);
}

Arma_Error wrp_write(const Wrp* w, Arena* arena, uint8_t** out, size_t* size)
{
    switch (w->kind)
    {
    case WRP_OPRW: return wrp_write_oprw(&w->oprw, arena, out, size);
    case WRP_WVR8_FAMILY: return wrp_write_wvr8(&w->wvr8, arena, out, size);
    case WRP_WVR4: return wrp_write_wvr4(&w->wvr4, arena, out, size);
    case WRP_WVR1: return wrp_write_wvr1(&w->wvr1, arena, out, size);
    }
    return ARMA_ERR_INVALID_DATA;
}
