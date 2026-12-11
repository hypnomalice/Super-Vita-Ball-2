"""Flush the current GX batch before reserving existing GXM ring space."""
CORE=r'''
extern float *smbita_gxm_stream_reserve(unsigned) __attribute__((weak));
float *smbita_gx_dynamic_alloc(unsigned count) {
    GxCore *gl=g_core;
    if(!gl || !count || count>MAX_BATCH_VERTS || s_dl_batch || s_dl_ext_verts ||
       !s_gx.mode || gl->ui_tev || gl->projection_type!=0 || !smbita_gxm_stream_reserve) return NULL;
    gx_flush_pending(gl);
    return smbita_gxm_stream_reserve(count);
}
'''

def adapt(source):
    return source+CORE
