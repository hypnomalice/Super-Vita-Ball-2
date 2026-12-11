/* Read-only diagnostic for submissions from the ordinary stage model pass.
 * A repeated family is an upper bound. Consecutive compatible submissions
 * preserve order, while all other runs require a separate ordering proof. */
enum { RIGID_GEOMETRY_CAP = 768, RIGID_STATE_CAP = 192, RIGID_VERTEX_CAP = 2048 };
static int rigid_audit_active;
unsigned smbita_rigid_audit_group;

typedef struct {
    const float *vertices;
    unsigned count, primitive, family;
    uint64_t signature;
} RigidGeometry;

typedef struct {
    GxDrawConsts dc;
    GxTevConsts tc;
    const SceGxmFragmentProgram *program;
    const VertEntry *vertex;
    const GxmTexture *textures[8];
    unsigned revisions[8];
    unsigned family, groups, last_group, last_draw, run, face;
    int raster[13];
} RigidState;

static RigidGeometry rigid_geometry[RIGID_GEOMETRY_CAP];
static unsigned rigid_geometry_count, rigid_generation;
static RigidState rigid_states[RIGID_STATE_CAP];
static unsigned rigid_state_count;
static struct {
    unsigned draws, ordinary, candidates, dynamic, generated, raster, capacity;
    unsigned split_state, duplicates, adjacent, max_group, max_run, top_family, top_vertices;
} rigid_counts;

void smbita_rigid_audit_begin(void) {
    if (!rigid_audit_requested || !smbita_load_prof_enabled ||
        gxm.prof_frames % 30u != 14u || stage_probe.stage_id <= 0)
        return;
    rigid_audit_active = 1;
    rigid_state_count = 0;
    memset(&rigid_counts, 0, sizeof rigid_counts);
}

void smbita_rigid_audit_end(void) {
    if (!rigid_audit_active) return;
    rigid_audit_active = 0;
    char text[384];
    int length = snprintf(text, sizeof text,
        "GXM rigid_audit frame=%u stage_id=%d draws=%u ordinary=%u candidates=%u dynamic=%u"
        " generated=%u raster=%u capacity=%u split_state=%u duplicates=%u adjacent=%u"
        " max_groups=%u max_run=%u top_family=%u top_vertices=%u",
        gxm.prof_frames + 1, stage_probe.stage_id, rigid_counts.draws, rigid_counts.ordinary,
        rigid_counts.candidates, rigid_counts.dynamic, rigid_counts.generated, rigid_counts.raster,
        rigid_counts.capacity, rigid_counts.split_state, rigid_counts.duplicates,
        rigid_counts.adjacent, rigid_counts.max_group, rigid_counts.max_run,
        rigid_counts.top_family, rigid_counts.top_vertices);
    if (length > 0 && (size_t)length < sizeof text) smbita_frame_log_submit(text, (size_t)length);
}

static uint64_t rigid_geometry_signature(const float *vertices, unsigned count) {
    uint64_t hash = 0xcbf29ce484222325ull;
    for (unsigned i = 0; i < count; ++i) {
        const float *v = vertices + i * 16;
        for (unsigned axis = 0; axis < 3; ++axis) {
            double relative = (double)v[axis] - (double)vertices[axis];
            if (relative == 0.0) relative = 0.0;
            uint64_t bits;
            memcpy(&bits, &relative, sizeof bits);
            hash = (hash ^ bits) * 0x100000001b3ull;
        }
        for (unsigned field = 3; field < 16; ++field) {
            uint32_t bits;
            memcpy(&bits, v + field, sizeof bits);
            hash = (hash ^ bits) * 0x100000001b3ull;
        }
    }
    return hash;
}

static int rigid_geometry_equal(const float *a, const float *b, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        const float *p = a + i * 16, *q = b + i * 16;
        for (unsigned k = 0; k < 3; ++k)
            if ((double)p[k] - a[k] != (double)q[k] - b[k]) return 0;
        if (memcmp(p + 3, q + 3, 13 * sizeof(float))) return 0;
    }
    return 1;
}

static unsigned rigid_family(const float *vertices, unsigned count, unsigned primitive) {
    if (rigid_generation != gxm.static_vbo_generation) {
        rigid_geometry_count = 0;
        rigid_state_count = 0;
        rigid_generation = gxm.static_vbo_generation;
    }
    for (unsigned i = 0; i < rigid_geometry_count; ++i) {
        const RigidGeometry *entry = &rigid_geometry[i];
        if (entry->vertices == vertices && entry->count == count && entry->primitive == primitive)
            return entry->family;
    }
    if (rigid_geometry_count == RIGID_GEOMETRY_CAP) return 0;
    uint64_t signature = rigid_geometry_signature(vertices, count);
    unsigned family = rigid_geometry_count + 1;
    for (unsigned i = 0; i < rigid_geometry_count; ++i) {
        const RigidGeometry *entry = &rigid_geometry[i];
        if (entry->count == count && entry->primitive == primitive && entry->signature == signature &&
            rigid_geometry_equal(vertices, entry->vertices, count)) {
            family = entry->family;
            break;
        }
    }
    rigid_geometry[rigid_geometry_count++] = (RigidGeometry){vertices, count, primitive, family, signature};
    return family;
}

