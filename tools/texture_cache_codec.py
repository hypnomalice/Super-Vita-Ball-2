"""Compute the texture cache version hash from the GX decoder and GXM uploader."""
import ctypes, hashlib, re, subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def function(source, name):
    match = re.search(r"^(?:static )?[\w *]+\b" + name + r"\([^;]+?\)\s*\{", source, re.M)
    if not match:
        raise ValueError("Function boundary changed: " + name)
    begin = source.index("{", match.start())
    end = begin + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start() : end]

def inputs(pc):
    core=(pc/'src/render/gx_core.c').read_text()
    decoder=core[core.index('static uint32_t gx_rgb565('):core.index('/* --perf memory log:')]
    renderer = (ROOT / "src/gxm/gxm_backend.c").read_text()
    code = function(renderer, "morton_axis") + "\n" + function(renderer, "gxm_tex_create_impl")
    mip = (ROOT / "src/gxm/gx_texture_mips.c").read_text()
    # Alpha metadata must track the same production implementation, too.
    alpha = function((ROOT / "src/gxm/gx_alpha.c").read_text(), "smbita_gx_texture_alpha")
    return decoder,code,mip,alpha

def version(pc):
    return int.from_bytes(hashlib.sha256('\n'.join(inputs(pc)).encode()).digest()[:8],'little')

def header(pc,out):
    v=version(pc);out.parent.mkdir(parents=True,exist_ok=True)
    out.write_text(f'#define SMBITA_TEXTURE_CACHE_VERSION_LO 0x{v&0xffffffff:08x}u\n#define SMBITA_TEXTURE_CACHE_VERSION_HI 0x{v>>32:08x}u\n')

