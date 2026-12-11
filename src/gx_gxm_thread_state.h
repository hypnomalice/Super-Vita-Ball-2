#ifndef SMBITA_GXM_THREAD_STATE_H
#define SMBITA_GXM_THREAD_STATE_H

#include <psp2/kernel/threadmgr.h>
#include <psp2/gxm.h>

/* Set at initialization, before the producer and renderer overlap. */
static int rt_enabled;
static SceUID rt_owner = -1, rt_producer = -1;
static unsigned rt_present_drains_static;
static unsigned rt_particle_hint, rt_actor_reference, rt_texmtx2_mask;
static unsigned rt_specular_coords;
static unsigned rt_shader_serial, rt_projection_serial, rt_lighting_serial, rt_fog_serial;
static const GxTevConsts *rt_core_tev;
static GxmTexture *const *rt_draw_textures;
static const SceGxmTexture *rt_draw_descriptors;
static void rt_before_present_log(uint64_t now, uint64_t swap);
static void rt_zgx_finish_capture(void);
static size_t rt_format_metrics(char *line, size_t capacity);

static int rt_on_producer(void) {
    return rt_enabled && sceKernelGetThreadId() == rt_producer;
}

/* Keep all calls between backend functions on the context owner. Calls from
 * GX and game code enter the queue through the public wrappers below. */
#define smbita_gxm_set_native_packets rt_raw_set_native_packets
#define smbita_gxm_particle_register rt_raw_particle_register
#define smbita_gxm_particle_registered rt_raw_particle_registered
#define smbita_gxm_diagnostic_menu_pass rt_raw_diagnostic_menu_pass
#define smbita_gxm_diagnostic_dim_quad rt_raw_diagnostic_dim_quad
#define smbita_gxm_workload_probe_update rt_raw_workload_probe_update
#define smbita_gxm_alloc_static_vbo rt_raw_alloc_static_vbo
#define smbita_gxm_static_vbo_generation rt_raw_static_vbo_generation
#define smbita_gxm_static_bounds rt_raw_static_bounds
#define smbita_gxm_early_visible rt_raw_early_visible
#define smbita_gxm_prof_snapshot rt_raw_prof_snapshot
#define smbita_gxm_prepared_texture rt_raw_prepared_texture
#define smbita_gxm_draw_minimap_terrain rt_raw_draw_minimap_terrain
#define smbita_gxm_stage_atlas_create rt_raw_stage_atlas_create
#define smbita_gxm_stage_atlas_destroy rt_raw_stage_atlas_destroy
#define smbita_gxm_draw_material_batch rt_raw_draw_material_batch
#define smbita_gxm_draw_stage_atlas rt_raw_draw_stage_atlas
#define smbita_gxm_dev_stage_barrier rt_raw_dev_stage_barrier
#define smbita_gxm_background_begin rt_raw_background_begin
#define smbita_gxm_background_end rt_raw_background_end
#define smbita_gxm_background_enabled rt_raw_background_enabled
#define smbita_gxm_world_end rt_raw_world_end
#define smbita_gxm_zgx_invalidate rt_raw_zgx_invalidate
#define smbita_gxm_retained_shape rt_raw_retained_shape
#define smbita_gear_begin rt_raw_gear_begin
#define smbita_gear_end rt_raw_gear_end
#define smbita_gear_sequence_begin rt_raw_gear_sequence_begin
#define smbita_gear_sequence_end rt_raw_gear_sequence_end
#define smbita_gear_boundary rt_raw_gear_boundary

#endif
