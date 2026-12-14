#include "gxm_internal.h"

/* Optional 720x408 background pass. Included after the native clear helper.
 * Prefix/stage colour is copied at native resolution. Depth is sampled as
 * float throughout; it is never packed into an 8-bit colour channel. */
static int background_selfcheck(FILE *log);
static int world_selfcheck(FILE *log);

void background_select_resolution(unsigned tier) {
    if (!background.automatic) return;
    while (tier && !background.target[tier]) --tier;
    background.active_tier = tier;
    background.width = scene_sizes[tier][0];
    background.height = scene_sizes[tier][1];
    background.stride = (background.width + 63u) & ~63u;
}

static BackgroundSlot *background_active_slot(void) {
    unsigned tier = background.active_tier;
    return (tier ? background.alternate[tier - 1] : background.slot) + gxm.ring_slot;
}

static void background_free_buffers(void) {
    for (unsigned i = 0; i < DYN_RING_SLOTS; ++i) {
        BackgroundSlot *s = &background.slot[i];
        gpu_free(&s->prefix_color); gpu_free(&s->prefix_depth);
        gpu_free(&s->low_color); gpu_free(&s->low_depth);
    }
    for (unsigned i = 0; i < SCENE_TIERS; ++i) {
        if (background.target[i]) {
            sceGxmDestroyRenderTarget(background.target[i]);
            background.target[i] = NULL;
        }
    }
    background.active_tier = SCENE_720;
}

void background_shutdown(void) {
    background_free_buffers();
    /* The owner destroys the patcher before releasing registered raw GXP. */
    free(background.import_raw); background.import_raw = NULL;
    free(background.resolve_raw); background.resolve_raw = NULL;
    background.enabled = 0;
}

static int background_texture(SceGxmTexture *t, void *data, unsigned w, unsigned h,
                              unsigned stride, int depth) {
    int rc = sceGxmTextureInitLinearStrided(t, data,
        depth ? SCE_GXM_TEXTURE_FORMAT_F32_R : SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,
        w, h, stride * 4u);
    if (rc < 0) return 0;
    sceGxmTextureSetUAddrMode(t, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(t, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetMinFilter(t, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(t, SCE_GXM_TEXTURE_FILTER_POINT);
    return 1;
}

static int background_surface(BackgroundSlot *s) {
    if (background.whole_scene) {
        if (sceGxmColorSurfaceInit(&s->low_surface,SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
                SCE_GXM_COLOR_SURFACE_LINEAR,SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,background.width,background.height,background.stride,s->low_color.ptr)<0 ||
            sceGxmDepthStencilSurfaceInit(&s->low_ds,SCE_GXM_DEPTH_STENCIL_FORMAT_DF32,
                SCE_GXM_DEPTH_STENCIL_SURFACE_LINEAR,background.stride,s->low_depth.ptr,NULL)<0)
            return 0;
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&s->low_ds,1.0f);
        if (!background_texture(&s->low_tex,s->low_color.ptr,background.width,background.height,background.stride,0) ||
            !background_texture(&s->low_z,s->low_depth.ptr,background.width,background.height,background.stride,1)) return 0;
        sceGxmTextureSetMinFilter(&s->low_tex,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&s->low_tex,SCE_GXM_TEXTURE_FILTER_LINEAR);
        return 1;
    }
    if (sceGxmColorSurfaceInit(&s->prefix_surface, SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
            SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
            SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, FB_W, FB_H, FB_STRIDE, s->prefix_color.ptr) < 0 ||
        sceGxmColorSurfaceInit(&s->low_surface, SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
            SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
            SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, background.width, background.height, background.stride, s->low_color.ptr) < 0 ||
        sceGxmDepthStencilSurfaceInit(&s->prefix_ds, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32,
            SCE_GXM_DEPTH_STENCIL_SURFACE_LINEAR, FB_STRIDE, s->prefix_depth.ptr, NULL) < 0 ||
        sceGxmDepthStencilSurfaceInit(&s->low_ds, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32,
            SCE_GXM_DEPTH_STENCIL_SURFACE_LINEAR, background.stride, s->low_depth.ptr, NULL) < 0)
        return 0;
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&s->prefix_ds, 1.0f);
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&s->low_ds, 1.0f);
    if (!background_texture(&s->prefix_tex, s->prefix_color.ptr, FB_W, FB_H, FB_STRIDE, 0) ||
        !background_texture(&s->prefix_z, s->prefix_depth.ptr, FB_W, FB_H, FB_STRIDE, 1) ||
        !background_texture(&s->low_tex, s->low_color.ptr, background.width, background.height, background.stride, 0) ||
        !background_texture(&s->low_z, s->low_depth.ptr, background.width, background.height, background.stride, 1)) return 0;
    /* Background colour/coverage is premultiplied; filtering both together
     * avoids dark fringes around the low-resolution transparent edges. */
    sceGxmTextureSetMinFilter(&s->low_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&s->low_tex, SCE_GXM_TEXTURE_FILTER_LINEAR);
    return 1;
}

