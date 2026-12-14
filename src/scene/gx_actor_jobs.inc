/* Core 2 sees immutable asset inputs and copied bone palettes. The render
 * thread keeps ownership of the live vertex array, material state and GX. */
#include <stdlib.h>

enum { ACTOR_PARTS = 12, ACTOR_BONES = 50, ACTOR_VERTICES = 4096,
       ACTOR_PACK_VERTICES = 16384, ACTOR_STREAMS = 128, ACTOR_STREAM_LOOKUP = 256 };

typedef struct {
    const struct GMAModel *model;
    unsigned serial, first, count, bones;
    float palette[ACTOR_BONES][12];
    int ready;
} ActorSkinJob;

typedef struct {
    const void *stream;
    unsigned serial, entries, first, count;
    struct DrawColor color;
    int textured;
} ActorPackPlan;

static ActorSkinJob actor_skin_jobs[ACTOR_PARTS], *actor_skin_active;
static ActorPackPlan actor_pack_plans[ACTOR_STREAMS];
static unsigned char actor_stream_lookup[ACTOR_STREAM_LOOKUP];
static unsigned actor_pack_offsets[ACTOR_PACK_VERTICES];
static unsigned char *actor_skin_vertices;
static float *actor_packed_vertices;
static unsigned actor_jobs_count, actor_skin_count, actor_plan_count, actor_pack_count;
static unsigned actor_worker_plan_count;
static int actor_jobs_running;

void smbita_actor_queue_skin(const struct GMAModel *model, const void *palette, unsigned bones)
{
    if (!model || !(model->flags & GCMF_SKIN) || (model->flags & (GCMF_16BIT | 0x40)) ||
        !bones || bones != model->mtxCount || bones > ACTOR_BONES || actor_jobs_count == ACTOR_PARTS)
        return;
    const unsigned serial = smbita_scene_model_serial(model);
    if (!serial) return;
    for (unsigned i = 0; i < actor_jobs_count; ++i)
        if (actor_skin_jobs[i].model == model) return;
    const struct DeformHeader *h = (const void *)((const u8 *)model + model->headerSize);
    if (!h->vtxCount || h->vtxCount > ACTOR_VERTICES - actor_skin_count) return;
    ActorSkinJob *job = &actor_skin_jobs[actor_jobs_count++];
    job->model = model;
    job->serial = serial;
    job->first = actor_skin_count;
    job->count = h->vtxCount;
    job->bones = bones;
    job->ready = 0;
    memcpy(job->palette, palette, bones * sizeof job->palette[0]);
    actor_skin_count += job->count;
}

static int actor_prepare_skin(ActorSkinJob *job)
{
    const u8 *ph = (const u8 *)job->model + job->model->headerSize;
    const struct DeformHeader *h = (const void *)ph;
    const u8 *attributes = ph + h->vtxArrayOff;
    const u8 *influence = ph + h->skinSrcOff;
    u8 *vertices = actor_skin_vertices + job->first * 64;
    for (unsigned i = 0; i < job->count; ++i, attributes += 64) {
        /* The inline fallback only writes the first six floats. */
        memcpy(vertices + i * 64 + 24, attributes + 24, 40);
        for (unsigned k = 0; k < attributes[0x34]; ++k, influence += 32) {
            const unsigned slot = *(const u16 *)(influence + 0x18);
            if (slot >= job->bones && slot < AVDISP_MTX_SLOTS) return 0;
        }
    }
    float *slots[AVDISP_MTX_SLOTS] = {0};
    for (unsigned i = 0; i < job->bones; ++i) slots[i] = job->palette[i];
    SmbitaSkinRange range = {ph + h->skinSrcOff, vertices, job->count, slots};
    smbita_skin_range(&range);
    return 1;
}

static void actor_prepare_vertices(void *unused)
{
    (void)unused;
    for (unsigned i = 0; i < actor_jobs_count; ++i) {
        ActorSkinJob *job = &actor_skin_jobs[i];
        job->ready = actor_prepare_skin(job);
        if (!job->ready) continue;
        const u8 *base = actor_skin_vertices + job->first * 64;
        for (unsigned j = 0; j < actor_worker_plan_count; ++j) {
            const ActorPackPlan *plan = &actor_pack_plans[j];
            if (plan->serial != job->serial) continue;
            const struct DrawColor fixed_color = { .useVtxColor = 0 };
            const u8 material[4] = {plan->color.r, plan->color.g, plan->color.b, plan->color.a};
            float fixed[16];
            float *out = actor_packed_vertices + plan->first * 16;
            for (unsigned k = 0; k < 4; ++k) fixed[6 + k] = (float)material[k] / 255.0f;
            for (unsigned k = 0; k < plan->count; ++k, out += 16) {
                const u8 *vertex = base + actor_pack_offsets[plan->first + k];
                if (plan->color.useVtxColor)
                    for (unsigned c = 0; c < 4; ++c) fixed[6 + c] = (float)vertex[0x30 + c] / 255.0f;
                smbita_deform_f32(out, (const float *)vertex, &fixed_color, fixed, plan->textured);
            }
        }
    }
}

void smbita_actor_prepare_apes(void);

