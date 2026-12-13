"""Reuse proven blank native-readback fallbacks with independent ownership."""
HELPER=r'''
extern int smbita_gxm_readback_unavailable(void) __attribute__((weak));
extern int smbita_gxm_expanded_efb_formats(void) __attribute__((weak));
extern unsigned smbita_gxm_texture_revision(void *) __attribute__((weak));
static const unsigned char s_smbita_capture_zero[4096];
static int smbita_copy_zero_format(int cf) {
    switch (cf) {
        case 4: case 0x20: case 0x28: case 0x2C: case 0x39: return 1;
        default: return 0;
    }
}

/* FNV-1a over n zero bytes is the offset basis times prime**n modulo 2^64. */
static uint64_t smbita_copy_zero_hash(uint32_t n) {
    uint64_t h=0xcbf29ce484222325ull, prime=0x100000001b3ull;
    for(;n;n>>=1) {
        if(n&1) h*=prime;
        prime*=prime;
    }
    return h;
}

/* Use the existing encoder for at most four distinct tiles. The opaque
 * black interior and transparent padding differ for RGB5A3 and RGBA8.
 * Intensity formats also use the encoder's luma offset. */
static void smbita_copy_blank_tiles(int e,int w,int h,int cf) {
    int tw,th;
    tex_fmt_bpp(cf,&tw,&th);
    int rem_w=w%tw, rem_h=h%th;
    uint8_t rgba[8*8*4]={0};
    uint8_t (*tile)[64]=s_tc[e].blank_tiles;
    for(unsigned i=3;i<sizeof rgba;i+=4) rgba[i]=255;
    tex_encode(tile[0],rgba,tw,th,cf);
    if(rem_w) tex_encode(tile[1],rgba,rem_w,th,cf);
    if(rem_h) tex_encode(tile[2],rgba,tw,rem_h,cf);
    if(rem_w && rem_h) tex_encode(tile[3],rgba,rem_w,rem_h,cf);
}
static int smbita_copy_blank_bytes(int e,void *image,int w,int h,int cf,int write) {
    unsigned char *bytes=image;
    if(smbita_copy_zero_format(cf)) {
        size_t n=tex_level_bytes(w,h,cf);
        if(write) { memset(bytes,0,n); return 1; }
        while(n) {
            size_t chunk=n<sizeof s_smbita_capture_zero?n:sizeof s_smbita_capture_zero;
            if(memcmp(bytes,s_smbita_capture_zero,chunk)) return 0;
            bytes+=chunk;
            n-=chunk;
        }
        return 1;
    }
    int tw,th;
    int tile_bytes=tex_fmt_bpp(cf,&tw,&th)==32?64:32;
    for(int y=0;y<h;y+=th) {
        int row=y+th>h?2:0;
        for(int x=0;x<w;x+=tw,bytes+=tile_bytes) {
            const uint8_t *expected=s_tc[e].blank_tiles[row+(x+tw>w)];
            if(write) memcpy(bytes,expected,tile_bytes);
            else if(memcmp(bytes,expected,tile_bytes)) return 0;
        }
    }
    return 1;
}
static int smbita_copy_contents_valid(int e,const void *image) {
    if(s_tc[e].empty_capture)
        return smbita_copy_blank_bytes(e,(void *)image,s_tc[e].w,s_tc[e].h,s_tc[e].copy_fmt,0);
    return tex_hash((const uint8_t *)image,s_tc[e].bytes)==s_tc[e].hash;
}
/* Keep one independently owned texture per existing registry entry. Sharing
 * a handle would alias sampler updates and destruction; no refcount/lifetime
 * changes are needed to eliminate repeated image allocation and upload. */
static int smbita_copy_empty_capture(void *dest,int W,int H,int dw,int dh,int cf) {
    if(s_copy_cpu_resample!=0 || dw<1 || dh<1 ||
       !smbita_gxm_readback_unavailable || !smbita_gxm_readback_unavailable() || !smbita_gxm_texture_revision) return 0;
    int expanded=!smbita_gxm_expanded_efb_formats || smbita_gxm_expanded_efb_formats();
    if(!expanded && !((cf==0x20 && dw<=64 && dh<=64) ||
                      (cf==4 && dw<=320 && dh<=224) ||
                      (cf==0x28 && dw<=128 && dh<=128))) return 0;
    /* Main Game render-mode and private effect buffers fit inside these
     * bounds. Select only formats audited against tex_encode. */
    if(dw>640 || dh>480) return 0;
    switch(cf) {
        case 0: case 1: case 4: case 5: case 6:
        case 0x20: case 0x28: case 0x2C: case 0x39: break;
        default: return 0;
    }
    uint32_t bytes=tex_level_bytes(dw,dh,cf);
    tc_land_overlaps(dest,bytes);
    int e=tc_slot(dest);
    int fmt=tex_copy_sample_fmt(cf);
    /* Match the ordinary copy's refresh of an already initialized sampler,
     * provided its decoder fits inside these bytes. */
    if(s_tc[e].up_fmt>=0 && s_tc[e].up_w==dw && s_tc[e].up_h==dh &&
       tex_level_bytes(dw,dh,s_tc[e].up_fmt)<=bytes) fmt=s_tc[e].up_fmt;
    int same_layout=s_tc[e].empty_capture && s_tc[e].copy_fmt==cf &&
                    s_tc[e].w==dw && s_tc[e].h==dh;
    /* Bonus glass captures crop to a projected rectangle. A natural RGB565
     * blank is opaque black at every UV, so its existing backing image can
     * serve another logical size. GXTexObj still gets the requested size.
     * Reinterpreted samplers and other formats require the original size. */
    int resize_black=expanded && cf==4 && fmt==4;
    int reuse=s_tc[e].empty_capture && s_tc[e].tex && s_tc[e].copy_fmt==cf &&
              s_tc[e].up_fmt==fmt &&
              (resize_black || (s_tc[e].up_w==dw && s_tc[e].up_h==dh));
    /* The raw write is required even for a cache hit. Keep the original
     * content check for CPU writes between GXCopyTex and GXInitTexObj. */
    if(!same_layout && !smbita_copy_zero_format(cf)) smbita_copy_blank_tiles(e,dw,dh,cf);
    smbita_copy_blank_bytes(e,dest,dw,dh,cf,1);
    uint64_t hash=same_layout?s_tc[e].hash:
        smbita_copy_zero_format(cf)?smbita_copy_zero_hash(bytes):tex_hash(dest,bytes);
    s_tc[e].ptr=dest;s_tc[e].bytes=bytes;s_tc[e].w=dw;s_tc[e].h=dh;
    s_tc[e].copy_fmt=cf;s_tc[e].stamp=++s_tc_stamp;
    s_tc[e].hash=hash;
    if(!reuse) {
        unsigned before=smbita_gxm_texture_revision(s_tc[e].tex);
        s_tc[e].up_fmt=-1;
        tc_upload(e,fmt,dw,dh,0,0);
        s_tc[e].empty_capture=s_tc[e].tex && s_tc[e].up_fmt==fmt &&
            smbita_gxm_texture_revision(s_tc[e].tex)!=before;
    } else {
        s_tc[e].up_w=dw;
        s_tc[e].up_h=dh;
        g_gpu->tex_wrap(s_tc[e].tex,0,0); /* original copy resets clamp */
    }
#ifdef __vita__
    smbita_load_prof_efb_fallback((unsigned)W*(unsigned)H,(unsigned)dw*(unsigned)dh);
#endif
    return 1;
}
'''