static int background_init(FILE *log) {
    if (!background.requested) return 0;
    if (!gxm.blit_vp_raw || !gxm.blit_vprog || !gxm.blit_u_uv) goto unavailable;
    static const char import_source[] =
        "void main(float2 uv:TEXCOORD0, uniform sampler2D z:TEXUNIT0,"
        " out half4 col:COLOR, out float depth:DEPTH) {"
        " col=half4(0.0h); depth=tex2D(z,uv).r; }\n";
    static const char resolve_source[] =
        "void main(float2 uv:TEXCOORD0, uniform sampler2D base:TEXUNIT0,"
        " uniform sampler2D baseZ:TEXUNIT1, uniform sampler2D bg:TEXUNIT2,"
        " uniform sampler2D bgZ:TEXUNIT3, uniform float use_bg,"
        " out half4 col:COLOR, out float depth:DEPTH) {"
        " half4 a=(half4)tex2D(base,uv); float za=tex2D(baseZ,uv).r;"
        " col=a; depth=za; if(use_bg>0.5f) {"
        " half4 b=(half4)tex2D(bg,uv); float zb=tex2D(bgZ,uv).r;"
        " if(b.a>0.0h && zb<=za) { col=b+a*(1.0h-b.a); depth=min(za,zb); } } }\n";
    static const char world_source[] =
        "void main(float2 uv:TEXCOORD0, uniform sampler2D world:TEXUNIT0,"
        " uniform sampler2D worldZ:TEXUNIT1, out half4 col:COLOR, out float depth:DEPTH) {"
        " col=(half4)tex2D(world,uv); depth=tex2D(worldZ,uv).r; }\n";
    if (!background.whole_scene) background.import_raw = smbita_cg_compile_or_load_precise(1,
        smbita_cg_hash_bytes(import_source, sizeof import_source - 1), import_source, log);
    const char *resolve = background.whole_scene ? world_source : resolve_source;
    background.resolve_raw = smbita_cg_compile_or_load_precise(1,
        smbita_cg_hash_bytes(resolve, strlen(resolve)), resolve, log);
    if ((!background.whole_scene && (!background.import_raw ||
            !sceGxmProgramIsDepthReplaceUsed(background.import_raw))) || !background.resolve_raw ||
        !sceGxmProgramIsDepthReplaceUsed(background.resolve_raw)) goto unavailable;
    if (!background.whole_scene &&
        (sceGxmShaderPatcherRegisterProgram(gxm.patcher, background.import_raw, &background.import_id) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, background.import_id,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, NULL,
            gxm.blit_vp_raw, &background.import_program) < 0)) goto unavailable;
    if (sceGxmShaderPatcherRegisterProgram(gxm.patcher, background.resolve_raw, &background.resolve_id) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, background.resolve_id,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, NULL,
            gxm.blit_vp_raw, &background.resolve_program) < 0) goto unavailable;
    background.resolve_mode = sceGxmProgramFindParameterByName(background.resolve_raw, "use_bg");
    if (!background.whole_scene && !background.resolve_mode) goto unavailable;
    SceGxmRenderTargetParams p = {0};
    p.width = background.width; p.height = background.height; p.scenesPerFrame = 1;
    p.multisampleMode = SCE_GXM_MULTISAMPLE_NONE; p.driverMemBlock = -1;
    if (sceGxmCreateRenderTarget(&p, &background.target[SCENE_720]) < 0) goto unavailable;
    for (unsigned i = 0; i < DYN_RING_SLOTS; ++i) {
        BackgroundSlot *s = &background.slot[i];
        unsigned padded_h = (background.height + 31u) & ~31u;
        if ((!background.whole_scene &&
            (!gpu_alloc(&s->prefix_color, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, FB_STRIDE * FB_H * 4u, 0) ||
             !gpu_alloc(&s->prefix_depth, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, FB_STRIDE * FB_H * 4u, 0))) ||
            !gpu_alloc(&s->low_color, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, background.stride * padded_h * 4u, 0) ||
            !gpu_alloc(&s->low_depth, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, background.stride * padded_h * 4u, 0) ||
            !background_surface(s)) goto unavailable;
        memset(s->low_color.ptr, 0, s->low_color.size);
        if (s->prefix_color.ptr) memset(s->prefix_color.ptr, 0, s->prefix_color.size);
        float *z = s->low_depth.ptr;
        for (unsigned k = 0; k < s->low_depth.size / sizeof(float); ++k) z[k] = 1.0f;
        z = s->prefix_depth.ptr;
        for (unsigned k = 0; k < s->prefix_depth.size / sizeof(float); ++k) z[k] = 1.0f;
    }
    if (sceGxmDepthStencilSurfaceInit(&gxm.depth_surf, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32,
            SCE_GXM_DEPTH_STENCIL_SURFACE_LINEAR, FB_STRIDE, gxm.depth_mem.ptr, NULL) < 0) {
        sceGxmDepthStencilSurfaceInit(&gxm.depth_surf, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
            SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, (FB_W + 31u) & ~31u, gxm.depth_mem.ptr, NULL);
        goto unavailable;
    }
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&gxm.depth_surf, 1.0f);
    background.enabled = 1; background.phase = background.whole_scene ? BG_LOW : BG_PREFIX;
    if (!(background.whole_scene ? world_selfcheck(log) : background_selfcheck(log))) {
        background.enabled = 0;
        sceGxmDepthStencilSurfaceInit(&gxm.depth_surf, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
            SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, (FB_W + 31u) & ~31u, gxm.depth_mem.ptr, NULL);
        goto unavailable;
    }
    for (unsigned tier = SCENE_640; background.automatic && tier < SCENE_TIERS; ++tier) {
        /* All layouts use the same fenced ring storage and immutable descriptors. */
        p.width = scene_sizes[tier][0]; p.height = scene_sizes[tier][1];
        if (sceGxmCreateRenderTarget(&p, &background.target[tier]) >= 0) {
            background_select_resolution(tier);
            int ready = 1;
            for (unsigned i = 0; i < DYN_RING_SLOTS && ready; ++i) {
                BackgroundSlot *small = background.alternate[tier - 1] + i;
                small->low_color = background.slot[i].low_color;
                small->low_depth = background.slot[i].low_depth;
                ready = background_surface(small);
            }
            if (ready) ready = world_selfcheck(log);
            background_select_resolution(SCENE_720);
            if (!ready) {
                sceGxmDestroyRenderTarget(background.target[tier]);
                background.target[tier] = NULL;
            }
        }
        fprintf(log, "GXM automatic scene resolution: %ux%u target %s\n",
                p.width, p.height, background.target[tier] ? "ready" : "unavailable");
    }
    if (background.whole_scene)
        fprintf(log, "GXM scene %ux%u; HUD/minimap 960x544; two scenes\n",
                background.width, background.height);
    else fputs(
        "GXM backgrounds 720x408; foreground 960x544; DF32 depth resolve; 3 GPU slots\n",log);
    return 1;