def compile_codec(pc,out):
    out.mkdir(parents=True,exist_ok=True)
    decoder,conversion,mip,alpha=inputs(pc)
    source=r'''
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gx_texture_mips.h"
enum {GX_TF_I4=0,GX_TF_I8=1,GX_TF_IA4=2,GX_TF_IA8=3,GX_TF_RGB565=4,GX_TF_RGB5A3=5,GX_TF_RGBA8=6,GX_TF_CMPR=14};
typedef int SceGxmTextureFormat;
enum {SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB=0,SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ABGR=1,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR=2};
enum {DIAG_LINEAR32=1,DIAG_SWIZZLED32=2,SCE_GXM_TEXTURE_ADDR_CLAMP=0,SCE_GXM_TEXTURE_FILTER_LINEAR=0,SCE_GXM_TEXTURE_MIP_FILTER_ENABLED=1,SCE_GXM_TEXTURE_MIP_FILTER_DISABLED=0};
typedef struct {uint32_t stride;} MockTexture;
typedef struct GxmTexture {MockTexture gxm_tex;void *data;size_t offset,bytes;int w,h,mips,is_swizzled,fmt;unsigned min_alpha,revision;struct GxmTexture *next;} GxmTexture;
static struct {int ready;GxmTexture *textures;size_t tex_bytes;} gxm={1};
static struct {int mode;} diagnostic;
typedef struct {uint8_t min_alpha,opaque,one_bit;} SmbitaTextureAlpha;
static void *tex_heap_alloc(size_t n,size_t *off){*off=0;return calloc(1,n);}
static void tex_heap_free_now(void *p){free(p);}
static void gxm_fail(const char *s,int rc){fprintf(stderr,"%s %d\n",s,rc);}
static int gxm_wrap(int x){return x;}
static int sceGxmTextureInitLinear(MockTexture *t,void *p,int f,unsigned w,unsigned h,unsigned m){t->stride=(w+15)&~15u;return 0;}
static int sceGxmTextureInitSwizzled(MockTexture *t,void *p,int f,unsigned w,unsigned h,unsigned m){t->stride=w;return 0;}
static int sceGxmTextureInitLinearStrided(MockTexture *t,void *p,int f,unsigned w,unsigned h,unsigned s){t->stride=s/(f==2?4:2);return 0;}
#define sceGxmTextureSetUAddrMode(...) (void)0
#define sceGxmTextureSetVAddrMode(...) (void)0
#define sceGxmTextureSetMinFilter(...) (void)0
#define sceGxmTextureSetMagFilter(...) (void)0
#define sceGxmTextureSetMipFilter(...) (void)0
'''+decoder+'\n'+alpha+'\n'+conversion+r'''
int convert(const void *raw,unsigned w,unsigned h,unsigned fmt,unsigned mip,unsigned *meta,void **data) {
 uint32_t *rgba=gx_decode_texture(raw,w,h,fmt);if(!rgba)return 0;
 GxmTexture *t=gxm_tex_create_impl(rgba,w,h,0,0,mip);free(rgba);if(!t)return 0;
 meta[0]=t->w;meta[1]=t->h;meta[2]=t->gxm_tex.stride;meta[3]=t->fmt;
 meta[4]=t->mips;meta[5]=t->is_swizzled;meta[6]=t->min_alpha;meta[7]=t->bytes;
 *data=t->data;gxm.textures=NULL;free(t);return 1;
}
void *decode_rgba(const void *raw,unsigned w,unsigned h,unsigned fmt) {
 return gx_decode_texture(raw,w,h,fmt);
}
void *encode_mips(const void *rgba,unsigned w,unsigned h,unsigned levels,unsigned *prefix) {
 unsigned available=0;
 size_t allocated=smbita_rgb565_mip_bytes(w,h,&available);
 if(!allocated||!levels||levels>available)return NULL;
 void *out=malloc(allocated);
 if(!out)return NULL;
 smbita_rgb565_mip_write(out,rgba,w,h);
 *prefix=0;
 for (unsigned i=0;i<levels;++i) {
   *prefix+=((w+7u)&~7u)*h*2u;
   if(w>1)w>>=1;
   if(h>1)h>>=1;
 }
 return out;
}
void release(void *data){free(data);}
'''
    (out/'codec.c').write_text(source)
    subprocess.run(['cc','-std=c11','-O2','-shared','-fPIC','-I',str(ROOT/'src'),str(out/'codec.c'),str(ROOT/'src/gx_texture_mips.c'),'-o',str(out/'codec.so')],check=True)
    lib=ctypes.CDLL(str(out/'codec.so'));lib.convert.argtypes=[ctypes.c_void_p,*([ctypes.c_uint]*4),ctypes.POINTER(ctypes.c_uint),ctypes.POINTER(ctypes.c_void_p)];lib.release.argtypes=[ctypes.c_void_p]
    lib.decode_rgba.argtypes=[ctypes.c_void_p,*([ctypes.c_uint]*3)]
    lib.decode_rgba.restype=ctypes.c_void_p
    lib.encode_mips.argtypes=[ctypes.c_void_p,*([ctypes.c_uint]*3),ctypes.POINTER(ctypes.c_uint)]
    lib.encode_mips.restype=ctypes.c_void_p
    def convert(raw,w,h,fmt,mip):
        data=ctypes.c_void_p();meta=(ctypes.c_uint*8)()
        if not lib.convert(raw,w,h,fmt,mip,meta,ctypes.byref(data)):raise RuntimeError('Conversion failed')
        payload=ctypes.string_at(data,meta[7]);lib.release(data);return list(meta),payload
    def decode_rgba(raw,w,h,fmt):
        data=lib.decode_rgba(raw,w,h,fmt)
        if not data:raise RuntimeError('Decoding failed')
        payload=ctypes.string_at(data,w*h*4);lib.release(data);return payload
    def encode_mips(rgba,w,h,levels):
        size=ctypes.c_uint()
        data=lib.encode_mips(rgba,w,h,levels,ctypes.byref(size))
        if not data:raise RuntimeError('Atlas mip conversion failed')
        payload=ctypes.string_at(data,size.value);lib.release(data);return payload
    convert.decode_rgba=decode_rgba
    convert.encode_mips=encode_mips
    return convert

if __name__=='__main__':
    import argparse
    p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('header',type=Path);a=p.parse_args();header(a.pc,a.header)
