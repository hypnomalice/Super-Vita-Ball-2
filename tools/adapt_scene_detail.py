"""Use original GMA detail levels and reduce repeated backdrop work on Vita."""
from pathlib import Path
import sys


def edit(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Review scene-detail source boundary: " + old)
    return text.replace(old, new)


def adapt(text, unit):
    if unit == "game_mode.c":
        # Both sites must select the same asset, including multiplayer handoff.
        text = edit(text, "modeCtrl.currPlayer : 0xFF, 0,\n",
                    "modeCtrl.currPlayer : 0xFF, 1,\n")
        return edit(text, "preload_ape(active_monkey_id[next], 0, 0, 1);",
                    "preload_ape(active_monkey_id[next], 1, 0, 1);")

    if unit == "stage.c":
        # This boundary runs once for a new archive, before gameplay uses it.
        text = edit(text, '    fn_1_57A70(stageId);\n    g_something_with_init_or_maybe_leftover_from_smb1();',
                    '''    if (smbita_world_atlas_prefetch) smbita_world_atlas_prefetch(stageId);
    fn_1_57A70(stageId);
    g_something_with_init_or_maybe_leftover_from_smb1();''')
        text = edit(text, '        lbl_1_data_2EFB8 = stageId;\n        DVDChangeDir("stage");',
                    '''        lbl_1_data_2EFB8 = stageId;
        if (smbita_texture_cache_stage) smbita_texture_cache_stage(stageId);
        DVDChangeDir("stage");''')
        text = edit(text, '        OSSetCurrentHeap(oldHeap);\n        DVDChangeDir("/");\n    }\n}\n\nstruct NlObj **lbl_1_data_2F050', '''
        OSSetCurrentHeap(oldHeap);
        DVDChangeDir("/");
        if (smbita_world_load_stage) smbita_world_load_stage(stageId);
        if (smbita_minimap_terrain_prepare) smbita_minimap_terrain_prepare(stageId);
    }
}

struct NlObj **lbl_1_data_2F050''')
        return ('extern void smbita_world_load_stage(unsigned) __attribute__((weak));\n'
                'extern void smbita_world_atlas_prefetch(unsigned) __attribute__((weak));\n'
                'extern void smbita_minimap_terrain_prepare(unsigned) __attribute__((weak));\n'
                'extern void smbita_texture_cache_stage(unsigned) __attribute__((weak));\n') + edit(
            text, "if (size > lod->minSize)\n            return lod->model;", """
        if (size > lod->minSize) {
            /* Select at most one coarser authored mesh. Preserve null/culled
             * entries, close-ups, and models with translucent geometry. */
            struct GMAModel *visible = lod->model;
            if (visible && i + 1 < ref->lodCount && size < 160.0f &&
                size * 0.5f <= lod->minSize && lod[1].model &&
                !visible->translucentShapeCount && !lod[1].model->translucentShapeCount &&
                lod[1].model != visible) {
                ++g_smbita_detail_lods;
                return lod[1].model;
            }
            return visible;
        }""").replace("struct GMAModel *g_some_draw_func4(struct StageModelRef *ref, float scale)\n{",
                       "unsigned g_smbita_detail_lods;\nstruct GMAModel *g_some_draw_func4(struct StageModelRef *ref, float scale)\n{")

    if unit != "background.c":
        raise ValueError(unit)
    load="g_bg_gma = g_load_gma(gmaFileName, g_bg_tpl);"
    text=edit(text,load,load+"\n                if (smbita_world_background) smbita_world_background(g_bg_gma,bgName);")
    text=edit(text, "            sprintf(gmaFileName, \"%s.gma\", bgName);\n            sprintf(tplFileName, \"%s.tpl\", bgName);\n            queue_disc_read",
              "            if (smbita_world_prefetch_background) smbita_world_prefetch_background(bgName);\n            sprintf(gmaFileName, \"%s.gma\", bgName);\n            sprintf(tplFileName, \"%s.tpl\", bgName);\n            queue_disc_read")
    text=edit(text,"                g_something_freeing_heap(g_bg_gma);",
              "                if (smbita_world_background) smbita_world_background(NULL,NULL);\n                g_something_freeing_heap(g_bg_gma);")
    text=("struct GMA;\nextern void smbita_world_background(struct GMA *,const char *) __attribute__((weak));\n"
          "extern unsigned smbita_world_prefetch_background(const char *) __attribute__((weak));\n")+text
    anchor = "void g_render_foreground_objects(Mtx viewFromWorld, struct StageBgModel *bgObj, int bgObjCount)\n{"
    text = edit(text, anchor, """/* Each entry stores numeric inputs and a local matrix only. Stage reloads
 * can recycle an address; all nine transform components must still match. */
struct SmbitaBackdropTransform {
    const struct StageBgModel *owner;
    unsigned serial;
    Vec pos, scale;
    s16 rotX, rotY, rotZ;
    Mtx local;
};
static struct SmbitaBackdropTransform s_backdrop_transform[256];
static unsigned s_backdrop_serial;
unsigned g_smbita_detail_small, g_smbita_detail_transforms;
extern unsigned smbita_backdrop_detail_pixels __attribute__((weak));
""" + anchor + """
    int backdrop = bgObj && stagedef && bgObj == stagedef->bgModels;
""")
    first = text.index(anchor)
    last = text.index("void fn_1_71844(", first)
    body = text[first:last]
    body = edit(body, "    for (i = 0; i < bgObjCount; i++, bgObj++)", """
    unsigned render_ticket = 0;
    if (&smbita_fidelity_scene_enabled && smbita_fidelity_scene_enabled && backdrop && bgObjCount >= 8 && bgObjCount <= 256) {
        SmbitaPlacement *jobs = smbita_render_jobs_begin(bgObjCount);
        if (jobs) {
            for (i=0; i<bgObjCount; ++i) {
                struct StageBgModel *object=bgObj+i;
                const struct SmbitaBackdropTransform *t=s_backdrop_transform+i;
                jobs[i].serial=0;
                if (!object->model || object->anim || t->owner!=object) continue;
                jobs[i].serial=t->serial;
                memcpy(jobs[i].local,t->local,sizeof jobs[i].local);
                memcpy(jobs[i].center,&object->model->boundSphereCenter,sizeof jobs[i].center);
                float largest=MAX(object->scale.x,object->scale.y);
                jobs[i].radius=object->model->boundSphereRadius * MAX(object->scale.z,largest);
            }
            render_ticket=smbita_render_jobs_publish(viewFromWorld,frustumViewNormals);
        }
    }
    for (i = 0; i < bgObjCount; i++, bgObj++)""")
    old = """        mtxa_from_mtx(viewFromWorld);
        mtxa_translate(&bgObj->pos);
        mtxa_rotate_z(bgObj->rotZ);
        mtxa_rotate_y(bgObj->rotY);
        mtxa_rotate_x(bgObj->rotX);
        mtxa_scale(&bgObj->scale);"""
    body = edit(body, old, """        int prepared_visibility = -1;
        if (backdrop && !bgObj->anim) {
            struct SmbitaBackdropTransform *t = &s_backdrop_transform[(unsigned)i % 256u];
            if (t->owner != bgObj || t->rotX != bgObj->rotX || t->rotY != bgObj->rotY ||
                t->rotZ != bgObj->rotZ || memcmp(&t->pos, &bgObj->pos, sizeof(Vec)) ||
                memcmp(&t->scale, &bgObj->scale, sizeof(Vec))) {
                mtxa_from_translate(&bgObj->pos);
                mtxa_rotate_z(bgObj->rotZ);
                mtxa_rotate_y(bgObj->rotY);
                mtxa_rotate_x(bgObj->rotX);
                mtxa_scale(&bgObj->scale);
                mtxa_to_mtx(t->local);
                t->pos = bgObj->pos;
                t->scale = bgObj->scale;
                t->rotX = bgObj->rotX;
                t->rotY = bgObj->rotY;
                t->rotZ = bgObj->rotZ;
                t->owner = bgObj;
                if (!++s_backdrop_serial) ++s_backdrop_serial;
                t->serial=s_backdrop_serial;
            } else {
                ++g_smbita_detail_transforms;
            }
            float max_scale=MAX(bgObj->scale.x,bgObj->scale.y);
            float radius=model->boundSphereRadius * MAX(bgObj->scale.z,max_scale);
            Mtx prepared;
            if (render_ticket && smbita_render_jobs_get(render_ticket,i,t->serial,viewFromWorld,
                frustumViewNormals,&model->boundSphereCenter,radius,prepared,&prepared_visibility)) {
                mtxa_from_mtx(prepared);
            } else {
                mtxa_from_mtx(viewFromWorld);
                mtxa_mult_right(t->local);
            }
        } else {
""" + old + """
        }""")
    body = edit(body, "        customLightGroup = bgObj->flags >> 28;", """
        int distant_scenery = 0;
        /* Use the nearest possible depth and account for off-axis expansion.
         * The vertical focal length is in the game's 480-line reference view.
         * Keep animated, translucent, shadow and special-effect objects. */
        if (backdrop && !bgObj->anim && !bgObj->effect && !model->translucentShapeCount &&
            bgObj->translucency == 0 && !(bgObj->flags & ((1u << 5) | (1u << 24))) &&
            bgObj->scale.x > 0 && bgObj->scale.y > 0 && bgObj->scale.z > 0 &&
            g_current_camera && g_current_camera->sub28.view.tanHalfFov > 0) {
            Vec center;
            mtxa_tf_point(&model->boundSphereCenter, &center);
            float radius = scale * model->boundSphereRadius;
            float depth = -center.z;
            float off_axis = MAX(__builtin_fabsf(center.x), __builtin_fabsf(center.y));
            float detail = &smbita_backdrop_detail_pixels ? smbita_backdrop_detail_pixels : 10.0f;
            if (smbita_scene_quality_mask() & SMBITA_SIMPLIFY_SCENERY) {
                distant_scenery = radius > 0 && depth > radius &&
                    480.0f * radius * (depth + off_axis) <
                    120.0f * depth * (depth - radius) * g_current_camera->sub28.view.tanHalfFov;
                if (detail < 14.0f) detail = 14.0f;
            }
            if (radius > 0 && depth > radius &&
                480.0f * radius * (depth + off_axis) <
                detail * depth * (depth - radius) * g_current_camera->sub28.view.tanHalfFov) {
                ++g_smbita_detail_small;
                continue;
            }
        }
        customLightGroup = bgObj->flags >> 28;""")
    body = edit(body, "if (g_is_sphere_visible_scaled(&model->boundSphereCenter, model->boundSphereRadius, scale) == 0)",
                "if (prepared_visibility == 0 || (prepared_visibility < 0 && !g_is_sphere_visible_scaled(&model->boundSphereCenter, model->boundSphereRadius, scale)))")
    body = edit(body, "    unsigned render_ticket = 0;", """    int packet_sequence = backdrop && current_stage_id == 52 &&
        &smbita_gear_packet_mode && smbita_gear_packet_mode == 3 &&
        smbita_gear_sequence_begin && smbita_gear_sequence_end && smbita_gear_boundary &&
        smbita_gear_sequence_begin();
    const unsigned backdrop_options = backdrop && !(g_some_render_flag.flags & (1 << 2)) ?
        (smbita_scene_quality_mask() & (SMBITA_BACKDROP_FLAGS | SMBITA_CHEAP_LIQUID | SMBITA_BACKDROP_SECTORS)) : 0;
    if (backdrop_options) smbita_backdrop_begin_view();
    unsigned render_ticket = 0;""")
    body = edit(body, "        effect = bgObj->effect;", """        effect = bgObj->effect;
        if (packet_sequence && (effect || r27 || bgObj->translucency >= FLT_EPSILON))
            smbita_gear_boundary();""")
    body = edit(body, """    if (scrollActive != 0)
        g_something_with_texture_scroll_2(0);""", """    if (packet_sequence) smbita_gear_sequence_end();
    if (scrollActive != 0)
        g_something_with_texture_scroll_2(0);""")
    body = edit(body, """        if (bgObj->translucency < FLT_EPSILON)
            avdisp_draw_model_unculled_sort_auto(model);""", """        if (bgObj->translucency < FLT_EPSILON) {
            unsigned tier = 0, cheap_liquid = 0;
            if (backdrop_options && !(bgObj->flags & ((1u << 5) | (1u << 24))) &&
                (backdrop_options & SMBITA_CHEAP_LIQUID) && !model->translucentShapeCount) {
                Vec center;
                mtxa_tf_point(&model->boundSphereCenter, &center);
                float radius = scale * model->boundSphereRadius;
                cheap_liquid = radius > 0 && -center.z > 5.0f * radius;
            }
            if (backdrop_options && !scrollActive && (!effect || !effect->textureScroll) &&
                !(bgObj->flags & ((1u << 5) | (1u << 24))) &&
                bgObj->scale.x > 0 && bgObj->scale.y > 0 && bgObj->scale.z > 0) {
                Vec center;
                mtxa_tf_point(&model->boundSphereCenter, &center);
                float radius = scale * model->boundSphereRadius;
                float depth = -center.z;
                if ((backdrop_options & SMBITA_BACKDROP_OCCLUSION) && !effect && !bgObj->anim &&
                    !model->translucentShapeCount &&
                    smbita_backdrop_hidden(&mtxa->mtxA[0][0], &model->boundSphereCenter.x,
                                           model->boundSphereRadius)) {
                    if (customLightGroup > 0) pop_light_group();
                    HFR_UNTAG();
                    continue;
                }
                if ((backdrop_options & SMBITA_BACKDROP_MESHES) && radius > 0.0f && depth > 3.0f * radius)
                    tier = 1;
                if ((backdrop_options & SMBITA_BACKDROP_LAYERS) && radius > 0.0f && depth > 10.0f * radius)
                    tier = 2;
                if (tier && (backdrop_options & (SMBITA_BACKDROP_CHUNKS | SMBITA_BACKDROP_SECTORS)) &&
                    i + 1 < bgObjCount &&
                    !bgObj->anim && !effect && !customLightGroup && !r27) {
                    const unsigned limit = backdrop_options & SMBITA_BACKDROP_SECTORS ? 8 : 2;
                    Mtx local[8], eye;
                    struct GMAModel *models[8] = { model };
                    memcpy(local[0], s_backdrop_transform[(unsigned)i % 256u].local, sizeof local[0]);
                    mtxa_to_mtx(eye);
                    unsigned offered = 1;
                    for (; offered < limit && i + (int)offered < bgObjCount; ++offered) {
                        const struct StageBgModel *next = bgObj + offered;
                        if (!next->model || next->model->mtxCount || next->effect || next->anim ||
                            next->flags != bgObj->flags || next->translucency ||
                            next->scale.x <= 0 || next->scale.y <= 0 || next->scale.z <= 0) break;
                        mtxa_from_translate(&next->pos);
                        mtxa_rotate_z(next->rotZ);
                        mtxa_rotate_y(next->rotY);
                        mtxa_rotate_x(next->rotX);
                        mtxa_scale(&next->scale);
                        mtxa_to_mtx(local[offered]);
                        mtxa_from_mtx(viewFromWorld);
                        mtxa_mult_right(local[offered]);
                        Vec other;
                        mtxa_tf_point(&next->model->boundSphereCenter, &other);
                        float other_scale = MAX(next->scale.x, MAX(next->scale.y, next->scale.z));
                        float other_radius = other_scale * next->model->boundSphereRadius;
                        const unsigned other_tier = other_radius <= 0 ? 0 :
                            ((backdrop_options & SMBITA_BACKDROP_LAYERS) && -other.z > 10.0f * other_radius) ? 2 :
                            ((backdrop_options & SMBITA_BACKDROP_MESHES) && -other.z > 3.0f * other_radius) ? 1 : 0;
                        const float distance = __builtin_fabsf(next->pos.x-bgObj->pos.x)
                            + __builtin_fabsf(next->pos.y-bgObj->pos.y)
                            + __builtin_fabsf(next->pos.z-bgObj->pos.z);
                        if (other_tier != tier || distance > 4.0f * (radius + other_radius) ||
                            !g_is_sphere_visible_scaled(&next->model->boundSphereCenter,
                                                       next->model->boundSphereRadius, other_scale)) break;
                        models[offered] = next->model;
                    }
                    unsigned drawn = 0;
                    if (offered >= 2) {
                        load_gx_pos_nrm_mtx(viewFromWorld, 0);
                        drawn = smbita_backdrop_draw_chunk((unsigned)i, models,
                                    (const float (*)[12])local, offered, tier - 1);
                    }
                    mtxa_from_mtx(eye);
                    load_gx_pos_nrm_mtx(eye, 0);
                    if (drawn) {
                        i += drawn - 1;
                        bgObj += drawn - 1;
                        HFR_UNTAG();
                        continue;
                    }
                }
            }
            int packet_scope = backdrop && current_stage_id == 52 && !effect &&
                &smbita_gear_packet_mode && smbita_gear_packet_mode && smbita_gear_begin &&
                smbita_gear_end && smbita_gear_begin();
            unsigned previous_scenery = smbita_far_scenery;
            unsigned previous_liquid = smbita_distant_liquid;
            smbita_far_scenery = distant_scenery && !r27;
            smbita_distant_liquid = cheap_liquid;
            if (tier) smbita_backdrop_view_model(&mtxa->mtxA[0][0], tier, !effect && !bgObj->anim);
            avdisp_draw_model_unculled_sort_auto(model);
            if (tier) smbita_backdrop_view_model(NULL, 0, 0);
            smbita_far_scenery = previous_scenery;
            smbita_distant_liquid = previous_liquid;
            if (packet_scope) smbita_gear_end();
            if (packet_sequence && r27) smbita_gear_boundary();
        }""")
    return ('extern int smbita_gear_packet_mode __attribute__((weak));\n'
            'extern int smbita_gear_begin(void) __attribute__((weak));\n'
            'extern void smbita_gear_end(void) __attribute__((weak));\n'
            'extern int smbita_gear_sequence_begin(void) __attribute__((weak));\n'
            'extern void smbita_gear_sequence_end(void) __attribute__((weak));\n'
            'extern void smbita_gear_boundary(void) __attribute__((weak));\n'
            '#include <string.h>\n#include "vita_render_jobs.h"\n#include "gx_scene_quality.h"\n'
            'extern void smbita_backdrop_begin_view(void);\n'
            'extern void smbita_backdrop_view_model(const float *, unsigned, int);\n'
            'extern int smbita_backdrop_hidden(const float *, const float *, float);\n'
            'struct GMAModel;\n'
            'extern unsigned smbita_backdrop_draw_chunk(unsigned, struct GMAModel *const [], const float [][12], unsigned, unsigned);\n'
            'extern unsigned smbita_distant_liquid;\n'
            'extern unsigned smbita_far_scenery;\n#pragma weak smbita_fidelity_scene_enabled\n'
            '#pragma weak smbita_render_jobs_begin\n#pragma weak smbita_render_jobs_publish\n'
            '#pragma weak smbita_render_jobs_get\n') + text[:first] + body + text[last:]


if __name__ == "__main__":
    source, output = map(Path, sys.argv[1:])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(adapt(source.read_text(), source.name))
