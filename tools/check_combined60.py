#!/usr/bin/env python3
"""Actual-source semantic checks for the combined candidate; no FPS inference."""
import argparse,json,struct,subprocess
from pathlib import Path
from check_cached_draws import compile_run,check_material,check_batches
from check_draw_reuse import function
from texture_cache_codec import header,compile_codec,ROOT
from build_texture_cache import fingerprint

def textures(pc,out,pack):
    header(pc,out/'gx_texture_cache_version.h')
    code=r'''
#include "gx_texture_cache.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char **argv) {
 FILE *f=fopen(argv[1],"rb");assert(f);fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);
 unsigned char *bytes=malloc(n);assert(fread(bytes,1,n,f)==(size_t)n);fclose(f);
 smbita_texture_cache_start(argv[1]);assert(smbita_texture_cache_bytes==(unsigned)n);
 unsigned count;memcpy(&count,bytes+4,4);SmbitaPreparedTexture *e=(void*)(bytes+32);
 for(unsigned i=0;i<count;++i) {
  const void *raw=bytes+e[i].raw_offset;
  const SmbitaPreparedTexture *p=smbita_texture_cache_find(raw,e[i].width,e[i].height,e[i].gx_format,e[i].mipmap);
  assert(p && !memcmp(p,e+i,sizeof *p));
  assert(!memcmp(smbita_texture_cache_data(p),bytes+p->data_offset,p->data_bytes));
  unsigned char *changed=malloc(e[i].raw_bytes);memcpy(changed,raw,e[i].raw_bytes);changed[e[i].raw_bytes/2]^=1;
  const SmbitaPreparedTexture *m=smbita_texture_cache_find(changed,e[i].width,e[i].height,e[i].gx_format,e[i].mipmap);
  assert(!m);free(changed);
 }
 smbita_texture_cache_stop();assert(!smbita_texture_cache_bytes);
 smbita_texture_cache_start("/this/cache/does/not/exist");assert(!smbita_texture_cache_bytes);
 /* Truncation, stale conversion ABI and payload corruption fail closed. */
 for(unsigned test=0;test<3;++test){
  unsigned char saved=bytes[test==1?12:n-1];if(test) bytes[test==1?12:n-1]^=1;
  f=fopen(argv[2],"wb");assert(f);fwrite(bytes,1,n-(!test),f);fclose(f);
  smbita_texture_cache_start(argv[2]);assert(!smbita_texture_cache_bytes);
  bytes[test==1?12:n-1]=saved;
 }
 printf("GPU-ready cache: %u exact raw/payload hits, source mutation, missing/stale/truncated/corrupt fallback passed\n",count);
 free(bytes);
}
'''
    path=out/'texture-cache.c';path.write_text(code)
    subprocess.run(['cc','-std=c11','-O1','-g','-fsanitize=address,undefined','-fno-pie','-no-pie',
        '-I',str(out),'-I',str(ROOT/'src'),str(path),str(ROOT/'src/gx_texture_cache.c'),str(ROOT/'src/gx_texture_mips.c'),'-o',str(out/'texture-cache')],check=True)
    subprocess.run([str(out/'texture-cache'),str(pack),str(out/'invalid.gtc')],check=True)
    # Compare every cached payload against the unmodified production decoder
    # and uploader again, independent of disk layout and runtime lookup.
    convert=compile_codec(pc,out/'codec');data=pack.read_bytes();count=struct.unpack_from('<I',data,4)[0]
    for i in range(count):
        e=struct.unpack_from('<16I',data,32+i*64);raw=data[e[13]:e[13]+e[1]]
        meta,payload=convert(raw,e[2],e[3],e[4],e[5]);assert meta==list(e[6:13])+[e[15]]
        assert payload==data[e[14]:e[14]+e[15]]
    print(f'Production conversion equality: {count} real asset variants, all bytes/descriptors/min-alpha identical')

def particles(pc,out):
    from check_particle_batch import check
    check(pc,out)

