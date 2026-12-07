#include "p3d_internal.h"

static Reader odol_reader(const uint8_t* data, size_t size, uint32_t version)
{
    Reader r = reader_make((uint8_t*)data, size);
    r.version = version;
    r.lzo = version >= 44;
    r.compression_flag = version >= 64;
    return r;
}

// ---- LOD bodies ----

static uint32_t read_vertex_index(Reader* r)
{
    return r->version >= 69 ? read_u32(r) : read_u16(r);
}

// u32 count, then a compressed array of u16 (u32 from v69) indices.
static uint32_t* read_index_array(Reader* r, Arena* arena, size_t* count)
{
    *count = 0;
    size_t n = read_count(r, 0);
    if (n == 0 || r->err != ARMA_OK) return NULL;
    if (r->version >= 69)
    {
        uint32_t* out = (uint32_t*)read_compressed_array_n(r, n, 4, arena);
        if (out) *count = n;
        return out;
    }
    uint16_t* small = (uint16_t*)read_compressed_array_n(r, n, 2, arena);
    if (!small) return NULL;
    uint32_t* out = ARENA_ARRAY(arena, uint32_t, n);
    for (size_t i = 0; i < n; i++) out[i] = small[i];
    *count = n;
    return out;
}

static void read_stage_texture(Reader* r, uint32_t mv, P3d_Stage_Texture* s)
{
    if (mv >= 5) s->render_flags = read_u32(r);
    s->texture = read_cstring(r);
    if (mv >= 8) s->stage = read_u32(r);
    if (mv >= 11) s->use_world_env = read_bool(r);
}

void p3d_unpack_normal(int32_t v, float out[3])
{
    for (int i = 0; i < 3; i++)
    {
        int32_t x = (v >> (10 * i)) & 1023;
        if (x > 511) x -= 1024;
        out[i] = (float)x * -0.0019569471f;
    }
}

static bool read_bone_weights(Reader* r, P3d_Bone_Weights* w)
{
    w->count = read_i32(r);
    const uint8_t* b = reader_take(r, 8);
    if (!b || w->count < 0 || w->count > 4) return false;
    for (int i = 0; i < 4; i++)
    {
        w->pairs[i][0] = b[2 * i];
        w->pairs[i][1] = b[2 * i + 1];
    }
    return true;
}

static Arma_Error read_uv_set(Reader* r, Arena* arena, P3d_Uv_Set* u)
{
    u->discretized = r->version >= 45;
    if (u->discretized)
    {
        u->min_u = read_f32(r);
        u->min_v = read_f32(r);
        u->max_u = read_f32(r);
        u->max_v = read_f32(r);
    }
    u->count = read_u32(r);
    u->default_fill = read_bool(r);
    size_t size = u->discretized ? 4 : 8;
    if (u->default_fill)
    {
        u->default_value = reader_take(r, size);
    }
    else if (u->count > 0)
    {
        if (u->count > (reader_remaining(r) + 1) * 256 / size + 1024) reader_fail(r, ARMA_ERR_INVALID_DATA);
        u->data = read_compressed(r, u->count * size, false, arena);
        u->data_size = u->data ? u->count * size : 0;
    }
    return r->err;
}

