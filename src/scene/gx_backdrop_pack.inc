#include "gx_scene_quality.h"
extern void *smbita_gxm_alloc_static_vbo(size_t) __attribute__((weak));
extern unsigned smbita_gxm_static_vbo_generation(void) __attribute__((weak));

typedef struct {
    unsigned first, count, fingerprint, source_bytes, layout, raster, flags;
} BackdropSpan;

static struct {
    char stem[24];
    const struct GMA *archive;
    WorldModel *models;
    const WorldModel *far_spans;
    BackdropSpan *spans;
    const float *cpu[2];
    float *gpu[2];
    const void *pixels;
    void *texture;
    unsigned vertices[2], count, generation, width, height;
    int tried, texture_failed;
} backdrop_mesh;

static struct {
    char stem[24];
    unsigned revision, models, h[10];
    unsigned char *body;
} backdrop_pack_job;
static atomic_int backdrop_read_done;
static SceUID backdrop_reader = -1;

static void backdrop_pack_reset(const struct GMA *archive, const char *stem) {
    if (backdrop_mesh.texture && smbita_gxm_stage_atlas_destroy)
        smbita_gxm_stage_atlas_destroy(backdrop_mesh.texture);
    free(backdrop_mesh.models);
    unsigned generation = backdrop_mesh.generation + 1;
    memset(&backdrop_mesh, 0, sizeof backdrop_mesh);
    backdrop_mesh.generation = generation;
    if (archive && stem && strlen(stem) < sizeof backdrop_mesh.stem &&
        strspn(stem, "abcdefghijklmnopqrstuvwxyz0123456789_") == strlen(stem)) {
        backdrop_mesh.archive = archive;
        strcpy(backdrop_mesh.stem, stem);
    }
}

static int backdrop_pack_read(SceSize size, void *unused) {
    (void)size;
    (void)unused;
    char path[80];
    snprintf(path, sizeof path, "ux0:data/SMBITA/%s.bda2", backdrop_pack_job.stem);
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(path, sizeof path, "ux0:data/SMBITA/%s.bda", backdrop_pack_job.stem);
        file = fopen(path, "rb");
    }
    unsigned *h = backdrop_pack_job.h;
    unsigned char *body = NULL;
    if (!file || fread(h, sizeof(unsigned), 9, file) != 9 ||
        (memcmp(h, "BDA1", 4) && memcmp(h, "BDA2", 4)) ||
        h[1] != world_crc32((const unsigned char *)backdrop_pack_job.stem, strlen(backdrop_pack_job.stem)) ||
        h[2] != backdrop_pack_job.models || !h[2] || h[2] > 4096 ||
        !h[3] || h[3] > 8192 || !h[4] || h[4] > 65535 ||
        h[5] < 8 || h[5] > 2048 || (h[5] & (h[5] - 1)) ||
        h[6] < 8 || h[6] > 2048 || (h[6] & (h[6] - 1)) || h[8] != 4)
        goto done;
    const int layered = !memcmp(h, "BDA2", 4);
    h[9] = h[4];
    if (layered && (fread(h + 9, sizeof(unsigned), 1, file) != 1 || !h[9] || h[9] > h[4])) goto done;
    size_t texture_bytes = smbita_rgb565_mip_prefix_bytes(h[5], h[6], 4);
    size_t bytes = h[2] * sizeof(WorldModel) + h[3] * sizeof(BackdropSpan) +
        (layered ? h[3] * sizeof(WorldModel) : 0) + ((size_t)h[4] + h[9]) * 64u + texture_bytes;
    body = malloc(bytes);
    if (!body) goto done;
    for (size_t at = 0; at < bytes;) {
        size_t block = bytes-at > 262144u ? 262144u : bytes-at;
        if (fread(body+at, 1, block, file) != block) goto done;
        at += block;
        sceKernelDelayThread(2000);
    }
    if (fgetc(file) != EOF || world_crc32(body, bytes) != h[7]) goto done;
    WorldModel *models = (void *)body;
    BackdropSpan *spans = (void *)(models + h[2]);
    const WorldModel *far = (const void *)(spans + h[3]);
    for (unsigned i = 0; i < h[2]; ++i)
        if (models[i].first > h[3] || models[i].count > h[3] - models[i].first) goto done;
    for (unsigned i = 0; i < h[3]; ++i) {
        if (spans[i].first > h[4] || spans[i].count > h[4] - spans[i].first ||
            spans[i].count % 3 || spans[i].raster > 3) goto done;
        if (layered && (far[i].first > h[9] || far[i].count > h[9] - far[i].first ||
                        far[i].count > spans[i].count || far[i].count % 3 ||
                        (!!far[i].count != !!spans[i].count))) goto done;
    }
    backdrop_pack_job.body = body;
    body = NULL;