def adapt(source):
    marker='    uint64_t pending;       /* async copy'
    if source.count(marker)!=1:raise ValueError('Review EFB registry entry')
    source=source.replace(marker,'    unsigned empty_capture;\n    uint8_t blank_tiles[4][64];\n'+marker,1)
    marker='        g_gpu->tex_image(&s_tc[e].tex, rgba, w, h);'
    if source.count(marker)!=1:raise ValueError('Review EFB image ownership')
    source=source.replace(marker,'        s_tc[e].empty_capture=0;\n'+marker,1)
    marker='        rgba = gx_decode_texture(s_tc[e].ptr, w, h, (uint32_t)fmt);'
    if source.count(marker)!=1:raise ValueError('Review EFB decode allocation')
    source=source.replace(marker,marker+'\n        if(!rgba) return;',1)
    source=source.replace('    s_tc[oldest].up_fmt = -1;', '    s_tc[oldest].empty_capture=0;\n    s_tc[oldest].up_fmt = -1;',1)
    branch='    if (tex_hash((const uint8_t*)image, s_tc[e].bytes) != s_tc[e].hash) {'
    if source.count(branch)!=1:raise ValueError('Review EFB object content check')
    source=source.replace(branch,'    if (!smbita_copy_contents_valid(e,image)) {',1)
    marker='static int texcopy_init_obj(GXTexObj* obj, void* image, uint16_t w, uint16_t h,\n                            int fmt, int wrapS, int wrapT, uint8_t mipmap) {'
    if source.count(marker)!=1:raise ValueError('Review EFB object definition')
    # Validation calls the encoder through a forward declaration. The copy
    # helper also needs tc_slot/overlap routines declared further below.
    before,copy=HELPER.split('/* Keep one independently',1)
    source=source.replace(marker,'static void tex_encode(uint8_t *,const uint8_t *,int,int,int);\n'+before+'\n'+marker,1)
    marker='static void GXCopyTex_impl(void* dest, uint8_t clear);'
    if source.count(marker)!=1:raise ValueError('Review copy implementation boundary')
    source=source.replace(marker,'/* Keep one independently'+copy+'\n'+marker,1)
    marker='    if (H < 1) H = 1;'
    if source.count(marker)!=1:raise ValueError('Review copy rectangle boundary')
    source=source.replace(marker,marker+'\n    if(smbita_copy_empty_capture(dest,W,H,dw,dh,cf)) goto clear;',1)
    # Every ordinary encoded/async copy invalidates the blank proof.
    marker='    s_tc[e].ptr = dest;'
    if source.count(marker)!=2:raise ValueError('Review EFB ordinary copy writers')
    source=source.replace(marker,'    s_tc[e].empty_capture=0;\n'+marker)
    marker='/* ================ texgen/fog/texcopy block end ================== */'
    if source.count(marker)!=1:raise ValueError('Review private blank capture boundary')
    source=source.replace(marker,r'''
/* These two stage-owned buffers are only written by the Whale capture passes.
 * Verify the exact registry slot and sampler on every use so an evicted
 * texture takes the original copy/init path. Keep the original EFB clear. */
int smbita_repeat_whale_blank(GXTexObj *obj, void *dest, unsigned w, unsigned h, unsigned cf) {
    GxCore *gl = g_core;
    if (!gl || !obj || !dest || s_copy_cpu_resample != 0 || !smbita_gxm_readback_unavailable ||
        !smbita_gxm_readback_unavailable() || obj->tex_id < TC_ID_BASE) return 0;
    unsigned e = obj->tex_id - TC_ID_BASE;
    if (e >= TEXCOPY_MAX || obj->image_data != dest || s_tc[e].ptr != dest ||
        s_tc[e].pending || !s_tc[e].empty_capture || !s_tc[e].tex ||
        s_tc[e].copy_fmt != (int)cf || s_tc[e].w != (int)w || s_tc[e].h != (int)h ||
        obj->width != w || obj->height != h || s_tc[e].up_fmt != (int)obj->format ||
        s_tc[e].up_w != (int)w || s_tc[e].up_h != (int)h) return 0;
    s_tc[e].stamp = ++s_tc_stamp;
    gx_flush_pending(gl);
    int box[4];
    pc_efb_rect_to_gl(0, 0, w, h, &box[0], &box[1], &box[2], &box[3]);
    if (box[2] < 1) box[2] = 1;
    if (box[3] < 1) box[3] = 1;
    g_gpu->clear(box, s_copy_clear_rgba, s_copy_clear_z, 1);
    return 1;
}

'''+marker,1)
    return source

