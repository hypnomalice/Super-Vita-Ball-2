"""Emit fresh deformable vertices directly; preserve the scalar fallback."""
from adapt_gx_state_guards import function_span

# The physical UI/actors test regressed the complete actor region by ~1.3 ms.
# Keep the bounded experiment testable; production uses the measured CPU bulk
# emitter and its normal batched memcpy into GPU memory.
DIRECT_STREAM = False

HELPERS=r'''
extern float *smbita_gx_dynamic_alloc(unsigned) __attribute__((weak));
extern int smbita_gx_dl_replay(int,int,const float *,int) __attribute__((weak));
static void smbita_deform_color(float *dst,const u8 *color) {
    for(unsigned j=0;j<4;++j) {
        u8 value=s_post_in_tev ? color[j] : post_color_u8((float)color[j],(int)j);
        dst[6+j]=(float)value/255.0f;
    }
}
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
static inline void smbita_deform_f32(float *dst, const float *src, const struct DrawColor *col,
                                    const float *fixed, int textured) {
#ifdef __ARM_NEON
    const float32x4_t tail = vld1q_f32(src + 4);
    float local[16];
    if (col->useVtxColor) {
        smbita_deform_color(local, (const u8 *)src + 0x30);
        fixed = local;
    }
    const float32x4_t rgba = vld1q_f32(fixed + 6);
    const float32x2_t uv = textured ? vget_high_f32(tail) : vdup_n_f32(-1.0f);
    vst1q_f32(dst, vld1q_f32(src));
    vst1q_f32(dst + 4, vcombine_f32(vget_low_f32(tail), vget_low_f32(rgba)));
    vst1q_f32(dst + 8, vcombine_f32(vget_high_f32(rgba), uv));
    vst1q_f32(dst + 12, vdupq_n_f32(0.0f));
#else
    memcpy(dst, src, 6 * sizeof(float));
    if (col->useVtxColor) smbita_deform_color(dst, (const u8 *)src + 0x30);
    else memcpy(dst + 6, fixed + 6, 4 * sizeof(float));
    dst[10] = textured ? src[6] : -1.0f;
    dst[11] = textured ? src[7] : -1.0f;
    dst[12] = dst[13] = dst[14] = dst[15] = 0.0f;
#endif
}
/* Validate/count immutable strip topology before reserving GPU-ring space.
 * Animation vertices are always read afresh; only the existing slot lifetime
 * owns the output. Invalid/oversized streams retain the CPU/scalar path. */
static unsigned smbita_deform_stream_count(const void *indices,u32 entries,int compressed) {
    unsigned at=0,total=0;
    while(at<entries) {
        unsigned count=compressed ? rd_u16((const u8 *)indices+at*2) : ((const u32 *)indices)[at];
        ++at;
        if(!count || count>entries-at || count>65535u) return 0;
        unsigned extra=total ? ((total&1u)?3u:2u) : 0;
        if(count>16384u || total>16384u-count || extra>16384u-total-count) return 0;
        total+=extra+count;at+=count;
    }
    return total;
}
static int smbita_deform_stream(const void *indices,u32 entries,const u8 *vtxBase,
                                const struct DrawColor *col,int emitTex,int compressed) {
    if(!smbita_gx_dynamic_alloc || !smbita_gx_dl_replay) return 0;
    unsigned total=smbita_deform_stream_count(indices,entries,compressed);
    if(!total) return 0;
    float *stream=smbita_gx_dynamic_alloc(total);
    if(!stream) return 0;
    float fixed[16];const u8 material[4]={col->r,col->g,col->b,col->a};
    if(!col->useVtxColor) smbita_deform_color(fixed,material);
    unsigned at=0,out=0;
    while(at<entries) {
        unsigned count=compressed ? rd_u16((const u8 *)indices+at*2) : ((const u32 *)indices)[at];++at;
        float *duplicate=NULL;
        if(out) {
            unsigned copies=(out&1u)?2u:1u;
            const float *last=stream+(out-1u)*16u;
            for(unsigned i=0;i<copies;++i) {memcpy(stream+out*16u,last,64);++out;}
            duplicate=stream+out*16u;++out;
        }
        float *first=stream+out*16u;
        for(unsigned i=0;i<count;++i,++at,++out) {
            unsigned offset=compressed ? rd_u16((const u8 *)indices+at*2) : ((const u32 *)indices)[at];
            const u8 *vp=vtxBase+offset;float *v=stream+out*16u;
            if(compressed) {
                v[0]=rd_s16(vp)*POS_S16_SCALE;v[1]=rd_s16(vp+2)*POS_S16_SCALE;v[2]=rd_s16(vp+4)*POS_S16_SCALE;
                v[3]=rd_s16(vp+6)*NRM_S16_SCALE;v[4]=rd_s16(vp+8)*NRM_S16_SCALE;v[5]=rd_s16(vp+10)*NRM_S16_SCALE;
                v[10]=emitTex ? rd_s16(vp+12)*TEX_S16_SCALE : -1.0f;
                v[11]=emitTex ? rd_s16(vp+14)*TEX_S16_SCALE : -1.0f;
            } else {
                const float *f=(const float *)vp;memcpy(v,f,6*sizeof(float));
                v[10]=emitTex ? f[6] : -1.0f;v[11]=emitTex ? f[7] : -1.0f;
            }
            if(col->useVtxColor) smbita_deform_color(v,vp+(compressed?0x18:0x30));
            else memcpy(v+6,fixed+6,4*sizeof(float));
            v[12]=v[13]=v[14]=v[15]=0;
        }
        if(duplicate)memcpy(duplicate,first,64);
    }
    /* The prepass and emitter use the exact same strip-parity rule. */
    return smbita_gx_dl_replay(0x98,emitTex,stream,(int)out);
}
'''

