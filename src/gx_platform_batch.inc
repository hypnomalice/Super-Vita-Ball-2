/* Consecutive stage submissions retain their triangle order and native
 * fragment program. Only the source of the two vertex matrices changes. */
enum { PLATFORM_MESHES = 96, PLATFORM_VERTICES = 2048, PLATFORM_BYTES = 1024 * 1024 };

typedef struct {
    const float *source;
    unsigned count, primitive;
} PlatformSpan;

typedef struct {
    PlatformSpan span[SMBITA_PLATFORM_PARTS];
    unsigned parts;
    const float *vbo;
} PlatformMesh;

static struct {
    VertEntry *vertex;
    FragEntry *fragment;
    SceGxmFragmentProgram *program;
    GxmTexture *textures[8];
    GxDrawConsts draw;
    GxTevConsts tev;
    float mv[SMBITA_PLATFORM_PARTS][16], nrm[SMBITA_PLATFORM_PARTS][16];
    PlatformSpan span[SMBITA_PLATFORM_PARTS];
    unsigned parts, vertices;
    int no_cull;
} platform;

static PlatformMesh platform_meshes[PLATFORM_MESHES];
static GpuMem platform_geometry;
static unsigned platform_mesh_count, platform_generation, platform_bytes;
static unsigned platform_candidates, platform_batches, platform_saved, platform_fallback;
static unsigned platform_failures[6];
unsigned smbita_moving_platform_group;

static unsigned platform_triangle_vertices(unsigned primitive, unsigned n) {
    switch (primitive) {
    case GXD_TRIANGLES: return n - n % 3u;
    case GXD_TRISTRIP:
    case GXD_TRIFAN: return n >= 3 ? (n - 2u) * 3u : 0;
    case GXD_QUADS: return n / 4u * 6u;
    default: return 0;
    }
}

static unsigned platform_source_index(unsigned primitive, unsigned vertex) {
    const unsigned triangle = vertex / 3u, corner = vertex % 3u;
    if (primitive == GXD_TRISTRIP)
        return triangle + ((triangle & 1u) && corner < 2u ? 1u - corner : corner);
    if (primitive == GXD_TRIFAN) return corner ? triangle + corner : 0;
    if (primitive == GXD_QUADS) {
        static const unsigned quad[] = {0, 1, 2, 0, 2, 3};
        return vertex / 6u * 4u + quad[vertex % 6u];
    }
    return vertex;
}

static int platform_same_mesh(const PlatformMesh *mesh, unsigned parts) {
    if (mesh->parts != parts) return 0;
    for (unsigned i = 0; i < parts; ++i) {
        const PlatformSpan *a = mesh->span + i, *b = platform.span + i;
        if (a->source != b->source || a->count != b->count || a->primitive != b->primitive) return 0;
    }
    return 1;
}

static const float *platform_mesh(unsigned parts) {
    if (platform_generation != gxm.static_vbo_generation) {
        platform_generation = gxm.static_vbo_generation;
        platform_mesh_count = platform_bytes = 0;
    }
    for (unsigned i = 0; i < platform_mesh_count; ++i)
        if (platform_same_mesh(platform_meshes + i, parts)) return platform_meshes[i].vbo;
    const unsigned bytes = platform.vertices * 64u;
    if (platform_mesh_count == PLATFORM_MESHES || bytes > PLATFORM_BYTES - platform_bytes) return NULL;
    if (!platform_geometry.ptr &&
        !gpu_alloc(&platform_geometry, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, PLATFORM_BYTES, 0)) return NULL;

    float *cpu = malloc(bytes);
    if (!cpu) return NULL;
    float *dst = cpu;
    for (unsigned part = 0; part < parts; ++part) {
        const PlatformSpan *span = platform.span + part;
        const unsigned vertices = platform_triangle_vertices(span->primitive, span->count);
        for (unsigned i = 0; i < vertices; ++i, dst += 16) {
            const unsigned source = platform_source_index(span->primitive, i);
            memcpy(dst, span->source + source * 16u, 64u);
            dst[15] = (float)part;
        }
    }
    float *vbo = (void *)((char *)platform_geometry.ptr + platform_bytes);
    memcpy(vbo, cpu, bytes);
    free(cpu);
    PlatformMesh *mesh = platform_meshes + platform_mesh_count++;
    memcpy(mesh->span, platform.span, parts * sizeof *mesh->span);
    mesh->parts = parts;
    mesh->vbo = vbo;
    platform_bytes += bytes;
    return vbo;
}

