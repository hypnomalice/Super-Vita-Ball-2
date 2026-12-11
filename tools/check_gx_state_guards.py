#!/usr/bin/env python3
"""Compare actual GX setter functions and their deferred draws under sanitizers."""
import argparse
import re
from pathlib import Path

from adapt_gx_state_guards import adapt, function_span
from check_cached_draws import compile_run, check_batches, check_lifetime


def check_state(folder, upstream, native=False):
    text = (upstream / 'src/render/gx_core.c').read_text()
    guarded = adapt(text)
    baseline = guarded if native else text
    if native:
        from adapt_native_materials import CORE_STAGE
        guarded += '\n' + CORE_STAGE
    names = ['gxfx_touch', 'gxfx_enter', 'gxfx_leave', 'gxfx_color4',
             'gxfx_tev_order', 'gxfx_tev_cin', 'gxfx_tev_ain', 'gxfx_tev_op',
             'GXSetChanMatColor', 'GXSetChanAmbColor', 'GXSetChanCtrl',
             'gxfx_kcolor', 'gxfx_tev_reg', 'gxfx_ksel', 'gxfx_load_nrm',
             'gxfx_num_stages', 'GXSetTevColor', 'gx_ui_tev_disable',
             'gxind_reset', 'gxfx_swap_mode', 'gxfx_set_tev_op_inputs']
    state_start = text.index('static struct {\n    int mode;')
    state_end = text.index('} s_gx;', state_start) + len('} s_gx;')
    state = text[state_start:state_end].replace('static struct {', 'typedef struct {', 1)
    state = state.replace('} s_gx;', '} State;')
    code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef float Mtx[3][4];
typedef struct { uint8_t r,g,b,a; } GXColor;
typedef struct { float pos[3],dir[3],a[3],k[3]; uint8_t color[4]; } GxfxLight;
typedef struct { int ui_tev; float tev_c0[4],tev_c1[4]; unsigned n,ids[64]; } Core;
''' + state + r'''
typedef struct { State state; float c0[4],c1[4]; int ui; unsigned id; } Draw;
static Draw reference[20000],actual[20000];
static unsigned reference_n,actual_n,reference_flushes,actual_flushes;
static State ref_state,opt_state;
static Core ref_core_value,opt_core_value;
static Core *ref_core=&ref_core_value,*opt_core=&opt_core_value;
static void flush(Core *c,State *s,Draw *draws,unsigned *count,unsigned *flushes) {
    ++*flushes;
    for (unsigned i=0;i<c->n;++i) {
        assert(*count<20000);
        Draw *d=&draws[(*count)++]; memset(d,0,sizeof *d);
        d->state=*s; d->state.dirty=0;
        memcpy(d->c0,c->tev_c0,sizeof d->c0); memcpy(d->c1,c->tev_c1,sizeof d->c1);
        d->ui=c->ui_tev; d->id=c->ids[i];
    }
    c->n=0;
}
static void ref_flush(Core *c) {flush(c,&ref_state,reference,&reference_n,&reference_flushes);}
static void opt_flush(Core *c) {flush(c,&opt_state,actual,&actual_n,&actual_flushes);}
'''
    for prefix, source in [('ref', baseline), ('opt', guarded)]:
        selected = []
        extra_prefix = ''
        if prefix == 'opt' or native:
            selected.append('unsigned g_smbita_gx_state_skips;')
            selected.append('unsigned g_smbita_material_packets;')
            a = source.index('static int smbita_gx_configured(void) {')
            b = source.index('static void gxfx_touch(', a)
            extra_prefix = source[a:b]
        # Prototypes make extraction independent of upstream function order.
        functions = []
        extra_names = ['smbita_gx_tev_stage'] if native and prefix == 'opt' else []
        for name in names + extra_names:
            start, begin, end = function_span(source, name)
            functions.append(source[start:end])
        selected.extend(f[:f.index('{')].strip() + ';' for f in functions)
        selected.append(extra_prefix)
        selected.extend(functions)
        block = '\n'.join(selected)
        renames = names + extra_names + (['smbita_gx_configured', 'smbita_gx_material_begin'] if prefix == 'opt' or native else [])
        for name in renames:
            block = re.sub(r'\b' + name + r'\b', prefix + '_' + name, block)
        block = re.sub(r'\bs_gx\b', prefix + '_state', block)
        block = re.sub(r'\bg_core\b', prefix + '_core', block)
        block = re.sub(r'\bgx_flush_pending\b', prefix + '_flush', block)
        code += block + '\n'
    code += r'''