static Arma_Error read_lod_body(Reader* r, Arena* arena, P3d_Lod* l)
{
    uint32_t v = r->version;
    size_t n = read_count(r, 61);
    TRY(r->err);
    l->proxy_count = n;
    l->proxies = ARENA_ARRAY(arena, P3d_Proxy, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Proxy* p = &l->proxies[i];
        p->model = read_cstring(r);
        p3d_read_matrix(r, p->transform);
        p->sequence_id = read_i32(r);
        p->named_selection = read_i32(r);
        p->bone = read_i32(r);
        if (v >= 40) p->section = read_i32(r);
    }
    n = read_count(r, 4);
    TRY(r->err);
    l->item_count = n;
    l->items = ARENA_ARRAY(arena, uint32_t, n);
    for (size_t i = 0; i < n; i++) l->items[i] = read_u32(r);
    n = read_count(r, 4);
    TRY(r->err);
    l->bone_link_count = n;
    l->bone_links = ARENA_ARRAY(arena, P3d_U32_List, n);
    for (size_t i = 0; i < n; i++)
    {
        size_t m = read_count(r, 4);
        TRY(r->err);
        l->bone_links[i].count = m;
        l->bone_links[i].items = ARENA_ARRAY(arena, uint32_t, m);
        for (size_t k = 0; k < m; k++) l->bone_links[i].items[k] = read_u32(r);
    }
    if (v >= 50) l->vertex_count = read_u32(r);
    else l->clip_old = (uint32_t*)read_condensed_array(r, 4, arena, &l->clip_old_count);
    if (v >= 51) l->face_area = read_f32(r);
    l->or_hints = read_i32(r);
    l->and_hints = read_i32(r);
    read_vec3(r, l->bbox_min);
    read_vec3(r, l->bbox_max);
    read_vec3(r, l->bbox_center);
    l->bbox_radius = read_f32(r);
    n = read_count(r, 1);
    TRY(r->err);
    l->texture_count = n;
    l->textures = ARENA_ARRAY(arena, String_View, n);
    for (size_t i = 0; i < n; i++) l->textures[i] = read_cstring(r);

    n = read_count(r, 100);
    TRY(r->err);
    l->material_count = n;
    l->materials = ARENA_ARRAY(arena, P3d_Lod_Material, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Lod_Material* m = &l->materials[i];
        m->name = read_cstring(r);
        m->version = read_u32(r);
        uint32_t mv = m->version;
        p3d_read_vec4(r, m->emissive);
        p3d_read_vec4(r, m->ambient);
        p3d_read_vec4(r, m->diffuse);
        p3d_read_vec4(r, m->forced_diffuse);
        p3d_read_vec4(r, m->specular);
        p3d_read_vec4(r, m->specular2);
        m->specular_power = read_f32(r);
        m->pixel_shader = read_i32(r);
        m->vertex_shader = read_i32(r);
        m->main_light = read_i32(r);
        m->fog_mode = read_i32(r);
        if (mv == 3) read_u8(r);
        if (mv >= 6) m->surface = read_cstring(r);
        if (mv >= 4)
        {
            m->render_flag_count = read_u32(r);
            m->render_flags = read_u32(r);
        }
        size_t ntex = mv > 6 ? read_count(r, 1) : 0;
        size_t ntrans = mv > 8 ? read_count(r, 52) : 0;
        TRY(r->err);
        m->stage_texture_count = ntex;
        m->stage_textures = ARENA_ARRAY(arena, P3d_Stage_Texture, ntex);
        for (size_t k = 0; k < ntex; k++) read_stage_texture(r, mv, &m->stage_textures[k]);
        m->stage_transform_count = ntrans;
        m->stage_transforms = ARENA_ARRAY(arena, P3d_Stage_Transform, ntrans);
        for (size_t k = 0; k < ntrans; k++)
        {
            m->stage_transforms[k].uv_source = read_u32(r);
            p3d_read_matrix(r, m->stage_transforms[k].transform);
        }
        if (mv >= 10) read_stage_texture(r, mv, &m->dummy_stage);
        TRY(r->err);
    }
    l->edges_mlod = read_index_array(r, arena, &l->edges_mlod_count);
    l->edges_vertex = read_index_array(r, arena, &l->edges_vertex_count);

    size_t nfaces = read_count(r, 7);
    l->sections_offset = read_u32(r);
    read_u16(r);
    TRY(r->err);
    l->face_count = nfaces;
    l->faces = ARENA_ARRAY(arena, P3d_Lod_Face, nfaces);
    for (size_t i = 0; i < nfaces; i++)
    {
        P3d_Lod_Face* f = &l->faces[i];
        f->count = read_u8(r);
        if (f->count < 3 || f->count > 4)
        {
            TRY(r->err);
            return ARMA_ERR_INVALID_DATA;
        }
        for (int k = 0; k < f->count; k++) f->indices[k] = read_vertex_index(r);
    }

    n = read_count(r, 30);
    TRY(r->err);
    l->section_count = n;
    l->sections = ARENA_ARRAY(arena, P3d_Lod_Section, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Lod_Section* s = &l->sections[i];
        s->face_start = read_u32(r);
        s->face_end = read_u32(r);
        s->min_bone = read_u32(r);
        s->bone_count = read_u32(r);
        s->common_point_user_value = read_u32(r);
        s->common_texture = read_i16(r);
        s->common_face_flags = read_u32(r);
        s->material_index = read_i32(r);
        if (s->material_index == -1) s->material = read_cstring(r);
        size_t nstages = 1;
        if (v >= 36) nstages = read_count(r, 4);
        TRY(r->err);
        s->stage_count = nstages;
        s->stages = ARENA_ARRAY(arena, float, nstages);
        for (size_t k = 0; k < nstages; k++) s->stages[k] = read_f32(r);
        if (v >= 67)
        {
            s->has_unknown_floats = read_i32(r) >= 1;
            if (s->has_unknown_floats)
            {
                for (int k = 0; k < 11; k++) s->unknown_floats[k] = read_f32(r);
            }
        }
    }

    n = read_count(r, 20);
    TRY(r->err);
    l->selection_count = n;
    l->selections = ARENA_ARRAY(arena, P3d_Lod_Selection, n);
    for (size_t i = 0; i < n; i++)
    {
        P3d_Lod_Selection* s = &l->selections[i];
        s->name = read_cstring(r);
        s->faces = read_index_array(r, arena, &s->face_count);
        read_u32(r); // always 0
        s->is_sectional = read_bool(r);
        s->sections = (int32_t*)read_compressed_array(r, 4, arena, &s->section_count);
        s->vertices = read_index_array(r, arena, &s->vertex_count);
        size_t nw = read_count(r, 0);
        if (nw > 0)
        {
            s->vertex_weights = read_compressed(r, nw, false, arena);
            s->vertex_weight_count = s->vertex_weights ? nw : 0;
        }
        TRY(r->err);
    }

    TRY(p3d_read_properties(r, arena, &l->properties, &l->property_count));
    TRY(p3d_read_frames(r, arena, &l->frames, &l->frame_count));

    l->icon_color = read_u32(r);
    l->selected_color = read_u32(r);
    l->special = read_u32(r);
    l->vertex_bone_ref_is_simple = read_bool(r);
    l->size_of_rest = read_u32(r);
    if (v >= 50) l->clip = (uint32_t*)read_condensed_array(r, 4, arena, &l->clip_count);

    // UV sets: the default set, then u32 count (including the default) and the others.
    P3d_Uv_Set def;
    memset(&def, 0, sizeof(def));
    TRY(read_uv_set(r, arena, &def));
    size_t nuv = read_u32(r);
    if (nuv > 0) nuv--;
    reader_check_count(r, (int64_t)nuv, 9);
    TRY(r->err);
    l->uv_set_count = nuv + 1;
    l->uv_sets = ARENA_ARRAY(arena, P3d_Uv_Set, nuv + 1);
    l->uv_sets[0] = def;
    for (size_t i = 1; i <= nuv; i++) TRY(read_uv_set(r, arena, &l->uv_sets[i]));

    l->vertices = (float(*)[3])read_compressed_array(r, 12, arena, &l->vertex_array_count);
    if (v >= 45)
    {
        size_t np;
        int32_t* packed = (int32_t*)read_condensed_array(r, 4, arena, &np);
        l->normal_count = np;
        l->normals = (float(*)[3])ARENA_ARRAY(arena, float, np * 3);
        for (size_t i = 0; i < np; i++) p3d_unpack_normal(packed[i], l->normals[i]);
        size_t nst = read_count(r, 0);
        int32_t(*packed_st)[2] = (int32_t(*)[2])read_compressed_array_n(r, nst, 8, arena);
        if (packed_st)
        {
            l->st_count = nst;
            l->st = (float(*)[2][3])ARENA_ARRAY(arena, float, nst * 6);
            for (size_t i = 0; i < nst; i++)
            {
                p3d_unpack_normal(packed_st[i][0], l->st[i][0]);
                p3d_unpack_normal(packed_st[i][1], l->st[i][1]);
            }
        }
    }
    else
    {
        l->normals = (float(*)[3])read_condensed_array(r, 12, arena, &l->normal_count);
        size_t nst = read_count(r, 0);
        l->st = (float(*)[2][3])read_compressed_array_n(r, nst, 24, arena);
        l->st_count = l->st ? nst : 0;
    }
    TRY(r->err);

    size_t nref = read_count(r, 0);
    const uint8_t* raw = nref > 0 ? read_compressed(r, nref * 12, false, arena) : NULL;
    TRY(r->err);
    l->vertex_bone_ref_count = nref;
    l->vertex_bone_refs = ARENA_ARRAY(arena, P3d_Bone_Weights, nref);
    {
        Reader sub = reader_make((uint8_t*)raw, raw ? nref * 12 : 0);
        for (size_t i = 0; i < nref; i++)
        {
            if (!read_bone_weights(&sub, &l->vertex_bone_refs[i])) return ARMA_ERR_INVALID_DATA;
        }
    }
    size_t nnb = read_count(r, 0);
    raw = nnb > 0 ? read_compressed(r, nnb * 32, false, arena) : NULL;
    TRY(r->err);
    l->neighbour_bone_ref_count = nnb;
    l->neighbour_bone_refs = ARENA_ARRAY(arena, P3d_Vertex_Neighbour, nnb);
    {
        Reader sub = reader_make((uint8_t*)raw, raw ? nnb * 32 : 0);
        for (size_t i = 0; i < nnb; i++)
        {
            P3d_Vertex_Neighbour* nb = &l->neighbour_bone_refs[i];
            nb->pos_a = read_u16(&sub);
            nb->unknown_a = read_u16(&sub);
            bool ok_a = read_bone_weights(&sub, &nb->weights_a);
            nb->pos_b = read_u16(&sub);
            nb->unknown_b = read_u16(&sub);
            bool ok_b = read_bone_weights(&sub, &nb->weights_b);
            if (!ok_a || !ok_b) return ARMA_ERR_INVALID_DATA;
        }
    }
    if (v >= 67) l->unknown_end = read_u32(r);
    if (v >= 68) l->unknown_end2 = read_u8(r);
    return r->err;
}

