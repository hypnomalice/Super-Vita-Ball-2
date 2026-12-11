"""Record ordinary GMA material setup without caching callbacks or matrices.

Every original GX setter still runs on replay. This caches the material recipe,
not the current GX state, so intervening UI/effects cannot make it stale.
"""

# Function argument types in the upstream material-building helpers. Colors
# are copied as four bytes and texture objects are resolved again on replay.
CALLS = {
    'GXSetChanCtrl': ['int', 'u8', 'int', 'int', 'u32', 'int', 'int'],
    'GXSetChanMatColor': ['int', 'GXColor'],
    'GXSetChanAmbColor': ['int', 'GXColor'],
    'GXSetTevColor': ['int', 'GXColor'],
    'GXSetTevColorIn_cached': ['int'] * 5,
    'GXSetTevAlphaIn_cached': ['int'] * 5,
    'GXSetTevColorOp_cached': ['int'] * 4 + ['u8', 'int'],
    'GXSetTevAlphaOp_cached': ['int'] * 4 + ['u8', 'int'],
    'GXSetTevKColor_cached': ['int', 'GXColor'],
    'GXSetTevKColorSel_cached': ['int'] * 2,
    'GXSetTevKAlphaSel_cached': ['int'] * 2,
    'GXSetTevSwapMode_cached': ['int'] * 3,
    'GXSetTevSwapModeTable_cached': ['int'] * 5,
    'g_GXSetTevOrder_wrapper': ['int'] * 4,
    'GXSetTexCoordGen': ['int'] * 4,
    'GXLoadTexObj_cached': ['GXTexObj *', 'int'],
    'GXSetNumTevStages_cached': ['u8'],
    'GXSetNumIndStages': ['u8'],
    'GXSetNumTexGens': ['u8'],
    'gx_set_multi_texcoord': ['int'],
}

PRELUDE = r'''
/* Ordinary material recipes own copied inputs, never model allocations. Exact
 * input comparisons handle animation, heap-address reuse and changed lighting.
 * Specular helpers depend on per-model lazy matrix flags and stay uncached. */
#define SMBITA_MATERIAL_SLOTS 128u
#define SMBITA_MATERIAL_COMMANDS 48u
typedef struct {
    uintptr_t model;
    uintptr_t shape_identity;
    struct GMAShape shape;
    struct GMATevLayer layers[3];
    float ambient[3], post_mult[4], post_add[4], alpha;
    u32 light_mask;
    int light_attn;
} SmbitaMaterialKey;
typedef struct { unsigned op; uintptr_t arg[19]; } SmbitaMaterialCommand;
typedef struct {
    int valid;
    unsigned count;
    SmbitaMaterialKey key;
    SmbitaMaterialCommand commands[SMBITA_MATERIAL_COMMANDS];
    int multi_tc;
} SmbitaMaterialRecipe;
static SmbitaMaterialRecipe s_material_recipes[SMBITA_MATERIAL_SLOTS];
static SmbitaMaterialRecipe *s_recording_material;
static unsigned s_material_replace;
unsigned smbita_material_cache_hits, smbita_material_cache_misses, smbita_material_cache_fallbacks;
static uintptr_t smbita_material_color(GXColor color) {
    u32 value;
    memcpy(&value, &color, sizeof value);
    return value;
}
static GXColor smbita_material_uncolor(uintptr_t value) {
    GXColor color;
    u32 word = (u32)value;
    memcpy(&color, &word, sizeof word);
    return color;
}
static void smbita_material_record(unsigned op, const uintptr_t *args, unsigned n) {
    SmbitaMaterialRecipe *r = s_recording_material;
    if (!r) return;
    if (r->count >= SMBITA_MATERIAL_COMMANDS) { r->valid = 0; return; }
    SmbitaMaterialCommand *c = &r->commands[r->count++];
    c->op = op;
    memcpy(c->arg, args, n * sizeof *args);
}
'''

