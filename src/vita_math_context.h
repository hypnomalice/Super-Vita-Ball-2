#ifndef SMBITA_MATH_CONTEXT_H
#define SMBITA_MATH_CONTEXT_H
extern unsigned smbita_render_math_depth;
void smbita_render_math_begin(void);
void smbita_render_math_end(void);
float pc_sqrtf(float);
float pc_sinf(float);
float pc_acosf(float);
double pc_sin(double);
double pc_cos(double);
/* Shared mathutil is also used by collision/physics. Only render calls switch
 * libm implementation. No fast-math or changed contraction is enabled here. */
static inline float smbita_context_sqrtf(float x) {
    return smbita_render_math_depth ? __builtin_sqrtf(x) : pc_sqrtf(x);
}
static inline float smbita_context_sinf(float x) {
    return smbita_render_math_depth ? __builtin_sinf(x) : pc_sinf(x);
}
static inline float smbita_context_acosf(float x) {
    return smbita_render_math_depth ? __builtin_acosf(x) : pc_acosf(x);
}
static inline double smbita_context_sin(double x) {
    return smbita_render_math_depth ? __builtin_sin(x) : pc_sin(x);
}
static inline double smbita_context_cos(double x) {
    return smbita_render_math_depth ? __builtin_cos(x) : pc_cos(x);
}
#endif
