#ifndef SMBITA_GX_SCENE_PACKETS_H
#define SMBITA_GX_SCENE_PACKETS_H

/* Included by the adapted avdisp implementation, after its endian readers.
 * Cache geometry layout only: colours, lighting, skin results, UV animation,
 * matrices, materials and GPU handles are never retained here. */
#include <stdint.h>
#include "gx_bounds.h"
extern int smbita_gx_scene_visible(const SmbitaBounds *) __attribute__((weak));
extern int smbita_gx_scene_classify(const SmbitaBounds *) __attribute__((weak));
extern const int g_smbita_zero_gx_enabled __attribute__((weak));
extern int smbita_gxm_rt_shapes_enabled(void) __attribute__((weak));
extern int smbita_gxm_rt_models_enabled(void) __attribute__((weak));
extern int smbita_gxm_rt_deform(const void *, const unsigned *, unsigned, const float[3],
                                unsigned, int, unsigned, int) __attribute__((weak));
extern float *smbita_gxm_rt_deform_reserve(unsigned, unsigned) __attribute__((weak));
extern int smbita_gxm_rt_model(const void *const *, unsigned, const float[3], unsigned,
                               int, unsigned, int) __attribute__((weak));
extern int smbita_gxm_rt_ordered_model(const void *const *, unsigned, const float[3], unsigned,
                                       int, unsigned, int, float, const float *, const float *,
                                       unsigned, const float *, unsigned, const float *,
                                       void (*)(unsigned)) __attribute__((weak));
extern int smbita_gxm_rt_variants_enabled(void) __attribute__((weak));
extern int smbita_gxm_rt_shape(const void *, const float[3], unsigned, int, unsigned,
                               int, const float *, float, const float *, const float *, unsigned, const float *, void (*)(unsigned), unsigned) __attribute__((weak));
extern void smbita_gxm_zgx_invalidate(void) __attribute__((weak));
extern void smbita_gxm_zgx_capture_begin(const void *, const float[3], unsigned, int, unsigned, int, float) __attribute__((weak));
extern void smbita_gxm_zgx_deform_capture_begin(const void *, const float[3], unsigned, int, unsigned, int, float) __attribute__((weak));
extern int smbita_gxm_retained_shape(const void *, const void *, const float[3], unsigned, int,
                                   unsigned, int) __attribute__((weak));
extern void smbita_gxm_zgx_capture_end(void) __attribute__((weak));
extern int smbita_gxm_zgx_replay(const void *, const float[3], unsigned, int, unsigned, int, const float *, float) __attribute__((weak));
extern int smbita_gxm_zgx_minimap_replay(const void *, const float[4], int) __attribute__((weak));
extern void smbita_gxm_zgx_model_try_build(const void *, const void *const *, unsigned, const float[3], unsigned, int, unsigned, int) __attribute__((weak));
extern int smbita_gxm_zgx_model_replay(const void *, const float[3], unsigned, int, unsigned, int, const float *, float) __attribute__((weak));
extern int smbita_gxm_zgx_deform_has(const void *, unsigned, const float[3], unsigned, int, unsigned, int) __attribute__((weak));
extern int smbita_gxm_zgx_deform_submit(const void *, unsigned, const float *, unsigned, const float[3], unsigned, int, unsigned, int, float) __attribute__((weak));
void smbita_scene_cache_invalidate(void);
static int smbita_scene_zero_gx_enabled(void) {
    return &g_smbita_zero_gx_enabled && g_smbita_zero_gx_enabled;
}

enum { SCENE_TOPO_HIT, SCENE_TOPO_MISS, SCENE_TOPO_EMIT, SCENE_PACKET_HIT,
       SCENE_PACKET_MISS, SCENE_MODEL_CULL, SCENE_SHAPE_CULL,
       SCENE_MAP_MODEL_CULL, SCENE_MAP_SHAPE_CULL, SCENE_FALLBACK,
       SCENE_STAT_COUNT };
unsigned g_smbita_scene_stats[SCENE_STAT_COUNT];
static int s_scene_minimap;
void smbita_scene_minimap_scope(int on) { s_scene_minimap=!!on; }
int g_smbita_actor_reference;
int smbita_scene_actor_scope(int enabled) {
    int previous=g_smbita_actor_reference;
    g_smbita_actor_reference=enabled;
    return previous;
}

