"""Run identical queue workloads against the original and Vita implementations."""
import argparse
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from adapt_order_table import adapt


MOCKS = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef struct { float x,y,z; } Vec;
struct OrdTblNode {struct OrdTblNode *next;void (*drawFunc)(struct OrdTblNode *);};
struct Table {struct OrdTblNode *entries,*lastEntry,*firstEntry;int maxEntries;
              float depthOffset,minDepth,maxDepth,depthRange;};
static struct Table table,*g_ord_tbl_stuff=&table;
u32 monkey_flags=0x100,g_some_other_flags;
#define PC_PTR_SCALE 1
#define HFR_NODE_BEGIN(...)
#define HFR_NODE_END(...)
#define HFR_NODE_ALLOC(...)
#define perf_init_timer(t) ((void)0)
#define perf_stop_timer(t) 0
void OSReport(const char *message, ...){(void)message;}
static float mathutil_vec_len(const Vec *v){return v->x;}
static void mtxa_tf_point(Vec *p,Vec *q){*q=*p;}
"""

FIXTURE = r"""
static struct OrdTblNode buckets[16384],nodes[700];
static unsigned seed=17,used;
static uint32_t random_word(void){seed=seed*1664525u+1013904223u;return seed;}
static void visit(struct OrdTblNode *n){
    unsigned id=(unsigned)(n-nodes);
    printf("%u ",id);
    if ((id % 19)==0 && id<250 && used<700){
        struct OrdTblNode *later=fn_1_CCD5C(random_word()%table.maxEntries);
        struct OrdTblNode *child=&nodes[used++];
        child->drawFunc=visit;
        fn_1_CD418(later,child);
    }
}
int main(void){
    for(unsigned outer=0;outer<4;++outer){
        fn_1_CCAA0(0,0,400,buckets,outer%2?16384:383);
        for(unsigned pass=0;pass<80;++pass){
            used=0;
            unsigned n=pass%5?random_word()%250:0;
            for(unsigned i=0;i<n;++i){
                int bin=(i%4)?random_word()%table.maxEntries:table.maxEntries-1;
                struct OrdTblNode *e=fn_1_CCD5C(bin),*entry=&nodes[used++];
                entry->drawFunc=visit;
                if(i%2) fn_1_CD418(e,entry);
                else {entry->next=e->next;e->next=entry;}
            }
            monkey_flags=pass%13?0x100:0;
            ord_tbl_draw_nodes();
            for(int i=0;i<table.maxEntries;++i)
                if(buckets[i].drawFunc || buckets[i].next!=(i?buckets+i-1:NULL)) return 2;
            puts("");
        }
    }
}
"""

if __name__ == "__main__":
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument("decomp",type=Path)
    args=cli.parse_args()
    source=(args.decomp/"src/main_loop/ord_tbl.c").read_text()
    outputs=[]
    with TemporaryDirectory() as tmp:
        for variant in (source,adapt(source)):
            body=re.sub(r'^#include "[^"]+"','',variant,flags=re.M)
            code=MOCKS+body.replace('extern struct\n{','struct\n{',1)+FIXTURE
            path=Path(tmp)/"queue.c"
            path.write_text(code)
            exe=path.with_suffix("")
            subprocess.run([os.environ.get("CC","cc"),"-std=c11","-O2",str(path),"-o",str(exe)],check=True)
            outputs.append(subprocess.check_output([str(exe)]))
    assert outputs[0]==outputs[1]
    print("320 passes matched callback order and every restored sentinel, including mid-walk insertions")