static int rigid_opaque_program(const FragEntry *fe, const SceGxmFragmentProgram *program) {
    /* GMA commonly requests source-over. The patched GXM program may have
     * blending elided by the existing alpha proof. Inspect that effective
     * pipeline, including its colour-write mask, instead of the GX request. */
    for (unsigned i = 0; i < fe->n_blends; ++i)
        if (fe->blends[i].fprog == program) return fe->blends[i].blend_key == 0;
    return 0;
}

static void rigid_audit_draw(VertEntry *ve, FragEntry *fe, SceGxmFragmentProgram *fp,
                            const GxDrawConsts *dc, const GxTevConsts *tc,
                            GxmTexture *const textures[8], int prim, int no_cull,
                            const void *vertices, unsigned count) {
    ++rigid_counts.draws;
    unsigned group = smbita_rigid_audit_group;
    if (!group) return;
    ++rigid_counts.ordinary;
    uintptr_t start = (uintptr_t)gxm.static_vbo.ptr;
    uintptr_t address = (uintptr_t)vertices;
    if (address < start || address - start >= STATIC_VBO_BYTES ||
        count > (STATIC_VBO_BYTES - (address - start)) / (16 * sizeof(float))) {
        ++rigid_counts.dynamic;
        return;
    }
    if (ve->key.has_uvrect || ve->key.tg_posmask || ve->key.tg_nrmmask) {
        ++rigid_counts.generated;
        return;
    }
    const float *m = dc->mv;
    float determinant = m[0] * (m[5] * m[10] - m[6] * m[9])
                      - m[1] * (m[4] * m[10] - m[6] * m[8])
                      + m[2] * (m[4] * m[9] - m[5] * m[8]);
    if (!rigid_opaque_program(fe, fp) || !gxm.depth_cmp || !gxm.depth_upd ||
        (gxm.depth_func != GX_LESS && gxm.depth_func != GX_LEQUAL) ||
        prim == GXD_POINTS || determinant == 0.0f) {
        ++rigid_counts.raster;
        return;
    }
    unsigned family = count <= RIGID_VERTEX_CAP ? rigid_family(vertices, count, prim) : 0;
    if (!family) {
        ++rigid_counts.capacity;
        return;
    }
    ++rigid_counts.candidates;
    const int raster[] = {gxm.vp_x, gxm.vp_y, gxm.vp_w, gxm.vp_h, gxm.sc_on,
        gxm.sc_x, gxm.sc_y, gxm.sc_w, gxm.sc_h, gxm.depth_func, gxm.cull_mode, no_cull, background.phase};
    const unsigned face = determinant < 0.0f;
    const size_t unchanged = offsetof(GxDrawConsts, texmtx);
    unsigned split_state = 0;
    const GxmTexture *bindings[8] = {0};
    unsigned revisions[8] = {0};
    for (unsigned i = 0; i < 8; ++i) {
        if (!(fe->tex_mask & (1u << i))) continue;
        bindings[i] = textures[i];
        revisions[i] = textures[i] ? textures[i]->revision : 0;
    }
    for (unsigned i = 0; i < rigid_state_count; ++i) {
        RigidState *entry = &rigid_states[i];
        if (entry->family != family) continue;
        split_state = 1;
        if (entry->program != fp || entry->vertex != ve || entry->face != face ||
            memcmp(entry->raster, raster, sizeof raster) ||
            memcmp(entry->textures, bindings, sizeof bindings) ||
            memcmp(entry->revisions, revisions, sizeof revisions) ||
            memcmp(entry->dc.proj, dc->proj, sizeof dc->proj) ||
            memcmp(&entry->dc.texmtx, &dc->texmtx, sizeof *dc - unchanged) ||
            memcmp(&entry->tc, tc, sizeof *tc))
            continue;
        ++rigid_counts.duplicates;
        if (entry->last_draw + 1 == rigid_counts.draws) {
            ++entry->run;
            ++rigid_counts.adjacent;
        } else {
            entry->run = 1;
        }
        entry->last_draw = rigid_counts.draws;
        if (entry->last_group != group) ++entry->groups;
        entry->last_group = group;
        if (entry->run > rigid_counts.max_run) rigid_counts.max_run = entry->run;
        if (entry->groups > rigid_counts.max_group) {
            rigid_counts.max_group = entry->groups;
            rigid_counts.top_family = family;
            rigid_counts.top_vertices = count;
        }
        return;
    }
    rigid_counts.split_state += split_state;
    if (rigid_state_count == RIGID_STATE_CAP) {
        ++rigid_counts.capacity;
        return;
    }
    RigidState *entry = &rigid_states[rigid_state_count++];
    entry->dc = *dc;
    entry->tc = *tc;
    entry->program = fp;
    entry->vertex = ve;
    memcpy(entry->textures, bindings, sizeof bindings);
    memcpy(entry->revisions, revisions, sizeof revisions);
    memcpy(entry->raster, raster, sizeof raster);
    entry->family = family;
    entry->groups = entry->run = 1;
    entry->face = face;
    entry->last_group = group;
    entry->last_draw = rigid_counts.draws;
}