void smbita_actor_job_begin(void)
{
    actor_skin_active = NULL;
    if (!smbita_core0_feature(4096u) || smbita_core0_feature(4u)) return;
    if (!actor_skin_vertices) {
        actor_skin_vertices = malloc((ACTOR_VERTICES + ACTOR_PACK_VERTICES) * 64u);
        if (!actor_skin_vertices) return;
        actor_packed_vertices = (float *)(actor_skin_vertices + ACTOR_VERTICES * 64u);
    }
    actor_jobs_count = actor_skin_count = 0;
    smbita_actor_prepare_apes();
    if (actor_jobs_count && (actor_plan_count == ACTOR_STREAMS || actor_pack_count >= ACTOR_PACK_VERTICES - 2048u)) {
        int live = 0;
        for (unsigned i = 0; i < actor_jobs_count && !live; ++i)
            for (unsigned j = 0; j < actor_plan_count; ++j)
                if (actor_pack_plans[j].serial == actor_skin_jobs[i].serial) { live = 1; break; }
        if (!live) {
            actor_plan_count = actor_pack_count = 0;
            memset(actor_stream_lookup, 0, sizeof actor_stream_lookup);
        }
    }
    actor_worker_plan_count = actor_plan_count;
    if (actor_jobs_count) actor_jobs_running = smbita_wave_jobs_begin(actor_prepare_vertices, NULL);
}

void smbita_actor_job_end(void)
{
    actor_skin_active = NULL;
    if (!actor_jobs_running) return;
    uint64_t start = 0;
    if (smbita_core0_audit && !smbita_wave_jobs_ready()) start = sceKernelGetSystemTimeWide();
    smbita_wave_jobs_wait();
    if (start) smbita_actor_job_note(1, 0, 0, sceKernelGetSystemTimeWide() - start);
    actor_jobs_running = 0;
}

static int smbita_actor_use_skin(const struct GMAModel *model, u8 *ph)
{
    actor_skin_active = NULL;
    if (!actor_jobs_running || !smbita_actor_render_scope || !smbita_wave_jobs_ready()) return 0;
    for (unsigned i = 0; i < actor_jobs_count; ++i) {
        ActorSkinJob *job = &actor_skin_jobs[i];
        if (job->model != model || !job->ready || job->serial != smbita_scene_model_serial(model))
            continue;
        for (unsigned slot = 0; slot < job->bones; ++slot)
            if (!s_mtx_slot[slot] || memcmp(s_mtx_slot[slot], job->palette[slot], sizeof job->palette[slot]))
                return 0;
        const struct DeformHeader *h = (const void *)ph;
        memcpy(ph + h->vtxArrayOff, actor_skin_vertices + job->first * 64, job->count * 64);
        actor_skin_active = job;
        smbita_actor_job_note(1, job->count, job->count, 0);
        return 1;
    }
    return 0;
}

static int smbita_actor_copy_packed(float *out, const SmbitaTopology *topo, const u8 *base,
                                    const struct DrawColor *color, int textured, int compressed)
{
    const ActorSkinJob *job = actor_skin_active;
    if (!job || compressed || !smbita_actor_render_scope) return 0;
    const u8 *ph = (const u8 *)job->model + job->model->headerSize;
    const struct DeformHeader *h = (const void *)ph;
    if (base != ph + h->vtxArrayOff) return 0;
    if (!s_post_in_tev)
        for (unsigned i = 0; i < 4; ++i)
            if (s_postMult[i] != 1.0f || s_postAdd[i] != 0.0f) return 0;
    unsigned bucket = (((uintptr_t)topo->stream >> 3) ^ topo->entries ^ job->serial * 67u) &
                      (ACTOR_STREAM_LOOKUP - 1u);
    while (actor_stream_lookup[bucket]) {
        const unsigned i = actor_stream_lookup[bucket] - 1u;
        const ActorPackPlan *plan = &actor_pack_plans[i];
        bucket = (bucket + 1u) & (ACTOR_STREAM_LOOKUP - 1u);
        if (plan->serial != job->serial || plan->stream != topo->stream ||
            plan->entries != topo->entries || plan->count != topo->count || plan->textured != textured ||
            plan->color.useVtxColor != color->useVtxColor || (!color->useVtxColor &&
                (plan->color.r != color->r || plan->color.g != color->g ||
                 plan->color.b != color->b || plan->color.a != color->a))) continue;
        if (i >= actor_worker_plan_count) return 0;
        memcpy(out, actor_packed_vertices + plan->first * 16, plan->count * 64);
        smbita_actor_job_note(0, plan->count, plan->count, 0);
        return 1;
    }
    if (actor_plan_count == ACTOR_STREAMS || topo->count > ACTOR_PACK_VERTICES - actor_pack_count)
        return 0;
    const uint32_t *offsets = s_scene_offsets + topo->first;
    for (unsigned i = 0; i < topo->count; ++i)
        if (offsets[i] % 64 || offsets[i] / 64 >= job->count) return 0;
    actor_stream_lookup[bucket] = actor_plan_count + 1u;
    actor_pack_plans[actor_plan_count++] = (ActorPackPlan){
        topo->stream, job->serial, topo->entries, actor_pack_count, topo->count, *color, textured};
    memcpy(actor_pack_offsets + actor_pack_count, offsets, topo->count * sizeof *offsets);
    actor_pack_count += topo->count;
    return 0;
}
