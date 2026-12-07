#include "arma/rvmat.h"

#include <string.h>

const Rvmat_Uv_Transform RVMAT_IDENTITY_UV = {{1, 0, 0}, {0, 1, 0}, {0, 0, 0}, {0, 0, 0}};

static String_View get_string(const Cfg_Class* c, const char* name)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    String_View s = SV("");
    if (e && !cfg_as_string(e->value, &s)) s = SV("");
    return s;
}

static float get_f32(const Cfg_Class* c, const char* name, float def)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    float v;
    if (e && cfg_as_float(e->value, &v)) return v;
    return def;
}

static bool get_floats(const Cfg_Class* c, const char* name, float* out, size_t n)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    Cfg_Array arr;
    if (!e || !cfg_as_array(e->value, &arr)) return false;
    for (size_t i = 0; i < arr.count && i < n; i++)
    {
        float f;
        out[i] = cfg_as_float(arr.items[i], &f) ? f : 0;
    }
    return true;
}

static void get_color(const Cfg_Class* c, const char* name, const float def[4], float out[4])
{
    memcpy(out, def, 4 * sizeof(float));
    get_floats(c, name, out, 4);
}

static bool get_transform(const Cfg_Class* c, Rvmat_Uv_Transform* t)
{
    *t = RVMAT_IDENTITY_UV;
    Cfg_Class* tc = cfg_find_class(c, SV("uvTransform"));
    if (!tc) return false;
    get_floats(tc, "aside", t->aside, 3);
    get_floats(tc, "up", t->up, 3);
    get_floats(tc, "dir", t->dir, 3);
    get_floats(tc, "pos", t->pos, 3);
    return true;
}

static bool parse_int(String_View s, int64_t* out)
{
    if (!string_view_is_integer(s, 10)) return false;
    *out = string_view_to_long_long(s, 10);
    return true;
}

// A stage's `texGen` (a number, or a string holding one, as BI writes it); -1 when absent.
static int64_t get_tex_gen(const Cfg_Class* c)
{
    Cfg_Entry* tg = cfg_find_entry(c, SV("texGen"));
    if (!tg) return -1;
    int64_t n;
    if (cfg_as_int(tg->value, &n)) return n;
    String_View s;
    if (cfg_as_string(tg->value, &s) && parse_int(s, &n)) return n;
    return -1;
}

// "Stage12" with prefix "stage" -> 12. Case-insensitive.
static bool numbered(String_View name, const char* prefix, int64_t* out)
{
    size_t pl = strlen(prefix);
    if (name.length <= pl || !sv_eq_fold(sv_slice(name, 0, pl), string_view_s((char*)prefix))) return false;
    String_View rest = sv_from(name, pl);
    for (size_t i = 0; i < rest.length; i++)
        if (rest.buffer[i] < '0' || rest.buffer[i] > '9') return false;
    return parse_int(rest, out);
}

static const float WHITE[4] = {1, 1, 1, 1};
static const float ZERO[4] = {0, 0, 0, 0};

Arma_Error rvmat_from_config(Arena* arena, const Config* cfg, Rvmat* out)
{
    memset(out, 0, sizeof(*out));
    Rvmat* m = out;
    m->config = *cfg;
    const Cfg_Class* root = cfg->root;
    get_color(root, "ambient", WHITE, m->ambient);
    get_color(root, "diffuse", WHITE, m->diffuse);
    get_color(root, "forcedDiffuse", ZERO, m->forced_diffuse);
    get_color(root, "emmisive", ZERO, m->emissive);
    get_color(root, "specular", ZERO, m->specular);
    m->specular_power = get_f32(root, "specularPower", 0);
    m->pixel_shader = get_string(root, "PixelShaderID");
    m->vertex_shader = get_string(root, "VertexShaderID");
    m->main_light = get_string(root, "mainLight");
    m->fog_mode = get_string(root, "fogMode");
    m->surface_info = get_string(root, "surfaceInfo");

    Cfg_Entry* rf = cfg_find_entry(root, SV("renderFlags"));
    Cfg_Array arr;
    if (rf && cfg_as_array(rf->value, &arr))
    {
        m->render_flags = ARENA_ARRAY(arena, String_View, arr.count);
        m->render_flag_count = arr.count;
        for (size_t i = 0; i < arr.count; i++)
            if (!cfg_as_string(arr.items[i], &m->render_flags[i])) m->render_flags[i] = SV("");
    }

    for (size_t i = 0; i < root->entry_count; i++)
    {
        Cfg_Entry* e = &root->entries[i];
        if (e->kind != CFG_ENTRY_CLASS) continue;
        int64_t idx;
        Cfg_Class* c = e->cls;
        if (numbered(e->name, "stage", &idx))
        {
            Rvmat_Stage* s = ARRAY_PUSH(arena, m->stages, m->stage_count, m->stage_cap);
            s->name = e->name;
            s->index = idx;
            s->texture = get_string(c, "texture");
            s->uv_source = get_string(c, "uvSource");
            s->filter = get_string(c, "filter");
            s->cls = c;
            s->tex_gen = get_tex_gen(c);
            s->has_transform = get_transform(c, &s->uv_transform);
        }
        else if (numbered(e->name, "texgen", &idx))
        {
            Rvmat_Tex_Gen* t = ARRAY_PUSH(arena, m->tex_gens, m->tex_gen_count, m->tex_gen_cap);
            t->name = e->name;
            t->index = idx;
            t->uv_source = get_string(c, "uvSource");
            t->cls = c;
            t->has_transform = get_transform(c, &t->uv_transform);
        }
    }
    // Insertion sort: materials have a handful of stages.
    for (size_t i = 1; i < m->stage_count; i++)
        for (size_t j = i; j > 0 && m->stages[j].index < m->stages[j - 1].index; j--)
        {
            Rvmat_Stage tmp = m->stages[j];
            m->stages[j] = m->stages[j - 1];
            m->stages[j - 1] = tmp;
        }
    for (size_t i = 1; i < m->tex_gen_count; i++)
        for (size_t j = i; j > 0 && m->tex_gens[j].index < m->tex_gens[j - 1].index; j--)
        {
            Rvmat_Tex_Gen tmp = m->tex_gens[j];
            m->tex_gens[j] = m->tex_gens[j - 1];
            m->tex_gens[j - 1] = tmp;
        }
    return ARMA_OK;
}