unavailable:
    background_free_buffers();
    fputs("GXM background resolution unavailable; native rendering retained\n", log);
    return 0;
}

int background_begin_scene(void) {
    BackgroundSlot *s = background_active_slot();
    SceGxmColorSurface *color = &gxm.fb_surf[gxm.fb_back];
    SceGxmDepthStencilSurface *depth = &gxm.depth_surf;
    SceGxmRenderTarget *target = gxm.rt;
    SceGxmSyncObject *sync = gxm.fb_sync[gxm.fb_back];
    if (background.checking) sync = NULL;
    unsigned flags = SCE_GXM_SCENE_VERTEX_WAIT_FOR_DEPENDENCY;
    if (background.phase != BG_FINAL) {
        int low = background.phase == BG_LOW;
        color = low ? &s->low_surface : &s->prefix_surface;
        depth = low ? &s->low_ds : &s->prefix_ds;
        target = low ? background.target[background.active_tier] : gxm.rt;
        sync = NULL;
        flags = SCE_GXM_SCENE_FRAGMENT_SET_DEPENDENCY |
            (low && !background.whole_scene ? SCE_GXM_SCENE_VERTEX_WAIT_FOR_DEPENDENCY : 0);
    }
    if (background.checking && background.whole_scene) flags = 0;
    sceGxmDepthStencilSurfaceSetForceLoadMode(depth, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(depth, background.phase == BG_FINAL && !background.checking ?
        SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    uint64_t started = smbita_load_prof_start();
    int rc = sceGxmBeginScene(gxm.ctx, flags, target, NULL, NULL, sync, color, depth);
    smbita_load_prof_end(LOAD_GXM_BEGIN, started);
    if (rc < 0) { gxm_fail("background BeginScene", rc); return 0; }
    if (background.whole_scene && background.phase == BG_LOW && !background.used) {
        ++background.passes; background.used = 1;
    }
    gxm.in_scene = 1;
    gxm.bound_vp = NULL; gxm.bound_fp = NULL;
    memset(gxm.bound_gxm_tex, 0, sizeof gxm.bound_gxm_tex);
    apply_viewport_scissor(); apply_depth_cull();
    return 1;
}

static void background_quad(int resolve, int use_background) {
    BackgroundSlot *s = background_active_slot();
    unsigned w = resolve ? FB_W : background.width, h = resolve ? FB_H : background.height;
    sceGxmSetViewport(gxm.ctx, w * .5f, w * .5f, h * .5f, -(float)h * .5f, 0, 1);
    sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, w - 1u, h - 1u);
    sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetVertexProgram(gxm.ctx, gxm.blit_vprog);
    sceGxmSetFragmentProgram(gxm.ctx, resolve ? background.resolve_program : background.import_program);
    void *buffer = NULL;
    sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &buffer);
    const float uv[4] = {0, 1, 1, 0};
    if (buffer && gxm.blit_u_uv) sceGxmSetUniformDataF(buffer, gxm.blit_u_uv, 0, 4, uv);
    if (background.whole_scene) {
        sceGxmSetFragmentTexture(gxm.ctx,0,&s->low_tex);
        sceGxmSetFragmentTexture(gxm.ctx,1,&s->low_z);
    } else if (resolve) {
        float mode = use_background != 0;
        sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &buffer);
        if (buffer) sceGxmSetUniformDataF(buffer, background.resolve_mode, 0, 1, &mode);
        sceGxmSetFragmentTexture(gxm.ctx, 0, &s->prefix_tex);
        sceGxmSetFragmentTexture(gxm.ctx, 1, &s->prefix_z);
        sceGxmSetFragmentTexture(gxm.ctx, 2, &s->low_tex);
        sceGxmSetFragmentTexture(gxm.ctx, 3, &s->low_z);
    } else {
        sceGxmSetFragmentTexture(gxm.ctx, 0, &s->prefix_z);
    }
    sceGxmSetVertexStream(gxm.ctx, 0, gxm.quad_ndc_vbo.ptr);
    sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, gxm.idx_quad.ptr, 6);
    ++gxm.draws; ++gxm.prof_draws;
    if(!background.checking) {++gxm.prof_dynamic_submits;gxm.prof_dynamic_submit_vertices+=6;}
    gxm.bound_vp = NULL; gxm.bound_fp = NULL;
    memset(gxm.bound_gxm_tex, 0, sizeof gxm.bound_gxm_tex);
    apply_viewport_scissor(); apply_depth_cull();
}

