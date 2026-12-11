#ifndef SMBITA_GX_UNIFORM_PLAN_H
#define SMBITA_GX_UNIFORM_PLAN_H

/* No assumptions about half precision, arrays or matrix packing are used on
 * the fast path until the real SDK upload has validated the complete write. */
#define UNIFORM_PLAN_CAP 32u
enum { UNIFORM_DRAW, UNIFORM_TEV, UNIFORM_ALPHA_REFS, UNIFORM_TEXTURE_SIZE, UNIFORM_ALPHA_THRESHOLD };
typedef struct {
    const SceGxmProgramParameter *parameter;
    unsigned short source_offset, destination_offset, count;
    unsigned char source, fast;
} UniformCopy;
typedef struct {
    UniformCopy copy[UNIFORM_PLAN_CAP];
    unsigned count;
} UniformPlan;

#endif
