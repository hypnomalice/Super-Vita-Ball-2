#!/usr/bin/env python3
"""Check real display-list decode, capture and replay at the GX batch boundary."""
import argparse
from pathlib import Path

from adapt_avdisp_shim import adapt as adapt_shim
from adapt_gx_core import adapt as adapt_core
from check_cached_draws import compile_run
from check_draw_reuse import function


def check(upstream, output):
    shim = (upstream / 'src/game/shim/avdisp_shim.c').read_text()
    edited = adapt_shim(shim)
    key = edited.index('#define SMBITA_DL_CACHE_SLOTS')
    start = edited.rindex('#include <stdlib.h>', 0, key)
    parser = function(edited, 'parse_disp_list')
    prefix = edited[start:edited.index(parser, start)]
    for include in ('vita_render_jobs.h', 'vita_load_prof.h'):
        prefix = prefix.replace(f'#include "{include}"\n', '')
    core = adapt_core((upstream / 'src/render/gx_core.c').read_text())
    fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int16_t s16;
typedef float Mtx[3][4];
#define MAX_BATCH_VERTS 65536
#define POS_S16_SCALE (1.0f/8192.0f)
#define NRM_S16_SCALE (1.0f/16384.0f)
#define TEX_S16_SCALE (1.0f/8192.0f)
struct GMAModel { unsigned serial; };
struct DrawColor { int useVtxColor; u8 r,g,b,a; };
static unsigned smbita_scene_model_serial(const struct GMAModel *model){ return model->serial; }
typedef struct { int vertex_count, current_prim_type, current_vtx_fmt, batch_has_texcoord; float *vertex_buffer; } GxCore;
static GxCore game, *g_core = &game;
static float live[MAX_BATCH_VERTS * 16], pool[120000 * 16], trace[120000 * 16];
static unsigned arena_used, generation = 1, fail_allocation, draws, vertices, resident;
static int prims[16], lengths[16];
static const float *s_dl_ext_verts;
static int s_dl_batch, s_dl_dup_first, s_dl_flushed;
static unsigned s_dl_probe_chunks, s_dl_probe_vertices;
static void (*s_dl_capture_chunk)(int,int,const float *,unsigned);
static void gx_flush_batch_impl(GxCore *gl) {
    assert(draws < 16 && vertices + gl->vertex_count <= 120000);
    prims[draws] = gl->current_prim_type & 0xf8;
    lengths[draws++] = gl->vertex_count;
    memcpy(trace + vertices * 16u, gl->vertex_buffer, (size_t)gl->vertex_count * 64u);
    resident += (uintptr_t)gl->vertex_buffer - (uintptr_t)pool < sizeof pool;
    vertices += gl->vertex_count;
    gl->vertex_count = gl->batch_has_texcoord = 0;
}
static void gx_flush_batch(GxCore *gl) {
    if (!gl->vertex_count) return;
    if (s_dl_capture_chunk) s_dl_capture_chunk(gl->current_prim_type, gl->batch_has_texcoord,
        gl->vertex_buffer, gl->vertex_count);
    gx_flush_batch_impl(gl);
}
static void shim_trace(const char *msg,...){ (void)msg; }
static unsigned char s_join_lists[64];
static unsigned s_join_generation;
static float s_postMult[4] = {1,1,1,1}, s_postAdd[4], s_gx_slot_mtx[10][12];
static int s_post_in_tev, s_multi_tc;
static void GXLoadPosMtxImm(void *m,int i){ (void)m;(void)i; }
static void GXLoadNrmMtxImm(void *m,int i){ (void)m;(void)i; }
static void GXSetCurrentMtx(int i){ (void)i; }
static void gx_texcoord_n2f32(int i,float s,float t){ (void)i;(void)s;(void)t; }
'''
    gx_functions = ('smbita_gx_dl_probe', 'smbita_gx_dl_begin', 'smbita_gx_dl_watch',
                    'smbita_gx_dl_capture', 'smbita_gx_dl_end', 'smbita_gx_dl_replay',
                    'smbita_gx_dl_alloc', 'core_begin', 'core_end', 'core_position3f32',
                    'core_normal3f32', 'core_color4u8', 'core_texcoord2f32')
    gx_code = '\n'.join(function(core, name) for name in gx_functions)
    gx_code = gx_code.replace('        s_dl_flushed = 1;\n#ifdef __vita__',
                              '        s_dl_flushed = 1;\n#if 1')
    wrappers = r'''
static void GXBegin(int p,int f,u16 n){core_begin(g_core,p,f,n);}
static void GXEnd(void){core_end(g_core);}
static void GXPosition3f32(float a,float b,float c){core_position3f32(g_core,a,b,c);}
static void GXNormal3f32(float a,float b,float c){core_normal3f32(g_core,a,b,c);}
static void GXTexCoord2f32(float s,float t){core_texcoord2f32(g_core,s,t);}
static void GXColor4u8(u8 r,u8 g,u8 b,u8 a){core_color4u8(g_core,r,g,b,a);}
'''
    readers = '\n'.join(function(shim, name) for name in
                        ('rd_u16', 'rd_s16', 'rd_f32', 'post_color_u8', 'emit_color'))
    test = r'''
