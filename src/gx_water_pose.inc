/* Water cloth has per-instance bones, even when several objects share a
 * model. Cache only the posed position and normal; keep live draw state,
 * texcoords and simulation on their original paths. */
enum { WATER_POSE_SLOTS = 32, WATER_POSE_VERTICES = 8192 };
typedef struct {
    const void *cloth;
    const struct GMAModel *model;
    unsigned serial, first, count, frame;
    int valid;
} WaterPose;

static struct {
    const void *cloth;
    const struct GMAModel *model;
    unsigned generation, vertices, entries;
    WaterPose pose[WATER_POSE_SLOTS];
    float cached[WATER_POSE_VERTICES][6];
} water_pose;

void smbita_water_bind_pose(const struct GMAModel *model, const void *cloth)
{
    water_pose.model = model;
    water_pose.cloth = cloth;
}

static WaterPose *water_pose_entry(const struct GMAModel *model, unsigned count)
{
    unsigned serial = smbita_scene_model_serial(model);
    if (!serial || !count) return NULL;
    if (water_pose.generation != s_join_generation) {
        water_pose.generation = s_join_generation;
        water_pose.vertices = water_pose.entries = 0;
    }
    for (unsigned i = 0; i < water_pose.entries; ++i) {
        WaterPose *pose = water_pose.pose + i;
        if (pose->cloth == water_pose.cloth && pose->model == model &&
            pose->serial == serial && pose->count == count) return pose;
    }
    if (water_pose.entries == WATER_POSE_SLOTS || count > WATER_POSE_VERTICES - water_pose.vertices)
        return NULL;
    WaterPose *pose = water_pose.pose + water_pose.entries++;
    *pose = (WaterPose){.cloth = water_pose.cloth, .model = model, .serial = serial,
                        .first = water_pose.vertices, .count = count};
    water_pose.vertices += count;
    return pose;
}

static void skin_water_pose(const struct GMAModel *model, u8 *header)
{
    if (water_pose.model != model || !water_pose.cloth || !smbita_core0_feature(512u)) {
        skin_transform(header);
        return;
    }
    const struct DeformHeader *deform = (const struct DeformHeader *)header;
    WaterPose *pose = water_pose_entry(model, deform->vtxCount);
    if (!pose) {
        skin_transform(header);
        return;
    }
    const unsigned frame = smbita_render_frame_serial();
    const int reuse = pose->valid && (pose->frame == frame ||
        ((frame & 1u) && frame - pose->frame == 1u));
    if (!reuse) skin_transform(header);
    u8 *vertex = header + deform->vtxArrayOff;
    for (unsigned i = 0; i < pose->count; ++i, vertex += 0x40) {
        float *saved = water_pose.cached[pose->first + i];
        if (reuse) memcpy(vertex, saved, sizeof water_pose.cached[0]);
        else memcpy(saved, vertex, sizeof water_pose.cached[0]);
    }
    if (!reuse) {
        pose->frame = frame;
        pose->valid = 1;
    }
    if (smbita_core0_audit) smbita_water_pose_note(reuse, pose->count);
}
