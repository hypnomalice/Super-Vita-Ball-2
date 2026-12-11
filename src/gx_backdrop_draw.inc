#include "gx_backdrop_visibility.h"
unsigned smbita_backdrop_detail_tier;
unsigned smbita_distant_liquid;
unsigned smbita_backdrop_stats[4];
static float backdrop_modelview[12];
static int backdrop_static_blocker;
static SmbitaBackdropBlocker backdrop_blocks[8];
static unsigned backdrop_block_count;

void smbita_backdrop_begin_view(void) {
    backdrop_block_count = 0;
    backdrop_pack_poll();
}

void smbita_backdrop_view_model(const float *matrix, unsigned tier, int static_blocker) {
    smbita_backdrop_detail_tier = tier;
    backdrop_static_blocker = static_blocker;
    if (matrix) memcpy(backdrop_modelview, matrix, sizeof backdrop_modelview);
}

int smbita_backdrop_hidden(const float *matrix, const float *center, float radius) {
    for (unsigned i = 0; i < backdrop_block_count; ++i)
        if (smbita_backdrop_occluded(backdrop_blocks+i, matrix, center, radius)) {
            ++smbita_backdrop_stats[3];
            return 1;
        }
    return 0;
}

static void backdrop_add_blocker(const float *vertices, unsigned count) {
    if (!backdrop_static_blocker || !(smbita_scene_quality_mask() & SMBITA_BACKDROP_OCCLUSION) ||
        backdrop_block_count == sizeof backdrop_blocks / sizeof *backdrop_blocks) return;
    SmbitaBackdropBlocker best = {0};
    float area = 0;
    for (unsigned i = 0; i + 2 < count && i < 48; i += 3) {
        SmbitaBackdropBlocker candidate;
        if (smbita_backdrop_triangle(&candidate, backdrop_modelview, vertices + i*16)) {
            float weight = __builtin_fabsf(candidate.area);
            if (weight > area) { best = candidate; area = weight; }
        }
    }
    if (area > 0.02f) backdrop_blocks[backdrop_block_count++] = best;
}

typedef struct {
    const struct GMAModel *model;
    const WorldModel *row;
    unsigned revision;
    unsigned char valid[256];
} BackdropModelCache;
static BackdropModelCache backdrop_checks[128];

static BackdropModelCache *backdrop_model(const struct GMAModel *model) {
    if (!model || !backdrop_mesh.models || !model->opaqueShapeCount || model->opaqueShapeCount > 256 ||
        (model->flags & (GCMF_STITCHING | GCMF_SKIN | GCMF_EFFECTIVE))) return NULL;
    unsigned bin = ((uintptr_t)model >> 5) % 128;
    BackdropModelCache *cache = backdrop_checks + bin;
    if (cache->model == model && cache->revision == backdrop_mesh.generation)
        return cache->row ? cache : NULL;
    *cache = (BackdropModelCache){.model = model, .revision = backdrop_mesh.generation};
    for (unsigned i = 0; i < backdrop_mesh.count; ++i) {
        if (backdrop_mesh.archive->modelEntries[i].model != model) continue;
        const WorldModel *entry = backdrop_mesh.models + i;
        if (entry->count != model->opaqueShapeCount) break;
        cache->row = entry;
        struct GMAShape *shape = (void *)((u8 *)model + model->headerSize);
        for (unsigned j = 0; j < entry->count; ++j) {
            const BackdropSpan *span = backdrop_mesh.spans + entry->first + j;
            struct GMAShape *next = next_shape(shape);
            if (span->count && span->layout == (shape->vtxAttrs | ((unsigned)shape->dispListFlags << 24)) &&
                !((span->flags ^ shape->flags) & ~SHAPE_FLAG_VERT_COLORS) &&
                span->source_bytes == (size_t)((u8 *)next - ((u8 *)shape + 96)) &&
                world_crc32((const u8 *)shape+96, span->source_bytes) == span->fingerprint)
                cache->valid[j] = 1;
            shape = next;
        }
        return cache;
    }
    return NULL;
}

static int backdrop_model_state(void) {
    if (!smbita_gx_draw_stage_atlas || s_scene_minimap || s_custom_material_cb ||
        s_avdisp_flag_320 || s_custom_tex_mtx_on || g_mtx_trace || s_materialAlpha != 1.0f ||
        smbita_scene_zero_gx_enabled()) return 0;
    for (unsigned i = 0; i < 4; ++i)
        if (s_postMult[i] != 1.0f || s_postAdd[i] != 0.0f) return 0;
    return 1;
}

static WorldModel backdrop_range(const BackdropSpan *span, unsigned tier) {
    if (tier && backdrop_mesh.far_spans)
        return backdrop_mesh.far_spans[span - backdrop_mesh.spans];
    return (WorldModel){span->first, span->count};
}

/* Draw consecutive eligible pieces only. Authored translucent and special
 * submissions retain their positions in the original draw loop. */
