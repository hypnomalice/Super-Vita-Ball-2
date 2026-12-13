"""Run the Vita stream cache against synthetic stereo tracks without a disc."""
from pathlib import Path
from tempfile import TemporaryDirectory

from check_cached_draws import ROOT, compile_run


def check(folder):
    source = (ROOT / "src/vita_disc_preload.c").read_text()
    code = r"""
#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "vita_disc_preload.h"
typedef struct ISOArchive { int dummy; } ISOArchive;
typedef struct { uint32_t size, offset; int is_directory; } ISOFileEntry;
typedef int64_t SceOff;
static ISOArchive archive, *cache_archive=&archive;
static ISOFileEntry entry;
static int preload_thread,preload_wake,smbita_load_prof_enabled=1;
static const ISOFileEntry *iso_get_file(ISOArchive *a,int index) { return &entry; }
static const char *iso_entry_name(const ISOArchive *a,int i) { return "music.dsp"; }
static void sceKernelSignalSema(int id, int count) {}
static unsigned wraps;
static void smbita_frame_log_submit(const char *line,size_t n) {
    assert(strstr(line,"ready=1")); ++wraps;
}
"""
    code += source[source.index("#define STREAM_SLOTS"):source.index("#define CACHE_STARTUP")]
    code += source[source.index("enum { HALF_EMPTY"):source.index("static unsigned stream_loop_next;")+len("static unsigned stream_loop_next;")]
    code += source[source.index("static bool is_dsp_stream"):source.index("static bool disc_asset_copy")]
    code += r"""
static unsigned char halves[STREAM_SLOTS][2][STREAM_HALF_BYTES], data[37824];
static unsigned char sample(unsigned i, unsigned pos) {
    return (unsigned char)(pos*13u + (pos>>9) + i*73u);
}
static void fill(void) {
    for(unsigned i=0;i<STREAM_SLOTS;++i) for(unsigned j=0;j<2;++j) {
        StreamHalf *h=&stream_slots[i].half[j];
        if(h->state!=HALF_FILLING) continue;
        h->valid=h->file_size-h->base;
        if(h->valid>STREAM_HALF_BYTES) h->valid=STREAM_HALF_BYTES;
        for(unsigned p=0;p<h->valid;++p) h->data[p]=sample(h->index,h->base+p);
        h->state=HALF_READY;
    }
}
static void be32(unsigned char *p,unsigned n) {
    p[0]=n>>24; p[1]=n>>16; p[2]=n>>8; p[3]=n;
}
static void read_pair(int file,unsigned pos,unsigned n) {
    for(int i=file;i<file+2;i++) {
        assert(stream_cache_copy(&archive,i,96+pos,n,data));
        for(unsigned p=0;p<n;p++) assert(data[p]==sample(i,96+pos+p));
    }
}
static void test(int file,unsigned start,unsigned end) {
    unsigned char header[96]={0};
    header[13]=1;
    be32(header+16,start*2+2); be32(header+20,end*2+31);
    entry.size=end+116;
    for(int i=file;i<file+2;i++) {
        assert(!stream_cache_copy(&archive,i,0,96,data));
        smbita_disc_stream_header(&archive,i,header);
    }
    unsigned p=0, expected=wraps+6;
    while(wraps<expected) {
        fill();
        unsigned n=end-p;
        if(n>sizeof data) n=sizeof data;
        read_pair(file,p,n);
        p+=n;
        if(p==end) {
            p=start;
            /* No worker progress between a tail and its loop remainder. */
            if(n<sizeof data) {
                read_pair(file,p,sizeof data-n);
                p+=sizeof data-n;
            }
        }
    }
}
int main(void) {
    for(unsigned i=0;i<STREAM_SLOTS;++i) for(int j=0;j<2;++j)
        stream_slots[i].half[j].data=halves[i][j];
    test(1,100032,1699424);
    test(3,0,1612608);
    test(5,0,1465888);
    test(7,320,STREAM_HALF_BYTES*4+32);
    test(9,0,128*1024);
    unsigned char header[96]={0};
    assert(!stream_cache_copy(&archive,11,0,96,data));
    smbita_disc_stream_header(&archive,11,header);
    StreamSlot *s=NULL;
    for(unsigned i=0;i<STREAM_SLOTS;++i) if(stream_slots[i].index==11) s=&stream_slots[i];
    assert(s && !s->loop_end);
    header[13]=1; be32(header+20,0xffffffffu);
    smbita_disc_stream_header(&archive,11,header);
    assert(!s->loop_end);
    entry.size=1699536;
    fill();
    stream_cache_copy(&archive,1,96,sizeof data,data);
    s=NULL;
    for(unsigned i=0;i<STREAM_SLOTS;++i) if(stream_slots[i].index==1) s=&stream_slots[i];
    assert(s && s->loop_start==100128 && s->loop_end==1699520);
    /* Incoming stage music and outgoing title music alternate during READY. */
    fill();
    for(int i=12;i<=15;i++) assert(!stream_cache_copy(&archive,i,0,96,data));
    for(unsigned pos=0;pos<12*sizeof data;pos+=sizeof data) {
        fill();
        read_pair(12,pos,sizeof data);
        read_pair(14,pos,sizeof data);
    }
    printf("%u channel wraps, byte-exact, no synchronous loop refill\n",wraps);
}
"""
    compile_run(folder, "dsp-loops", code)


if __name__ == "__main__":
    with TemporaryDirectory() as temp:
        check(Path(temp))