Arma_Error p3d_read_lod(const P3d_Odol* o, size_t index, Arena* arena, P3d_Lod* out)
{
    memset(out, 0, sizeof(*out));
    if (index >= o->lod_count) return ARMA_ERR_NOT_FOUND;
    Reader r = odol_reader(o->data, o->size, o->version);
    reader_seek(&r, o->lod_start[index]);
    TRY(read_lod_body(&r, arena, out));
    out->end = r.pos;
    return ARMA_OK;
}

// ---- header ----

static Arma_Error read_skeleton(Reader* r, Arena* arena, P3d_Skeleton* s)
{
    s->name = read_cstring(r);
    if (s->name.length == 0) return r->err;
    if (r->version >= 23) s->is_discrete = read_bool(r);
    size_t n = read_count(r, 2);
    TRY(r->err);
    s->bone_count = n;
    s->bones = ARENA_ARRAY(arena, P3d_Skeleton_Bone, n);
    for (size_t i = 0; i < n; i++)
    {
        s->bones[i].name = read_cstring(r);
        s->bones[i].parent = read_cstring(r);
    }
    if (r->version > 40) s->pivots_name = read_cstring(r);
    return r->err;
}

static Arma_Error read_i32s(Reader* r, Arena* arena, size_t n, int32_t** out)
{
    reader_check_count(r, (int64_t)n, 4);
    TRY(r->err);
    *out = ARENA_ARRAY(arena, int32_t, n + 1);
    for (size_t i = 0; i < n; i++) (*out)[i] = read_i32(r);
    return r->err;
}

