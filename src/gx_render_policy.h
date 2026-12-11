#ifndef SMBITA_GX_RENDER_POLICY_H
#define SMBITA_GX_RENDER_POLICY_H
#include <string.h>

/* Normal Main Game and its selection screens; unknown/boot/party modes retain
 * the original path. No Stage 1 or profiler flag is required. */
static inline int smbita_main_game_render_scene(const char *mode) {
    return mode && (!strcmp(mode,"MD_GAME") || !strcmp(mode,"MD_SEL"));
}
static inline unsigned smbita_render_policy(int main_game,int gx_3d,unsigned diagnostic_pass,
        int explicit_probe,unsigned probe_render) {
    if(!gx_3d || diagnostic_pass==2) return 0;
    /* Explicit baseline/ablation probes keep their measured original meaning. */
    if(explicit_probe) return probe_render;
    return main_game ? 3u : 0u; /* STAGE_RENDER_SAFE_ALPHA / NORMAL */
}
#endif