static unsigned backdrop_draw_run(struct GMAModel *model, SmbitaShapePacket *part,
                                  unsigned first, unsigned remaining) {
    if (!smbita_backdrop_detail_tier || !backdrop_model_state()) return 0;
    BackdropModelCache *cache = backdrop_model(model);
    if (!cache || !cache->valid[first]) return 0;
    const BackdropSpan *span = backdrop_mesh.spans + cache->row->first + first;
    unsigned tier = smbita_backdrop_detail_tier == 2;
    const WorldModel range = backdrop_range(span, tier);
    unsigned n = 1, vertices = range.count;
    while (n < remaining && cache->valid[first + n] && span[n].raster == span->raster) {
        const WorldModel next = backdrop_range(span + n, tier);
        if (next.first != range.first + vertices || next.count > 65535 - vertices) break;
        vertices += next.count;
        ++n;
    }
    if (!backdrop_pack_upload(tier, 1)) return 0;
    int cull = span->raster & 1 ? CULL_NONE : static_cull(0);
    int fog_off = !!(span->raster & 2);
    const float *gpu = backdrop_mesh.gpu[tier] + range.first * 16u;
    if (!smbita_gx_draw_stage_atlas(gpu, vertices, backdrop_mesh.texture, cull, fog_off, 1)) return 0;
    if (!tier && (span->raster & 1))
        backdrop_add_blocker(backdrop_mesh.cpu[0] + span->first * 16u, vertices);
    struct GMAShape *last = (struct GMAShape *)part[n-1].shape;
    struct DrawColor color;
    bind_shape_material(model, last, &color);
    GXSetCullMode_cached(cull == CULL_NONE ? CULL_NONE : static_cull(!!(last->dispListFlags & 2)));
    smbita_backdrop_stats[tier]++;
    smbita_backdrop_stats[2] += n - 1;
    return n;
}

static const BackdropSpan *backdrop_complete_model(const struct GMAModel *model,
                                                   unsigned tier, WorldModel *range) {
    if (model->translucentShapeCount) return NULL;
    BackdropModelCache *data = backdrop_model(model);
    if (!data) return NULL;
    const BackdropSpan *spans = backdrop_mesh.spans + data->row->first;
    const unsigned first = backdrop_range(spans, tier).first;
    unsigned count = 0;
    for (unsigned i = 0; i < data->row->count; ++i) {
        const WorldModel next = backdrop_range(spans + i, tier);
        if (!data->valid[i] || spans[i].raster != spans[0].raster || next.first != first + count) return NULL;
        count += next.count;
    }
    *range = (WorldModel){first, count};
    return spans;
}

typedef struct {
    const struct GMAModel *model[8];
    float transform[8][12];
    const float *vertices;
    unsigned pack_generation, gpu_generation, tier, count;
} BackdropChunk;
static BackdropChunk backdrop_chunks[192];
static unsigned backdrop_chunk_generation, backdrop_chunk_bytes;

unsigned smbita_backdrop_draw_chunk(unsigned slot, struct GMAModel *const models[],
                                    const float local[][12], unsigned offered, unsigned tier) {
    if (tier > 1 || !backdrop_model_state() || slot >= sizeof backdrop_chunks / sizeof *backdrop_chunks ||
        !(smbita_scene_quality_mask() & (SMBITA_BACKDROP_CHUNKS | SMBITA_BACKDROP_SECTORS))) return 0;
    WorldModel ranges[8];
    unsigned total = 0, count = 0, raster = 0;
    for (; count < offered && count < 8; ++count) {
        const BackdropSpan *span = backdrop_complete_model(models[count], tier, ranges + count);
        if (!span || (count && span->raster != raster) || ranges[count].count > 4096 - total) break;
        raster = span->raster;
        total += ranges[count].count;
    }
    if (count < 2 || !backdrop_pack_upload(tier, 0)) return 0;
    if (backdrop_chunk_generation != backdrop_gpu_generation) {
        backdrop_chunk_generation = backdrop_gpu_generation;
        backdrop_chunk_bytes = 0;
    }
    BackdropChunk *chunk = backdrop_chunks + slot;
    if (chunk->pack_generation != backdrop_mesh.generation ||
        chunk->gpu_generation != backdrop_gpu_generation || chunk->tier != tier ||
        chunk->count != count || memcmp(chunk->model, models, count * sizeof *models) ||
        memcmp(chunk->transform, local, count * sizeof *local)) {
        if (total * 64u > 1024u * 1024u - backdrop_chunk_bytes) return 0;
        float *cpu = malloc(total * 64u);
        if (!cpu) return 0;
        float *destination = cpu;
        for (unsigned i = 0; i < count; ++i) {
            const float *source = backdrop_mesh.cpu[tier] + ranges[i].first * 16u;
            for (unsigned v = 0; v < ranges[i].count; ++v, source += 16, destination += 16) {
                memcpy(destination, source, 64);
                for (unsigned axis = 0; axis < 3; ++axis) {
                    const float *row = local[i] + axis*4;
                    destination[axis] = row[0]*source[0] + row[1]*source[1] +
                                        row[2]*source[2] + row[3];
                }
            }
        }
        float *vertices = smbita_gxm_alloc_static_vbo(total * 64u);
        if (vertices) memcpy(vertices, cpu, total * 64u);
        free(cpu);
        if (!vertices) return 0;
        backdrop_chunk_bytes += total * 64u;
        *chunk = (BackdropChunk){.vertices = vertices, .count = count,
            .pack_generation = backdrop_mesh.generation, .gpu_generation = backdrop_gpu_generation,
            .tier = tier};
        memcpy(chunk->model, models, count * sizeof *models);
        memcpy(chunk->transform, local, count * sizeof *local);
    }
    if (!smbita_gx_draw_stage_atlas(chunk->vertices, total, backdrop_mesh.texture,
                                    raster & 1 ? CULL_NONE : static_cull(0), !!(raster & 2), 1)) return 0;
    struct GMAModel *model = models[count - 1];
    struct GMAShape *last = (void *)((u8 *)model + model->headerSize);
    for (unsigned i = 1; i < model->opaqueShapeCount; ++i) last = next_shape(last);
    struct DrawColor color;
    bind_shape_material(model, last, &color);
    GXSetCullMode_cached(raster & 1 ? CULL_NONE : static_cull(!!(last->dispListFlags & 2)));
    smbita_backdrop_stats[tier]++;
    for (unsigned i = 0; i < count; ++i) smbita_backdrop_stats[2] += models[i]->opaqueShapeCount;
    --smbita_backdrop_stats[2];
    return count;
}
