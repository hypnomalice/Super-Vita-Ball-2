#ifndef SMBITA_GX_BACKDROP_VISIBILITY_H
#define SMBITA_GX_BACKDROP_VISIBILITY_H

/* Perspective projection without the common focal length or screen offset.
 * Only triangles actually submitted with opaque, double-sided depth writes
 * can be blockers. An enclosing box must fit wholly inside one triangle. */
typedef struct {
    float corner[3][2];
    float depth, area;
} SmbitaBackdropBlocker;

static inline int smbita_backdrop_project(const float matrix[12], const float p[3],
                                           float projected[2], float *depth) {
    float x = matrix[0]*p[0] + matrix[1]*p[1] + matrix[2]*p[2] + matrix[3];
    float y = matrix[4]*p[0] + matrix[5]*p[1] + matrix[6]*p[2] + matrix[7];
    *depth = -(matrix[8]*p[0] + matrix[9]*p[1] + matrix[10]*p[2] + matrix[11]);
    if (!(*depth > 1.0f)) return 0;
    projected[0] = x / *depth;
    projected[1] = y / *depth;
    return 1;
}

static inline float smbita_backdrop_edge(const float a[2], const float b[2], const float p[2]) {
    return (b[0]-a[0])*(p[1]-a[1]) - (b[1]-a[1])*(p[0]-a[0]);
}

static inline int smbita_backdrop_triangle(SmbitaBackdropBlocker *candidate, const float matrix[12],
                                            const float *vertices) {
    candidate->depth = 0;
    for (unsigned i = 0; i < 3; ++i) {
        float depth;
        if (!smbita_backdrop_project(matrix, vertices + i*16, candidate->corner[i], &depth)) return 0;
        if (depth > candidate->depth) candidate->depth = depth;
    }
    candidate->area = smbita_backdrop_edge(candidate->corner[0], candidate->corner[1], candidate->corner[2]);
    return candidate->area > 0.005f || candidate->area < -0.005f;
}

static inline int smbita_backdrop_occluded(const SmbitaBackdropBlocker *blocker, const float matrix[12],
                                           const float center[3], float radius) {
    if (!(radius > 0)) return 0;
    float sign = blocker->area > 0 ? 1.0f : -1.0f;
    float margin = blocker->area * sign * 0.02f;
    for (unsigned i = 0; i < 8; ++i) {
        float p[3], projected[2], depth;
        for (unsigned axis = 0; axis < 3; ++axis)
            p[axis] = center[axis] + ((i & (1u<<axis)) ? radius : -radius);
        if (!smbita_backdrop_project(matrix, p, projected, &depth) ||
            !(depth > blocker->depth * 1.02f)) return 0;
        for (unsigned edge = 0; edge < 3; ++edge)
            if (!(sign * smbita_backdrop_edge(blocker->corner[edge], blocker->corner[(edge+1)%3],
                                               projected) > margin)) return 0;
    }
    return 1;
}

#endif
