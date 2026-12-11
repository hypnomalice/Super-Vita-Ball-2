"""Tag paper-fragment models without changing their culling or deferred order."""
from pathlib import Path
import argparse

def adapt_effect(source):
    marker='void effect_paperfrag_disp(struct Effect *effect)\n{'
    if source.count(marker)!=1:raise ValueError('Review confetti display boundary')
    return source.replace(marker,'''extern void smbita_gxm_particle_register(const void *) __attribute__((weak));
'''+marker+'\n    if(smbita_gxm_particle_register) smbita_gxm_particle_register(effect->model);',1)

def adapt_avdisp(source):
    begin=source.index('static struct GMAShape *draw_shape(')
    end=source.index('/* ---- deformable',begin)
    prefix,source,suffix=source[:begin],source[begin:end],source[end:]
    marker='    int textured = bind_shape_material(model, shape, &col);'
    if source.count(marker)!=1:raise ValueError('Review static shape boundary')
    source=source.replace(marker,'''    extern int smbita_gxm_particle_registered(const void *) __attribute__((weak));
    extern void smbita_gx_particle_hint(int);
    smbita_gx_particle_hint(smbita_gxm_particle_registered ? smbita_gxm_particle_registered(model) : 0);
'''+marker,1)
    marker='    return (struct GMAShape *)dl;'
    if source.count(marker)!=1:raise ValueError('Review static shape return')
    return prefix+source.replace(marker,'    smbita_gx_particle_hint(0);\n'+marker,1)+suffix

CORE=r'''
unsigned g_smbita_particle_hint;
void smbita_gx_particle_hint(int on) {
    if(g_smbita_particle_hint==(unsigned)!!on)return;
    if(g_core) gx_flush_pending(g_core);
    g_smbita_particle_hint=!!on;
}
'''

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('out',type=Path);a=p.parse_args()
    a.out.parent.mkdir(parents=True,exist_ok=True);a.out.write_text(adapt_effect(a.source.read_text()))
