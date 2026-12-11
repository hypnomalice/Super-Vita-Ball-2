/* Draw the existing GX minimap between the reduced world scene and its native
 * resolve. The native framebuffer is never ended or sampled for this cache. */
enum { MAP_SIZE = 256, MAP_COLOR_SLOTS = 4 };
typedef struct { int x, y, w, h; } GxmMapRect;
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

static void minimap_cache_free(void) {
    if (map_cache.blit) sceGxmShaderPatcherReleaseFragmentProgram(gxm.patcher, map_cache.blit);
    if (map_cache.target) sceGxmDestroyRenderTarget(map_cache.target);
    if (map_cache.depth.ptr) gpu_free(&map_cache.depth);
    for (unsigned i = 0; i < MAP_COLOR_SLOTS; ++i)
        if (map_cache.color[i].mem.ptr) gpu_free(&map_cache.color[i].mem);
    memset(&map_cache, 0, sizeof map_cache);
}

static int minimap_cache_init(void) {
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

static unsigned minimap_cache_target_size(void) { return map_cache.active ? MAP_SIZE : 0; }

static int minimap_cache_viewport(void) {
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

static void minimap_cache_begin(const GxmMapRect *rect) {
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

static void minimap_cache_blit(void) {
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

static void minimap_cache_end(void) {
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