static int platform_uniforms_match(const UniformPlan *plan, const GxDrawConsts *draw,
                                   const GxTevConsts *tev) {
    const size_t first_matrix = offsetof(GxDrawConsts, mv);
    const size_t next_uniform = offsetof(GxDrawConsts, texmtx);
    for (unsigned i = 0; i < plan->count; ++i) {
        const UniformCopy *copy = plan->copy + i;
        const size_t start = copy->source_offset, bytes = copy->count * sizeof(float);
        if (copy->source == UNIFORM_DRAW) {
            const char *a = (const char *)&platform.draw, *b = (const char *)draw;
            const size_t end = start + bytes;
            const size_t prefix = end < first_matrix ? end : first_matrix;
            const size_t suffix = start > next_uniform ? start : next_uniform;
            if ((prefix > start && memcmp(a + start, b + start, prefix - start)) ||
                (end > suffix && memcmp(a + suffix, b + suffix, end - suffix))) return 0;
        } else if (copy->source == UNIFORM_TEV) {
            if (memcmp((const char *)&platform.tev + start, (const char *)tev + start, bytes)) return 0;
        } else if (copy->source == UNIFORM_ALPHA_REFS || copy->source == UNIFORM_ALPHA_THRESHOLD) {
            if (memcmp(platform.draw.acmp, draw->acmp, sizeof draw->acmp)) return 0;
        }
    }
    return 1;
}

static int platform_emit(unsigned parts) {
    unsigned blend = 0, found = 0;
    for (unsigned i = 0; i < platform.fragment->n_blends; ++i) {
        if (platform.fragment->blends[i].fprog != platform.program) continue;
        blend = platform.fragment->blends[i].blend_key;
        found = 1;
        break;
    }
    if (!found) { ++platform_failures[0]; return 0; }
    GxVertKey key = platform.vertex->key;
    key.depth_clamp |= SMBITA_VERTEX_PLATFORM;
    VertEntry *vertex = get_vert_prog(&key);
    if (!vertex) { ++platform_failures[1]; return 0; }
    const unsigned uniform_bytes = sceGxmProgramGetDefaultUniformBufferSize(vertex->prog);
    _Alignas(16) float uniforms[1024];
    if (!uniform_bytes || uniform_bytes > sizeof uniforms) { ++platform_failures[2]; return 0; }
    memset(uniforms, 0, uniform_bytes);
    uniform_plan_upload(&vertex->uniforms, uniforms, &platform.draw, &platform.tev, platform.textures);
    static const char *const names[][2] = {{"u_mv1", "u_nrm1"}, {"u_mv2", "u_nrm2"}, {"u_mv3", "u_nrm3"}};
    for (unsigned i = 1; i < parts; ++i) {
        const SceGxmProgramParameter *mv = sceGxmProgramFindParameterByName(vertex->prog, names[i - 1][0]);
        const SceGxmProgramParameter *nrm = sceGxmProgramFindParameterByName(vertex->prog, names[i - 1][1]);
        if (!mv || sceGxmSetUniformDataF(uniforms, mv, 0, 16, platform.mv[i]) < 0 ||
            (nrm && sceGxmSetUniformDataF(uniforms, nrm, 0, 16, platform.nrm[i]) < 0)) {
            ++platform_failures[3];
            return 0;
        }
    }
    const float *vbo = platform_mesh(parts);
    if (!vbo) { ++platform_failures[4]; return 0; }
    SceGxmFragmentProgram *program = get_blended_frag(platform.fragment, vertex, blend);
    if (!program) { ++platform_failures[5]; return 0; }
    submit_draw_with_blob(vertex, platform.fragment, program, &platform.draw, &platform.tev,
                          platform.textures, GXD_TRIANGLES, platform.no_cull, vbo, NULL,
                          platform.vertices, (UniformTags){0}, NULL, 0, uniforms, uniform_bytes);
    return 1;
}