Arma_Error rvmat_load(Arena* arena, const uint8_t* data, size_t size, Rvmat* out)
{
    Config cfg;
    TRY(cfg_load(arena, data, size, &cfg));
    return rvmat_from_config(arena, &cfg, out);
}

Arma_Error rvmat_load_file(Arena* arena, const char* path, Rvmat* out)
{
    Config cfg;
    TRY(cfg_load_file(arena, path, &cfg));
    return rvmat_from_config(arena, &cfg, out);
}

String_View rvmat_stage_uv_source(const Rvmat* m, const Rvmat_Stage* s)
{
    if (s->uv_source.length) return s->uv_source;
    if (s->tex_gen >= 0)
    {
        for (size_t i = 0; i < m->tex_gen_count; i++)
            if (m->tex_gens[i].index == s->tex_gen && m->tex_gens[i].uv_source.length) return m->tex_gens[i].uv_source;
    }
    return SV("tex");
}

Rvmat_Stage* rvmat_stage(const Rvmat* m, int64_t index)
{
    for (size_t i = 0; i < m->stage_count; i++)
        if (m->stages[i].index == index) return &m->stages[i];
    return NULL;
}

// ---- writing ----

static void set(Arena* arena, Cfg_Class* c, const char* name, Cfg_Entry_Kind kind, Cfg_Value v)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    if (!e)
    {
        e = cfg_add_entry(arena, c);
        e->name = string_view_s((char*)name);
    }
    e->kind = kind;
    e->value = v;
    e->cls = NULL;
}

static Cfg_Class* add_class(Arena* arena, Cfg_Class* outer, String_View name)
{
    Cfg_Class* c = cfg_new_class(arena, name, SV(""), outer);
    Cfg_Entry* e = cfg_add_entry(arena, outer);
    e->kind = CFG_ENTRY_CLASS;
    e->name = name;
    e->cls = c;
    return c;
}

static Cfg_Value floats(Arena* arena, const float* v, size_t n)
{
    Cfg_Value out;
    memset(&out, 0, sizeof(out));
    out.type = CFG_ARRAY;
    out.as.array.items = ARENA_ARRAY(arena, Cfg_Value, n);
    out.as.array.count = n;
    for (size_t i = 0; i < n; i++) out.as.array.items[i] = cfg_float(v[i]);
    return out;
}

static void put_color(Arena* arena, Cfg_Class* c, const char* name, const float v[4], const float def[4])
{
    // Unchanged (a missing entry holds the engine default).
    float cur[4];
    get_color(c, name, def, cur);
    if (memcmp(cur, v, sizeof(cur)) == 0) return;
    set(arena, c, name, CFG_ENTRY_ARRAY, floats(arena, v, 4));
}

static void put_string(Arena* arena, Cfg_Class* c, const char* name, String_View v)
{
    Cfg_Entry* e = cfg_find_entry(c, string_view_s((char*)name));
    if (!e)
    {
        if (v.length) set(arena, c, name, CFG_ENTRY_VALUE, cfg_string(v));
        return;
    }
    String_View cur;
    if (cfg_as_string(e->value, &cur) && sv_eq(cur, v)) return;
    set(arena, c, name, CFG_ENTRY_VALUE, cfg_string(v));
}

static void put_render_flags(Arena* arena, Cfg_Class* c, const String_View* flags, size_t n)
{
    Cfg_Entry* e = cfg_find_entry(c, SV("renderFlags"));
    if (!e && n == 0) return;
    Cfg_Array arr;
    if (e && cfg_as_array(e->value, &arr) && arr.count == n)
    {
        bool same = true;
        for (size_t i = 0; i < n && same; i++)
        {
            String_View s;
            if (!cfg_as_string(arr.items[i], &s)) s = SV("");
            same = sv_eq(s, flags[i]);
        }
        if (same) return;
    }
    Cfg_Value v;
    memset(&v, 0, sizeof(v));
    v.type = CFG_ARRAY;
    v.as.array.items = ARENA_ARRAY(arena, Cfg_Value, n);
    v.as.array.count = n;
    for (size_t i = 0; i < n; i++) v.as.array.items[i] = cfg_string(flags[i]);
    set(arena, c, "renderFlags", CFG_ENTRY_ARRAY, v);
}

