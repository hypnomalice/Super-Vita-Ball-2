/* The producer owns each ticket's key. The renderer owns its native draws and
 * publishes the outcome once. Cache generations change only at a drained
 * resource or static-arena boundary. */
enum { RT_ZGX_PENDING=1, RT_ZGX_REJECTED=2, RT_ZGX_READY=4, RT_ZGX_LIGHTS=8, RT_ZGX_AMBIENT=16 };
typedef struct {
    const void *shape;
    unsigned vbo_gen, tex_gen, light_mask, mode, policy;
    int light_attn;
    RtInts blend, depth;
    int acmp[4];
    unsigned fog, deform_draws, specular, live_matrix;
    float specular_light[3];
    float material[9];
} RtZgxKey;
typedef struct {
    RtZgxKey key;
    float ambient[3];
    unsigned vertices[ZGX_MAX_DRAWS];
    unsigned capture_frame, attempts, draw_count;
    atomic_uint result;
} RtZgxTicket;
typedef struct { RtZgxKey key; float ambient[3], base_amb[3]; unsigned index; } RtZgxBegin;
typedef struct { unsigned index, draws; } RtZgxEnd;
typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned index, custom, specular;
    float texmtx[];
} RtZgxReplay;

static RtZgxTicket rt_tickets[ZGX_SLOTS];
static unsigned rt_zgx_expected, rt_deform_replays, rt_deform_captures;
static int rt_zgx_recording = -1;

static void rt_zgx_start_worker(const RtZgxBegin *command) {
    const RtZgxKey *key = &command->key;
    ZeroGxEntry *entry = &zgx.entries[command->index];
    memset(entry, 0, sizeof *entry);
    zgx.capturing = NULL;
    if (!gxm.ready || key->tex_gen != zgx.tex_gen || key->vbo_gen != gxm.static_vbo_generation ||
        diagnostic.trace_current || diagnostic.mask_menu_dim_color ||
        (!key->deform_draws && key->policy != zgx_current_render_policy())) return;
    entry->shape = key->shape;
    entry->vbo_gen = key->vbo_gen;
    entry->tex_gen = key->tex_gen;
    entry->render_policy = key->policy;
    entry->light_mask = key->light_mask;
    entry->light_attn = key->light_attn;
    entry->avdisp_mode = key->mode;
    entry->in_blend_key = gxm.blend_key;
    entry->depth_cmp = key->depth.a;
    entry->depth_func = key->depth.b;
    entry->depth_upd = key->depth.c;
    entry->amb_scalable = 1;
    entry->is_deform = key->deform_draws != 0;
    entry->specular = key->specular;
    entry->fog_type = key->fog;
    memcpy(entry->acmp, key->acmp, sizeof entry->acmp);
    memcpy(entry->ambient, command->ambient, sizeof entry->ambient);
    memcpy(entry->shape_base_amb, command->base_amb, sizeof entry->shape_base_amb);
    zgx.capturing = entry;
}
static void rt_zgx_finish_worker(const RtZgxEnd *command) {
    ZeroGxEntry *entry = &zgx.entries[command->index];
    unsigned result = RT_ZGX_REJECTED | (unsigned)(entry->failed ? entry->failed : 7) << 8;
    if (zgx.capturing == entry && !entry->failed && command->draws &&
        entry->draw_count == command->draws &&
        (!entry->is_deform || rt_tickets[command->index].key.deform_draws == command->draws)) {
        entry->ready = 1;
        rt_tickets[command->index].draw_count = entry->draw_count;
        if (entry->is_deform) ++rt_deform_captures;
        for (unsigned i = 0; i < entry->draw_count; ++i)
            rt_tickets[command->index].vertices[i] = entry->draws[i].nverts;
        result = RT_ZGX_READY | (entry->needs_lights ? RT_ZGX_LIGHTS : 0) |
            (entry->amb_scalable ? RT_ZGX_AMBIENT : 0);
    }
    zgx.capturing = NULL;
    atomic_store_explicit(&rt_tickets[command->index].result, result, memory_order_release);
}
static void rt_zgx_replay_worker(const RtZgxReplay *command) {
    const ZeroGxEntry *entry = &zgx.entries[command->index];
    if (!entry->ready || gxm.static_vbo_generation != entry->vbo_gen || zgx.tex_gen != entry->tex_gen ||
        gxm.blend_key != entry->in_blend_key || gxm.depth_cmp != entry->depth_cmp ||
        gxm.depth_func != entry->depth_func || gxm.depth_upd != entry->depth_upd ||
        entry->render_policy != zgx_current_render_policy()) {
        gxm_fail("threaded native packet generation or raster state", -1);
        return;
    }
    GxDrawConsts *dc = &rt_render.constants.draw;
    float saved_mv[16], saved_nrm[16];
    memcpy(saved_mv, dc->mv, sizeof saved_mv);
    memcpy(saved_nrm, dc->nrm, sizeof saved_nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);
    const int ambient_changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
    const float *specular = command->specular ? command->texmtx + (command->custom ? 12 : 0) : NULL;
    zgx_submit_draws(entry->draws, entry->draw_count, dc, &rt_render.constants.tev, command->ambient,
                     ambient_changed, command->custom ? command->texmtx : NULL, 1, specular);
    memcpy(dc->mv, saved_mv, sizeof dc->mv);
    memcpy(dc->nrm, saved_nrm, sizeof dc->nrm);
}

enum { RT_MODEL_SHAPES = 128 };
typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned count, ordered, live_matrix;
    uint16_t indices[];
} RtZgxModel;