#define BOTH(name,...) do { ref_##name(__VA_ARGS__); opt_##name(__VA_ARGS__); } while(0)
static unsigned logical_draws;
static void draw(void) {
    assert(ref_core->n<64 && opt_core->n<64);
    ref_core->ids[ref_core->n++]=logical_draws;
    opt_core->ids[opt_core->n++]=logical_draws++;
    if (ref_core->n==64) ref_flush(ref_core);
    if (opt_core->n==64) opt_flush(opt_core);
}
static void material(unsigned i) {
    ref_gx_ui_tev_disable(); opt_smbita_gx_material_begin();
    GXColor c={30,60,120,(uint8_t)(i%7?255:128)};
    BOTH(GXSetChanCtrl,4,0,0,1,0,0,2);
    BOTH(GXSetChanMatColor,4,c);
    BOTH(gxfx_tev_order,0,0,1,4);
    BOTH(gxfx_tev_cin,0,15,8,10,15);
    BOTH(gxfx_tev_ain,0,7,4,5,7);
    ref_gxfx_tev_op(ref_state.cop,0,0,0,0,1,0);
    opt_gxfx_tev_op(opt_state.cop,0,0,0,0,1,0);
    ref_gxfx_tev_op(ref_state.aop,0,0,0,0,1,0);
    opt_gxfx_tev_op(opt_state.aop,0,0,0,0,1,0);
    BOTH(gxfx_num_stages,1);
    draw();
}
int main(void) {
    for (unsigned i=0;i<1500;++i) {
        if (i%100==0) {
            ref_flush(ref_core); opt_flush(opt_core);
            ref_state.ind_n=opt_state.ind_n=1;
            ref_state.tev_ind[0][1]=opt_state.tev_ind[0][1]=3;
            BOTH(gxfx_swap_mode,0,1,2);
        }
        material(i);
        if (i%4==0) {
            GXColor c={(uint8_t)i,30,50,255};
            BOTH(GXSetTevColor,1,c); draw();
        }
        if (i%3==0) {
            BOTH(gxfx_tev_order,1,255,255,255);
            BOTH(gxfx_tev_cin,1,15,15,15,(int)(i%4));
            BOTH(gxfx_tev_ain,1,7,7,7,(int)(i%4));
            GXColor k={50,100,(uint8_t)i,255};
            BOTH(gxfx_kcolor,0,k); BOTH(gxfx_tev_reg,2,k); BOTH(gxfx_ksel,1,i%16,i%2);
            BOTH(GXSetChanAmbColor,2,k); BOTH(GXSetChanAmbColor,0,k);
            BOTH(GXSetChanCtrl,4,1,i%2,0,0x105,2,1);
            Mtx m={{1,0,0,0},{0,1,0,0},{0,0,1,0}}; m[0][3]=i;
            BOTH(gxfx_load_nrm,m,0); BOTH(gxfx_load_nrm,m,0);
            draw();
        }
        BOTH(gxfx_tev_cin,-1,0,0,0,0); BOTH(gxfx_tev_ain,16,0,0,0,0);
        BOTH(GXSetChanCtrl,1,0,0,0,0,0,0); /* original mode side effect is retained */
    }
    ref_flush(ref_core); opt_flush(opt_core);
    assert(reference_n==logical_draws && actual_n==logical_draws);
    for (unsigned i=0;i<logical_draws;++i) assert(!memcmp(reference+i,actual+i,sizeof(Draw)));
    assert(g_smbita_gx_state_skips>1000 && actual_flushes<reference_flushes);
    printf("GX state guards: %u deferred draws identical, %u redundant writes skipped, flush requests %u -> %u\n",
        logical_draws,g_smbita_gx_state_skips,reference_flushes,actual_flushes);
}
'''
    if native:
        code = code.replace('ref_gx_ui_tev_disable(); opt_smbita_gx_material_begin();',
                            'ref_smbita_gx_material_begin(); opt_smbita_gx_material_begin();')
        start = code.index('    BOTH(gxfx_tev_order,0,0,1,4);')
        end = code.index('    BOTH(gxfx_num_stages,1);', start)
        reference = '''    ref_gxfx_tev_order(0,0,1,4);
    ref_gxfx_tev_cin(0,15,8,10,15); ref_gxfx_tev_ain(0,7,4,5,7);
    ref_gxfx_tev_op(ref_state.cop,0,0,0,0,1,0);
    ref_gxfx_tev_op(ref_state.aop,0,0,0,0,1,0);
    const int ci[4]={15,8,10,15}, ai[4]={7,4,5,7}, op[4]={0,0,0,1};
    opt_smbita_gx_tev_stage(0,0,1,ci,ai,op,op);
'''
        code = code[:start] + reference + code[end:]
    compile_run(folder, 'native-state' if native else 'state-guards', code)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('upstream', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    check_state(args.output, args.upstream)
    check_batches(args.output, args.upstream)
    check_lifetime(args.output)
