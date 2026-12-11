"""Use optional exact GPU-ready data at initial texture creation, never updates."""
def adapt(source):
    marker='    rgba = gx_decode_texture(data, w, h, fmt);'
    if source.count(marker)!=1:raise ValueError('Review texture factory boundary')
    source=source.replace('static void* core_create_handle(','''extern void *smbita_gxm_prepared_texture(const void *,unsigned,unsigned,unsigned,int,int,int) __attribute__((weak));
static void* core_create_handle(''',1)
    return source.replace(marker,'''    handle=smbita_gxm_prepared_texture ? smbita_gxm_prepared_texture(data,w,h,fmt,wrapS,wrapT,mipmap) : NULL;
    if(!handle) {
'''+marker,1).replace('    free(rgba);\n    PERF_END(tc0, PERF_T_TEXCREATE);','    free(rgba);\n    }\n    PERF_END(tc0, PERF_T_TEXCREATE);',1)