static Arma_Error read_model_info(Reader* r, Arena* arena, P3d_Model_Info* m, size_t nlods)
{
    uint32_t v = r->version;
    m->index = read_u32(r);
    m->mem_lod_sphere = read_f32(r);
    m->geo_lod_sphere = read_f32(r);
    m->remarks = read_u32(r);
    m->and_hints = read_u32(r);
    m->or_hints = read_u32(r);
    read_vec3(r, m->aiming_center);
    p3d_read_color(r, m->map_icon_color);
    p3d_read_color(r, m->map_selected_color);
    m->view_density = read_f32(r);
    read_vec3(r, m->bbox_min);
    read_vec3(r, m->bbox_max);
    if (v >= 70) m->lod_density_coef = read_f32(r);
    if (v >= 71) m->draw_importance = read_f32(r);
    if (v >= 52)
    {
        read_vec3(r, m->bbox_min_visual);
        read_vec3(r, m->bbox_max_visual);
    }
    read_vec3(r, m->bounding_center);
    read_vec3(r, m->geometry_center);
    read_vec3(r, m->center_of_mass);
    for (int i = 0; i < 3; i++) read_vec3(r, m->inv_inertia[i]);
    m->auto_center = read_bool(r);
    m->lock_auto_center = read_bool(r);
    m->can_occlude = read_bool(r);
    m->can_be_occluded = read_bool(r);
    if (v >= 73) m->ai_covers = read_bool(r);
    if (v >= 42)
    {
        m->ht_min = read_f32(r);
        m->ht_max = read_f32(r);
        m->af_max = read_f32(r);
        m->mf_max = read_f32(r);
    }
    if (v >= 43)
    {
        m->m_fact = read_f32(r);
        m->t_body = read_f32(r);
    }
    if (v >= 33) m->force_not_alpha = read_bool(r);
    if (v >= 37)
    {
        m->sb_source = read_i32(r);
        m->prefer_shadow_volume = read_bool(r);
    }
    if (v >= 48) m->shadow_offset = read_f32(r);
    m->animated = read_bool(r);
    TRY(read_skeleton(r, arena, &m->skeleton));
    m->map_type = read_u8(r);
    size_t start = r->pos;
    m->mass_array = (float*)read_compressed_array(r, 4, arena, &m->mass_array_count);
    if (r->err == ARMA_OK)
    {
        m->mass_array_stored = r->data + start;
        m->mass_array_stored_size = r->pos - start;
        m->mass_array_hash = arma_fnv1a64(m->mass_array, m->mass_array_count * 4);
    }
    m->mass = read_f32(r);
    m->inv_mass = read_f32(r);
    m->armor = read_f32(r);
    m->inv_armor = read_f32(r);
    if (v >= 72) m->explosion_shielding = read_f32(r);
    m->memory = read_u8(r);
    m->geometry = read_u8(r);
    if (v >= 53) m->geometry_simple = read_u8(r);
    if (v >= 54) m->geometry_phys = read_u8(r);
    m->geometry_fire = read_u8(r);
    m->geometry_view = read_u8(r);
    m->geometry_view_pilot = read_u8(r);
    m->geometry_view_gunner = read_u8(r);
    m->unknown_i8 = read_i8(r);
    m->geometry_view_cargo = read_u8(r);
    m->land_contact = read_u8(r);
    m->roadway = read_u8(r);
    m->paths = read_u8(r);
    m->hitpoints = read_u8(r);
    m->min_shadow = read_u32(r);
    if (v >= 38) m->can_blend = read_bool(r);
    m->property_class = read_cstring(r);
    m->property_damage = read_cstring(r);
    m->property_frequent = read_bool(r);
    if (v >= 31)
    {
        size_t count = read_count(r, 1);
        TRY(r->err);
        m->unknown_string_count = count;
        m->unknown_strings = ARENA_ARRAY(arena, String_View, count);
        for (size_t i = 0; i < count; i++) m->unknown_strings[i] = read_cstring(r);
    }
    if (v >= 57)
    {
        TRY(read_i32s(r, arena, nlods, &m->preferred_shadow_volume_lod));
        TRY(read_i32s(r, arena, nlods, &m->preferred_shadow_buffer_lod));
        TRY(read_i32s(r, arena, nlods, &m->preferred_shadow_buffer_lod_visible));
    }
    return r->err;
}