def raw_cache(pc,out):
    source=(ROOT/'src/vita_disc_preload.c').read_text()
    a=source.index('static const char *const cache_paths[]');b=source.index('enum { PRELOAD_IDLE',a)
    definitions=source[a:b]
    funcs='\n'.join(function(source,n) for n in ('disc_cache_init','disc_cache_clear','smbita_disc_cache_available','smbita_disc_cache_copy','smbita_disc_cache_phase','disc_cache_next'))
    wrapper=function((ROOT/'src/vita_game_boot.c').read_text(),'__wrap_iso_extract_file')
    code=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "iso.h"
typedef uint64_t SceOff;
struct ISOArchive{int unused;};
#define DISC_CACHE_LIMIT (12u*1024u*1024u)
static int preload_wake=-1;
static int sceKernelSignalSema(int a,int b){return 0;}
static ISOFileEntry files[64];static unsigned file_count,real_extracts;
int iso_path_to_index(ISOArchive *a,const char *p){return file_count++;}
const ISOFileEntry *iso_get_file(ISOArchive *a,int index){return index>=0 && index<64?files+index:NULL;}
bool iso_archive_is_gamedata(ISOArchive *a){return false;}
static uint64_t smbita_load_prof_start(void){return 0;}
static void smbita_load_prof_cache_hit(unsigned n){}
static void smbita_load_prof_read(uint64_t t,const char *p,unsigned n){}
const char *iso_entry_name(ISOArchive *a,int i){return "asset";}
bool __real_iso_extract_file(ISOArchive *a,int i,void **dest,size_t *size){++real_extracts;return false;}
'''+definitions+funcs+wrapper+r'''
int main(void){
 ISOArchive archive={0};for(unsigned i=0;i<64;++i)files[i].size=64;
 disc_cache_init(&archive);assert(cache_count>20);
 CachedAsset *menu=disc_cache_next();assert(menu && !menu->phase);
 smbita_disc_cache_phase("MD_GAME");CachedAsset *stage=disc_cache_next();assert(stage && stage->phase);
 unsigned char copy[96];memset(stage->data,0xA5,stage->size);
 atomic_store(&stage->published,32);assert(!smbita_disc_cache_available(&archive,stage->index,64));
 assert(smbita_disc_cache_copy(&archive,stage->index,0,32,copy));assert(!smbita_disc_cache_copy(&archive,stage->index,0,64,copy));
 void *out=(void*)1;size_t bytes=123;assert(!__wrap_iso_extract_file(&archive,stage->index,&out,&bytes));assert(out==(void*)1 && bytes==123 && real_extracts==1);
 atomic_store_explicit(&stage->published,64,memory_order_release);assert(__wrap_iso_extract_file(&archive,stage->index,&out,&bytes));
 assert(bytes==64 && !memcmp(out,stage->data,64) && real_extracts==1);free(out);
 assert(smbita_disc_cache_copy(&archive,stage->index,32,64,copy));
 for(unsigned i=0;i<64;++i)assert(copy[i]==(i<32?0xA5:0));
 assert(!smbita_disc_cache_copy(NULL,stage->index,0,32,copy));
 stage->failed=true;assert(disc_cache_next()!=stage);disc_cache_clear();
 file_count=0;for(unsigned i=0;i<64;++i)files[i].size=1024*1024;disc_cache_init(&archive);
 assert(cache_count==12);disc_cache_clear();
 puts("Raw cache: phase priority, publication, full-file ownership/fallback, EOF padding, failed reads and 12 MiB bound passed");
}
'''
    compile_run(out,'raw-cache',code,['-I',str(pc/'include')])

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('out',type=Path);a=p.parse_args();a.out.mkdir(parents=True,exist_ok=True)
    from adapt_avdisp_shim import adapt as full_avdisp
    generated=full_avdisp((a.pc/'src/game/shim/avdisp_shim.c').read_text())
    assert generated.count('smbita_gx_particle_hint(smbita_gxm_particle_registered')==1
    assert 'smbita_deform_stream(' not in function(generated,'emit_indexed_f32')
    assert 'smbita_build_material_cached' not in generated and 'smbita_material_record' not in generated
    (a.out/'full-avdisp.c').write_text(generated)
    check_material(a.out,a.pc);check_material(a.out,a.pc,True);check_batches(a.out,a.pc)
    particles(a.pc,a.out);raw_cache(a.pc,a.out);textures(a.pc,a.out,a.out.parent/'texture_cache.gtc')
