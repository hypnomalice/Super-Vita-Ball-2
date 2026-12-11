typedef struct {
    const void *cloth, *indices;
    unsigned owner, generation, entries, count;
    unsigned flags;
    u8 color[4];
    float post_mult[4], post_add[4];
} WaterVertexKey;

static struct {
    unsigned epoch, count;
    struct { WaterVertexKey key; const float *vertices; } entries[64];
} water_vertices;

extern float *smbita_rt_water_reserve(unsigned) __attribute__((weak));

static void water_vertex_key(WaterVertexKey *key, const void *indices, unsigned entries,
                             unsigned count, const struct DrawColor *col, int textured, int compressed) {
    memset(key, 0, sizeof *key);
    key->cloth = water_pose.cloth;
    key->indices = indices;
    key->owner = smbita_scene_model_serial(water_pose.model);
    key->generation = s_join_generation;
    key->entries = entries;
    key->count = count;
    key->flags = (textured != 0) | ((compressed != 0) << 1) |
        ((col->useVtxColor != 0) << 2) | ((s_post_in_tev != 0) << 3);
    if (!col->useVtxColor) {
        key->color[0] = col->r; key->color[1] = col->g;
        key->color[2] = col->b; key->color[3] = col->a;
    }
    if (!s_post_in_tev) {
        memcpy(key->post_mult, s_postMult, sizeof key->post_mult);
        memcpy(key->post_add, s_postAdd, sizeof key->post_add);
    }
}

/* The available result is either immutable for this pair of frames or a
 * fresh reservation in the render worker's cached source buffer. */
static const float *water_cached_vertices(const WaterVertexKey *key, float **fresh) {
    if (!key->owner || !smbita_rt_water_reserve) return NULL;
    const unsigned frame = smbita_render_frame_serial();
    const unsigned epoch = frame & ~1u;
    if (water_vertices.epoch != epoch) {
        water_vertices.epoch = epoch;
        water_vertices.count = 0;
    }
    if (frame & 1u) {
        for (unsigned i = 0; i < water_vertices.count; ++i)
            if (!memcmp(&water_vertices.entries[i].key, key, sizeof *key))
                return water_vertices.entries[i].vertices;
        return NULL;
    }
    if (water_vertices.count == sizeof water_vertices.entries / sizeof *water_vertices.entries) return NULL;
    float *vertices = smbita_rt_water_reserve(key->count);
    if (vertices) {
        const unsigned index = water_vertices.count++;
        water_vertices.entries[index].key = *key;
        water_vertices.entries[index].vertices = vertices;
        *fresh = vertices;
    }
    return vertices;
}

