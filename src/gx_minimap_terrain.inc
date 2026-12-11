/* Collision surfaces give the map one untextured mesh per moving group.
 * The caller owns the original viewport, circular mask, goals and markers. */
#include <stdlib.h>
#include <string.h>
#include "gx_scene_quality.h"

extern unsigned smbita_terrain_minimap_stage __attribute__((weak));
extern unsigned smbita_gxm_static_vbo_generation(void) __attribute__((weak));
extern void *smbita_gxm_alloc_static_vbo(size_t) __attribute__((weak));
extern unsigned smbita_gxm_minimap_terrain_limit(void) __attribute__((weak));
extern void smbita_gx_draw_minimap_terrain(Mtx, const float *, unsigned) __attribute__((weak));

enum { MAP_GROUPS = 256, MAP_TRIANGLES = 16384, MAP_CELL_LIMIT = 16384 };
static struct {
    unsigned count;
    unsigned first;
} terrain_group[MAP_GROUPS];
static float *terrain_cpu;
static const float *terrain_gpu;
static unsigned terrain_count, terrain_generation, terrain_stage, terrain_groups;

void smbita_minimap_terrain_reset(void) {
    free(terrain_cpu);
    terrain_cpu = NULL;
    terrain_gpu = NULL;
    terrain_stage = terrain_count = terrain_groups = 0;
}

static void terrain_vertex(float *output, const Vec *point, float light,
                           const float rgb[3]) {
    const float rgba[4] = {rgb[0] * light, rgb[1] * light, rgb[2] * light, 1.0f};
    memset(output, 0, 16 * sizeof(float));
    output[0] = point->x;
    output[1] = point->y;
    output[2] = point->z;
    output[5] = 1.0f;
    memcpy(output + 6, rgba, sizeof rgba);
    output[10] = output[11] = -1.0f;
}

void smbita_minimap_terrain_prepare(unsigned stage) {
    smbita_minimap_terrain_reset();
    int lightweight = !!(smbita_scene_quality_for_stage(stage) & SMBITA_LIGHT_MINIMAP);
    if ((!lightweight && (!&smbita_terrain_minimap_stage || smbita_terrain_minimap_stage != stage)) ||
        !stagedef ||
        stagedef->itemGroupCount <= 0 || stagedef->itemGroupCount > MAP_GROUPS) return;

    float *vertices = malloc(MAP_TRIANGLES * 3u * 16u * sizeof(float));
    if (!vertices) return;
    unsigned triangles = 0;
    unsigned work = 0;
    unsigned limit = smbita_gxm_minimap_terrain_limit ? smbita_gxm_minimap_terrain_limit() / 3u : 0;
    mtxa_push();
    for (unsigned g = 0; g < (unsigned)stagedef->itemGroupCount; ++g) {
        static const float palette[][3] = {
            {0.28f, 0.66f, 0.80f}, {0.39f, 0.76f, 0.49f}, {0.86f, 0.70f, 0.36f},
            {0.56f, 0.57f, 0.82f}, {0.37f, 0.74f, 0.69f}
        };
        const float *color = palette[lightweight && g ? 1 + (g - 1) % 4 : 0];
        const struct StageCollHeader *coll = stagedef->collHeaders + g;
        unsigned first = triangles;
        terrain_group[g].first = first * 3u;
        terrain_group[g].count = 0;
        if (!coll->gridCellTris || !coll->triangles) continue;
        if (coll->gridCellCountX <= 0 || coll->gridCellCountZ <= 0 ||
            (unsigned)coll->gridCellCountX > MAP_CELL_LIMIT / (unsigned)coll->gridCellCountZ) goto finish;
        unsigned cells = (unsigned)coll->gridCellCountX * (unsigned)coll->gridCellCountZ;
        unsigned char seen[4096] = {0}; /* one bit for each non-negative s16 triangle index */
        for (unsigned c = 0; c < cells; ++c) {
            const s16 *index = coll->gridCellTris[c];
            for (; index && *index >= 0; ++index) {
                if (++work > 1024u * 1024u) goto finish;
                unsigned n = (unsigned)*index;
                unsigned bit = 1u << (n & 7);
                if (seen[n / 8] & bit) continue;
                seen[n / 8] |= bit;
                if (triangles == MAP_TRIANGLES || triangles - first == limit) goto finish;
                const struct StageColiTri *tri = coll->triangles + n;
                Vec a = tri->pos;
                Vec b = {tri->vert2.x, tri->vert2.y, 0.0f};
                Vec third = {tri->vert3.x, tri->vert3.y, 0.0f};
                mtxa_from_translate(&a);
                mtxa_rotate_y(tri->rot.y);
                mtxa_rotate_x(tri->rot.x);
                mtxa_rotate_z(tri->rot.z);
                mtxa_tf_point(&b, &b);
                mtxa_tf_point(&third, &third);
                float light = 0.68f + 0.32f * __builtin_fabsf(tri->normal.y);
                float *v = vertices + triangles++ * 48u;
                terrain_vertex(v, &tri->pos, light, color);
                terrain_vertex(v + 16, &b, light, color);
                terrain_vertex(v + 32, &third, light, color);
            }
        }
        terrain_group[g].count = (triangles - first) * 3u;
    }
    if (!triangles) goto finish;
    float *packed = realloc(vertices, triangles * 48u * sizeof(float));
    terrain_cpu = packed ? packed : vertices;
    terrain_count = triangles * 3u;
    terrain_stage = stage;
    terrain_groups = stagedef->itemGroupCount;
    vertices = NULL;
finish:
    mtxa_pop();
    free(vertices);
}

static int smbita_minimap_draw_terrain(void) {
    if (!(g_some_render_flag & 0x400) || terrain_stage != (unsigned)current_stage_id ||
        !terrain_count || !stagedef || terrain_groups != (unsigned)stagedef->itemGroupCount ||
        !smbita_gxm_alloc_static_vbo || !smbita_gxm_static_vbo_generation ||
        !smbita_gx_draw_minimap_terrain) return 0;
    unsigned generation = smbita_gxm_static_vbo_generation();
    if (!terrain_gpu || generation != terrain_generation) {
        size_t bytes = (size_t)terrain_count * 16u * sizeof(float);
        float *gpu = smbita_gxm_alloc_static_vbo(bytes);
        if (!gpu) return 0;
        memcpy(gpu, terrain_cpu, bytes);
        terrain_gpu = gpu;
        terrain_generation = generation;
    }
    for (unsigned i = 0; i < terrain_groups; ++i) {
        if (!terrain_group[i].count) continue;
        Mtx matrix;
        mtxa_from_mtxb();
        if (i) mtxa_mult_right(itemgroups[i].transform);
        mtxa_to_mtx(matrix);
        smbita_gx_draw_minimap_terrain(matrix, terrain_gpu + terrain_group[i].first * 16u,
                                     terrain_group[i].count);
    }
    return 1;
}