def adapt(source):
    for name,fmt in (('emit_indexed_f32',False),('emit_indexed_s16',True)):
        a,_,b=function_span(source,name);body=source[a:b]
        marker='    while (p < end) {' if fmt else '    while (w < end) {'
        if body.count(marker)!=1:raise ValueError('Review indexed stream boundary '+name)
        index='stream' if fmt else 'w'
        if DIRECT_STREAM:
            body=body.replace(marker,f'    if(smbita_deform_stream({index},entries,vtxBase,col,emitTex,{int(fmt)})) return;\n\n'+marker,1)
        begin='        GXBegin(0x99, 1, (u16)count);' if fmt else '        GXBegin(0x98, 0, (u16)count);'
        if body.count(begin)!=1:raise ValueError('Review deformable begin '+name)
        body=body.replace(begin, '''#ifdef __vita__
        if (smbita_core0_audit && &smbita_lava_wave_active && smbita_lava_wave_active)
            smbita_lava_audit_decode(LAVA_VERT_INDEXED, count);
#endif
'''+begin, 1)
        vertex=r'''
        int duplicate=0;
        float *bulk=smbita_gx_dl_alloc((int)count,emitTex,&duplicate);
        if(bulk) {
            float *first=bulk;
            const u8 material[4]={col->r,col->g,col->b,col->a};
            float fixed_color[16];
            if(!col->useVtxColor) smbita_deform_color(fixed_color,material);
            for(v=0;v<count;++v,bulk+=16) {
'''
        if fmt:
            vertex+=r'''
                const u8 *vp=vtxBase+rd_u16(p); p+=2;
                bulk[0]=rd_s16(vp)*POS_S16_SCALE; bulk[1]=rd_s16(vp+2)*POS_S16_SCALE;
                bulk[2]=rd_s16(vp+4)*POS_S16_SCALE;
                bulk[3]=rd_s16(vp+6)*NRM_S16_SCALE; bulk[4]=rd_s16(vp+8)*NRM_S16_SCALE;
                bulk[5]=rd_s16(vp+10)*NRM_S16_SCALE;
                if(emitTex) {bulk[10]=rd_s16(vp+12)*TEX_S16_SCALE;bulk[11]=rd_s16(vp+14)*TEX_S16_SCALE;}
                else {bulk[10]=-1.0f;bulk[11]=-1.0f;}
                if(col->useVtxColor) smbita_deform_color(bulk,vp+0x18);
                else memcpy(bulk+6,fixed_color+6,4*sizeof(float));
                bulk[12]=bulk[13]=bulk[14]=bulk[15]=0.0f;
'''
        else:
            vertex+=r'''
                const float *vp=(const float *)(vtxBase+*w++);
                smbita_deform_f32(bulk, vp, col, fixed_color, emitTex);
'''
        vertex+=r'''
            }
            if(duplicate) memcpy(first-16,first,16*sizeof(float));
            GXEnd();
            continue;
        }
'''
        body=body.replace(begin,begin+'\n'+vertex,1)
        source=source[:a]+body+source[b:]
    pos=source.index('static void emit_indexed_f32(')
    return source[:pos]+HELPERS+'\n'+source[pos:]