static Arma_Error read_animations(Reader* r, Arena* arena, P3d_Animations* a)
{
    uint32_t v = r->version;
    size_t nclasses = read_count(r, 30);
    TRY(r->err);
    a->class_count = nclasses;
    a->classes = ARENA_ARRAY(arena, P3d_Animation_Class, nclasses);
    for (size_t i = 0; i < nclasses; i++)
    {
        P3d_Animation_Class* c = &a->classes[i];
        uint32_t t = read_u32(r);
        if (t > P3D_ANIM_HIDE)
        {
            TRY(r->err);
            return ARMA_ERR_INVALID_DATA;
        }
        c->type = (P3d_Anim_Type)t;
        c->name = read_cstring(r);
        c->source = read_cstring(r);
        c->min_phase = read_f32(r);
        c->max_phase = read_f32(r);
        c->min_value = read_f32(r);
        c->max_value = read_f32(r);
        if (v >= 56)
        {
            c->period = read_f32(r);
            c->init_phase = read_f32(r);
        }
        c->source_address = read_u32(r);
        switch (c->type)
        {
        case P3D_ANIM_ROTATION:
        case P3D_ANIM_ROTATION_X:
        case P3D_ANIM_ROTATION_Y:
        case P3D_ANIM_ROTATION_Z:
            c->angle0 = read_f32(r);
            c->angle1 = read_f32(r);
            break;
        case P3D_ANIM_TRANSLATION:
        case P3D_ANIM_TRANSLATION_X:
        case P3D_ANIM_TRANSLATION_Y:
        case P3D_ANIM_TRANSLATION_Z:
            c->offset0 = read_f32(r);
            c->offset1 = read_f32(r);
            break;
        case P3D_ANIM_DIRECT:
            read_vec3(r, c->axis_pos);
            read_vec3(r, c->axis_dir);
            c->axis_angle = read_f32(r);
            c->axis_offset = read_f32(r);
            break;
        case P3D_ANIM_HIDE:
            c->hide_value = read_f32(r);
            if (v >= 55) c->unknown_hide = read_f32(r);
            break;
        }
        TRY(r->err);
    }
    size_t nres = read_count(r, 4);
    TRY(r->err);
    a->bones2anims_count = nres;
    a->bones2anims = ARENA_ARRAY(arena, P3d_Lod_Bones_Anims, nres);
    for (size_t i = 0; i < nres; i++)
    {
        size_t nbones = read_count(r, 4);
        TRY(r->err);
        a->bones2anims[i].bone_count = nbones;
        a->bones2anims[i].bones = ARENA_ARRAY(arena, P3d_U32_List, nbones);
        for (size_t b = 0; b < nbones; b++)
        {
            size_t n = read_count(r, 4);
            TRY(r->err);
            P3d_U32_List* list = &a->bones2anims[i].bones[b];
            list->count = n;
            list->items = ARENA_ARRAY(arena, uint32_t, n);
            for (size_t k = 0; k < n; k++) list->items[k] = read_u32(r);
        }
    }
    a->anims2bones_count = nres;
    a->anims2bones = ARENA_ARRAY(arena, P3d_Anim_Bone*, nres);
    for (size_t i = 0; i < nres; i++)
    {
        reader_check_count(r, (int64_t)nclasses, 4);
        TRY(r->err);
        P3d_Anim_Bone* lod = ARENA_ARRAY(arena, P3d_Anim_Bone, nclasses);
        a->anims2bones[i] = lod;
        for (size_t ci = 0; ci < nclasses; ci++)
        {
            P3d_Anim_Bone* b = &lod[ci];
            b->bone = read_i32(r);
            P3d_Anim_Type t = a->classes[ci].type;
            if (b->bone != -1 && t != P3D_ANIM_DIRECT && t != P3D_ANIM_HIDE)
            {
                read_vec3(r, b->axis_pos);
                read_vec3(r, b->axis_dir);
            }
        }
    }
    return r->err;
}

