/* Included in the GMA owner. Only a registered, byte-matched display list can
 * acquire a world_row. The scene owner clears these rows on archive reload. */
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/dirent.h>
#include "gx_texture_mips.h"
typedef struct { unsigned first, count; } WorldModel;
typedef struct { unsigned attrs, bits, two_sided, a, b, raw, first, count; } WorldShape;
typedef struct {
    const float *colour_vbo;
    unsigned colour, generation;
} WorldColour;
typedef struct {
    WorldModel *models;
    WorldShape *shapes;
    WorldColour *colour;
    unsigned char *raw;
    float *cpu, *white;
    unsigned model_count, shape_count, vertex_count, generation, checksum;
} WorldGeometry;
static WorldGeometry stage_geometry, backdrop_geometry;
static unsigned world_geometry_revision;
static struct GMA *backdrop_owner;
static unsigned world_stage;
static unsigned world_requested_stage;
static int world_all_stages;
#define world_model stage_geometry.models
#define world_models stage_geometry.model_count
#define world_shape stage_geometry.shapes
#define world_shapes stage_geometry.shape_count
#define world_white stage_geometry.white
#define world_checksum stage_geometry.checksum
extern int smbita_fidelity_scene_enabled __attribute__((weak));
static int world_scene_enabled(void) {
    return &smbita_fidelity_scene_enabled && smbita_fidelity_scene_enabled;
}
unsigned smbita_world_stats[3]; /* ordinary submissions, receiver submissions, receiver shapes */
void smbita_world_resident_vertices(unsigned out[2]) {
    out[0]=stage_geometry.vertex_count;
    out[1]=backdrop_geometry.vertex_count;
}
extern s16 current_stage_id;
extern struct GMA *stage_gma;
extern unsigned smbita_world_atlas_stage __attribute__((weak));
extern int smbita_world_atlas_all __attribute__((weak));
extern void *smbita_gxm_stage_atlas_create(const void *, unsigned, unsigned, unsigned) __attribute__((weak));
extern void smbita_gxm_stage_atlas_destroy(void *) __attribute__((weak));