enum { SCENE_MODELS=1024, SCENE_SHAPES=8192, SCENE_TOPOLOGIES=256,
       SCENE_OFFSETS=65536, SCENE_MAX_VERTICES=16384 };
typedef struct {
    const struct GMAModel *model;
    const struct GMAShape *shape;
    struct GMAShape *next;
    SmbitaBounds bounds;
    unsigned join_offset, join_size, join_shapes, join_attrs, join_checked;
    unsigned world_row, backdrop_row;
#ifdef __vita__
    const float *material_vertices;
    unsigned material_generation, material_revision, material_shapes;
#endif
} SmbitaShapePacket;
typedef struct {
    const struct GMAModel *model;
    unsigned flags,header,opaque,translucent,first,count;
    unsigned world_model_row, world_revision;
    SmbitaBounds bounds;
} SmbitaModelPacket;
typedef struct {
    const void *stream;
    unsigned entries,compressed,first,count;
} SmbitaTopology;
static SmbitaShapePacket s_scene_shapes[SCENE_SHAPES];
static SmbitaModelPacket s_scene_models[SCENE_MODELS];
static SmbitaTopology s_scene_topologies[SCENE_TOPOLOGIES];
static uint32_t s_scene_offsets[SCENE_OFFSETS];
/* Synthetic GX lists are CPU inputs to the normal static VBO decoder. */
static unsigned char s_join_lists[512u * 1024u];
static unsigned s_join_used, s_join_generation;
unsigned g_smbita_join_saved;
unsigned g_smbita_face_pairs;
typedef struct {
    const struct GMAShape *shape;
    unsigned attrs, sizes[2], reverse, offset, bytes;
} SmbitaFacePair;
static SmbitaFacePair s_face_pairs[1024];
static unsigned s_scene_shape_used,s_scene_offset_used;
static const struct GMAModel *s_scene_deform_owner;
static const struct GMAModel *s_scene_loaded[1024];
static unsigned char s_scene_legacy_background[1024];
static unsigned s_scene_model_serials[1024], s_scene_serial;
#ifdef __vita__
#include "gx_world_pack.inc"
static void smbita_town_reset(void);
#endif
static int smbita_scene_model_owned(const struct GMAModel *model) {
    unsigned bucket=((uintptr_t)model>>5)&1020u;
    for(unsigned i=0;i<4;++i)
        if(s_scene_loaded[bucket+i]==model)return !s_scene_legacy_background[bucket+i];
    return 0;
}
static unsigned smbita_scene_model_serial(const struct GMAModel *model) {
    unsigned bucket = ((uintptr_t)model >> 5) & 1020u;
    for (unsigned i = bucket; i < bucket + 4; ++i)
        if (s_scene_loaded[i] == model) return s_scene_model_serials[i];
    return 0;
}
static int smbita_scene_model_can_cache(const struct GMAModel *model) {
    return !g_smbita_actor_reference && smbita_scene_model_owned(model);
}
void smbita_scene_mark_background(const struct GMAModel *model) {
    if(!model)return;
    unsigned bucket=((uintptr_t)model>>5)&1020u;
    for(unsigned i=0;i<4;++i)if(s_scene_loaded[bucket+i]==model) {
        s_scene_legacy_background[bucket+i]=1;
        return;
    }
}
void smbita_scene_model_register(const struct GMAModel *model) {
    unsigned bucket=((uintptr_t)model>>5)&1020u;
    for (unsigned i = bucket; i < bucket + 4; ++i) {
        if (s_scene_loaded[i] != model) continue;
        if (++s_scene_serial == 0) ++s_scene_serial;
        s_scene_model_serials[i] = s_scene_serial;
        return;
    }
    for(unsigned i=0;i<4;++i) {
        if(s_scene_loaded[bucket+i])continue;
        s_scene_loaded[bucket+i]=model;
        if (++s_scene_serial == 0) ++s_scene_serial;
        s_scene_model_serials[bucket+i] = s_scene_serial;
        s_scene_legacy_background[bucket+i]=0;
        return;
    }
}
void smbita_scene_model_forget(const struct GMAModel *model) {
    unsigned bucket=((uintptr_t)model>>5)&1020u;
    for(unsigned i=0;i<4;++i)if(s_scene_loaded[bucket+i]==model) {
        s_scene_loaded[bucket+i]=NULL;
        s_scene_model_serials[bucket+i]=0;
        s_scene_legacy_background[bucket+i]=0;
    }
    smbita_scene_cache_invalidate();
}