void background_finish(int with_background) {
    if (!background.enabled || background.phase == BG_FINAL) return;
    uint64_t started = sceKernelGetSystemTimeWide();
    flush_batch();
    if (gxm.in_scene) {
        int rc = sceGxmEndScene(gxm.ctx, NULL, NULL);
        if (rc < 0) { gxm_fail("background EndScene", rc); sceGxmFinish(gxm.ctx); }
        gxm.in_scene = 0;
    }
    background.phase = BG_FINAL; background.active = 0; background.used = 1;
    if (background_begin_scene()) background_quad(1, with_background);
    background.cpu_us += sceKernelGetSystemTimeWide() - started;
    if (!with_background) ++background.copies;
}

void rt_raw_background_begin(void) {
    if (!background.enabled || background.whole_scene || background.used || background.active ||
        gxm.vp_x || gxm.vp_y || gxm.vp_w != FB_W || gxm.vp_h != FB_H) return;
    ensure_scene(0);
    if (!gxm.in_scene) return;
    uint64_t started = sceKernelGetSystemTimeWide();
    flush_batch();
    int rc = sceGxmEndScene(gxm.ctx, NULL, NULL);
    gxm.in_scene = 0;
    if (rc < 0) { gxm_fail("background prefix EndScene", rc); sceGxmFinish(gxm.ctx); }
    background.phase = BG_LOW;
    if (!background_begin_scene()) {
        ++background.fallbacks;
        background_finish(0);
        return;
    }
    background_quad(0, 0);
    background.active = 1;
    ++background.passes;
    background.cpu_us += sceKernelGetSystemTimeWide() - started;
}

void rt_raw_background_end(void) {
    if (background.active) background_finish(1);
}

int rt_raw_background_enabled(void) { return background.enabled && !background.whole_scene; }

void rt_raw_world_end(void) {
    if (!background.enabled || !background.whole_scene || background.phase == BG_FINAL) return;
    if (!rt_enabled) render_end_frame();
    ensure_scene(0);
    background_finish(1);
}

int background_compatible(void) {
    return gxm.blend_type == GX_BM_BLEND && gxm.blend_src == GX_BL_SRCALPHA &&
        gxm.blend_dst == GX_BL_INVSRCALPHA && !gxm.blend_op && gxm.depth_cmp &&
        (gxm.depth_func == GX_LESS || gxm.depth_func == GX_LEQUAL);
}