static unsigned world_crc32(const unsigned char *data, size_t bytes) {
    static const unsigned table[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    unsigned crc = ~0u;
    while (bytes--) {
        crc ^= *data++;
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    return ~crc;
}

typedef struct { unsigned first, count, double_sided; } WorldAtlasSpan;
static WorldAtlasSpan *world_atlas;
static float *atlas_vertices, *atlas_gpu;
static unsigned atlas_vertex_count, atlas_generation, atlas_width, atlas_height;
static int atlas_addressing;
static unsigned atlas_mip_levels;
static void *atlas_texture;

typedef struct {
    unsigned header[8];
    unsigned char *body;
} AtlasFile;
static AtlasFile atlas_pending;
static unsigned atlas_requested;
static int atlas_stop;
static void world_stream_stop(void);
static SceUID atlas_mutex = -1, atlas_wake = -1, atlas_thread = -1;

static void world_atlas_close(void) {
    if (atlas_texture && smbita_gxm_stage_atlas_destroy)
        smbita_gxm_stage_atlas_destroy(atlas_texture);
    free(world_atlas);
    world_atlas = NULL;
    atlas_vertices = atlas_gpu = NULL;
    atlas_texture = NULL;
}

static AtlasFile world_atlas_read(unsigned stage) {
    AtlasFile result = {0};
    char path[80];
    snprintf(path, sizeof path, "ux0:data/SMBITA/world-%03u.nwa", stage);
    FILE *file = fopen(path, "rb");
    if (!file) return result;
    unsigned *h = result.header;
    unsigned char *body = NULL;
    if (fread(h, 1, sizeof result.header, file) != sizeof result.header ||
        (memcmp(h, "NWA1", 4) && memcmp(h, "NWA2", 4) && memcmp(h, "NWA3", 4)) ||
        h[1] != stage || !h[2] || h[2] > 4096 || !h[3] || h[3] > 65536 ||
        !h[4] || !h[5] || h[4] > 2048 || h[5] > 2048 ||
        (h[4] & (h[4] - 1)) || (h[5] & (h[5] - 1)))
        goto done;
    size_t at = h[2] * sizeof(WorldAtlasSpan) + h[3] * 64u;
    size_t tex_bytes = !memcmp(h, "NWA3", 4) ? smbita_rgb565_mip_prefix_bytes(h[4], h[5], 4) :
                       h[4] * h[5] * sizeof(uint32_t);
    size_t bytes = at + tex_bytes;
    body = malloc(bytes);
    if (!body || fread(body, 1, bytes, file) != bytes || fgetc(file) != EOF ||
        world_crc32(body, bytes) != h[7]) goto done;
    WorldAtlasSpan *spans = (WorldAtlasSpan *)body;
    for (unsigned n = 0; n < h[2]; ++n) {
        const WorldAtlasSpan *s = spans + n;
        if (s->first > h[3] || s->count > h[3] - s->first || s->count % 3 ||
            s->double_sided > 1) goto done;
    }
    result.body = body;
    body = NULL;
done:
    free(body);
    fclose(file);
    return result;
}

static int world_atlas_worker(SceSize size, void *arg) {
    (void)size;
    (void)arg;
    while (sceKernelWaitSema(atlas_wake, 1, NULL) >= 0) {
        sceKernelLockMutex(atlas_mutex, 1, NULL);
        int stop = atlas_stop;
        unsigned stage = atlas_requested;
        sceKernelUnlockMutex(atlas_mutex, 1);
        if (stop) break;
        if (!stage) continue;
        AtlasFile loaded = world_atlas_read(stage);
        sceKernelLockMutex(atlas_mutex, 1, NULL);
        if (stage == atlas_requested && !atlas_stop) {
            free(atlas_pending.body);
            atlas_pending = loaded;
            loaded.body = NULL;
        }
        sceKernelUnlockMutex(atlas_mutex, 1);
        free(loaded.body);
    }
    return 0;
}

void smbita_world_atlas_prefetch(unsigned stage) {
    if (!stage || stage > 999 ||
        !((&smbita_world_atlas_all && smbita_world_atlas_all) ||
          (&smbita_world_atlas_stage && smbita_world_atlas_stage == stage))) return;
    if (atlas_thread < 0) {
        atlas_mutex = sceKernelCreateMutex("SMBITA atlas state", 0, 0, NULL);
        atlas_wake = sceKernelCreateSema("SMBITA atlas request", 0, 0, 1, NULL);
        if (atlas_mutex >= 0 && atlas_wake >= 0)
            atlas_thread = sceKernelCreateThread("SMBITA atlas read", world_atlas_worker,
                                                 0x81, 32768, 0, 0, NULL);
        if (atlas_thread < 0 || sceKernelStartThread(atlas_thread, 0, NULL) < 0) {
            if (atlas_thread >= 0) sceKernelDeleteThread(atlas_thread);
            if (atlas_mutex >= 0) sceKernelDeleteMutex(atlas_mutex);
            if (atlas_wake >= 0) sceKernelDeleteSema(atlas_wake);
            atlas_thread = atlas_mutex = atlas_wake = -1;
            return;
        }
    }
    sceKernelLockMutex(atlas_mutex, 1, NULL);
    int changed = stage != atlas_requested;
    if (changed) {
        atlas_requested = stage;
        free(atlas_pending.body);
        atlas_pending = (AtlasFile){0};
    }
    sceKernelUnlockMutex(atlas_mutex, 1);
    if (changed) sceKernelSignalSema(atlas_wake, 1);
}

void smbita_world_atlas_stop(void) {
    world_stream_stop();
    if (atlas_thread >= 0) {
        sceKernelLockMutex(atlas_mutex, 1, NULL);
        atlas_stop = 1;
        sceKernelUnlockMutex(atlas_mutex, 1);
        sceKernelSignalSema(atlas_wake, 1);
        sceKernelWaitThreadEnd(atlas_thread, NULL, NULL);
        sceKernelDeleteThread(atlas_thread);
        sceKernelDeleteMutex(atlas_mutex);
        sceKernelDeleteSema(atlas_wake);
        atlas_thread = atlas_mutex = atlas_wake = -1;
        free(atlas_pending.body);
        atlas_pending = (AtlasFile){0};
        atlas_requested = 0;
        atlas_stop = 0;
    }
    world_atlas_close();
}

static void world_atlas_open(void) {
    if (!world_model || world_atlas) return;
    smbita_world_atlas_prefetch(world_stage);
    if (atlas_thread < 0 || sceKernelTryLockMutex(atlas_mutex, 1) < 0) return;
    AtlasFile selected = {0};
    if (atlas_pending.body && atlas_pending.header[1] == world_stage) {
        selected = atlas_pending;
        atlas_pending = (AtlasFile){0};
        atlas_requested = 0;
    }
    sceKernelUnlockMutex(atlas_mutex, 1);
    if (!selected.body) return;
    unsigned *h = selected.header;
    if (h[2] != world_models || h[6] != world_checksum) {
        free(selected.body);
        return;
    }
    world_atlas = (WorldAtlasSpan *)selected.body;
    atlas_vertices = (float *)(world_atlas + world_models);
    atlas_vertex_count = h[3];
    atlas_width = h[4];
    atlas_height = h[5];
    atlas_addressing = memcmp(h, "NWA1", 4) != 0;
    atlas_mip_levels = !memcmp(h, "NWA3", 4) ? 4u : 0u;
}

typedef struct { char name[40]; unsigned offset, length; } SgpGeometryEntry;
static SgpGeometryEntry *sgp_entries;
static unsigned sgp_entry_count;
static long sgp_file_end;
static int sgp_index_state; /* 0 = unloaded, 1 = loaded, -1 = unavailable */
static int loose_nwp_scanned, loose_nwp_overflow;
static char loose_nwp_names[64][40];
static unsigned loose_nwp_count;

static void world_cache_reset(void) {
    free(sgp_entries);
    sgp_entries = NULL;
    sgp_entry_count = 0;
    sgp_file_end = 0;
    sgp_index_state = 0;
    loose_nwp_scanned = 0;
    loose_nwp_overflow = 0;
    loose_nwp_count = 0;
}

static int world_has_loose_nwp(const char *filename) {
    if (!loose_nwp_scanned) {
        loose_nwp_count = 0;
        loose_nwp_overflow = 0;
        SceUID dfd = sceIoDopen("ux0:data/SMBITA");
        if (dfd >= 0) {
            SceIoDirent ent;
            memset(&ent, 0, sizeof ent);
            while (sceIoDread(dfd, &ent) > 0) {
                size_t len = strlen(ent.d_name);
                if (len > 4 && len < sizeof loose_nwp_names[0] &&
                    !strcmp(ent.d_name + len - 4, ".nwp")) {
                    if (loose_nwp_count < 64u) {
                        memcpy(loose_nwp_names[loose_nwp_count++], ent.d_name, len + 1);
                    } else {
                        loose_nwp_overflow = 1;
                    }
                }
                memset(&ent, 0, sizeof ent);
            }
            sceIoDclose(dfd);
        }
        loose_nwp_scanned = 1;
    }
    if (loose_nwp_overflow) return 1;
    for (unsigned i = 0; i < loose_nwp_count; ++i)
        if (!strcmp(loose_nwp_names[i], filename)) return 1;
    return 0;
}

static const SgpGeometryEntry *world_find_sgp_entry(const char *filename) {
    for (unsigned i = 0; i < sgp_entry_count; ++i)
        if (!strncmp(sgp_entries[i].name, filename, sizeof sgp_entries[i].name))
            return sgp_entries + i;
    return NULL;
}

static FILE *world_geometry_file(const char *path,unsigned *length) {
    const char *name=strrchr(path,'/');
    if (!name || world_has_loose_nwp(name+1)) {
        FILE *f=fopen(path,"rb");
        if (f) {
            if (!fseek(f,0,SEEK_END)) {
                long bytes=ftell(f);
                if (bytes>=0 && !fseek(f,0,SEEK_SET)) { *length=(unsigned)bytes; return f; }
            }
            fclose(f);
        }
    }
    if (!name || sgp_index_state<0) return NULL;
    const SgpGeometryEntry *hit=NULL;
    if (sgp_index_state==1) {
        hit=world_find_sgp_entry(name+1);
        if (!hit) return NULL;
    }
    FILE *f=fopen("ux0:data/SMBITA/native-geometry.sgp","rb");
    if (!f) { sgp_index_state=-1; return NULL; }
    if (sgp_index_state==0) {
        unsigned h[3];
        SgpGeometryEntry *entries=NULL;
        if (fread(h,1,sizeof h,f)!=sizeof h || memcmp(h,"SGP1",4) || !h[1] || h[1]>512) goto sgp_fail;
        unsigned bytes=h[1]*sizeof(SgpGeometryEntry);
        entries=malloc(bytes);
        if (!entries || fread(entries,1,bytes,f)!=bytes || world_crc32((unsigned char *)entries,bytes)!=h[2] ||
            fseek(f,0,SEEK_END)) goto sgp_fail;
        long end=ftell(f);
        if (end<=0) goto sgp_fail;
        sgp_entries=entries;
        sgp_entry_count=h[1];
        sgp_file_end=end;
        sgp_index_state=1;
        hit=world_find_sgp_entry(name+1);
        if (!hit) { fclose(f); return NULL; }
        goto sgp_seek;
    sgp_fail:
        free(entries);
        fclose(f);
        sgp_index_state=-1;
        return NULL;
    }
sgp_seek:;
    unsigned min_off=12u+sgp_entry_count*sizeof(SgpGeometryEntry);
    if (hit->offset<min_off || hit->offset>(unsigned long)sgp_file_end ||
        hit->length>(unsigned long)sgp_file_end-hit->offset || fseek(f,hit->offset,SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    *length=hit->length;
    return f;
}

static int world_read_body(FILE *file,unsigned char *body,size_t bytes,int slot,unsigned serial);
static void world_open(WorldGeometry *pack, const char *path, unsigned key,int slot,unsigned serial) {
    unsigned length=0;
    FILE *f = world_geometry_file(path,&length);
    if (!f) return;
    unsigned h[7];
    unsigned char *body = NULL;
    if (fread(h,1,sizeof h,f) != sizeof h || memcmp(h,"NWP1",4) || h[1] != key ||
        !h[2] || h[2] > 4096 || !h[3] || h[3] > 8192 || h[4] > 0x400000 || (h[4]&3) ||
        !h[5] || h[5] > 65536) goto done;
    size_t bytes = h[2]*sizeof(WorldModel) + h[3]*sizeof(WorldShape) + h[4] + h[5]*64u;
    body = malloc(bytes);
    if (!body || length!=sizeof h+bytes || !world_read_body(f,body,bytes,slot,serial) ||
        world_crc32(body,bytes) != h[6]) goto done;
    WorldModel *models = (WorldModel *)body;
    WorldShape *shapes = (WorldShape *)(models+h[2]);
    for (unsigned i=0;i<h[2];++i)
        if (models[i].first>h[3] || models[i].count>h[3]-models[i].first) goto done;
    for (unsigned i=0;i<h[3];++i) {
        const WorldShape *s = shapes+i;
        if (!s->count) continue;
        if ((s->attrs!=0x600 && s->attrs!=0x2600) || !s->bits || s->bits>3 || s->two_sided>1 ||
            s->first>h[5] || s->count>h[5]-s->first || s->count%3 || s->raw>h[4] ||
            s->a>h[4]-s->raw || s->b>h[4]-s->raw-s->a) goto done;
    }
    pack->colour = calloc(h[3], sizeof *pack->colour);
    if (!pack->colour) goto done;
    pack->model_count=h[2]; pack->shape_count=h[3]; pack->vertex_count=h[5];
    pack->models=models; pack->shapes=shapes;
    pack->checksum=h[6];
    pack->raw=(unsigned char *)(shapes+h[3]); pack->cpu=(float *)(pack->raw+h[4]);
    body=NULL;
done:
    free(body);
    fclose(f);
}

void smbita_world_select(unsigned stage, int all_stages) {
    world_requested_stage = stage;
    world_all_stages = all_stages;
}

static void world_geometry_release(WorldGeometry *pack) {
    free(pack->models);
    free(pack->colour);
    *pack=(WorldGeometry){0};
}

#include "gx_world_stream.inc"
#include "gx_backdrop_pack.inc"

void smbita_world_background(struct GMA *owner,const char *stem) {
    backdrop_pack_reset(owner,stem);
    if (backdrop_geometry.models || (owner && world_scene_enabled()))
        smbita_scene_cache_invalidate();
    world_geometry_release(&backdrop_geometry);
    backdrop_owner=NULL;
    if (!world_scene_enabled() || !owner || !stem) {
        world_cancel(1);
        return;
    }
    backdrop_owner=owner;
    backdrop_key=smbita_world_prefetch_background(stem);
    smbita_world_stream_poll();
}

void smbita_world_load_stage(unsigned stage) {
    if (!world_all_stages && stage != world_requested_stage) stage = 0;
    if (stage == world_stage) {
        world_atlas_open();
        return;
    }
    smbita_scene_cache_invalidate();
    world_atlas_close();

    /* GPU buffers are suballocations owned by the static arena. CPU storage
     * can be dropped here because queued draws only reference arena memory. */
    world_geometry_release(&stage_geometry);
    world_stage = stage;
    if (world_stage) {
        char path[80];
        snprintf(path,sizeof path,"ux0:data/SMBITA/world-%03u.nwp",world_stage);
        world_request(0,world_stage,path);
        world_atlas_open();
    } else {
        world_cancel(0);
    }
}

static void world_match_archive(SmbitaModelPacket *p, struct GMA *archive,WorldGeometry *pack,int backdrop) {
    if (!archive || !pack->models || archive->numModels!=pack->model_count) return;
    for (unsigned id=0;id<pack->model_count;++id) {
        if (archive->modelEntries[id].model != p->model) continue;
        const WorldModel *m=pack->models+id;
        if (m->count != p->opaque) return;
        unsigned matched = 0;
        for (unsigned j=0;j<m->count;++j) {
            SmbitaShapePacket *packet = s_scene_shapes+p->first+j;
            const struct GMAShape *s = packet->shape;
            const WorldShape *row=pack->shapes+m->first+j;
            if (row->count && s->vtxAttrs==row->attrs && s->dispListFlags==row->bits &&
                !!(s->flags&2u)==row->two_sided &&
                (!(row->bits&1u) || s->dispListSizes[0]==row->a) &&
                (!(row->bits&2u) || s->dispListSizes[1]==row->b) &&
                !memcmp((const u8 *)s+96,pack->raw+row->raw,row->a+row->b)) {
                packet->world_row=m->first+j+1;
                packet->backdrop_row=backdrop;
                ++matched;
            }
        }
        if (!backdrop && matched == m->count) p->world_model_row = id + 1;
        return;
    }
}
extern struct GMA *g_bg_gma;
static void world_match_model(SmbitaModelPacket *p) {
    p->world_revision=world_geometry_revision;
    p->world_model_row = 0;
    for (unsigned i = 0; i < p->opaque; ++i) {
        SmbitaShapePacket *shape = s_scene_shapes + p->first + i;
        shape->world_row = 0;
        shape->backdrop_row = 0;
    }
    if (world_stage && current_stage_id==(int)world_stage)
        world_match_archive(p,stage_gma,&stage_geometry,0);
    if (backdrop_owner && backdrop_owner==g_bg_gma)
        world_match_archive(p,backdrop_owner,&backdrop_geometry,1);
}