done:
    free(body);
    if (file) fclose(file);
    atomic_store_explicit(&backdrop_read_done, 1, memory_order_release);
    return 0;
}

static void backdrop_pack_join(void) {
    if (backdrop_reader < 0) return;
    sceKernelWaitThreadEnd(backdrop_reader, NULL, NULL);
    sceKernelDeleteThread(backdrop_reader);
    backdrop_reader = -1;
}

static void backdrop_pack_poll(void) {
    if (backdrop_reader >= 0) {
        if (!atomic_load_explicit(&backdrop_read_done, memory_order_acquire)) return;
        backdrop_pack_join();
        if (backdrop_pack_job.revision == backdrop_mesh.generation && backdrop_pack_job.body) {
            unsigned *h = backdrop_pack_job.h;
            WorldModel *models = (void *)backdrop_pack_job.body;
            BackdropSpan *spans = (void *)(models + h[2]);
            backdrop_mesh.models = models;
            backdrop_mesh.spans = spans;
            backdrop_mesh.count = h[2];
            backdrop_mesh.vertices[0] = h[4];
            backdrop_mesh.vertices[1] = h[9];
            backdrop_mesh.cpu[0] = (const void *)(spans + h[3]);
            if (!memcmp(h, "BDA2", 4)) {
                backdrop_mesh.far_spans = (const void *)(spans + h[3]);
                backdrop_mesh.cpu[0] = (const void *)(backdrop_mesh.far_spans + h[3]);
            }
            backdrop_mesh.cpu[1] = backdrop_mesh.cpu[0] + 16u * h[4];
            backdrop_mesh.pixels = backdrop_mesh.cpu[1] + 16u * h[9];
            backdrop_mesh.width = h[5];
            backdrop_mesh.height = h[6];
            backdrop_pack_job.body = NULL;
        }
        free(backdrop_pack_job.body);
        backdrop_pack_job.body = NULL;
    }
    if (backdrop_mesh.tried || !backdrop_mesh.archive || !backdrop_mesh.stem[0] ||
        !(smbita_scene_quality_mask() & (SMBITA_BACKDROP_FLAGS | SMBITA_BACKDROP_SECTORS))) return;
    backdrop_mesh.tried = 1;
    strcpy(backdrop_pack_job.stem, backdrop_mesh.stem);
    backdrop_pack_job.models = backdrop_mesh.archive->numModels;
    backdrop_pack_job.revision = backdrop_mesh.generation;
    atomic_store_explicit(&backdrop_read_done, 0, memory_order_relaxed);
    backdrop_reader = sceKernelCreateThread("SMBITA backdrop read", backdrop_pack_read,
                                           0x94, 16384, 0, 0, NULL);
    if (backdrop_reader >= 0 && sceKernelStartThread(backdrop_reader, 0, NULL) < 0) {
        sceKernelDeleteThread(backdrop_reader);
        backdrop_reader = -1;
    }
}

void smbita_backdrop_shutdown(void) {
    backdrop_pack_join();
    free(backdrop_pack_job.body);
    backdrop_pack_job.body = NULL;
    backdrop_pack_reset(NULL, NULL);
}

static unsigned backdrop_gpu_generation;
static int backdrop_pack_upload(int tier, int need_vertices) {
    if (backdrop_mesh.texture_failed || !smbita_gxm_stage_atlas_create || !smbita_gxm_alloc_static_vbo ||
        !smbita_gxm_static_vbo_generation) return 0;
    if (!backdrop_mesh.texture) {
        backdrop_mesh.texture = smbita_gxm_stage_atlas_create(backdrop_mesh.pixels,
            backdrop_mesh.width, backdrop_mesh.height, 4);
        if (!backdrop_mesh.texture) {
            backdrop_mesh.texture_failed = 1;
            return 0;
        }
    }
    unsigned generation = smbita_gxm_static_vbo_generation();
    if (backdrop_gpu_generation != generation) {
        backdrop_mesh.gpu[0] = backdrop_mesh.gpu[1] = NULL;
        backdrop_gpu_generation = generation;
    }
    if (!need_vertices) return 1;
    if (!backdrop_mesh.gpu[tier]) {
        unsigned bytes = backdrop_mesh.vertices[tier] * 64u;
        backdrop_mesh.gpu[tier] = smbita_gxm_alloc_static_vbo(bytes);
        if (!backdrop_mesh.gpu[tier]) return 0;
        memcpy(backdrop_mesh.gpu[tier], backdrop_mesh.cpu[tier], bytes);
    }
    return 1;
}
