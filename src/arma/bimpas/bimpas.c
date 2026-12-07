#include "arma/bimpas.h"

#include <string.h>

const char* const BIMPAS_CORNER_NAMES[4] = {"tlAlpha", "trAlpha", "blAlpha", "brAlpha"};

static String_View get_string(const Cfg_Class* c, const char* name)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    String_View s = SV("");
    if (e && !cfg_as_string(e->value, &s)) s = SV("");
    return s;
}

static float get_f32(const Cfg_Class* c, const char* name)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    float v;
    if (e && cfg_as_float(e->value, &v)) return v;
    return 0;
}

// "Pass12" with prefix "pass" -> 12. Case-insensitive.
static bool numbered(String_View name, const char* prefix, int64_t* out)
{
    size_t pl = strlen(prefix);
    if (name.length <= pl || !sv_eq_fold(sv_slice(name, 0, pl), string_view_s((char*)prefix))) return false;
    String_View rest = sv_from(name, pl);
    for (size_t i = 0; i < rest.length; i++)
        if (rest.buffer[i] < '0' || rest.buffer[i] > '9') return false;
    *out = string_view_to_long_long(rest, 10);
    return true;
}

Arma_Error bimpas_from_config(Arena* arena, const Config* cfg, Bimpas* out)
{
    memset(out, 0, sizeof(*out));
    out->config = *cfg;
    if (!cfg->root) return ARMA_OK;
    for (size_t i = 0; i < cfg->root->entry_count; i++)
    {
        Cfg_Entry* e = &cfg->root->entries[i];
        int64_t idx;
        if (e->kind != CFG_ENTRY_CLASS || !numbered(e->name, "pass", &idx)) continue;
        Bimpas_Pass* p = ARRAY_PUSH(arena, out->passes, out->pass_count, out->pass_cap);
        p->name = e->name;
        p->index = idx;
        p->material = get_string(e->cls, "material");
        p->texture = get_string(e->cls, "texture");
        p->cls = e->cls;
        for (int k = 0; k < 4; k++) p->alpha[k] = get_f32(e->cls, BIMPAS_CORNER_NAMES[k]);
    }
    // Insertion sort: a handful of passes.
    for (size_t i = 1; i < out->pass_count; i++)
        for (size_t j = i; j > 0 && out->passes[j].index < out->passes[j - 1].index; j--)
        {
            Bimpas_Pass tmp = out->passes[j];
            out->passes[j] = out->passes[j - 1];
            out->passes[j - 1] = tmp;
        }
    return ARMA_OK;
}

Arma_Error bimpas_load(Arena* arena, const uint8_t* data, size_t size, Bimpas* out)
{
    Config cfg;
    TRY(cfg_load(arena, data, size, &cfg));
    return bimpas_from_config(arena, &cfg, out);
}

Arma_Error bimpas_load_file(Arena* arena, const char* path, Bimpas* out)
{
    Config cfg;
    TRY(cfg_load_file(arena, path, &cfg));
    return bimpas_from_config(arena, &cfg, out);
}

Bimpas_Pass* bimpas_pass(const Bimpas* b, int64_t index)
{
    for (size_t i = 0; i < b->pass_count; i++)
        if (b->passes[i].index == index) return &b->passes[i];
    return NULL;
}

static void set(Arena* arena, Cfg_Class* c, const char* name, Cfg_Value v)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    if (!e)
    {
        e = cfg_add_entry(arena, c);
        e->name = string_view_s((char*)name);
    }
    e->kind = CFG_ENTRY_VALUE;
    e->value = v;
    e->cls = NULL;
}

static void put_string(Arena* arena, Cfg_Class* c, const char* name, String_View v)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    if (!e)
    {
        if (v.length) set(arena, c, name, cfg_string(v));
        return;
    }
    String_View cur;
    if (cfg_as_string(e->value, &cur) && sv_eq(cur, v)) return;
    set(arena, c, name, cfg_string(v));
}

void bimpas_to_config(Bimpas* b, Arena* arena)
{
    if (!b->config.root) b->config.root = cfg_new_class(arena, SV(""), SV(""), NULL);
    Cfg_Class* root = b->config.root;
    for (size_t i = 0; i < b->pass_count; i++)
    {
        Bimpas_Pass* p = &b->passes[i];
        if (!p->cls)
        {
            p->name = string_view_s(arena_printf(arena, "Pass%lld", (long long)p->index));
            p->cls = cfg_new_class(arena, p->name, SV(""), root);
            Cfg_Entry* e = cfg_add_entry(arena, root);
            e->kind = CFG_ENTRY_CLASS;
            e->name = p->name;
            e->cls = p->cls;
        }
        put_string(arena, p->cls, "material", p->material);
        put_string(arena, p->cls, "texture", p->texture);
        for (int k = 0; k < 4; k++)
            if (get_f32(p->cls, BIMPAS_CORNER_NAMES[k]) != p->alpha[k])
                set(arena, p->cls, BIMPAS_CORNER_NAMES[k], cfg_float(p->alpha[k]));
    }
}

Arma_Error bimpas_save(Bimpas* b, Bimpas_Save_Format format, Arena* arena, uint8_t** out, size_t* size)
{
    bimpas_to_config(b, arena);
    Bimpas_Save_Format f = format;
    if (f == BIMPAS_SAVE_SAME) f = b->config.source == CFG_SOURCE_TEXT ? BIMPAS_SAVE_TEXT : BIMPAS_SAVE_RAP;
    if (f == BIMPAS_SAVE_RAP)
    {
        Cfg_Rap_Options opt = {false, false};
        return cfg_write_rap(&b->config, &opt, arena, out, size);
    }
    String_View text = cfg_to_text(&b->config, arena);
    *out = (uint8_t*)text.buffer;
    *size = text.length;
    return ARMA_OK;
}
