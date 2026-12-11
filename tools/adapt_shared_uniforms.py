"""Version frame-constant owners at mutations, not per-draw state hashes."""
from adapt_gx_state_guards import function_span

def adapt(source):
    source='unsigned g_smbita_projection_serial=1,g_smbita_lighting_serial=1,g_smbita_fog_serial=1;\n'+source
    owner='static GxDrawConsts s_dc;'
    if source.count(owner)!=1:raise ValueError('Review draw constant owner')
    source=source.replace(owner,owner+'\nconst GxDrawConsts *const g_smbita_core_draw_constants=&s_dc;',1)
    change='        s_smbita_matrices.valid |= 1u;'
    if source.count(change)!=1:raise ValueError('Review projection mutation')
    source=source.replace(change,change+'\n        ++g_smbita_projection_serial;',1)
    for name,serial in [('GXLoadLightObjImm','lighting'),('gxfx_defaults','lighting'),
                        ('gxfx_init_state','lighting'),('GXSetFog','fog'),('fn_80066520','fog')]:
        _,_,b=function_span(source,name)
        source=source[:b-1]+'    ++g_smbita_'+serial+'_serial;\n'+source[b-1:]
    return source