static void put_transform(Arena* arena, Cfg_Class* c, const Rvmat_Uv_Transform* t, bool wanted)
{
    if (!wanted) return;
    Rvmat_Uv_Transform cur;
    bool found = get_transform(c, &cur);
    if (found && memcmp(&cur, t, sizeof(cur)) == 0) return;
    Cfg_Class* tc = cfg_find_class(c, SV("uvTransform"));
    if (!tc) tc = add_class(arena, c, SV("uvTransform"));
    set(arena, tc, "aside", CFG_ENTRY_ARRAY, floats(arena, t->aside, 3));
    set(arena, tc, "up", CFG_ENTRY_ARRAY, floats(arena, t->up, 3));
    set(arena, tc, "dir", CFG_ENTRY_ARRAY, floats(arena, t->dir, 3));
    set(arena, tc, "pos", CFG_ENTRY_ARRAY, floats(arena, t->pos, 3));
}

Arma_Error rvmat_to_config(Rvmat* m, Arena* arena)
{
    if (!m->config.root) m->config.root = cfg_new_class(arena, SV(""), SV(""), NULL);
    Cfg_Class* root = m->config.root;
    put_color(arena, root, "ambient", m->ambient, WHITE);
    put_color(arena, root, "diffuse", m->diffuse, WHITE);
    put_color(arena, root, "forcedDiffuse", m->forced_diffuse, ZERO);
    put_color(arena, root, "emmisive", m->emissive, ZERO);
    put_color(arena, root, "specular", m->specular, ZERO);
    if (get_f32(root, "specularPower", 0) != m->specular_power)
        set(arena, root, "specularPower", CFG_ENTRY_VALUE, cfg_float(m->specular_power));
    put_string(arena, root, "PixelShaderID", m->pixel_shader);
    put_string(arena, root, "VertexShaderID", m->vertex_shader);
    put_string(arena, root, "mainLight", m->main_light);
    put_string(arena, root, "fogMode", m->fog_mode);
    put_string(arena, root, "surfaceInfo", m->surface_info);
    put_render_flags(arena, root, m->render_flags, m->render_flag_count);

    for (size_t i = 0; i < m->stage_count; i++)
    {
        Rvmat_Stage* s = &m->stages[i];
        if (!s->cls)
        {
            s->name = string_view_s(arena_printf(arena, "Stage%lld", (long long)s->index));
            s->cls = add_class(arena, root, s->name);
        }
        Cfg_Class* c = s->cls;
        put_string(arena, c, "texture", s->texture);
        put_string(arena, c, "uvSource", s->uv_source);
        put_string(arena, c, "filter", s->filter);
        if (s->tex_gen >= 0 && get_tex_gen(c) != s->tex_gen) // a string, as BI writes it
            set(arena, c, "texGen", CFG_ENTRY_VALUE, cfg_string(string_view_s(arena_printf(arena, "%lld", (long long)s->tex_gen))));
        put_transform(arena, c, &s->uv_transform, s->has_transform);
    }
    for (size_t i = 0; i < m->tex_gen_count; i++)
    {
        Rvmat_Tex_Gen* t = &m->tex_gens[i];
        if (!t->cls)
        {
            t->name = string_view_s(arena_printf(arena, "TexGen%lld", (long long)t->index));
            t->cls = add_class(arena, root, t->name);
        }
        put_string(arena, t->cls, "uvSource", t->uv_source);
        put_transform(arena, t->cls, &t->uv_transform, t->has_transform);
    }
    return ARMA_OK;
}

Arma_Error rvmat_save(Rvmat* m, Rvmat_Save_Format format, Arena* arena, uint8_t** out, size_t* size)
{
    TRY(rvmat_to_config(m, arena));
    Rvmat_Save_Format f = format;
    if (f == RVMAT_SAVE_SAME)
    {
        switch (m->config.source)
        {
        case CFG_SOURCE_RAP: f = RVMAT_SAVE_RAP; break;
        case CFG_SOURCE_RAP_OFP: f = RVMAT_SAVE_RAP_OFP; break;
        default: f = RVMAT_SAVE_TEXT; break;
        }
    }
    if (f == RVMAT_SAVE_RAP || f == RVMAT_SAVE_RAP_OFP)
    {
        Cfg_Rap_Options opt = {f == RVMAT_SAVE_RAP_OFP, false};
        return cfg_write_rap(&m->config, &opt, arena, out, size);
    }
    String_View text = cfg_to_text(&m->config, arena);
    *out = (uint8_t*)text.buffer;
    *size = text.length;
    return ARMA_OK;
}