WRAPPER = r'''
static void smbita_build_material_cached(struct GMAModel *model, struct GMAShape *shape) {
    if (s_avdisp_flag_320 || s_custom_material_cb || shape->tevLayerCount > 3) {
        ++smbita_material_cache_fallbacks;
        build_tev_material(model, shape);
        return;
    }
    SmbitaMaterialKey key;
    memset(&key, 0, sizeof key);
    key.model = (uintptr_t)model;
    key.shape_identity = (uintptr_t)shape;
    memcpy(&key.shape, shape, sizeof *shape);
    memcpy(key.ambient, s_ambient, sizeof key.ambient);
    memcpy(key.post_mult, s_postMult, sizeof key.post_mult);
    memcpy(key.post_add, s_postAdd, sizeof key.post_add);
    key.alpha = s_materialAlpha;
    key.light_mask = s_lightMask;
    key.light_attn = s_lightAttnFn;
    if (!(shape->flags & SHAPE_FLAG_SIMPLE_MATERIAL)) {
        struct GMATevLayer *layers = (struct GMATevLayer *)((u8 *)model + 0x40);
        for (unsigned i = 0; i < shape->tevLayerCount && i < 3; ++i) {
            if (shape->tevLayerIdxs[i] >= model->tevLayerCount) {
                ++smbita_material_cache_fallbacks;
                build_tev_material(model, shape); return;
            }
            const struct GMATevLayer *layer = layers + shape->tevLayerIdxs[i];
            if (layer->flags & (TEV_LAYER_ALPHA_BLEND | TEV_LAYER_TYPE3 |
                    TEV_LAYER_VIEW_SPECULAR | TEV_LAYER_WORLD_SPECULAR | TEV_LAYER_WORLD_SPECULAR2) ||
                    (layer->blendMode[3] & 15u) > 4 || (layer->blendMode[3] >> 4) > 5) {
                ++smbita_material_cache_fallbacks;
                build_tev_material(model, shape);
                return;
            }
            memcpy(&key.layers[i], layer, sizeof *layer);
        }
    }
    /* Pointer identity selects four candidates in O(1). No per-draw state
     * hashing. Exact owned-input comparisons protect animation/address reuse. */
    uintptr_t identity=(uintptr_t)shape;
    unsigned base=(unsigned)((identity >> 5) ^ (identity >> 12)) & (SMBITA_MATERIAL_SLOTS - 4u);
    SmbitaMaterialRecipe *r = NULL;
    for (unsigned i = base; i < base + 4; ++i) {
        SmbitaMaterialRecipe *candidate = &s_material_recipes[i];
        if (!candidate->valid) { if (!r) r = candidate; continue; }
        if (candidate->key.shape_identity==key.shape_identity &&
            candidate->key.model==key.model && !memcmp(&candidate->key, &key, sizeof key)) {
            ++smbita_material_cache_hits;
            smbita_material_replay(candidate);
            s_multi_tc = candidate->multi_tc;
            s_post_in_tev = 1;
            s_material_first = 0;
            return;
        }
    }
    ++smbita_material_cache_misses;
    if (!r) r = &s_material_recipes[base + (s_material_replace++ & 3u)];
    r->valid = 1;
    r->count = 0;
    r->key = key;
    s_recording_material = r;
    build_tev_material(model, shape);
    s_recording_material = NULL;
    r->multi_tc = s_multi_tc;
}
'''


def adapt(source):
    declarations = []
    functions = []
    replay = []
    defines = []
    for op, (name, types) in enumerate(CALLS.items()):
        args = ', '.join(f'{t} a{i}' for i, t in enumerate(types))
        names = ', '.join(f'a{i}' for i in range(len(types)))
        packed = ', '.join(f'smbita_material_color(a{i})' if t == 'GXColor' else
                           f'(uintptr_t)a{i}' for i, t in enumerate(types))
        unpacked = ', '.join(f'smbita_material_uncolor(c->arg[{i}])' if t == 'GXColor' else
                             f'({t})c->arg[{i}]' for i, t in enumerate(types))
        declarations.append(f'extern void {name}({args});')
        functions.append(f'''static void smbita_record_{name}({args}) {{
    uintptr_t values[] = {{ {packed} }};
    smbita_material_record({op}, values, {len(types)});
    {name}({names});
}}''')
        replay.append(f'        case {op}: {name}({unpacked}); break;')
        defines.append(f'#define {name} smbita_record_{name}')
    # Native complete-stage packets contain transient arrays; copy their
    # contents into the recipe instead of retaining stack pointers.
    native = 'smbita_gx_tev_stage('
    if native in source:
        op=len(CALLS)
        functions.append(f'''static void smbita_record_native_stage(int stage,int coord,int map,
                const int *cin,const int *ain,const int *cop,const int *aop) {{
            uintptr_t a[19]={{stage,coord,map}};
            for(unsigned j=0;j<4;++j) {{a[3+j]=cin[j];a[7+j]=ain[j];a[11+j]=cop[j];a[15+j]=aop[j];}}
            smbita_material_record({op},a,19);
            smbita_gx_tev_stage(stage,coord,map,cin,ain,cop,aop);
        }}''')
        declarations.append('extern void smbita_gx_tev_stage(int,int,int,const int*,const int*,const int*,const int*);')
        replay.append(f'''case {op}: {{ int a[16];for(unsigned j=0;j<16;++j) a[j]=(int)c->arg[3+j];
            smbita_gx_tev_stage((int)c->arg[0],(int)c->arg[1],(int)c->arg[2],a,a+4,a+8,a+12);break; }}''')
        defines.append('#define smbita_gx_tev_stage smbita_record_native_stage')
    prefix = '\n'.join(declarations) + '\n' + PRELUDE + '\n'.join(functions)
    prefix += '''
static void smbita_material_replay(const SmbitaMaterialRecipe *r) {
    for (unsigned i = 0; i < r->count; ++i) {
        const SmbitaMaterialCommand *c = &r->commands[i];
        switch (c->op) {
''' + '\n'.join(replay) + '\n        }\n    }\n}\n'
    prefix += '\n'.join(defines) + '\n'
    start = 'static void tev_stage_simple('
    end = '/* Material setup shared by the static and deformable shape paths:'
    if source.count(start) != 1 or source.count(end) != 1:
        raise ValueError('Review GMA material helper boundaries')
    source = source.replace(start, prefix + start, 1)
    suffix = '\n'.join(f'#undef {name}' for name in CALLS) + '\n#undef smbita_gx_tev_stage\n' + WRAPPER + '\n'
    source = source.replace(end, suffix + end, 1)
    # The wrapper is outside the macro region. Calls in its fallback are real.
    offset = source.index(end)
    tail = source[offset:]
    if tail.count('build_tev_material(model, shape);') not in (1,2):
        raise ValueError('Review bind_shape_material call')
    return source[:offset] + tail.replace('build_tev_material(model, shape);',
                                         'smbita_build_material_cached(model, shape);')
