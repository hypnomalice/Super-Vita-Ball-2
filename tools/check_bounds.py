#!/usr/bin/env python3
"""Conservative culling checks using the actual native bounds/registry code."""
import argparse
from pathlib import Path
from check_cached_draws import ROOT, compile_run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('upstream', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    header = (args.upstream / 'src/render/gx_gpu.h').read_text()
    definitions = header[header.index('enum { GXD_TRIANGLES'):header.index('struct GxDisplayTiming;')]
    native = (ROOT / 'src/gx_gxm.c').read_text()
    first = native.index('void smbita_gxm_static_bounds(')
    last = native.index('static void gxm_fail(', first)
    registry = native[first:last]
    code = r'''
#include "gx_bounds.h"
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
''' + definitions + r'''
#define STATIC_BOUNDS_CAP 4096u
typedef struct { const void *vertices; unsigned count; SmbitaBounds bounds; unsigned all_vertex_alpha_one; } StaticBounds;
static struct {
    StaticBounds static_bounds[STATIC_BOUNDS_CAP];
    SmbitaViewPlanes view_planes;
    float bounds_mv[16],bounds_proj[16]; int has_bounds_matrix;
    unsigned prof_bounds_tested,prof_bounds_culled,prof_bounds_vertices;
    unsigned static_vbo_generation;
    int ready;
} gxm;
''' + registry + r'''
static float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
static uint32_t rng=1234567;
static float random_float(void) {rng=rng*1664525u+1013904223u;return (rng>>8)*(1.0f/16777216.0f);}
static void mul(const float *m,const float p[4],float out[4]) {
    for (unsigned r=0;r<4;++r) out[r]=m[r]*p[0]+m[4+r]*p[1]+m[8+r]*p[2]+m[12+r]*p[3];
}
static int point_visible(const float v[3],const float mv[16],const float proj[16]) {
    float p[4]={v[0],v[1],v[2],1},eye[4],clip[4]; mul(mv,p,eye); mul(proj,eye,clip);
    return clip[3]>0 && clip[0]>=-clip[3] && clip[0]<=clip[3] &&
        clip[1]>=-clip[3] && clip[1]<=clip[3];
}
int main(void) {
    gxm.ready=1;
    unsigned rejected=0,samples=0,kept=0;
    for (unsigned trial=0;trial<10000;++trial) {
        float mv[16],proj[16]={0},vertices[8][16]={{0}};
        memcpy(mv,identity,sizeof mv);
        float angle=random_float()*6.28f,scale=0.25f+random_float()*3;
        mv[0]=cosf(angle)*scale;mv[2]=sinf(angle)*scale;
        mv[8]=-sinf(angle)*scale;mv[10]=cosf(angle)*scale;
        mv[12]=(random_float()-.5f)*400;mv[13]=(random_float()-.5f)*300;mv[14]=(random_float()-.5f)*400;
        proj[0]=1.125f;proj[5]=2;proj[10]=-0.000005f;proj[11]=-1;proj[14]=-.1f;
        if (trial%10==0) memcpy(proj,identity,sizeof proj);
        float center[3],extent[3];
        for (unsigned k=0;k<3;++k) {center[k]=(random_float()-.5f)*100;extent[k]=random_float()*40;}
        for (unsigned i=0;i<8;++i) for (unsigned k=0;k<3;++k)
            vertices[i][k]=center[k]+((i&(1u<<k))?extent[k]:-extent[k]);
        SmbitaBounds b;SmbitaViewPlanes p;
        smbita_bounds_make(&b,&vertices[0][0],8,16);smbita_bounds_planes(&p,mv,proj);
        int visible=smbita_bounds_visible(&b,&p);
        rejected+=!visible;kept+=visible;
        for (unsigned i=0;i<24;++i) {
            float v[3];
            for (unsigned k=0;k<3;++k) v[k]=i<8?vertices[i][k]:center[k]+(random_float()*2-1)*extent[k];
            if (point_visible(v,mv,proj)) assert(visible);
            ++samples;
        }
    }
    assert(rejected>1000 && kept>1000);
    float vertices[8][16]={{0}};
    for (unsigned i=0;i<8;++i) {vertices[i][0]=100+(i&1);vertices[i][1]=(i&2)?1:-1;vertices[i][2]=(i&4)?1:-1;}
    GxDrawConsts c={0};GxDrawCall d={.dc=&c,.nverts=8};
    memcpy(c.mv,identity,sizeof c.mv);memcpy(c.proj,identity,sizeof c.proj);c.mode[0]=1;
    for (unsigned i=0;i<5;++i) {
        const void *gpu=(void *)(uintptr_t)(0x10000u+i*0x40000u);
        smbita_gxm_static_bounds(gpu,&vertices[0][0],8); d.verts=gpu;
        assert(static_draw_visible(&d)==(i==4)); /* collision fallback draws */
    }
    d.verts=(void *)0x10000u;c.mode[1]=1;assert(static_draw_visible(&d));
    c.mode[1]=0;c.mode[0]=0;assert(static_draw_visible(&d));
    c.mode[0]=1;d.nverts=7;assert(static_draw_visible(&d));
    d.nverts=8;memset(gxm.static_bounds,0,sizeof gxm.static_bounds);assert(static_draw_visible(&d));
    /* A visible early result is consumed once, under the exact matrices and
     * pool generation which proved it. A changed camera must be retested. */
    for (unsigned i=0;i<8;++i) {
        vertices[i][0]=(i&1)?0.5f:-0.5f;
        vertices[i][1]=(i&2)?0.5f:-0.5f;
        vertices[i][2]=(i&4)?0.5f:-0.5f;
    }
    smbita_gxm_static_bounds(d.verts,&vertices[0][0],8);
    unsigned before=gxm.prof_bounds_tested;
    assert(smbita_gxm_early_visible(d.verts,8,c.mv,c.proj));
    assert(static_draw_visible(&d) && gxm.prof_bounds_tested==before+1);
    assert(static_draw_visible(&d) && gxm.prof_bounds_tested==before+2);
    assert(smbita_gxm_early_visible(d.verts,8,c.mv,c.proj));
    c.mv[12]=100;assert(!static_draw_visible(&d));c.mv[12]=0;
    assert(smbita_gxm_early_visible(d.verts,8,c.mv,c.proj));
    ++gxm.static_vbo_generation;before=gxm.prof_bounds_tested;
    assert(static_draw_visible(&d) && gxm.prof_bounds_tested==before+1);
    assert(smbita_gxm_early_visible(d.verts,8,c.mv,c.proj));
    d.nverts=7;before=gxm.prof_bounds_tested;assert(static_draw_visible(&d));
    assert(gxm.prof_bounds_tested==before);d.nverts=8;
    c.mv[12]=100;assert(!smbita_gxm_early_visible(d.verts,8,c.mv,c.proj));
    c.mv[12]=0;
    for (unsigned i=0;i<8;++i) vertices[i][0]+=100;
    SmbitaBounds b;SmbitaViewPlanes p;
    smbita_bounds_make(&b,&vertices[0][0],8,16);smbita_bounds_planes(&p,identity,identity);
    assert(!smbita_bounds_visible(&b,&p));
    uint32_t nan_bits=0x7fc00000u;memcpy(&vertices[0][0],&nan_bits,4);
    smbita_bounds_make(&b,&vertices[0][0],8,16);assert(smbita_bounds_visible(&b,&p));
    float invalid[16];memcpy(invalid,identity,sizeof invalid);memcpy(invalid,&nan_bits,4);
    smbita_bounds_planes(&p,invalid,identity);assert(smbita_bounds_visible(&b,&p));
    float edge[3]={1,0,0};smbita_bounds_make(&b,edge,1,3);smbita_bounds_planes(&p,identity,identity);
    assert(smbita_bounds_visible(&b,&p));
    {
        float alpha_vertices[5][16]={{0}};
        GxDrawCall alpha_draw={.verts=(const float *)(uintptr_t)0xabc400,.nverts=5};
        memset(gxm.static_bounds,0,sizeof gxm.static_bounds);
        for(unsigned i=0;i<5;++i) alpha_vertices[i][9]=1;
        smbita_gxm_static_bounds(alpha_draw.verts,&alpha_vertices[0][0],5);
        assert(static_vertex_alpha_one(&alpha_draw));
        alpha_draw.nverts=4;assert(!static_vertex_alpha_one(&alpha_draw));alpha_draw.nverts=5;
        alpha_vertices[3][9]=.999f;
        smbita_gxm_static_bounds(alpha_draw.verts,&alpha_vertices[0][0],5);assert(!static_vertex_alpha_one(&alpha_draw));
        memcpy(&alpha_vertices[3][9],&nan_bits,4);
        smbita_gxm_static_bounds(alpha_draw.verts,&alpha_vertices[0][0],5);assert(!static_vertex_alpha_one(&alpha_draw));
        alpha_vertices[3][9]=1;
        smbita_gxm_static_bounds(alpha_draw.verts,&alpha_vertices[0][0],5);assert(static_vertex_alpha_one(&alpha_draw));
        memset(gxm.static_bounds,0,sizeof gxm.static_bounds);assert(!static_vertex_alpha_one(&alpha_draw));
    }
    puts("immutable vertex alpha: exact-one metadata, changed upload, count mismatch, NaN and generation reset passed");
    printf("bounds: %u points checked, %u boxes rejected, %u kept; no visible samples culled\n",samples,rejected,kept);
    puts("registry: collisions, stale generation, count mismatch, UI bypass, invalid data and frustum boundary passed");
    puts("early bounds: one-use proof, exact camera, generation/count changes and offscreen rejection passed");
}
'''
    compile_run(args.output, 'bounds', code, [ROOT / 'src/gx_bounds.c', '-O3', '-ffast-math', '-lm'])


if __name__ == '__main__':
    main()
