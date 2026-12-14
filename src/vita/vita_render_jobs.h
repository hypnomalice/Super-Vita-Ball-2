#ifndef SMBITA_VITA_RENDER_JOBS_H
#define SMBITA_VITA_RENDER_JOBS_H

enum { SMBITA_RENDER_PLACEMENTS = 256 };
typedef struct {
    unsigned serial;
    float local[3][4];
    float center[3], radius;
} SmbitaPlacement;

/* Main thread owns all game pointers and GXM calls. The worker sees copied
 * numbers for this pass only. A late result always takes the original path. */
SmbitaPlacement *smbita_render_jobs_begin(unsigned count);
unsigned smbita_render_jobs_publish(const void *view, const void *normals);
int smbita_render_jobs_get(unsigned ticket, unsigned index, unsigned serial,
                           const void *view, const void *normals, const void *center,
                           float radius, void *matrix, int *visible);
void smbita_render_jobs_stop(void);
int smbita_wave_jobs_begin(void (*decode)(void *), void *input);
int smbita_wave_jobs_ready(void);
void smbita_wave_jobs_wait(void);
void smbita_wave_jobs_stop(void);
extern unsigned smbita_wave_vertices, smbita_wave_candidates, smbita_wave_max_strip;
extern unsigned smbita_render_job_hits;
extern int smbita_fidelity_scene_enabled;
#endif