Arma_Error p3d_load_odol(Arena* arena, const uint8_t* data, size_t size, bool read_lods, P3d_Odol* out)
{
    memset(out, 0, sizeof(*out));
    P3d_Odol o;
    memset(&o, 0, sizeof(o));
    if (size >= 5 && memcmp(data, "ODOL", 4) != 0 && memcmp(data + 1, "ODOL", 4) == 0)
    {
        uint8_t* unpacked;
        size_t unpacked_size;
        TRY(lzss_decompress_unknown_size(arena, data, size, LZSS_CHECKSUM_UNSIGNED, &unpacked, &unpacked_size));
        data = unpacked;
        size = unpacked_size;
        o.lzss_packed = true;
    }
    o.data = data;
    o.size = size;
    Reader r = reader_make((uint8_t*)data, size);
    reader_expect_magic(&r, "ODOL");
    TRY(r.err);
    o.version = read_u32(&r);
    TRY(r.err);
    if (o.version < P3D_ODOL_MIN_VERSION || o.version > P3D_ODOL_MAX_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    uint32_t v = o.version;
    size_t pos = r.pos;
    r = odol_reader(data, size, v);
    r.pos = pos;
    if (v >= 75)
    {
        uint32_t a = read_u32(&r), b = read_u32(&r);
        TRY(r.err);
        if (a != 0 || b != 0) return ARMA_ERR_INVALID_DATA;
    }
    if (v >= 59) o.app_id = read_u32(&r);
    if (v >= 58) o.prefix = read_cstring(&r);
    size_t nlods = read_count(&r, 4);
    TRY(r.err);
    o.lod_count = nlods;
    o.resolutions = ARENA_ARRAY(arena, float, nlods + 1);
    for (size_t i = 0; i < nlods; i++) o.resolutions[i] = read_f32(&r);
    TRY(read_model_info(&r, arena, &o.info, nlods));
    if (v >= 30)
    {
        o.has_anims = read_bool(&r);
        if (o.has_anims) TRY(read_animations(&r, arena, &o.animations));
    }
    o.lod_start = ARENA_ARRAY(arena, uint32_t, nlods + 1);
    o.lod_end = ARENA_ARRAY(arena, uint32_t, nlods + 1);
    o.use_defaults = ARENA_ARRAY(arena, bool, nlods + 1);
    o.face_defaults = ARENA_ARRAY(arena, P3d_Face_Data, nlods + 1);
    for (size_t i = 0; i < nlods; i++) o.lod_start[i] = read_u32(&r);
    for (size_t i = 0; i < nlods; i++) o.lod_end[i] = read_u32(&r);
    for (size_t i = 0; i < nlods; i++) o.use_defaults[i] = read_bool(&r);
    for (size_t i = 0; i < nlods; i++)
    {
        if (o.use_defaults[i]) continue;
        P3d_Face_Data* f = &o.face_defaults[i];
        f->header_face_count = read_u32(&r);
        f->color = read_u32(&r);
        f->special = read_i32(&r);
        f->or_hints = read_u32(&r);
        if (v >= 39) f->has_skeleton = read_bool(&r);
        if (v >= 51)
        {
            f->vertex_count = read_i32(&r);
            f->face_area = read_f32(&r);
        }
    }
    TRY(r.err);
    o.header_end = r.pos;
    // Only the starts are checked: end addresses of small models that load fine can be past the end.
    for (size_t i = 0; i < nlods; i++)
    {
        if (o.lod_start[i] >= size) return ARMA_ERR_UNEXPECTED_EOF;
    }
    o.lods = ARENA_ARRAY(arena, P3d_Lod, nlods + 1);
    if (read_lods)
    {
        for (size_t i = 0; i < nlods; i++) TRY(p3d_read_lod(&o, i, arena, &o.lods[i]));
    }
    *out = o;
    return ARMA_OK;
}

int64_t p3d_odol_lod_index(const P3d_Odol* o, float resolution)
{
    for (size_t i = 0; i < o->lod_count; i++)
    {
        if (o->resolutions[i] == resolution) return (int64_t)i;
    }
    return -1;
}

float (*p3d_uv_coords(const P3d_Uv_Set* u, Arena* arena))[2]
{
    float(*out)[2] = (float(*)[2])ARENA_ARRAY(arena, float, u->count * 2 + 2);
    size_t size = u->discretized ? 4 : 8;
    const uint8_t* src = u->default_fill ? u->default_value : u->data;
    size_t n = u->default_fill ? (u->default_value ? u->count : 0) : (u->data ? u->data_size / size : 0);
    if (n > u->count) n = u->count;
    for (size_t i = 0; i < n; i++)
    {
        const uint8_t* b = u->default_fill ? src : src + i * size;
        if (u->discretized)
        {
            int16_t s0 = (int16_t)(uint16_t)(b[0] | b[1] << 8);
            int16_t s1 = (int16_t)(uint16_t)(b[2] | b[3] << 8);
            double step0 = ((double)s0 + 32767) / 65534, step1 = ((double)s1 + 32767) / 65534;
            out[i][0] = (float)((double)u->min_u + step0 * (double)(u->max_u - u->min_u));
            out[i][1] = (float)((double)u->min_v + step1 * (double)(u->max_v - u->min_v));
        }
        else
        {
            memcpy(out[i], b, 8);
        }
    }
    return out;
}

static int64_t find_offset(const uint32_t* offsets, size_t n, uint32_t key)
{
    size_t lo = 0, hi = n;
    while (lo < hi)
    {
        size_t mid = (lo + hi) / 2;
        if (offsets[mid] < key) lo = mid + 1;
        else hi = mid;
    }
    return lo < n && offsets[lo] == key ? (int64_t)lo : -1;
}

bool p3d_section_faces(const P3d_Lod* l, uint32_t version, Arena* arena, size_t (**ranges)[2])
{
    uint32_t index_size = version >= 69 ? 4 : 2;
    uint32_t* offsets = ARENA_ARRAY(arena, uint32_t, l->face_count + 1);
    uint32_t off = 0;
    for (size_t i = 0; i < l->face_count; i++)
    {
        offsets[i] = off;
        off += index_size * (1 + (uint32_t)l->faces[i].count);
    }
    offsets[l->face_count] = off;
    *ranges = (size_t(*)[2])ARENA_ARRAY(arena, size_t, l->section_count * 2 + 2);
    bool ok = true;
    for (size_t i = 0; i < l->section_count; i++)
    {
        int64_t a = find_offset(offsets, l->face_count + 1, l->sections[i].face_start);
        int64_t b = find_offset(offsets, l->face_count + 1, l->sections[i].face_end);
        if (a < 0 || b < 0 || a > b)
        {
            ok = false;
            continue;
        }
        (*ranges)[i][0] = (size_t)a;
        (*ranges)[i][1] = (size_t)b;
    }
    return ok;
}

P3d_Lod_Selection* p3d_lod_selection(const P3d_Lod* l, String_View name)
{
    for (size_t i = 0; i < l->selection_count; i++)
    {
        if (sv_eq_fold(l->selections[i].name, name)) return &l->selections[i];
    }
    return NULL;
}

bool p3d_lod_property(const P3d_Lod* l, String_View name, String_View* value)
{
    for (size_t i = 0; i < l->property_count; i++)
    {
        if (sv_eq_fold(l->properties[i].name, name))
        {
            *value = l->properties[i].value;
            return true;
        }
    }
    *value = SV_NULL;
    return false;
}

// ---- writing ----

static Arma_Error write_model_info(Writer* w, uint32_t v, const P3d_Model_Info* m)
{
    write_u32(w, m->index);
    write_f32(w, m->mem_lod_sphere);
    write_f32(w, m->geo_lod_sphere);
    write_u32(w, m->remarks);
    write_u32(w, m->and_hints);
    write_u32(w, m->or_hints);
    write_vec3(w, m->aiming_center);
    write_bytes(w, m->map_icon_color, 4);
    write_bytes(w, m->map_selected_color, 4);
    write_f32(w, m->view_density);
    write_vec3(w, m->bbox_min);
    write_vec3(w, m->bbox_max);
    if (v >= 70) write_f32(w, m->lod_density_coef);
    if (v >= 71) write_f32(w, m->draw_importance);
    if (v >= 52)
    {
        write_vec3(w, m->bbox_min_visual);
        write_vec3(w, m->bbox_max_visual);
    }
    write_vec3(w, m->bounding_center);
    write_vec3(w, m->geometry_center);
    write_vec3(w, m->center_of_mass);
    for (int i = 0; i < 3; i++) write_vec3(w, m->inv_inertia[i]);
    write_bool(w, m->auto_center);
    write_bool(w, m->lock_auto_center);
    write_bool(w, m->can_occlude);
    write_bool(w, m->can_be_occluded);
    if (v >= 73) write_bool(w, m->ai_covers);
    if (v >= 42)
    {
        write_f32(w, m->ht_min);
        write_f32(w, m->ht_max);
        write_f32(w, m->af_max);
        write_f32(w, m->mf_max);
    }
    if (v >= 43)
    {
        write_f32(w, m->m_fact);
        write_f32(w, m->t_body);
    }
    if (v >= 33) write_bool(w, m->force_not_alpha);
    if (v >= 37)
    {
        write_i32(w, m->sb_source);
        write_bool(w, m->prefer_shadow_volume);
    }
    if (v >= 48) write_f32(w, m->shadow_offset);
    write_bool(w, m->animated);

    const P3d_Skeleton* s = &m->skeleton;
    write_cstring(w, s->name);
    if (s->name.length > 0)
    {
        write_bool(w, s->is_discrete);
        write_u32(w, (uint32_t)s->bone_count);
        for (size_t i = 0; i < s->bone_count; i++)
        {
            write_cstring(w, s->bones[i].name);
            write_cstring(w, s->bones[i].parent);
        }
        if (v > 40) write_cstring(w, s->pivots_name);
    }
    else if (s->bone_count > 0)
    {
        return ARMA_ERR_INVALID_DATA; // a skeleton needs a name
    }

    write_u8(w, m->map_type);
    if (m->mass_array_stored && arma_fnv1a64(m->mass_array, m->mass_array_count * 4) == m->mass_array_hash)
        write_bytes(w, m->mass_array_stored, m->mass_array_stored_size);
    else write_counted_compressed_array(w, m->mass_array, m->mass_array_count, 4);
    write_f32(w, m->mass);
    write_f32(w, m->inv_mass);
    write_f32(w, m->armor);
    write_f32(w, m->inv_armor);
    if (v >= 72) write_f32(w, m->explosion_shielding);
    write_u8(w, m->memory);
    write_u8(w, m->geometry);
    if (v >= 53) write_u8(w, m->geometry_simple);
    if (v >= 54) write_u8(w, m->geometry_phys);
    write_u8(w, m->geometry_fire);
    write_u8(w, m->geometry_view);
    write_u8(w, m->geometry_view_pilot);
    write_u8(w, m->geometry_view_gunner);
    write_i8(w, m->unknown_i8);
    write_u8(w, m->geometry_view_cargo);
    write_u8(w, m->land_contact);
    write_u8(w, m->roadway);
    write_u8(w, m->paths);
    write_u8(w, m->hitpoints);
    write_u32(w, m->min_shadow);
    if (v >= 38) write_bool(w, m->can_blend);
    write_cstring(w, m->property_class);
    write_cstring(w, m->property_damage);
    write_bool(w, m->property_frequent);
    if (v >= 31)
    {
        write_u32(w, (uint32_t)m->unknown_string_count);
        for (size_t i = 0; i < m->unknown_string_count; i++) write_cstring(w, m->unknown_strings[i]);
    }
    return ARMA_OK;
}

static Arma_Error write_animations(Writer* w, uint32_t v, const P3d_Animations* a)
{
    write_u32(w, (uint32_t)a->class_count);
    for (size_t i = 0; i < a->class_count; i++)
    {
        const P3d_Animation_Class* c = &a->classes[i];
        write_u32(w, (uint32_t)c->type);
        write_cstring(w, c->name);
        write_cstring(w, c->source);
        write_f32(w, c->min_phase);
        write_f32(w, c->max_phase);
        write_f32(w, c->min_value);
        write_f32(w, c->max_value);
        if (v >= 56)
        {
            write_f32(w, c->period);
            write_f32(w, c->init_phase);
        }
        write_u32(w, c->source_address);
        switch (c->type)
        {
        case P3D_ANIM_ROTATION:
        case P3D_ANIM_ROTATION_X:
        case P3D_ANIM_ROTATION_Y:
        case P3D_ANIM_ROTATION_Z:
            write_f32(w, c->angle0);
            write_f32(w, c->angle1);
            break;
        case P3D_ANIM_TRANSLATION:
        case P3D_ANIM_TRANSLATION_X:
        case P3D_ANIM_TRANSLATION_Y:
        case P3D_ANIM_TRANSLATION_Z:
            write_f32(w, c->offset0);
            write_f32(w, c->offset1);
            break;
        case P3D_ANIM_DIRECT:
            write_vec3(w, c->axis_pos);
            write_vec3(w, c->axis_dir);
            write_f32(w, c->axis_angle);
            write_f32(w, c->axis_offset);
            break;
        case P3D_ANIM_HIDE:
            write_f32(w, c->hide_value);
            if (v >= 55) write_f32(w, c->unknown_hide);
            break;
        }
    }
    if (a->anims2bones_count != a->bones2anims_count) return ARMA_ERR_INVALID_DATA;
    write_u32(w, (uint32_t)a->bones2anims_count);
    for (size_t i = 0; i < a->bones2anims_count; i++)
    {
        const P3d_Lod_Bones_Anims* lod = &a->bones2anims[i];
        write_u32(w, (uint32_t)lod->bone_count);
        for (size_t b = 0; b < lod->bone_count; b++)
        {
            write_u32(w, (uint32_t)lod->bones[b].count);
            for (size_t k = 0; k < lod->bones[b].count; k++) write_u32(w, lod->bones[b].items[k]);
        }
    }
    for (size_t i = 0; i < a->anims2bones_count; i++)
    {
        const P3d_Anim_Bone* lod = a->anims2bones[i];
        if (a->class_count > 0 && !lod) return ARMA_ERR_INVALID_DATA;
        for (size_t ci = 0; ci < a->class_count; ci++)
        {
            const P3d_Anim_Bone* b = &lod[ci];
            write_i32(w, b->bone);
            P3d_Anim_Type t = a->classes[ci].type;
            if (b->bone != -1 && t != P3D_ANIM_DIRECT && t != P3D_ANIM_HIDE)
            {
                write_vec3(w, b->axis_pos);
                write_vec3(w, b->axis_dir);
            }
        }
    }
    return ARMA_OK;
}

Arma_Error p3d_write_odol(const P3d_Odol* o, Arena* arena, uint8_t** out, size_t* size)
{
    uint32_t v = o->version;
    if (v < P3D_ODOL_MIN_VERSION || v > P3D_ODOL_MAX_VERSION) return ARMA_ERR_UNSUPPORTED_VERSION;
    size_t n = o->lod_count;
    if (!o->lod_start || !o->lod_end || !o->use_defaults || !o->face_defaults || o->header_end == 0 || o->header_end > o->size)
        return ARMA_ERR_INVALID_DATA;
    const P3d_Model_Info* m = &o->info;
    if (v >= 57 && n > 0 && (!m->preferred_shadow_volume_lod || !m->preferred_shadow_buffer_lod || !m->preferred_shadow_buffer_lod_visible))
        return ARMA_ERR_INVALID_DATA;

    Arena scratch = {0};
    Writer w = writer_make(o->lzss_packed ? &scratch : arena, o->size + 256);
    w.lzo = v >= 44;
    w.compression_flag = v >= 64;
    Arma_Error err = ARMA_OK;
    write_str(&w, "ODOL");
    write_u32(&w, v);
    if (v >= 75)
    {
        write_u32(&w, 0);
        write_u32(&w, 0);
    }
    if (v >= 59) write_u32(&w, o->app_id);
    if (v >= 58) write_cstring(&w, o->prefix);
    write_u32(&w, (uint32_t)n);
    for (size_t i = 0; i < n; i++) write_f32(&w, o->resolutions[i]);
    err = write_model_info(&w, v, m);
    if (err == ARMA_OK && v >= 57)
    {
        for (size_t i = 0; i < n; i++) write_i32(&w, m->preferred_shadow_volume_lod[i]);
        for (size_t i = 0; i < n; i++) write_i32(&w, m->preferred_shadow_buffer_lod[i]);
        for (size_t i = 0; i < n; i++) write_i32(&w, m->preferred_shadow_buffer_lod_visible[i]);
    }
    if (err == ARMA_OK && v >= 30)
    {
        write_bool(&w, o->has_anims);
        if (o->has_anims) err = write_animations(&w, v, &o->animations);
    }
    if (err != ARMA_OK)
    {
        arena_free(&scratch);
        return err;
    }

    size_t addresses_at = w.len;
    for (size_t i = 0; i < 2 * n; i++) write_u32(&w, 0);
    for (size_t i = 0; i < n; i++) write_bool(&w, o->use_defaults[i]);
    for (size_t i = 0; i < n; i++)
    {
        if (o->use_defaults[i]) continue;
        const P3d_Face_Data* f = &o->face_defaults[i];
        write_u32(&w, f->header_face_count);
        write_u32(&w, f->color);
        write_i32(&w, f->special);
        write_u32(&w, f->or_hints);
        if (v >= 39) write_bool(&w, f->has_skeleton);
        if (v >= 51)
        {
            write_i32(&w, f->vertex_count);
            write_f32(&w, f->face_area);
        }
    }

    // The LOD bodies, moved with the header.
    int64_t delta = (int64_t)w.len - (int64_t)o->header_end;
    for (size_t i = 0; i < n; i++)
    {
        int64_t start = (int64_t)o->lod_start[i] + delta, end = (int64_t)o->lod_end[i] + delta;
        if (start < 0 || end < 0 || start > UINT32_MAX || end > UINT32_MAX)
        {
            arena_free(&scratch);
            return ARMA_ERR_INVALID_DATA;
        }
        writer_patch_u32(&w, addresses_at + 4 * i, (uint32_t)start);
        writer_patch_u32(&w, addresses_at + 4 * (n + i), (uint32_t)end);
    }
    write_bytes(&w, o->data + o->header_end, o->size - o->header_end);

    if (!o->lzss_packed)
    {
        *out = w.buf;
        *size = w.len;
        return ARMA_OK;
    }
    lzss_compress(arena, w.buf, w.len, LZSS_CHECKSUM_UNSIGNED, out, size);
    arena_free(&scratch);
    return ARMA_OK;
}
