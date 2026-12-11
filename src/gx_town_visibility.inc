/* Stage 027's three distant town models have moving placements. Test their
 * rigid opaque geometry against the current placement's live camera matrix. */
enum { TOWN_MODELS=3, TOWN_SHAPES=96 };
typedef struct {
    struct GMAModel *model;
    struct GMAShape *next[TOWN_SHAPES];
    SmbitaBounds bounds[TOWN_SHAPES];
    unsigned count;
} TownVisibility;
static TownVisibility towns[TOWN_MODELS];
static const struct GMA *town_archive;
static int town_enabled;
unsigned smbita_town_stats[2];
void smbita_town_select(int enabled) { town_enabled=enabled; }
static void smbita_town_reset(void) { town_archive=NULL; }
extern void smbita_gx_visible_shapes(const SmbitaBounds *,unsigned,unsigned char *) __attribute__((weak));

static const TownVisibility *town_visibility(struct GMAModel *model,unsigned char *visible) {
    extern struct GMA *g_bg_gma;
    if (!town_enabled || current_stage_id!=27 || !g_bg_gma || !smbita_gx_visible_shapes ||
        s_custom_material_cb || s_avdisp_flag_320 || g_mtx_trace || s_scene_minimap ||
        (model->flags&(GCMF_STITCHING|GCMF_EFFECTIVE|GCMF_SKIN))) return NULL;
    if (town_archive!=g_bg_gma) {
        static const char *names[TOWN_MODELS]={"WHA_TOWN_A","WHA_TOWN_B","WHA_TOWN_C"};
        memset(towns,0,sizeof towns);
        for (unsigned k=0;k<g_bg_gma->numModels;++k) {
            const char *name=g_bg_gma->modelEntries[k].name;
            if (!name) continue;
            for (unsigned j=0;j<TOWN_MODELS;++j)
                if (!strcmp(name,names[j])) towns[j].model=g_bg_gma->modelEntries[k].model;
        }
        town_archive=g_bg_gma;
    }
    for (unsigned j=0;j<TOWN_MODELS;++j) {
        TownVisibility *t=&towns[j];
        if (model!=t->model || !model->opaqueShapeCount || model->opaqueShapeCount>TOWN_SHAPES) continue;
        if (!t->count) {
            t->count=model->opaqueShapeCount;
            struct GMAShape *s=(struct GMAShape *)((u8 *)model+model->headerSize);
            for (unsigned i=0;i<t->count;++i) {
                SmbitaShapePacket p;
                smbita_scene_shape_prepare(&p,model,s);
                t->bounds[i]=p.bounds;
                t->next[i]=s=p.next;
            }
        }
        smbita_gx_visible_shapes(t->bounds,t->count,visible);
        smbita_town_stats[0]+=t->count;
        return t;
    }
    return NULL;
}