void *smbita_gxm_alloc_static_vbo(size_t bytes) {
    assert(bytes % 64u == 0);
    size_t n = bytes / 64u;
    if (fail_allocation || n > 120000u - arena_used) return NULL;
    void *ptr = pool + arena_used * 16u;
    arena_used += n;
    return ptr;
}
unsigned smbita_gxm_static_vbo_generation(void) { return generation; }
static void be16(u8 *p,unsigned n){p[0]=n>>8;p[1]=n;}
static void be32(u8 *p,float f){ u32 n;memcpy(&n,&f,4);p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n; }
static u8 *emit(u8 *p,unsigned prim,unsigned n,int compressed,int color){
    *p++=prim|(unsigned)compressed; be16(p,n); p+=2;
    for (unsigned i=0;i<n;++i){
        for (unsigned j=0;j<3;++j){
            if (compressed){ be16(p,i+j);p+=2; }
            else {be32(p,(float)(i+j));p+=4;}
        }
        if(color){*p++=37;*p++=55;*p++=79;*p++=255;}
    }
    return p;
}
static void render(struct GMAModel *model,u8 *p,u8 *end,int color) {
    const struct DrawColor c = {color,255,255,255,255};
    draws = vertices = resident = 0;
    parse_disp_list(model,p,(u32)(end-p),(1u<<9)|(color ? 1u<<11 : 0),&c,0);
    assert(game.vertex_buffer==live && !s_dl_capture_chunk && !s_dl_ext_verts);
}
int main(void){
    static u8 list[524288], large[786432];
    static float expected[120000*16];
    struct GMAModel model = {1};
    game.vertex_buffer=live;
    u8 *end=emit(list,0x90,4101,0,1);
    end=emit(end,0x98,17,0,1);
    assert(end-list>65536);
    render(&model,list,end,1);
    unsigned n=vertices;
    assert(draws==2 && resident==0 && n==4118 && arena_used==n);
    memcpy(expected,trace,n*64u);
    render(&model,list,end,1);
    assert(draws==2 && resident==2 && prims[0]==0x90 && prims[1]==0x98 && lengths[0]==4101);
    assert(vertices==n && !memcmp(expected,trace,n*64u));
    s_postMult[0]=0.5f;
    render(&model,list,end,1);
    assert(draws==2 && resident==0 && trace[6]!=expected[6] && arena_used==n);
    s_postMult[0]=1;
    be32(list+16u*10u+3,99.0f); /* not a sampled fingerprint word */
    ++model.serial;
    render(&model,list,end,1);
    assert(resident==0 && trace[160]==99.0f);
    render(&model,list,end,1);
    assert(resident==2 && trace[160]==99.0f);
    ++generation; arena_used=0;
    end=emit(large,0x90,32766,1,0);end=emit(end,0x90,32770,1,0);
    fail_allocation=1;
    render(&model,large,end,0);
    assert(draws==1 && vertices==65536u && resident==0 && arena_used==0);
    fail_allocation=0;
    render(&model,large,end,0);
    assert(draws==1 && vertices==65536u && resident==0 && arena_used==65536u);
    render(&model,large,end,0);
    assert(draws==1 && vertices==65536u && resident==1);
    unsigned before=arena_used;
    end=list;
    for(unsigned i=0;i<9;++i) end=emit(end,i%2?0x90:0x98,4,0,0);
    render(&model,list,end,0);assert(draws==9 && resident==0 && arena_used==before);
    render(&model,list,end,0);assert(draws==9 && resident==0 && arena_used==before);
    end=emit(list,0x90,3,0,0);*end++=0xff;
    render(&model,list,end,0);assert(draws==1 && resident==0 && arena_used==before);
    ++generation; arena_used=0;
    end=emit(large,0x90,46332,0,0);
    assert(end-large > 524288 && end-large < 786432);
    struct GMAModel unregistered = {0};
    render(&unregistered,large,end,0);
    assert(resident==0 && arena_used==0);
    memcpy(expected,trace,vertices*64u);
    render(&model,large,end,0);
    assert(resident==0 && arena_used==46332);
    render(&model,large,end,0);
    assert(resident==1 && vertices==46332 && !memcmp(expected,trace,vertices*64u));
    puts("Display lists: ordered multi-chunk replay, identity colour, 65536 vertices, owner and GPU generations, budget and malformed fallbacks passed");
}
'''
    compile_run(output, 'display-list-cache', '\n'.join((fixture, gx_code, wrappers, readers, prefix, parser, test)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('upstream', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    check(args.upstream, args.output)