static int world_selfcheck(FILE *log) {
    /* Offscreen startup check. Distinct rows expose UV flips; adjacent float
     * depths expose accidental half-precision conversion. Native geometry on
     * the right half must see the imported depth, not a freshly cleared Z. */
    static const float depths[4]={0.125f,0.875f,0.99900001287460327f,0.99899995326995850f};
    static const uint32_t colors[4]={0xFF0000FFu,0xFFFF0000u,0xFFFFFFFFu,0xFF0000FFu};
    BackgroundSlot *s = background_active_slot();
    unsigned saved_draws=gxm.draws,saved_prof=gxm.prof_draws;
    int ok=0;
    for (unsigned y=0;y<background.height;++y) for (unsigned x=0;x<background.width;++x) {
        unsigned band=y*4u/background.height;
        ((uint32_t*)s->low_color.ptr)[y*background.stride+x]=colors[band];
        ((float*)s->low_depth.ptr)[y*background.stride+x]=depths[band];
    }
    background.checking=1;background.phase=BG_FINAL;
    if (!background_begin_scene()) goto done;
    background_quad(1,1);
    sceGxmSetViewport(gxm.ctx,FB_W*.5f,FB_W*.5f,FB_H*.5f,-(float)FB_H*.5f,0,1);
    sceGxmSetRegionClip(gxm.ctx,SCE_GXM_REGION_CLIP_OUTSIDE,FB_W/2,0,FB_W-1,FB_H-1);
    sceGxmSetCullMode(gxm.ctx,SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(gxm.ctx,SCE_GXM_DEPTH_FUNC_LESS);
    sceGxmSetBackDepthFunc(gxm.ctx,SCE_GXM_DEPTH_FUNC_LESS);
    sceGxmSetFrontDepthWriteEnable(gxm.ctx,SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetBackDepthWriteEnable(gxm.ctx,SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetVertexProgram(gxm.ctx,gxm.clear_vprog);
    sceGxmSetFragmentProgram(gxm.ctx,gxm.clear_fprog);
    void *vb=NULL,*fb=NULL;float z=.5f,col[4]={0,1,0,1};
    sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx,&vb);
    sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx,&fb);
    if (!vb || !fb || !gxm.clear_u_z || !gxm.clear_u_col) goto done;
    sceGxmSetUniformDataF(vb,gxm.clear_u_z,0,1,&z);
    sceGxmSetUniformDataF(fb,gxm.clear_u_col,0,4,col);
    sceGxmSetVertexStream(gxm.ctx,0,gxm.quad_ndc_vbo.ptr);
    sceGxmDraw(gxm.ctx,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,gxm.idx_quad.ptr,6);
    if (sceGxmEndScene(gxm.ctx,NULL,NULL)<0) goto done;
    gxm.in_scene=0;sceGxmFinish(gxm.ctx);
    for (unsigned i=0;i<4;++i) for (unsigned side=0;side<2;++side) {
        unsigned x=FB_W*(side?3u:1u)/4u,y=(2u*i+1u)*FB_H/8u;
        int green=side && i;
        float expected_z=green?.5f:depths[i];
        float actual_z=((float*)gxm.depth_mem.ptr)[y*FB_STRIDE+x];
        uint32_t expected=green?0xFF00FF00u:colors[i];
        uint32_t actual=((uint32_t*)gxm.fb_mem[gxm.fb_back].ptr)[y*FB_STRIDE+x];
        if (memcmp(&actual_z,&expected_z,sizeof actual_z)) {
            fprintf(log,"GXM scene selfcheck depth band=%u side=%u expected=%.9g actual=%.9g\n",
                    i,side,(double)expected_z,(double)actual_z);goto done;
        }
        for (unsigned c=0;c<4;++c)
            if (abs((int)((actual>>(8*c))&255u)-(int)((expected>>(8*c))&255u))>1) goto done;
    }
    ok=1;
done:
    if (gxm.in_scene) {sceGxmEndScene(gxm.ctx,NULL,NULL);gxm.in_scene=0;}
    sceGxmFinish(gxm.ctx);
    background.checking=0;background.phase=BG_LOW;background.used=0;background.active=0;
    gxm.bound_vp=NULL;gxm.bound_fp=NULL;memset(gxm.bound_gxm_tex,0,sizeof gxm.bound_gxm_tex);
    gxm.draws=saved_draws;gxm.prof_draws=saved_prof;
    fprintf(log,"GXM scene GPU selfcheck %s (orientation, float depth, native overlay occlusion)\n",ok?"passed":"failed");
    return ok;
}

static int background_selfcheck(FILE *log) {
    /* Never presented or written as an image. Four horizontal bands expose
     * vertical flips and accidental half/8-bit depth conversion. */
    static const float depth[4] = {0.125f, 0.875f, 0.99900001287460327f, 0.99899995326995850f};
    static const float colors[4][4] = {{1,0,0,1},{0,0,1,1},{1,1,1,1},{1,0,0,1}};
    unsigned saved_draws = gxm.draws, saved_prof = gxm.prof_draws;
    int ok = 0;
    background.checking = 1;
    BackgroundSlot *s = &background.slot[gxm.ring_slot];
    background.phase = BG_PREFIX;
    if (!background_begin_scene()) goto done;
    sceGxmSetViewport(gxm.ctx, FB_W * .5f, FB_W * .5f, FB_H * .5f, -(float)FB_H * .5f, 0, 1);
    sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
    sceGxmSetVertexProgram(gxm.ctx, gxm.clear_vprog);
    sceGxmSetFragmentProgram(gxm.ctx, gxm.clear_fprog);
    sceGxmSetVertexStream(gxm.ctx, 0, gxm.quad_ndc_vbo.ptr);
    for (unsigned i = 0; i < 4; ++i) {
        sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_OUTSIDE, 0, i * (FB_H / 4u),
                            FB_W - 1u, (i + 1u) * (FB_H / 4u) - 1u);
        void *vb = NULL, *fb = NULL;
        sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &vb);
        sceGxmReserveFragmentDefaultUniformBuffer(gxm.ctx, &fb);
        if (!vb || !fb || !gxm.clear_u_z || !gxm.clear_u_col) goto done;
        sceGxmSetUniformDataF(vb, gxm.clear_u_z, 0, 1, &depth[i]);
        sceGxmSetUniformDataF(fb, gxm.clear_u_col, 0, 4, colors[i]);
        sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, gxm.idx_quad.ptr, 6);
    }
    if (sceGxmEndScene(gxm.ctx, NULL, NULL) < 0) goto done;
    gxm.in_scene = 0;
    background.phase = BG_LOW;
    if (!background_begin_scene()) goto done;
    background_quad(0, 0);
    if (sceGxmEndScene(gxm.ctx, NULL, NULL) < 0) goto done;
    gxm.in_scene = 0;
    sceGxmFinish(gxm.ctx);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned y = (2u * i + 1u) * background.height / 8u;
        float z = ((const float *)s->low_depth.ptr)[y * background.stride + background.width / 2u];
        if (memcmp(&z, depth + i, sizeof z)) {
            fprintf(log, "GXM background selfcheck import band=%u expected=%.9g actual=%.9g\n",
                    i, (double)depth[i], (double)z);
            goto done;
        }
    }
    /* One premultiplied green layer in front, another behind the prefix. */
    for (unsigned y = 0; y < background.height; ++y) {
        if (y >= background.height / 4u && y < background.height * 3u / 4u) continue;
        for (unsigned x = 0; x < background.width; ++x) {
            ((uint32_t *)s->low_color.ptr)[y * background.stride + x] = 0x80008000u;
            ((float *)s->low_depth.ptr)[y * background.stride + x] = y < background.height / 4u ? 0.0625f : 1.0f;
        }
    }
    background.phase = BG_FINAL;
    if (!background_begin_scene()) goto done;
    background_quad(1, 1);
    if (sceGxmEndScene(gxm.ctx, NULL, NULL) < 0) goto done;
    gxm.in_scene = 0;
    sceGxmFinish(gxm.ctx);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned y = (2u * i + 1u) * FB_H / 8u;
        float z = ((const float *)gxm.depth_mem.ptr)[y * FB_STRIDE + FB_W / 2u];
        float expected_z = i == 0 ? 0.0625f : depth[i];
        uint32_t color = ((const uint32_t *)gxm.fb_mem[gxm.fb_back].ptr)[y * FB_STRIDE + FB_W / 2u];
        unsigned expected[4][3] = {{127,128,0},{0,0,255},{255,255,255},{255,0,0}};
        if (memcmp(&z, &expected_z, sizeof z)) goto done;
        for (unsigned c = 0; c < 3; ++c) {
            int actual = (color >> (c * 8u)) & 255u;
            if (abs(actual - (int)expected[i][c]) > 1) goto done;
        }
    }
    ok = 1;
