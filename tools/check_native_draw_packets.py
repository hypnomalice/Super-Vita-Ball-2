#!/usr/bin/env python3
"""Check retention guards and live constants with the real backend helpers."""

import argparse
from pathlib import Path

from check_cached_draws import compile_run

FIXTURE = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "gx_gpu.h"

typedef int SceGxmProgramParameter;
#include "gx_uniform_plan.h"
typedef unsigned SceGxmProgram;
typedef int SceGxmFragmentProgram, VertEntry;
typedef struct {
    unsigned has_unifs;
    SceGxmProgram *prog;
    UniformPlan uniforms;
} FragEntry;
typedef struct {int w,h; unsigned fmt,min_alpha;} GxmTexture;
enum {SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB=1, DIAG_OFF, DIAG_NO_MENU_DIM,
      STAGE_RENDER_NORMAL, STAGE_RENDER_SAFE_ALPHA};
static int native_packets_enabled=1;
static struct {
    struct {void *ptr;} static_vbo;
    uintptr_t static_vbo_pos;
    unsigned static_vbo_generation,blend_key;
    int depth_upd,blend_type,blend_src,blend_dst,blend_op;
    GxmTexture *bound[8];
} gxm;
static struct {int trace_current,mask_menu_dim_color,mode;} diagnostic;
static struct {unsigned captured,stage_frames;} alpha_audit;
static struct {unsigned in_stage1;} stage_probe;
static unsigned sceGxmProgramGetDefaultUniformBufferSize(const SceGxmProgram *p){return *p * sizeof(float);}
float smbita_gx_alpha_threshold(const GxDrawConsts *c){return (c->acmp[3]&255)/255.0f;}

#include "gx_native_draw_packets.inc"
const void *g_smbita_native_shape;

int main(void) {
    float vertices[16*3];
    gxm.static_vbo.ptr=vertices;
    gxm.static_vbo_pos=sizeof vertices;
    gxm.depth_upd=1;
    GxDrawConsts c={.mode={1,0,1,0},.tg2={0,1,0,0},.acmp={4,7,0,0xff10}};
    GxTevConsts t={.misc={1,0,0,0}};
    GxDrawCall d={.prim=GXD_TRIANGLES,.verts=vertices,.nverts=3,.dc=&c,.tc=&t};
    g_smbita_native_shape=&t;
    GxmTexture texture={32,64,1,255};
    gxm.bound[0]=&texture;
    unsigned words=12;
    VertEntry ve=4;
    SceGxmFragmentProgram fp=5;
    FragEntry fe={.has_unifs=1,.prog=&words,.uniforms={
        .count=4,.copy={
            {.source=UNIFORM_DRAW,.source_offset=offsetof(GxDrawConsts,fog_color),.count=4,.fast=1,.destination_offset=0},
            {.source=UNIFORM_TEV,.source_offset=offsetof(GxTevConsts,reg),.count=4,.fast=1,.destination_offset=16},
            {.source=UNIFORM_TEXTURE_SIZE,.count=2,.fast=1,.destination_offset=32},
            {.source=UNIFORM_ALPHA_REFS,.count=2,.fast=1,.destination_offset=40},
        },
    }};
    unsigned render=STAGE_RENDER_SAFE_ALPHA;
    diagnostic.mode=DIAG_OFF;
    NativeDrawPacket *packet=native_packet_slot(&d,render);
    assert(packet&&!native_packet_match(packet,&d,render));
    native_packet_save(packet,&d,render,&ve,&fe,&fp,1,0,1,1);
    assert(packet->fragment_bytes==48&&native_packet_match(packet,&d,render));
    native_packet_fragment_update(packet,&c,&t,1);
    assert(packet->fragment[8]==32&&packet->fragment[9]==64);
    assert(packet->fragment[10]==16&&packet->fragment[11]==255);

    /* Motion, lighting, fog color, TEV RGB and logical texture size stay live. */
    c.mv[12]=37;t.lpos[0][2]=18;c.fog_color[2]=0.7f;t.reg[0][1]=0.8f;texture.h=128;
    assert(native_packet_match(packet,&d,render));
    native_packet_fragment_update(packet,&c,&t,0);
    assert(packet->fragment[2]==0.7f&&packet->fragment[5]==0.8f&&packet->fragment[9]==128);
    assert(packet->fragment[10]==16);

    texture.min_alpha=0;assert(!native_packet_match(packet,&d,render));texture.min_alpha=255;
    ++gxm.static_vbo_generation;assert(!native_packet_match(packet,&d,render));--gxm.static_vbo_generation;
    ++gxm.blend_src;assert(!native_packet_match(packet,&d,render));--gxm.blend_src;
    ++gxm.depth_upd;assert(!native_packet_match(packet,&d,render));--gxm.depth_upd;
    c.acmp[3]=0xff11;assert(!native_packet_match(packet,&d,render));c.acmp[3]=0xff10;
    t.konst[0][3]=0.5f;assert(!native_packet_match(packet,&d,render));t.konst[0][3]=0;
    t.ord[0][1]=2;assert(!native_packet_match(packet,&d,render));t.ord[0][1]=0;
    t.chanfn[1][1]=1;assert(!native_packet_match(packet,&d,render));t.chanfn[1][1]=0;
    assert(native_packet_match(packet,&d,render));
    t.misc[1]=1;assert(!native_packet_slot(&d,render));t.misc[1]=0;
    diagnostic.trace_current=1;assert(!native_packet_slot(&d,render));diagnostic.trace_current=0;
    g_smbita_native_shape=NULL;assert(!native_packet_slot(&d,render));g_smbita_native_shape=&t;
    native_packets_enabled=0;assert(!native_packet_slot(&d,render));native_packets_enabled=1;
    gxm.depth_upd=0;assert(!native_packet_slot(&d,render));gxm.depth_upd=1;
    native_packet_save(packet,&d,render,&ve,&fe,&fp,1,0,1,0);
    assert(packet->fragment_bytes==0&&native_packet_match(packet,&d,render));
    fe.uniforms.copy[0].fast=0;
    native_packet_save(packet,&d,render,&ve,&fe,&fp,1,0,1,1);
    assert(packet->fragment_bytes==0);
    fe.uniforms.copy[0].fast=1;
    fe.uniforms.copy[2].destination_offset=28;
    native_packet_save(packet,&d,render,&ve,&fe,&fp,1,0,1,1);
    assert(packet->fragment_bytes==0);
    printf("Native draw packets: lifetime guards, live constants, unsupported paths and uniform ABI checks passed (%zu bytes)\n",
           sizeof native_packets);
}
'''

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    compile_run(args.output, "native-draw-packets", FIXTURE,
                ["-I", str(args.pc / "src/render"), "-I", str(args.pc / "include")])