void smbita_scene_cache_invalidate(void) {
#ifdef __vita__
    smbita_town_reset();
#endif
    /* Every model material initialization and avdisp reset is an ownership
     * boundary. No pointer survives archive reload/address reuse. */
    s_join_used = 0;
    ++s_join_generation;
    memset(s_face_pairs,0,sizeof s_face_pairs);
    memset(s_scene_models,0,sizeof s_scene_models);
    memset(s_scene_topologies,0,sizeof s_scene_topologies);
    s_scene_shape_used=s_scene_offset_used=0;s_scene_deform_owner=NULL;
    if (&smbita_gxm_zgx_invalidate) smbita_gxm_zgx_invalidate();
}

static int smbita_scene_finite(float x) {
    uint32_t bits;memcpy(&bits,&x,4);return (bits&0x7f800000u)!=0x7f800000u;
}
static void smbita_scene_add_point(SmbitaBounds *b,const float p[3]) {
    if(!b->valid) {memcpy(b->lo,p,12);memcpy(b->hi,p,12);b->valid=1;return;}
    for(unsigned j=0;j<3;++j) {if(p[j]<b->lo[j])b->lo[j]=p[j];if(p[j]>b->hi[j])b->hi[j]=p[j];}
}
static int smbita_scene_list_bounds(SmbitaBounds *b,const u8 *data,unsigned size,unsigned attrs) {
    /* PN/TEX matrix-index streams, non-position primitives and unknown
     * attribute layouts retain the original path, with no rejection. */
    if((attrs&511u) || !(attrs&(1u<<9)) || (attrs&~0x1fffffu) || size>1048576u) return 0;
    const u8 *p=data,*end=data+size;
    while(p<end) {
        unsigned op=*p++;if(!op)continue;
        unsigned prim=op&0xf8u,fmt=op&7u;
        if((prim!=0x80 && prim!=0x90 && prim!=0x98 && prim!=0xa0) || fmt>1 || end-p<2)return 0;
        unsigned count=rd_u16(p);p+=2;
        unsigned stride=fmt?6:12;
        if(attrs&(1u<<10))stride+=fmt?6:12;
        if(attrs&(1u<<11))stride+=4;
        if(attrs&(1u<<12))stride+=4;
        for(unsigned bit=13;bit<=20;++bit)if(attrs&(1u<<bit))stride+=(fmt && bit<=15)?4:8;
        if(count>(size_t)(end-p)/stride)return 0;
        for(unsigned i=0;i<count;++i,p+=stride) {
            float point[3];
            for(unsigned j=0;j<3;++j) {
                point[j]=fmt?rd_s16(p+j*2)*POS_S16_SCALE:rd_f32(p+j*4);
                if(!smbita_scene_finite(point[j]))return 0;
            }
            smbita_scene_add_point(b,point);
        }
    }
    return 1;
}
static void smbita_scene_shape_prepare(SmbitaShapePacket *out,const struct GMAModel *m,struct GMAShape *s) {
    memset(out,0,sizeof *out);out->model=m;out->shape=s;
    const u8 *p=(const u8 *)s+0x60;int valid=1;
    for(unsigned i=0;i<2;++i)if(s->dispListFlags&(1u<<i)) {
        if(!smbita_scene_list_bounds(&out->bounds,p,s->dispListSizes[i],s->vtxAttrs))valid=0;
        p+=s->dispListSizes[i];
    }
    if(s->dispListFlags&12u) {
        const struct GMAExtraDispLists *extra=(const struct GMAExtraDispLists *)p;p+=0x20;
        for(unsigned i=0;i<2;++i) {
            if((s->dispListFlags&(4u<<i)) && !smbita_scene_list_bounds(&out->bounds,p,extra->dispListSizes[i],s->vtxAttrs))valid=0;
            p+=extra->dispListSizes[i];
        }
    }
    out->next=(struct GMAShape *)p;
    if(!valid)out->bounds.valid=0;
}
static SmbitaModelPacket *smbita_scene_model_packet(struct GMAModel *model) {
    /* Geometry is immutable in ordinary GMA models. Stitching and animated
     * vertex arrays have different position ownership and are never culled. */
    if(!smbita_scene_model_can_cache(model) || (model->flags&(GCMF_STITCHING|GCMF_SKIN|GCMF_EFFECTIVE)))return NULL;
    unsigned bucket=((uintptr_t)model>>5)&(SCENE_MODELS-4u);
    SmbitaModelPacket *empty=NULL;
    for(unsigned i=0;i<4;++i) {
        SmbitaModelPacket *entry=s_scene_models+bucket+i;
        if(entry->model==model) {
            if(entry->flags!=(model->flags&~0x60u) || entry->header!=model->headerSize ||
               entry->opaque!=model->opaqueShapeCount || entry->translucent!=model->translucentShapeCount) {
                ++g_smbita_scene_stats[SCENE_FALLBACK];return NULL;
            }
            #ifdef __vita__
            if (entry->world_revision!=world_geometry_revision) world_match_model(entry);
            #endif
            ++g_smbita_scene_stats[SCENE_PACKET_HIT];return entry;
        }
        if(!entry->model && !empty)empty=entry;
    }
    unsigned count=(unsigned)model->opaqueShapeCount+model->translucentShapeCount;
    if(!empty || !count || count>256 || count>SCENE_SHAPES-s_scene_shape_used) {
        ++g_smbita_scene_stats[SCENE_FALLBACK];return NULL;
    }
    ++g_smbita_scene_stats[SCENE_PACKET_MISS];
    memset(empty,0,sizeof *empty);empty->model=model;empty->flags=model->flags&~0x60u;
    empty->header=model->headerSize;empty->opaque=model->opaqueShapeCount;empty->translucent=model->translucentShapeCount;
    empty->first=s_scene_shape_used;empty->count=count;
    struct GMAShape *shape=(struct GMAShape *)((u8 *)model+model->headerSize);int valid=1;
    for(unsigned i=0;i<count;++i) {
        SmbitaShapePacket *packet=s_scene_shapes+s_scene_shape_used++;
        smbita_scene_shape_prepare(packet,model,shape);shape=packet->next;
        if(packet->bounds.valid) {
            smbita_scene_add_point(&empty->bounds,packet->bounds.lo);
            smbita_scene_add_point(&empty->bounds,packet->bounds.hi);
        } else valid=0;
    }
    if(!valid)empty->bounds.valid=0;
#ifdef __vita__
    world_match_model(empty);
#endif
    return empty;
}