done:
    if (gxm.in_scene) { sceGxmEndScene(gxm.ctx, NULL, NULL); gxm.in_scene = 0; }
    sceGxmFinish(gxm.ctx);
    background.phase = BG_PREFIX; background.active = 0; background.used = 0;
    background.checking = 0;
    gxm.bound_vp = NULL; gxm.bound_fp = NULL;
    memset(gxm.bound_gxm_tex, 0, sizeof gxm.bound_gxm_tex);
    gxm.draws = saved_draws; gxm.prof_draws = saved_prof;
    fprintf(log, "GXM background GPU selfcheck %s (depth, orientation, native foreground, premultiplied resolve)\n",
            ok ? "passed" : "failed");
    return ok;
}

int __attribute__((no_profile_instrument_function, noinline))
background_init_without_showing_test(FILE *log)
{
    if (!background.requested) return 0;

    /* Use a dedicated colour target. The shell can still be scanning out the
     * launch splash while initialization runs, so never test in a display slot. */
    GpuMem scratch = {0};
    SceGxmColorSurface surface;
    if (!gpu_alloc(&scratch, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, FB_STRIDE * FB_H * 4u, 0) ||
        sceGxmColorSurfaceInit(&surface, SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
            SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
            SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, FB_W, FB_H, FB_STRIDE, scratch.ptr) < 0) {
        gpu_free(&scratch);
        fputs("GXM offscreen startup test target unavailable; native rendering retained\n", log);
        return 0;
    }

    const unsigned slot = gxm.fb_back;
    const GpuMem display_mem = gxm.fb_mem[slot];
    const SceGxmColorSurface display_surface = gxm.fb_surf[slot];
    gxm.fb_mem[slot] = scratch;
    gxm.fb_surf[slot] = surface;
    const int ready = background_init(log);
    gxm.fb_mem[slot] = display_mem;
    gxm.fb_surf[slot] = display_surface;
    gpu_free(&scratch);

    /* All resolution tiers share these buffers. Restore their original clear
     * state after the colour bands and depth markers have been read back. */
    if (ready) {
        for (unsigned i = 0; i < DYN_RING_SLOTS; ++i) {
            BackgroundSlot *scene = &background.slot[i];
            memset(scene->low_color.ptr, 0, scene->low_color.size);
            float *depth = scene->low_depth.ptr;
            for (size_t pixel = 0; pixel < scene->low_depth.size / sizeof *depth; ++pixel)
                depth[pixel] = 1.0f;
        }
        float *depth = gxm.depth_mem.ptr;
        for (size_t pixel = 0; pixel < gxm.depth_mem.size / sizeof *depth; ++pixel)
            depth[pixel] = 1.0f;
    }
    return ready;
}

