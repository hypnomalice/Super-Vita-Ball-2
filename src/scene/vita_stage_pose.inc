/* Included by stage.c with the original itemgroup and matrix declarations. */
typedef struct {
    Vec position, origin;
    S16Vec rotation, origin_rotation;
    Mtx matrix;
    int valid;
} SmbitaStagePose;

static SmbitaStagePose stage_pose[512];

static int stage_pose_basis_matches(const SmbitaStagePose *pose, const S16Vec *rotation,
                                    const struct StageCollHeader *coll)
{
    return pose->valid &&
           pose->rotation.x == rotation->x && pose->rotation.y == rotation->y &&
           pose->rotation.z == rotation->z &&
           pose->origin_rotation.x == coll->initRot.x && pose->origin_rotation.y == coll->initRot.y &&
           pose->origin_rotation.z == coll->initRot.z;
}

static void stage_pose_build(Vec *position, const S16Vec *rotation,
                             struct StageCollHeader *coll, Mtx transform)
{
    mtxa_from_translate(position);
    mtxa_rotate_z(rotation->z);
    mtxa_rotate_y(rotation->y);
    mtxa_rotate_x(rotation->x - coll->initRot.x);
    mtxa_rotate_y(-coll->initRot.y);
    mtxa_rotate_z(-coll->initRot.z);
    mtxa_translate_neg(&coll->initPos);
    mtxa_to_mtx(transform);
}

static void stage_pose_rebase(const SmbitaStagePose *memo, const Vec *position,
                             struct StageCollHeader *coll, Mtx transform)
{
    memcpy(transform, memo->matrix, sizeof memo->matrix);
    transform[0][3] = position->x;
    transform[1][3] = position->y;
    transform[2][3] = position->z;
    mtxa_from_mtx(transform);
    mtxa_translate_neg(&coll->initPos);
    mtxa_to_mtx(transform);
}

static void stage_pose_update(struct ItemGroup *ig, struct StageCollHeader *coll, unsigned index)
{
    SmbitaStagePose *memo = index < sizeof stage_pose / sizeof stage_pose[0]
        ? &stage_pose[index] : NULL;
    const int current_basis = memo && stage_pose_basis_matches(memo, &ig->rot, coll);
    const int previous_basis = memo && stage_pose_basis_matches(memo, &ig->prevRot, coll);
    const int same_origin = (current_basis || previous_basis) &&
        !memcmp(&memo->origin, &coll->initPos, sizeof memo->origin);
    const int current_hit = current_basis && same_origin && !memcmp(&memo->position, &ig->pos, sizeof ig->pos);
    const int previous_hit = previous_basis && same_origin && !memcmp(&memo->position, &ig->prevPos, sizeof ig->prevPos);
    if (current_hit)
        memcpy(ig->transform, memo->matrix, sizeof memo->matrix);
    else if (current_basis)
        stage_pose_rebase(memo, &ig->pos, coll, ig->transform);
    else
        stage_pose_build(&ig->pos, &ig->rot, coll, ig->transform);

    if (previous_hit) {
        memcpy(ig->prevTransform, memo->matrix, sizeof memo->matrix);
        /* Leave the matrix stack at the previous pose, as the original does. */
        mtxa_from_mtx(memo->matrix);
    } else if (previous_basis) {
        stage_pose_rebase(memo, &ig->prevPos, coll, ig->prevTransform);
    } else {
        stage_pose_build(&ig->prevPos, &ig->prevRot, coll, ig->prevTransform);
    }

    if (memo && !current_hit) {
        memo->position = ig->pos;
        memo->rotation = ig->rot;
        memo->origin = coll->initPos;
        memo->origin_rotation = coll->initRot;
        memcpy(memo->matrix, ig->transform, sizeof memo->matrix);
        memo->valid = 1;
    }
}
