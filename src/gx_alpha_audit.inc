/* One bounded Stage 1 snapshot, published through the existing background
 * logger. No disk I/O, screenshots, inputs or state hashing on the draw path. */
static struct {
    unsigned stage_frames, count, captured, window_rows;
    char rows[96][768];
} alpha_audit;

static void alpha_audit_draw(const GxDrawCall *d, unsigned bound, unsigned opaque,
                            const uint8_t minimum[8], unsigned properties,
                            const SmbitaAlphaProof *proof, int strategy) {
    if (smbita_load_prof_disabled || alpha_audit.captured || alpha_audit.stage_frames!=90 ||
        !stage_probe.in_stage1 || alpha_audit.count>=96) return;
    unsigned legacy=smbita_gx_alpha_properties(d,bound,opaque);
    if(legacy&SMBITA_GX_ALPHA_PASSES) return;
    const GxDrawConsts *c=d->dc; const GxTevConsts *t=d->tc;
    SmbitaAlphaProof old_proof;
    smbita_gx_alpha_properties_min(d,bound,opaque,NULL,&old_proof);
    if(c->acmp[0]!=GX_GREATER || c->acmp[1]!=GX_LEQUAL || c->acmp[2]!=0 ||
       (c->acmp[3]&65535)!=0xff00) old_proof.reasons|=SMBITA_ALPHA_TEST_UNSUPPORTED;
    unsigned index=alpha_audit.count;
    char *row=alpha_audit.rows[index];
    int n=snprintf(row,768,"GXM alpha_audit frame=%u kept_index=%u verts=%d static=%d depth=%d/%d/%d blend=%d/%d/%d/%d acmp=%d/%d/%d refs=%04x tev_n=%d ind=%d old_reasons=%x old_range=%d/%d reasons=%x range=%d/%d properties=%u strategy=%d bound=%02x opaque=%02x tex_min=%u,%u,%u,%u,%u,%u,%u,%u",
        gxm.prof_frames,index,d->nverts,(uintptr_t)d->verts>=(uintptr_t)gxm.static_vbo.ptr &&
            (uintptr_t)d->verts<(uintptr_t)gxm.static_vbo.ptr+gxm.static_vbo_pos,
        gxm.depth_cmp,gxm.depth_func,gxm.depth_upd,gxm.blend_type,gxm.blend_src,gxm.blend_dst,gxm.blend_op,
        c->acmp[0],c->acmp[1],c->acmp[2],c->acmp[3]&65535,t->misc[0],t->misc[1],old_proof.reasons,old_proof.lo,old_proof.hi,proof->reasons,
        proof->lo,proof->hi,properties,strategy,bound,opaque,
        minimum[0],minimum[1],minimum[2],minimum[3],minimum[4],minimum[5],minimum[6],minimum[7]);
    if(n<=0 || n>=768) return;
    for(unsigned i=0;i<8;++i) if(bound&(1u<<i)) {
        const GxmTexture *tex=gxm.bound[i];
        int added=snprintf(row+n,768-(size_t)n," t%u=%u:%dx%d:%08x",i,
            (unsigned)tex->offset,tex->w,tex->h,tex->fmt);
        if(added<0 || added>=768-n) break;
        n+=added;
    }
    for(unsigned i=0;i<8 && i<(unsigned)t->misc[0];++i) {
        const int *a=t->ain[i],*op=t->aop[i],*o=t->ord[i];
        int added=snprintf(row+n,768-(size_t)n," s%u=%d,%d,%d,%d:%d,%d,%d,%d:%d,%d,%d,%x",
            i,a[0],a[1],a[2],a[3],op[0],op[1],op[2],op[3],o[0],o[1],o[2],o[3]);
        if(added<0 || added>=768-n) break;
        n+=added;
    }
    row[n]=0; ++alpha_audit.count;
}

static void alpha_audit_end_frame(void) {
    if(smbita_load_prof_disabled || alpha_audit.captured) return;
    if(stage_probe.active && stage_probe.in_stage1) ++alpha_audit.stage_frames;
    if(alpha_audit.stage_frames<=90) return;
    alpha_audit.captured=1;
    for(unsigned i=0;i<alpha_audit.count;++i)
        smbita_frame_log_submit(alpha_audit.rows[i],strlen(alpha_audit.rows[i]));
    alpha_audit.window_rows=alpha_audit.count;
}
