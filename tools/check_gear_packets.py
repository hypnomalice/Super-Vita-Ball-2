"""Compare the Gear packet encoder with the reference upload on a host CPU."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def section(source, begin, end):
    return source[source.index(begin):source.index(end)]


def check():
    packet = (ROOT / "src/gx_gear_packets.inc").read_text()
    upload = (ROOT / "src/gx_uniform_plan.inc").read_text()
    plan = (ROOT / "src/gx_uniform_plan.h").read_text()
    code = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include <stdio.h>
typedef unsigned SceGxmProgram, SceGxmProgramParameter;
static unsigned sceGxmProgramGetDefaultUniformBufferSize(const unsigned *p) { return *p * sizeof(float); }
static void sceGxmSetUniformDataF(void *b, const unsigned *p, int o, unsigned n, const float *v) { assert(0); }
typedef struct { float mv[16]; int acmp[4]; } GxDrawConsts;
typedef struct { float rgb[4]; } GxTevConsts;
typedef struct { unsigned w,h; } GxmTexture;
static float smbita_gx_alpha_threshold(const GxDrawConsts *c) { return (c->acmp[3]&255)/255.0f; }
enum { GEAR_WORDS=384 };
typedef struct { GxDrawConsts dc; GxTevConsts tc; float dimensions[8][2]; } GearCommand;
static unsigned uniform_fast_uploads, uniform_api_uploads;
"""
    code += plan
    code += section(upload, "static inline void uniform_copy_f32", "static void vertex_uniform_plan")
    code += section(packet, "static unsigned gear_dense_bytes", "static void gear_prepare")
    code += r"""
int main(void) {
    GearCommand p={0};
    GxmTexture tex={64,128};
    GxmTexture *textures[8]={0};
    textures[5]=&tex;
    p.dimensions[5][0]=64; p.dimensions[5][1]=128;
    UniformPlan plan={.count=5,.copy={
        {.source=UNIFORM_DRAW,.source_offset=0,.destination_offset=16,.count=16,.fast=1},
        {.source=UNIFORM_TEV,.source_offset=0,.destination_offset=0,.count=4,.fast=1},
        {.source=UNIFORM_ALPHA_REFS,.destination_offset=80,.count=2,.fast=1},
        {.source=UNIFORM_TEXTURE_SIZE,.source_offset=5,.destination_offset=88,.count=2,.fast=1},
        {.source=UNIFORM_ALPHA_THRESHOLD,.destination_offset=96,.count=2,.fast=1}}};
    unsigned words=26;
    assert(gear_dense_bytes(&plan,&words)==104);
    for (int i=0;i<1024;++i) {
        float a[28],b[28];
        memset(a,0xaa,sizeof a); memset(b,0xaa,sizeof b);
        p.dc.acmp[3]=i*59;
        for (int j=0;j<16;++j) p.dc.mv[j]=(i-529.0f)*(j+1);
        for (int j=0;j<4;++j) p.tc.rgb[j]=(i+j)/1024.0f;
        uniform_plan_upload(&plan,a+1,&p.dc,&p.tc,textures);
        gear_encode(&plan,&p,b+1);
        assert(!memcmp(a,b,sizeof a));
    }
    unsigned short *offset=&plan.copy[1].destination_offset;
    *offset=4; assert(!gear_dense_bytes(&plan,&words)); /* missing first word */
    *offset=1; assert(!gear_dense_bytes(&plan,&words)); /* not word aligned */
    *offset=1728; assert(!gear_dense_bytes(&plan,&words));
    *offset=0; plan.copy[0].fast=0; assert(!gear_dense_bytes(&plan,&words));
    plan.copy[0].fast=1; --words; assert(!gear_dense_bytes(&plan,&words));
    puts("Gear: 1024 exact uniform images, guard bytes intact, unsupported layouts rejected");
}
"""
    with TemporaryDirectory() as tmp:
        binary = Path(tmp) / "gear"
        subprocess.run(["cc", "-std=c11", "-O2", "-x", "c", "-", "-o", binary],
                       input=code, text=True, check=True)
        subprocess.run([binary], check=True)


if __name__ == "__main__":
    check()