static void platform_flush(void) {
    const unsigned parts = platform.parts;
    if (!parts) return;
    platform.parts = 0;
    if (parts > 1 && platform_emit(parts)) {
        ++platform_batches;
        platform_saved += parts - 1;
        return;
    }
    if (parts > 1) ++platform_fallback;
    for (unsigned i = 0; i < parts; ++i) {
        const PlatformSpan *span = platform.span + i;
        memcpy(platform.draw.mv, platform.mv[i], sizeof platform.draw.mv);
        memcpy(platform.draw.nrm, platform.nrm[i], sizeof platform.draw.nrm);
        submit_draw_with_blob(platform.vertex, platform.fragment, platform.program, &platform.draw,
                              &platform.tev, platform.textures, span->primitive, platform.no_cull,
                              span->source, NULL, span->count, (UniformTags){0}, NULL, 0, NULL, 0);
    }
}

static int platform_record(VertEntry *vertex, FragEntry *fragment, SceGxmFragmentProgram *program,
                           const GxDrawConsts *draw, const GxTevConsts *tev, GxmTexture *const tex[8],
                           int primitive, int no_cull, const void *stream, unsigned n) {
    if (!smbita_moving_platform_group || !vertex->key.gx_mode || draw->mode[1] ||
        !gxm.depth_upd || gear_scope || diagnostic.trace_current || stage_probe.active ||
        vertex->key.has_uvrect || (vertex->key.depth_clamp & ~3u)) return 0;
    const uintptr_t address = (uintptr_t)stream, base = (uintptr_t)gxm.static_vbo.ptr;
    if (address < base || address - base >= gxm.static_vbo_pos ||
        n > (gxm.static_vbo_pos - (address - base)) / 64u) return 0;
    for (unsigned coords = vertex->key.tc_mask; coords; coords &= coords - 1u) {
        const unsigned index = __builtin_ctz(coords);
        if (((vertex->key.tg_srcsel >> (index * 2)) & 3) == 2) return 0;
    }
    const unsigned vertices = platform_triangle_vertices((unsigned)primitive, n);
    if (!vertices || vertices > PLATFORM_VERTICES) return 0;
    ++platform_candidates;
    if (platform.parts && (platform.parts == SMBITA_PLATFORM_PARTS ||
        platform.vertices + vertices > PLATFORM_VERTICES || platform.vertex != vertex ||
        platform.fragment != fragment || platform.program != program || platform.no_cull != no_cull ||
        memcmp(platform.textures, tex, sizeof platform.textures) ||
        !platform_uniforms_match(&vertex->uniforms, draw, tev) ||
        !platform_uniforms_match(&fragment->uniforms, draw, tev))) platform_flush();
    if (!platform.parts) {
        platform.vertex = vertex;
        platform.fragment = fragment;
        platform.program = program;
        platform.no_cull = no_cull;
        platform.draw = *draw;
        platform.tev = *tev;
        platform.vertices = 0;
        memcpy(platform.textures, tex, sizeof platform.textures);
    }
    const unsigned part = platform.parts++;
    platform.span[part] = (PlatformSpan){stream, n, (unsigned)primitive};
    memcpy(platform.mv[part], draw->mv, sizeof draw->mv);
    memcpy(platform.nrm[part], draw->nrm, sizeof draw->nrm);
    platform.vertices += vertices;
    return 1;
}

void smbita_moving_platform_end(void) {
    if (platform.parts) flush_batch();
}

static void platform_report(void) {
    if (!(smbita_scene_quality_mask() & SMBITA_MOVING_PLATFORMS)) return;
    char line[220];
    int n = snprintf(line, sizeof line,
        "GXM platforms frame=%u eligible=%u batches=%u saved=%u fallback=%u bytes=%u failures=%u/%u/%u/%u/%u/%u",
        gxm.prof_frames, platform_candidates, platform_batches, platform_saved, platform_fallback,
        platform_bytes, platform_failures[0], platform_failures[1], platform_failures[2],
        platform_failures[3], platform_failures[4], platform_failures[5]);
    if (n > 0 && (size_t)n < sizeof line) smbita_frame_log_submit(line, (size_t)n);
    platform_candidates = platform_batches = platform_saved = platform_fallback = 0;
    memset(platform_failures, 0, sizeof platform_failures);
}