static unsigned smbita_scene_index(const void *data,unsigned at,int compressed) {
    return compressed?rd_u16((const u8 *)data+at*2):((const u32 *)data)[at];
}
static const SmbitaTopology *smbita_scene_topology(const void *stream,unsigned entries,int compressed) {
    if(!s_scene_deform_owner || !entries || entries>65536u)return NULL;
    unsigned bucket=(((uintptr_t)stream>>3)^entries^(unsigned)compressed)&(SCENE_TOPOLOGIES-4u);
    SmbitaTopology *empty=NULL;
    for(unsigned i=0;i<4;++i) {
        SmbitaTopology *t=s_scene_topologies+bucket+i;
        if(t->stream==stream && t->entries==entries && t->compressed==(unsigned)compressed) {
            ++g_smbita_scene_stats[SCENE_TOPO_HIT];return t;
        }
        if(!t->stream && !empty)empty=t;
    }
    if(!empty)return NULL;
    ++g_smbita_scene_stats[SCENE_TOPO_MISS];
    unsigned at=0,total=0;
    while(at<entries) {
        unsigned count=smbita_scene_index(stream,at++,compressed);
        if(!count || count>entries-at || count>65535u)return NULL;
        unsigned extra=total?((total&1u)?3u:2u):0;
        if(count>SCENE_MAX_VERTICES-total || extra>SCENE_MAX_VERTICES-total-count)return NULL;
        total+=count+extra;at+=count;
    }
    if(total>SCENE_OFFSETS-s_scene_offset_used)return NULL;
    unsigned first=s_scene_offset_used,out=0;uint32_t *offsets=s_scene_offsets+first;at=0;
    while(at<entries) {
        unsigned count=smbita_scene_index(stream,at++,compressed);
        if(out) {
            unsigned copies=(out&1u)?2u:1u;uint32_t last=offsets[out-1];
            while(copies--)offsets[out++]=last;
            offsets[out++]=smbita_scene_index(stream,at,compressed);
        }
        for(unsigned i=0;i<count;++i)offsets[out++]=smbita_scene_index(stream,at++,compressed);
    }
    s_scene_offset_used+=out;empty->stream=stream;empty->entries=entries;
    empty->compressed=compressed;empty->first=first;empty->count=out;
    return empty;
}
#endif