/* Draw the existing GX minimap between the reduced world scene and its native
 * resolve. The native framebuffer is never ended or sampled for this cache. */
enum { MAP_SIZE = 256, MAP_COLOR_SLOTS = 4 };
static struct {
    SceGxmRenderTarget *target;
    SceGxmFragmentProgram *blit;
    GpuMem depth;
    SceGxmDepthStencilSurface depth_surface;
    struct { GpuMem mem; SceGxmColorSurface surface; SceGxmTexture texture; } color[MAP_COLOR_SLOTS];
    GxmMapRect rect;
    unsigned next, current;
    int active, ready;
} map_cache;

void minimap_cache_free(void) {
    if (map_cache.blit) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, map_cache.blit);
    if (map_cache.target) sceGxmDestroyRenderTarget(map_cache.target);
    if (map_cache.depth.ptr) gpu_free(&map_cache.depth);
    for (unsigned i = 0; i < MAP_COLOR_SLOTS; ++i)
        if (map_cache.color[i].mem.ptr) gpu_free(&map_cache.color[i].mem);
    memset(&map_cache, 0, sizeof map_cache);
}

int minimap_cache_init(void) {
    if (!background.enabled || !background.whole_scene) return 0;
    SceGxmRenderTargetParams target = {0};
    target.width = target.height = MAP_SIZE;
    target.scenesPerFrame = 1;
    target.driverMemBlock = -1;
    SceGxmBlendInfo blend = {
        .colorMask = SCE_GXM_COLOR_MASK_ALL,
        .colorFunc = SCE_GXM_BLEND_FUNC_ADD, .alphaFunc = SCE_GXM_BLEND_FUNC_ADD,
        .colorSrc = SCE_GXM_BLEND_FACTOR_ONE, .alphaSrc = SCE_GXM_BLEND_FACTOR_ONE,
        .colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
    };
    if (sceGxmCreateRenderTarget(&target, &map_cache.target) < 0 ||
        sceGxmShaderPatcherCreateFragmentProgram(gxm.patcher, gxm.blit_fid,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
            &blend, gxm.blit_vp_raw, &map_cache.blit) < 0 ||
        !gpu_alloc(&map_cache.depth, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, MAP_SIZE * MAP_SIZE * 4u, 0) ||
        sceGxmDepthStencilSurfaceInit(&map_cache.depth_surface, SCE_GXM_DEPTH_STENCIL_FORMAT_DF32,
            SCE_GXM_DEPTH_STENCIL_SURFACE_LINEAR, MAP_SIZE, map_cache.depth.ptr, NULL) < 0) goto failed;
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&map_cache.depth_surface, 0.0f);
    for (unsigned i = 0; i < MAP_COLOR_SLOTS; ++i) {
        if (!gpu_alloc(&map_cache.color[i].mem, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, MAP_SIZE * MAP_SIZE * 4u, 0) ||
            sceGxmColorSurfaceInit(&map_cache.color[i].surface, SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR,
                SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, MAP_SIZE, MAP_SIZE, MAP_SIZE, map_cache.color[i].mem.ptr) < 0 ||
            !background_texture(&map_cache.color[i].texture, map_cache.color[i].mem.ptr,
                MAP_SIZE, MAP_SIZE, MAP_SIZE, 0)) goto failed;
        sceGxmTextureSetMinFilter(&map_cache.color[i].texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&map_cache.color[i].texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    }
    map_cache.ready = 1;
    return 1;
failed:
    minimap_cache_free();
    return 0;
}

unsigned minimap_cache_target_size(void) { return map_cache.active ? MAP_SIZE : 0; }
int minimap_cache_active(void) { return map_cache.active; }