REPEAT_EFFECT = r'''
/* Repeat a stage-owned blank copy without rewriting identical CPU bytes.
 * The source rectangle and clear flag come from the original GX commands. */
__attribute__((no_profile_instrument_function))
int smbita_repeat_effect_blank(GXTexObj *obj, void *dest, int clear) {
    GxCore *gl = g_core;
    if (!gl || !obj || !dest || !s_cp_w || !s_cp_h || !s_cp_dw || !s_cp_dh ||
        s_copy_cpu_resample != 0 || !smbita_gxm_readback_unavailable ||
        !smbita_gxm_readback_unavailable() || obj->tex_id < TC_ID_BASE) return 0;
    const unsigned e = obj->tex_id - TC_ID_BASE;
    const int w = s_cp_dw, h = s_cp_dh, cf = s_cp_fmt;
    if (e >= TEXCOPY_MAX || obj->image_data != dest || s_tc[e].ptr != dest ||
        s_tc[e].pending || !s_tc[e].empty_capture || !s_tc[e].tex ||
        s_tc[e].copy_fmt != cf || s_tc[e].w != w || s_tc[e].h != h ||
        obj->width != w || obj->height != h || s_tc[e].up_fmt != (int)obj->format ||
        s_tc[e].up_w != w || s_tc[e].up_h != h) return 0;
    s_tc[e].stamp = ++s_tc_stamp;
    gx_flush_pending(gl);
    int box[4];
    pc_efb_rect_to_gl(s_cp_l, s_cp_t, s_cp_w, s_cp_h, &box[0], &box[1], &box[2], &box[3]);
    if (box[2] < 1) box[2] = 1;
    if (box[3] < 1) box[3] = 1;
    if (clear) g_gpu->clear(box, s_copy_clear_rgba, s_copy_clear_z, 1);
#ifdef __vita__
    smbita_load_prof_efb_fallback((unsigned)box[2]*(unsigned)box[3], (unsigned)w*(unsigned)h);
#endif
    return 1;
}
'''
