#ifndef SMBITA_VITA_ITEM_RAYCAST_H
#define SMBITA_VITA_ITEM_RAYCAST_H

/* Included after the Main Game's collision types. The banana's own group
 * can reuse a query while the rest of the collision pass stays live. */
typedef struct {
    const struct StageDef *stage;
    unsigned group, had_hit, group_won;
    float prior_height;
    Vec origin;
    struct RaycastHit hit;
    Mtx group_matrix, scratch_matrix;
} SmbitaItemRay;

extern SmbitaItemRay *smbita_item_ray_scope;

#endif