int minimap_cache_viewport(void) {
    if (!map_cache.active) return 0;
    const GxmMapRect r = map_cache.rect;
    const float sx = (float)MAP_SIZE / r.w, sy = (float)MAP_SIZE / r.h;
    const float w = gxm.vp_w * 0.5f, h = gxm.vp_h * 0.5f;
    const float top = FB_H - (gxm.vp_y + gxm.vp_h);
    sceGxmSetViewport(gxm.ctx, (gxm.vp_x + w - r.x) * sx, w * sx,
        (top + h - r.y) * sy, -h * sy, 0.0f, 1.0f);
    if (!gxm.sc_on) {
        sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, MAP_SIZE - 1, MAP_SIZE - 1);
        return 1;
    }
    int x0 = (int)floorf((gxm.sc_x - r.x) * sx);
    int y0 = (int)floorf((FB_H - (gxm.sc_y + gxm.sc_h) - r.y) * sy);
    int x1 = (int)ceilf((gxm.sc_x + gxm.sc_w - r.x) * sx) - 1;
    int y1 = (int)ceilf((FB_H - gxm.sc_y - r.y) * sy) - 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= MAP_SIZE) x1 = MAP_SIZE - 1;
    if (y1 >= MAP_SIZE) y1 = MAP_SIZE - 1;
    if (x0 > x1 || y0 > y1) x0 = y0 = x1 = y1 = 0;
    sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_OUTSIDE, x0, y0, x1, y1);
    return 1;
}

static void minimap_cache_reset_bindings(void) {
    gxm.bound_vp = NULL;
    gxm.bound_fp = NULL;
    memset(gxm.bound_gxm_tex, 0, sizeof gxm.bound_gxm_tex);
    apply_viewport_scissor();
    apply_depth_cull();
}

void minimap_cache_begin(const GxmMapRect *rect) {
    if (!map_cache.ready || background.phase != BG_LOW || !gxm.in_scene) {
        gxm_fail("minimap capture scene order", -1);
        return;
    }
    flush_batch();
    int rc = sceGxmEndScene(gxm.ctx, NULL, NULL);
    gxm.in_scene = 0;
    if (rc < 0) { gxm_fail("minimap world EndScene", rc); return; }
    unsigned i = map_cache.next++ % MAP_COLOR_SLOTS;
    rc = sceGxmBeginScene(gxm.ctx, SCE_GXM_SCENE_FRAGMENT_SET_DEPENDENCY, map_cache.target,
        NULL, NULL, NULL, &map_cache.color[i].surface, &map_cache.depth_surface);
    if (rc < 0) { gxm_fail("minimap BeginScene", rc); return; }
    background.phase = BG_FINAL;
    gxm.in_scene = map_cache.active = 1;
    map_cache.rect = *rect;
    map_cache.current = i;
    /* Tiles beyond the native minimap rectangle have no world depth in this
     * scene. Block terrain there too, then let the original rim open its mask. */
    gxm_clear(NULL, 0, 0.0f, 1);
    minimap_cache_reset_bindings();
}

void minimap_cache_blit(void) {
    if (!(gxm.in_scene && map_cache.ready && map_cache.next)) return;
    flush_batch();
    const GxmMapRect r = map_cache.rect;
    const float x = r.w * 0.5f, y = r.h * 0.5f;
    sceGxmSetViewport(gxm.ctx, r.x + x, x, r.y + y, -y, 0.0f, 1.0f);
    sceGxmSetRegionClip(gxm.ctx, SCE_GXM_REGION_CLIP_NONE, 0, 0, FB_W - 1, FB_H - 1);
    sceGxmSetCullMode(gxm.ctx, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetBackDepthFunc(gxm.ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetBackDepthWriteEnable(gxm.ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(gxm.ctx, gxm.blit_vprog);
    sceGxmSetFragmentProgram(gxm.ctx, map_cache.blit);
    void *uniforms = NULL;
    int rc = sceGxmReserveVertexDefaultUniformBuffer(gxm.ctx, &uniforms);
    if (rc >= 0 && uniforms) {
        const float uv[4] = {0, 1, 1, 0};
        sceGxmSetUniformDataF(uniforms, gxm.blit_u_uv, 0, 4, uv);
        sceGxmSetFragmentTexture(gxm.ctx, 0, &map_cache.color[map_cache.current].texture);
        sceGxmSetVertexStream(gxm.ctx, 0, gxm.quad_ndc_vbo.ptr);
        rc = sceGxmDraw(gxm.ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, gxm.idx_quad.ptr, 6);
    }
    if (rc < 0 || !uniforms) gxm_fail("minimap blit", rc < 0 ? rc : -1);
    else { ++gxm.draws; ++gxm.prof_draws; }
    minimap_cache_reset_bindings();
}

void minimap_cache_end(void) {
    if (map_cache.active) {
        flush_batch();
        int rc = sceGxmEndScene(gxm.ctx, NULL, NULL);
        if (rc < 0) gxm_fail("minimap EndScene", rc);
        map_cache.active = gxm.in_scene = 0;
        background.phase = BG_LOW;
    }
    background_finish(1);
    minimap_cache_blit();
}
