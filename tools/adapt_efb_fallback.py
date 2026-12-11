"""Avoid area-filtering an image whose readback has already failed."""
from adapt_gx_state_guards import function_span

HELPER=r'''
/* The legacy failed-readback path zeros every source pixel, then converts and
 * box-filters it. Its result is exactly RGB=0,A=255 for colour AND depth.
 * Generate that same destination directly. Successful readbacks are untouched.
 * Keep the original source allocation/failure behavior and all copy/clear/
 * texture-registration operations at their original boundaries. */
static void smbita_efb_empty_image(uint8_t *img,int dw,int dh,int W,int H) {
    size_t pixels=(size_t)dw*(size_t)dh;
    memset(img,0,pixels*4u);
    for(size_t i=0;i<pixels;++i) img[i*4u+3u]=255;
#ifdef __vita__
    smbita_load_prof_efb_fallback((unsigned)W*(unsigned)H,(unsigned)pixels);
#else
    (void)W;(void)H;
#endif
}
'''

def adapt(source):
    a,_,b=function_span(source,'GXCopyTex')
    body=source[a:b]
    call='    GXCopyTex_impl(dest, clear);'
    if body.count(call)!=1:raise ValueError('Review EFB-copy timing boundary')
    body=body.replace(call,'''#ifdef __vita__
    uint64_t smbita_copy_started=smbita_load_prof_start();
#endif
'''+call+'''
#ifdef __vita__
    smbita_load_prof_end(LOAD_EFB_COPY,smbita_copy_started);
#endif''',1)
    source=source[:a]+body+source[b:]
    marker='static int copy_cpu_resample('
    if source.count(marker)!=1:raise ValueError('Review EFB resampling function')
    for z,ptr,old in (
        (1,'d','            memset(d, 0, (size_t)W * H * sizeof(float));'),
        (0,'src','            memset(src, 0, (size_t)W * H * 4);'),
    ):
        branch=f'        if (!g_gpu->read_pixels(x0, y0, W, H, {z}, {ptr}))\n'+old
        if source.count(branch)!=1:raise ValueError('Review failed EFB readback branch')
        source=source.replace(branch,f'''        if (!g_gpu->read_pixels(x0, y0, W, H, {z}, {ptr})) {{
            free(src);
            smbita_efb_empty_image(img,dw,dh,W,H);
            return 1;
        }}''',1)
    source=source.replace(marker,HELPER+'\n'+marker,1)
    return '#ifdef __vita__\n#include "vita_load_prof.h"\n#endif\n'+source