static int rt_zgx_entry_live(const ZeroGxEntry *entry) {
    return entry->ready && gxm.static_vbo_generation == entry->vbo_gen &&
        zgx.tex_gen == entry->tex_gen && gxm.blend_key == entry->in_blend_key &&
        gxm.depth_cmp == entry->depth_cmp && gxm.depth_func == entry->depth_func &&
        gxm.depth_upd == entry->depth_upd &&
        (entry->is_deform || entry->render_policy == zgx_current_render_policy());
}

static void rt_zgx_model_worker(const RtZgxModel *command) {
    const float *custom = command->live_matrix ?
        (const float *)(command->indices + ((command->count + 1u) & ~1u)) : NULL;
    const ZeroGxDraw *draws[RT_MODEL_SHAPES * ZGX_MAX_DRAWS];
    uint8_t draw_amb_changed[RT_MODEL_SHAPES * ZGX_MAX_DRAWS];
    unsigned count = 0;
    for (unsigned i = 0; i < command->count; ++i) {
        const ZeroGxEntry *entry = &zgx.entries[command->indices[i]];
        const int changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
        if (!rt_zgx_entry_live(entry) || (changed && !entry->amb_scalable)) {
            gxm_fail("threaded native model state", -1);
            return;
        }
        for (unsigned j = 0; j < entry->draw_count; ++j) {
            draw_amb_changed[count] = (uint8_t)changed;
            draws[count++] = &entry->draws[j];
        }
    }
    GxDrawConsts *dc = &rt_render.constants.draw;
    float mv[16], nrm[16];
    memcpy(mv, dc->mv, sizeof mv);
    memcpy(nrm, dc->nrm, sizeof nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);

    /* Merge only adjacent complete lists with identical native packets and
     * adjacent vertex ranges. Strips keep their original restart boundaries. */
    for (unsigned i = 0; i < count;) {
        const ZeroGxDraw *first = draws[i];
        unsigned end = i + 1;
        unsigned vertices = first->nverts;
        const unsigned width = first->prim == GXD_TRIANGLES ? 3u : first->prim == GXD_QUADS ? 4u : 0;
        if (!command->ordered && width && vertices >= width && vertices % width == 0) {
            for (; end < count; ++end) {
                const ZeroGxDraw *next = draws[end];
                if (draw_amb_changed[end] != draw_amb_changed[i] ||
                    next->nverts < width || next->nverts % width ||
                    next->nverts > GXM_INDEX_VERTICES - vertices ||
                    (const uint8_t *)first->vbo + (size_t)vertices * 64u != next->vbo ||
                    !zgx_draws_mergeable(first, next)) break;
                vertices += next->nverts;
            }
        }
        ZeroGxDraw merged;
        if (end > i + 1) {
            merged = *first;
            merged.nverts = vertices;
            first = &merged;
            zgx.draws_merged += end - i - 1u;
        }
        zgx_submit_draws(first, 1, dc, &rt_render.constants.tev, command->ambient,
                         draw_amb_changed[i], custom, command->ordered, NULL);
        i = end;
    }
    ++zgx.model_hits;
    memcpy(dc->mv, mv, sizeof dc->mv);
    memcpy(dc->nrm, nrm, sizeof dc->nrm);
}


typedef struct {
    float mv[16], nrm[16], ambient[3];
    unsigned index, draw, vertices;
    _Alignas(16) float data[];
} RtZgxDeform;

static void rt_zgx_deform_worker(const RtZgxDeform *command) {
    const ZeroGxEntry *entry = &zgx.entries[command->index];
    if (!rt_zgx_entry_live(entry) || !entry->is_deform || command->draw >= entry->draw_count ||
        command->vertices != entry->draws[command->draw].nverts) {
        gxm_fail("threaded deformable draw state", -1);
        return;
    }
    ZeroGxDraw draw = entry->draws[command->draw];
    flush_batch();
    void *dest;
    const unsigned count = command->vertices;
    if (count > DYN_VERTS_PER_SLOT - gxm.dyn_vert_pos) {
        OverflowVertices *extra = calloc(1, sizeof *extra);
        if (!extra || !gpu_alloc(&extra->memory, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                (size_t)count * 64u, 0)) {
            free(extra);
            gxm_fail("deformable vertex overflow allocation", -1);
            return;
        }
        extra->next = gxm.overflow[gxm.ring_slot];
        gxm.overflow[gxm.ring_slot] = extra;
        dest = extra->memory.ptr;
    } else {
        const size_t vertex = (size_t)gxm.ring_slot * DYN_VERTS_PER_SLOT + gxm.dyn_vert_pos;
        dest = (uint8_t *)gxm.dyn_vbo.ptr + vertex * 64u;
        gxm.dyn_vert_pos += count;
    }
    copy_dynamic_vertices(dest, command->data, count, draw.ve->vertex_copy_bytes);
    draw.vbo = dest;

    GxDrawConsts *dc = &rt_render.constants.draw;
    float mv[16], nrm[16];
    memcpy(mv, dc->mv, sizeof mv);
    memcpy(nrm, dc->nrm, sizeof nrm);
    memcpy(dc->mv, command->mv, sizeof dc->mv);
    memcpy(dc->nrm, command->nrm, sizeof dc->nrm);
    const int changed = memcmp(entry->ambient, command->ambient, sizeof entry->ambient) != 0;
    if (zgx_submit_draws(&draw, 1, dc, &rt_render.constants.tev, command->ambient, changed, NULL, 2, NULL))
        ++rt_deform_replays;
    memcpy(dc->mv, mv, sizeof dc->mv);
    memcpy(dc->nrm, nrm, sizeof dc->nrm);
}

