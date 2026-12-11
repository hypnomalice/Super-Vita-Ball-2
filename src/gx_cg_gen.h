#ifndef SMBITA_GX_CG_GEN_H
#define SMBITA_GX_CG_GEN_H

#include "gx_gpu.h"
#include <psp2/gxm.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

typedef struct GxVertKey {
    uint8_t gx_mode;
    uint8_t chan_flags;   /* bit0: c0_en, bit1: c1_en, bit2: c0_matsrc, bit3: c1_matsrc, bit4: c0_ambsrc, bit5: c1_ambsrc */
    uint8_t light_mask0;
    uint8_t light_mask1;
    uint8_t chan0_fn;     /* diff | (attn << 2) */
    uint8_t chan1_fn;
    uint8_t tc_mask;      /* bitmask of texcoords 0..7 read by frag */
    uint8_t tg_posmask;
    uint8_t tg_nrmmask;
    uint8_t tg_normmask;
    uint8_t tg_postmask;
    uint8_t tg_q1mask;
    uint16_t tg_srcsel;
    uint8_t fog_on;
    uint8_t depth_clamp; /* bit0 requested clamp, bit1 corrected clip policy, bit2 shared frame block */
    uint8_t has_uvrect;
    uint8_t tc_proj_mask;
} GxVertKey;

typedef struct GxFragStageKey {
    int8_t ord_tc;
    int8_t ord_map;
    uint8_t ord_ras;
    uint8_t alpha_strategy; /* stage 0: alpha rule; stage 1: shared fog block */
    uint16_t ord_swap;
    uint8_t cin[4];
    uint8_t ain[4];
    uint8_t cop[4];
    uint8_t aop[4];
    uint8_t tind[4];
} GxFragStageKey;

typedef struct GxFragKey {
    uint8_t gx_mode;
    uint8_t ui_tev;
    uint8_t has_tex;
    uint8_t uvclamp;
    uint8_t fog_type;     /* 0=off, 1..7=GX fog type & 7 */
    uint8_t acmp0;
    uint8_t acmp1;
    uint8_t acmp_op;
    uint8_t tev_n;
    uint8_t ind_on;
    uint8_t ind_n;
    uint8_t tex_valid;
    uint8_t tc_proj_mask;
    uint8_t diagnostic_solid;
    uint8_t iord[4][4];
    GxFragStageKey st[8];
} GxFragKey;

enum { SMBITA_ALPHA_STANDARD=0, SMBITA_ALPHA_THRESHOLD=1, SMBITA_ALPHA_BLEND_ZERO=2,
       SMBITA_ALPHA_BLEND_WHITE=3 };
enum { SMBITA_VERTEX_CLIP_VERSION=2, SMBITA_VERTEX_SHARED=4, SMBITA_VERTEX_PARTICLE=8,
       SMBITA_VERTEX_ATLAS=16, SMBITA_VERTEX_MATERIAL=32, SMBITA_VERTEX_PLATFORM=64 };
enum { SMBITA_PLATFORM_PARTS = 4 };
enum { SMBITA_DRAW_ATLAS_ADDRESSING=2 };

uint64_t smbita_cg_hash_bytes(const void *data, size_t len);
void smbita_cg_make_vert_key(const GxDrawCall *d, uint8_t tc_mask, GxVertKey *out);
void smbita_cg_make_particle_vert_key(const GxVertKey *input,GxVertKey *out);
uint8_t smbita_cg_make_frag_key(const GxDrawCall *d, GxFragKey *out);
void smbita_cg_canonical_frag_key(GxFragKey *key);

/* Generate specialized Cg source into buf; returns length or 0 on overflow. */
size_t smbita_cg_gen_vert(const GxVertKey *k, char *buf, size_t cap);
size_t smbita_cg_gen_frag(const GxFragKey *k, char *buf, size_t cap);

/* Compile (or load from ux0:data/SMBITA/gxm_sc/) a SceGxmProgram.
 * Caller owns returned malloc'd SceGxmProgram buffer. */
SceGxmProgram *smbita_cg_compile_or_load(int is_frag, uint64_t hash, const char *cg_src, FILE *log);
SceGxmProgram *smbita_cg_compile_or_load_precise(int is_frag, uint64_t hash, const char *cg_src, FILE *log);

#endif
