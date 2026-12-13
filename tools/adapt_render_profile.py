#!/usr/bin/env python3
"""Time coarse polydisp phases, rather than adding per-vertex timers."""
import argparse,re
from pathlib import Path
from adapt_gx_state_guards import function_span

def instrument(source,name,calls):
    a,_,b=function_span(source,name);body=source[a:b]
    for call,phase in calls:
        count=body.count(call+';')
        if not count:raise ValueError('Review render timing boundary '+name+' '+call)
        body=body.replace(call+';',f'SMBITA_RENDER_TIME({phase}, {call});')
    return source[:a]+body+source[b:]

def adapt(source):
    source=instrument(source,'polydisp_main',[
        ('light_main()','LOAD_RENDER_LIGHTS'),('fog_main()','LOAD_RENDER_LIGHTS'),
        ('draw_stage_shadows()','LOAD_RENDER_SHADOWS'),
        ('draw_func_handler()','LOAD_RENDER_DISPATCH'),
        ('g_something_with_view_stage2()','LOAD_RENDER_DISPATCH'),
        ('g_something_with_rend_efc(1)','LOAD_RENDER_REFLECTION'),
        ('g_something_with_rend_efc(2)','LOAD_RENDER_REFLECTION'),
        ('g_draw_minimap()','LOAD_RENDER_MINIMAP')])
    source=instrument(source,'game_main_draw_func',[
        ('g_something_with_rend_efc(4)','LOAD_RENDER_CAPTURE'),
        ('g_draw_stage()','LOAD_RENDER_STAGE'),('g_draw_bg()','LOAD_RENDER_BACKGROUND'),
        ('g_draw_ball_and_ape()','LOAD_RENDER_ACTORS'),('g_draw_effects()','LOAD_RENDER_EFFECTS'),
        ('ord_tbl_draw_nodes()','LOAD_RENDER_GRAPH'),('draw_items()','LOAD_RENDER_ITEMS'),
        ('g_draw_stobjs()','LOAD_RENDER_ITEMS')])
    source=instrument(source,'g_draw_world_child',[
        ('g_draw_stage()','LOAD_RENDER_STAGE'),('g_draw_bg()','LOAD_RENDER_BACKGROUND'),
        ('g_draw_ball_and_ape()','LOAD_RENDER_ACTORS'),('ord_tbl_draw_nodes()','LOAD_RENDER_GRAPH'),
        ('draw_items()','LOAD_RENDER_ITEMS'),('g_draw_stobjs()','LOAD_RENDER_ITEMS')])
    source=instrument(source,'draw_stage_shadows',[
        ('draw_ball_shadow()','LOAD_RENDER_SHADOW_BALL'),('draw_item_shadows()','LOAD_RENDER_SHADOW_ITEMS'),
        ('g_draw_goal_and_wormhole_shadows()','LOAD_RENDER_SHADOW_MODELS'),
        ('g_draw_bg_model_shadows()','LOAD_RENDER_SHADOW_BG')])
    # This opt-in measurement removes world submission at its entry points.
    # Keep the order-table drain so actor and item callbacks still execute.
    for phase in ('STAGE', 'BACKGROUND', 'MINIMAP', 'SHADOWS', 'CAPTURE'):
        source = re.sub(
            rf'SMBITA_RENDER_TIME\(LOAD_RENDER_{phase}, ([^;]+)\);',
            rf'SMBITA_WORLD_BENCHMARK(LOAD_RENDER_{phase}, \1);', source)
    return '''#include "vita_load_prof.h"
extern unsigned smbita_world_benchmark_stage;
extern unsigned smbita_backdrop_benchmark_stage;
extern int smbita_dev_benchmark_active(void);
#define SMBITA_WORLD_BENCHMARK(phase, call) do { \\
    if ((phase) == LOAD_RENDER_BACKGROUND && smbita_backdrop_benchmark_stage && \\
        (int)smbita_backdrop_benchmark_stage == current_stage_id && main_mode == 2 && \\
        sub_mode == 0x33 && smbita_dev_benchmark_active()) break; \\
    if (!smbita_world_benchmark_stage || current_stage_id != (int)smbita_world_benchmark_stage || \\
        main_mode != 2 || sub_mode != 0x33) { \\
        SMBITA_RENDER_TIME(phase, call); \\
    } \\
} while (0)
#define SMBITA_RENDER_TIME(phase, call) do { \\
    SmbitaRenderScope smbita_scope=smbita_render_prof_begin(phase); \\
    unsigned smbita_saved_deferred = smbita_deferred_scope; \\
    int smbita_saved_view = smbita_platform_main_view; \\
    int smbita_saved_background = smbita_retained_background_view; \\
    unsigned smbita_saved_actors = smbita_actor_render_scope; \\
    if ((phase) == LOAD_RENDER_GRAPH) smbita_deferred_scope = 1; \\
    if ((phase) == LOAD_RENDER_STAGE) smbita_platform_main_view = main_mode == 2; \\
    if ((phase) == LOAD_RENDER_BACKGROUND) smbita_retained_background_view = main_mode == 2; \\
    if ((phase) == LOAD_RENDER_ACTORS) smbita_actor_render_scope = 1; \\
    call; \\
    smbita_actor_render_scope = smbita_saved_actors; \\
    smbita_platform_main_view = smbita_saved_view; \\
    smbita_retained_background_view = smbita_saved_background; \\
    if ((phase) == LOAD_RENDER_GRAPH) smbita_deferred_scope = smbita_saved_deferred; \\
    smbita_render_prof_end(phase,smbita_scope); \\
} while (0)
unsigned smbita_deferred_scope;
int smbita_platform_main_view;
int smbita_retained_background_view;
'''+source.replace('#include "pool.h"', '#include "pool.h"\n#include "stage.h"', 1)


def adapt_stage_draw(source):
    start, brace, end = function_span(source, 'g_draw_stage_models')
    body = source[brace+1:end]
    loop = '    for (i = 0; i < stagedef->itemGroupCount; i++, ig++, coll++)'
    draw = '            else\n                avdisp_draw_model_unculled_sort_never(model);'
    finish = '    g_handle_hardcoded_special_case_stages();'
    for marker in (loop, draw, finish):
        if body.count(marker) != 1:
            raise ValueError('Review rigid audit boundary ' + marker)
    body = body.replace(loop, '    if (smbita_rigid_audit_begin) smbita_rigid_audit_begin();\n'+loop)
    body = body.replace(draw, '''            else {
                unsigned previous = 0;
                if (&smbita_rigid_audit_group) {
                    previous = smbita_rigid_audit_group;
                    smbita_rigid_audit_group = coll->textureScroll ? 0 : i + 1;
                }
                avdisp_draw_model_unculled_sort_never(model);
                if (&smbita_rigid_audit_group) smbita_rigid_audit_group = previous;
            }''')
    body = body.replace(finish, '    if (smbita_rigid_audit_end) smbita_rigid_audit_end();\n'+finish)
    # Tag only base geometry from actual moving groups. Render the original
    # shadows and reflective/custom work at their original boundaries.
    body = body.replace('    shadow = g_check_some_condition(6);', '''    shadow = g_check_some_condition(6);
    int platform_batch = smbita_platform_main_view &&
        (smbita_scene_quality_mask() & SMBITA_MOVING_PLATFORMS);''')
    body = body.replace('                avdisp_draw_model_unculled_sort_never(model);', '''                smbita_moving_platform_group = platform_batch && i && coll->anim && !coll->textureScroll ? i + 1 : 0;
                avdisp_draw_model_unculled_sort_never(model);
                smbita_moving_platform_group = 0;''')
    body = body.replace('            avdisp_draw_model_unculled_sort_never(model);\n            if (shadow)', '''            smbita_moving_platform_group = platform_batch && i && coll->anim && !coll->textureScroll &&
                !(inst->modelRef->flags & 0x18u) ? i + 1 : 0;
            avdisp_draw_model_unculled_sort_never(model);
            smbita_moving_platform_group = 0;
            if (shadow)''')
    body = body.replace(finish, '    if (platform_batch) smbita_moving_platform_end();\n' + finish)
    body = body.replace(loop, '''    unsigned profile_frame = smbita_render_prof_in_stage() && smbita_park_stage_profile_frame
        ? smbita_park_stage_profile_frame() : 0;
    uint64_t refs_us = 0, instances_us = 0, shadow_us = 0;
''' + loop)
    body = body.replace('        refs = coll->modelRefs;', '''        refs = coll->modelRefs;
        uint64_t span_start = profile_frame ? sceKernelGetSystemTimeWide() : 0;''')
    body = body.replace('        inst = stagedef->collHeaders[i].instances;', '''        if (profile_frame) refs_us += sceKernelGetSystemTimeWide() - span_start;
        inst = stagedef->collHeaders[i].instances;
        span_start = profile_frame ? sceKernelGetSystemTimeWide() : 0;''')
    body = body.replace('        mtxa_pop();\n        HFR_UNTAG();', '''        mtxa_pop();
        if (profile_frame) instances_us += sceKernelGetSystemTimeWide() - span_start;
        HFR_UNTAG();''')
    shadow_call = '                g_some_shadow_draw_func(&s);'
    if body.count('\n' + shadow_call) != 2:
        raise ValueError('Review stage shadow registration timing')
    body = body.replace('\n' + shadow_call, '''
                uint64_t shadow_start = profile_frame ? sceKernelGetSystemTimeWide() : 0;
                g_some_shadow_draw_func(&s);
                if (profile_frame) shadow_us += sceKernelGetSystemTimeWide() - shadow_start;''')
    body = body.replace(finish, '''    if (profile_frame) {
        char line[256];
        int length = snprintf(line, sizeof line,
            "GXM park_stage_detail frame=%u refs_us=%llu instances_us=%llu shadow_us=%llu\\n",
            profile_frame, (unsigned long long)refs_us,
            (unsigned long long)instances_us, (unsigned long long)shadow_us);
        if (length > 0 && (size_t)length < sizeof line)
            smbita_frame_log_submit(line, (size_t)length);
    }
''' + finish)
    match = '            g_draw_stage_models();'
    if source.count(match) != 1:
        raise ValueError('Review minimap terrain draw boundary')
    source = source[:brace+1] + body + source[end:]
    source = source[:start] + '#include "gx_minimap_terrain.inc"\n' + source[start:]
    source = source.replace(match, '            if (!smbita_minimap_draw_terrain())\n    ' + match)
    return '''#include "vita_load_prof.h"
#include "gx_scene_quality.h"
extern int smbita_platform_main_view;
extern unsigned smbita_moving_platform_group;
void smbita_moving_platform_end(void);
extern unsigned smbita_park_stage_profile_frame(void) __attribute__((weak));
extern void smbita_rigid_audit_begin(void) __attribute__((weak));
extern void smbita_rigid_audit_end(void) __attribute__((weak));
extern unsigned smbita_rigid_audit_group __attribute__((weak));
'''+source


def adapt_shadow_receivers(source):
    member = '    /*0x104*/ GXColor kcolor;'
    assert source.count(member) == 1
    source = source.replace(member, member+'\n    unsigned smbita_support;', 1)
    prep, _, finish = function_span(source, 'fn_1_D4870')
    compute = '        mtxa_to_mtx(req->texMtx);'
    body = source[prep:finish]
    assert body.count(compute) == 1
    body = body.replace(compute, compute+'''
        req->smbita_support = smbita_shadow_tight_enabled() ? shadow_receiver_support(req) : 0;''')
    source = source[:prep] + '#include "gx_shadow_receivers.inc"\n' + body + source[finish:]
    start, _, end = function_span(source, 'g_some_shadow_draw_func')
    body = source[start:end]
    body = body.replace('    rcv = *receive;', '''    rcv = *receive;
    const int tight = rcv.modelType == 6 && smbita_platform_main_view && smbita_shadow_tight_enabled();
    SmbitaShadowBounds receiver_bounds[4];''', 1)
    # A receiver must pass both the axial and radial tests. Their squared
    # sum bounds the distance before normalizing the light direction.
    origin = '        mtxa_rigid_inv_tf_point(&req->viewPos, &viewPos);'
    assert body.count(origin) == 1
    body = body.replace(origin, origin + '''
        delta.x = center.x - viewPos.x;
        delta.y = center.y - viewPos.y;
        delta.z = center.z - viewPos.z;
        float distance_sq = mathutil_vec_sq_len(&delta);
        r = req->radius + req->tanHalf * len;
        const float extent = len + radius;
        const float radial = r + radius;
        const float limit = extent * extent + radial * radial;
        if (len >= 0 && radius >= 0 && distance_sq > limit + (limit + 1.0f) * 1e-5f)
            continue;''', 1)
    test = '        r = req->radius + req->tanHalf * len;\n        if (mathutil_vec_sq_len(&delta) - d * d'
    assert body.count(test) == 1
    body = body.replace(test, '        if (distance_sq - d * d', 1)
    body = body.replace('        if (!started)', '''        Mtx tex_matrix, ramp_matrix;
        mtxa_push();
        mtxa_mult_left(req->texMtx);
        mtxa_to_mtx(tex_matrix);
        mtxa_pop();
        mtxa_push();
        mtxa_mult_left(req->rampMtx);
        mtxa_to_mtx(ramp_matrix);
        mtxa_pop();
        if (tight) {
            receiver_bounds[st.stage] = shadow_receiver_bounds(req->smbita_support, tex_matrix, ramp_matrix);
            if (!smbita_shadow_model_overlap(rcv.model, &receiver_bounds[st.stage])) continue;
        }
        if (!started)''', 1)
    for field, local in (('texMtx','tex_matrix'), ('rampMtx','ramp_matrix')):
        old = "        mtxa_push();\n        mtxa_mult_left(req->" + field + ");\n        GXLoadTexMtxImm(mtxa->mtxA, st.texMtx, 0);\n        st.texMtx += 3;\n        mtxa_pop();"
        assert body.count(old) == 1
        body = body.replace(old, f"        GXLoadTexMtxImm({local}, st.texMtx, 0);\n        st.texMtx += 3;", 1)
    draw = '            avdisp_draw_model_unculled_sort_never(rcv.model);'
    assert body.count(draw) == 2
    body = body.replace(draw, '''            if (tight) smbita_shadow_set_scope(rcv.model, receiver_bounds, st.stage);
            avdisp_draw_model_unculled_sort_never(rcv.model);
            if (tight) smbita_shadow_set_scope(NULL, NULL, 0);''')
    return source[:start] + body + source[end:]


def adapt_deferred_whale(source):
    start, _, end = function_span(source, 'g_some_ord_node_func2')
    body = source[start:end]
    draw = '    g_avdisp_draw_model_now3(node->model);'
    assert body.count(draw) == 1
    body = body.replace(draw, '''    smbita_whale_deferred_scope =
        smbita_loaded_theme == 0x20 && smbita_core0_feature(SMBITA_CORE0_ORDERED_ITEMS);
''' + draw + '''
    smbita_whale_deferred_scope = 0;''', 1)
    return source[:start] + '''#include "vita_load_prof.h"
extern int smbita_loaded_theme;
unsigned smbita_whale_deferred_scope;
''' + body + source[end:]


def adapt_whale_capture(source):
    start, _, end = function_span(source, 'fn_1_95FFC')
    body = source[start:end]
    body = body.replace('    fn_1_96CA4(whale);', '''    smbita_whale_body_model = smbita_core0_feature(SMBITA_CORE0_BULK_EFFECTS) ? model : NULL;
    fn_1_96CA4(whale);''', 1)
    body = body.replace('    GXSetZCompLoc_cached(0);', '    GXSetZCompLoc_cached(0);\n    smbita_whale_body_model = NULL;', 1)
    source = source[:start] + 'const struct GMAModel *smbita_whale_body_model;\n' + body + source[end:]
    begin, _, end = function_span(source, 'g_something_with_stage_heap_and_whale_theme')
    init = source[begin:end]
    start = '    whale->texReady = 0;'
    assert init.count(start) == 1
    source = source[:begin] + init.replace(start, '    smbita_whale_capture_ready = 0;\n' + start, 1) + source[end:]
    # The skipped models render entirely inside the immediately cleared copy
    # rectangle. Preserve both copies and their texture setup, projected
    # matrices, light/fog restoration and drain of any existing deferred nodes.
    for name, mask, start, end in (
        ('fn_1_974DC', 1, '    GXLoadTexObj_cached(init_common_gma->modelEntries[97]',
         '    fn_1_10A69C(prev);'),
        ('fn_1_97A88', 2, '    extra = whale->extra;', '    fn_1_E2E18();'),
    ):
        first, _, last = function_span(source, name)
        body = source[first:last]
        start_at = body.index(start)
        end_at = body.index(end, start_at)
        if mask == 1:
            end_at = body.index('\n', end_at) + 1
        producer = body[start_at:end_at]
        gate = f'    if (!smbita_whale_capture_skip || !(smbita_whale_capture_skip() & {mask}u)) {{\n'
        producer = ''.join('    ' + line if line.strip() else line for line in producer.splitlines(True))
        source = source[:first] + body[:start_at] + gate + producer + '    }\n' + body[end_at:] + source[last:]
    for pass_index, (name, field, fmt) in enumerate((('fn_1_974DC', 'refl', '0x2C'), ('fn_1_97A88', 'refr', '4'))):
        first, _, last = function_span(source, name)
        body = source[first:last]
        begin = body.index('    GXSetTexCopySrc_cached(0, 0, width, height);')
        end = body.index('\n', body.index(f'    GXInitTexObj(&whale->{field}TexObj', begin)) + 1
        if field == 'refl':
            invalidate = '    GXInvalidateTexAll();\n'
            assert body[end:].startswith(invalidate)
            end += len(invalidate)
        copy = ''.join('    ' + line for line in body[begin:end].splitlines(True))
        bit = 1 << pass_index
        gate = f'''    if (smbita_core0_feature(32u) && (smbita_whale_capture_ready & {bit}u) && smbita_whale_capture_skip &&
          (smbita_whale_capture_skip() & 3u) == 3u && smbita_repeat_whale_blank &&
          smbita_repeat_whale_blank(&whale->{field}TexObj, whale->{field}TexData, width, height, {fmt})) {{
        smbita_whale_audit_reuse({pass_index}u);
    }} else {{
'''
        complete = f'        smbita_whale_capture_ready |= {bit}u;\n    }}\n'
        source = source[:first] + body[:begin] + gate + copy + complete + body[end:] + source[last:]
    for layer in ("A", "B"):
        old = f"    mtxa_translate(&whale->scroll{layer}.pos);"
        if source.count(old) != 1:
            raise ValueError("Review Whale ripple UV scroll")
        source = source.replace(old, "    if (!(smbita_scene_quality_mask() & SMBITA_REDUCE_DECORATIVE_EFFECTS))\n    " + old)
    return ('#include "gx_scene_quality.h"\n#include "vita_load_prof.h"\n'
            'extern unsigned smbita_whale_capture_skip(void) __attribute__((weak));\n' +
            'static unsigned smbita_whale_capture_ready;\n' +
            source.replace('void GXCopyTex(void *dest, int clear);',
                'void GXCopyTex(void *dest, int clear);\n'
                'extern int smbita_repeat_whale_blank(GXTexObj *, void *, unsigned, unsigned, unsigned)'
                ' __attribute__((weak));', 1))


def adapt_events(source):
    start, _, end = function_span(source, 'tick_events')
    body = source[start:end]
    for old, new in (
        ('    int i;', '    int i;\n    const int sample = smbita_event_audit_sample();\n'
                       '    uint64_t started = sample ? sceKernelGetSystemTimeWide() : 0;'),
        ('        perf_init_timer(5);', '        const int state = ev->state;'),
        ('        ev->time = perf_stop_timer(5);', '''        if (sample) {
            const uint64_t now = sceKernelGetSystemTimeWide();
            ev->time = (u32)(now - started);
            smbita_event_audit_note((unsigned)i, ev->name, state == EV_STATE_INITIALIZING ||
                state == EV_STATE_RUNNING || state == EV_STATE_FINISHING, ev->time);
            started = now;
        }'''),
    ):
        if body.count(old) != 1:
            raise ValueError('Review event timing boundary ' + old)
        body = body.replace(old, new)
    return '#include "vita_load_prof.h"\n' + source[:start] + body + source[end:]


def adapt_stage_pose(source):
    start, _, end = function_span(source, 'g_advance_stage_animation')
    body = source[start:end]
    assert body.count('evaluate_stagedef_keyframe(') == 6
    body = body.replace('evaluate_stagedef_keyframe(', 'stage_curve_value(')
    first = '    int i;\n'
    if body.count(first) != 1:
        raise ValueError('Review stage animation control')
    body = body.replace(first, first + '    const int reuse_pose = smbita_core0_feature(128u);\n', 1)
    start_pose = body.index('        mtxa_from_translate(&ig->pos);')
    stop_pose = body.index('        mtxa_to_mtx(ig->prevTransform);', start_pose)
    stop_pose = body.index('\n', stop_pose) + 1
    original = body[start_pose:stop_pose]
    body = body[:start_pose] + '''        if (reuse_pose)
            stage_pose_update(ig, coll, (unsigned)i);
        else {
''' + ''.join('    ' + line for line in original.splitlines(True)) + '        }\n' + body[stop_pose:]
    source = source[:start] + '#include "vita_stage_pose.inc"\n#include "vita_stage_curve.inc"\n' + body + source[end:]
    start, brace, end = function_span(source, 'init_itemgroups')
    body = source[brace:end]
    marker = '\n    for (i = 0; i < stagedef->itemGroupCount;'
    if body.count(marker) != 1:
        raise ValueError('Review stage pose reset boundary')
    body = body.replace(marker, '\n    memset(stage_pose, 0, sizeof stage_pose);\n' + marker, 1)
    return '#include "vita_load_prof.h"\n' + source[:brace] + body + source[end:]


def adapt_raycast(source):
    start, _, end = function_span(source, 'raycast_tri', return_type='int')
    original = '''    mtxa_from_translate(&tri->pos);
    mtxa_rotate_y(tri->rot.y);
    mtxa_rotate_x(tri->rot.x);
    mtxa_rotate_z(tri->rot.z);'''
    body = source[start:end]
    if body.count(original) != 1:
        raise ValueError('Review triangle raycast transform boundary')
    helper = '''/* The original rotations affect the basis only. Reuse its exact
 * floats for triangles sharing those angles, then load the live origin. */
static void raycast_triangle_matrix(struct StageColiTri *tri)
{
    enum { ANGLE_CACHE_SIZE = 128 };
    static struct { S16Vec rotation; Mtx matrix; int valid; } angles[ANGLE_CACHE_SIZE];
    u32 hash = (u16)tri->rot.x * 2654435761u ^ (u16)tri->rot.y * 2246822519u ^
               (u16)tri->rot.z * 3266489917u;
    const unsigned index = (hash ^ (hash >> 16)) & (ANGLE_CACHE_SIZE - 1);
    if (!angles[index].valid || angles[index].rotation.x != tri->rot.x ||
        angles[index].rotation.y != tri->rot.y || angles[index].rotation.z != tri->rot.z) {
''' + ''.join('    ' + line + '\n' for line in original.splitlines()) + '''        mtxa_to_mtx(angles[index].matrix);
        angles[index].rotation = tri->rot;
        angles[index].valid = 1;
        return;
    }
    angles[index].matrix[0][3] = tri->pos.x;
    angles[index].matrix[1][3] = tri->pos.y;
    angles[index].matrix[2][3] = tri->pos.z;
    mtxa_from_mtx(angles[index].matrix);
}

'''
    source = source[:start] + helper + body.replace(original, '    raycast_triangle_matrix(tri);') + source[end:]
    start, brace, end = function_span(source, 'raycast_stage_down', return_type='u32')
    ray = source[brace:end]
    marker = '    outHit->flags = 0;'
    assert ray.count(marker) == 1
    ray = ray.replace(marker, '''    SmbitaItemRay *item_ray = smbita_item_ray_scope;
    smbita_item_ray_scope = NULL;
    unsigned item_ray_reason = ITEM_RAY_SKIPPED;
''' + marker, 1)
    marker = '        cellTris = tri_coli_grid_lookup'
    assert ray.count(marker) == 1
    ray = ray.replace(marker, '''        SmbitaItemRay *own_group = item_ray && item_ray->group == (unsigned)i ? item_ray : NULL;
        const unsigned had_hit = own_group ? outHit->flags & 1u : 0;
        const float prior_height = had_hit ? outHit->pos.y : 0.0f;
        if (own_group) {
            if (item_ray->stage != stagedef) item_ray_reason = ITEM_RAY_STAGE;
            else if (item_ray->had_hit != had_hit ||
                     __builtin_memcmp(&item_ray->prior_height, &prior_height, sizeof prior_height))
                item_ray_reason = ITEM_RAY_PRIOR;
            else if (__builtin_memcmp(&item_ray->origin, rayOrigin, sizeof *rayOrigin))
                item_ray_reason = ITEM_RAY_ORIGIN;
            else if (__builtin_memcmp(item_ray->group_matrix, ig->transform, sizeof(Mtx)))
                item_ray_reason = ITEM_RAY_GROUP;
            else item_ray_reason = ITEM_RAY_HIT;
        }
        if (own_group && item_ray_reason == ITEM_RAY_HIT) {
            if (item_ray->group_won) {
                *outHit = item_ray->hit;
                hitIgId = i;
            }
            mtxa_from_mtx(item_ray->scratch_matrix);
            continue;
        }

''' + marker, 1)
    marker = '    }\n\n    if (g_some_draw_var)'
    assert ray.count(marker) == 1
    ray = ray.replace(marker, '''        if (own_group) {
            const unsigned won = (outHit->flags & 1u) && hitIgId == i;
            /* Group zero has no initial matrix load. A miss in that group
             * can leave the incoming scratch matrix live. */
            item_ray->stage = NULL;
            if (won || i > 0) {
                item_ray->had_hit = had_hit;
                item_ray->prior_height = prior_height;
                item_ray->group_won = won;
                item_ray->origin = *rayOrigin;
                if (won) item_ray->hit = *outHit;
                mtx_copy(ig->transform, item_ray->group_matrix);
                mtxa_to_mtx(item_ray->scratch_matrix);
                item_ray->stage = stagedef;
            }
        }
    }
    if (item_ray && smbita_core0_audit) smbita_item_ray_note(item_ray_reason);

    if (g_some_draw_var)''', 1)
    return source[:start] + '#include "vita_item_raycast.h"\n#include "vita_load_prof.h"\n' + source[start:brace] + ray + source[end:]


def adapt_ape(source):
    start, _, end = function_span(source, 'g_draw_ape')
    body = source[start:end]
    a = body.index('            switch (part->tag)')
    b = body.index('            for (j = 0; j < count; j++)', a)
    selection = body[a:b].replace('switch (part->tag)', 'switch (tag)')
    selection = ''.join(line[8:] + '\n' for line in selection.splitlines())
    helper = '''static struct ApeAnim *ape_part_skeleton(struct Ape *ape, int tag)
{
    struct ApeAnim *skel;
''' + selection + '''    return skel;
}

extern void smbita_actor_queue_skin(const struct GMAModel *, const void *, unsigned);

void smbita_actor_prepare_apes(void)
{
    if (modeCtrl.playerCount != 1 || !(monkey_flags & 0x40)) return;
    for (int slot = 0; slot < 8; ++slot) {
        const struct Ball *ball = &balls[slot];
        struct Ape *ape = ball->ape;
        if (!ball->status || ball->status == 4 || (ball->flags & 4) ||
            !ape || !ape->partList || (ape->flags & 0x00100020) ||
            g_ape_alphas[ape->apeIdx] < 1.0f) continue;
        for (int i = 0; i < ape->partList->count; ++i) {
            struct ApePartEntry *part = &ape->partList->entries[i];
            const struct GMAModel *model = ape->partModels[i];
            if (!model || !model->mtxCount || model->mtxCount > 50 || !part->boneMap ||
                model->mtxCount > seek(part->boneMap)) continue;
            if ((ape->lod == 2 || ape->lod == 3) &&
                (part->tag == 1 || part->tag == 6 || part->tag == 7)) continue;
            const struct Skeleton *skel = (const struct Skeleton *)ape_part_skeleton(ape, part->tag);
            if (!skel || !skel->bones) continue;
            Mtx palette[50];
            unsigned j;
            for (j = 0; j < model->mtxCount; ++j) {
                const int bone = part->boneMap[j];
                if (bone < 0 || bone >= skel->boneCount) break;
                mtx_copy(skel->bones[bone].mtx, palette[j]);
            }
            if (j == model->mtxCount) smbita_actor_queue_skin(model, palette, j);
        }
    }
}

'''
    return source[:start] + helper + body[:a] + '            skel = ape_part_skeleton(ape, part->tag);\n' + body[b:] + source[end:]


def adapt_items(source):
    start, _, _ = function_span(source, 'event_item_init')
    helper = r'''
unsigned smbita_coin_render_scope;
SmbitaItemRay *smbita_item_ray_scope;
static SmbitaItemRay item_ray_cache[256];

static int item_raycast(struct Item *item, Vec *position, Vec *unused, int reusable)
{
    const unsigned slot = (unsigned)(item - items);
    if (reusable && item->type == IT_COIN && item->state == 2 && item->unk5E < 0 &&
        slot < sizeof item_ray_cache / sizeof item_ray_cache[0]) {
        SmbitaItemRay *cached = &item_ray_cache[slot];
        if (cached->group != (unsigned)item->animGroupId) {
            cached->group = (unsigned)item->animGroupId;
            cached->stage = NULL;
        }
        smbita_item_ray_scope = cached;
    }
    return raycast_stage_down(position, &item->hit, unused);
}

'''
    source = source[:start] + '#include "vita_item_raycast.h"\n' + helper + source[start:]
    source = source.replace('    g_next_item_id = 0;', '    memset(item_ray_cache, 0, sizeof item_ray_cache);\n    g_next_item_id = 0;', 1)
    source = source.replace('    item = &items[idx];', '    item_ray_cache[idx].stage = NULL;\n    item = &items[idx];', 1)
    start, _, end = function_span(source, 'event_item_tick')
    tick = source[start:end]
    assert tick.count('    status = g_poolInfo.itemPool.statusList;') == 1
    tick = tick.replace('    status = g_poolInfo.itemPool.statusList;', '    const int reuse_shadow = smbita_core0_feature(8192u);\n    status = g_poolInfo.itemPool.statusList;', 1)
    assert tick.count('raycast_stage_down(&pos, &item->hit, &unused)') == 1
    tick = tick.replace('raycast_stage_down(&pos, &item->hit, &unused)', 'item_raycast(item, &pos, &unused, reuse_shadow)', 1)
    source = source[:start] + tick + source[end:]
    marker = '            item_disp_funcs[item->type](item);'
    assert source.count(marker) == 1
    source = source.replace(marker, '''            smbita_coin_render_scope = item->type == IT_COIN;
''' + marker + '''
            smbita_coin_render_scope = 0;''', 1)
    return '#include "vita_load_prof.h"\n' + source


def adapt_cutscene(source, unit):
    if unit == 'scnplay_draw.c':
        source = instrument(source, 'fn_1_1439F4', [
            ('g_something_with_rend_efc(4)', 'LOAD_RENDER_CAPTURE'),
            ('g_draw_stage()', 'LOAD_RENDER_STAGE'),
            ('g_draw_bg()', 'LOAD_RENDER_BACKGROUND'),
            ('draw_shadow_reqs()', 'LOAD_RENDER_SHADOWS'),
            ('g_draw_effects()', 'LOAD_RENDER_EFFECTS'),
            ('ord_tbl_draw_nodes()', 'LOAD_RENDER_GRAPH'),
        ])
    else:
        source = instrument(source, 'fn_1_142720', [
            ('draw_ape(inst->ape)', 'LOAD_RENDER_ACTORS'),
            ('draw_ape(inst->parent->ape)', 'LOAD_RENDER_ACTORS'),
        ])
    return r'''#include "vita_load_prof.h"
extern unsigned smbita_deferred_scope;
#define SMBITA_RENDER_TIME(phase, call) do { \
    const SmbitaRenderScope scope = smbita_render_prof_begin(phase); \
    const unsigned actor = smbita_actor_render_scope; \
    const unsigned deferred = smbita_deferred_scope; \
    if ((phase) == LOAD_RENDER_ACTORS && smbita_core0_feature(SMBITA_CORE0_STORY_RENDER)) \
        smbita_actor_render_scope = 1; \
    if ((phase) == LOAD_RENDER_GRAPH) smbita_deferred_scope = 1; \
    call; \
    smbita_actor_render_scope = actor; \
    smbita_deferred_scope = deferred; \
    smbita_render_prof_end(phase, scope); \
} while (0)
''' + source


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.parent.mkdir(parents=True,exist_ok=True)
    transform = {'stage_draw.c': adapt_stage_draw, 'bg_whale.c': adapt_whale_capture,
                 'shadow_tex.c': adapt_shadow_receivers, 'event.c': adapt_events,
                 'stage.c': adapt_stage_pose, 'stcoli.c': adapt_raycast,
                 'ape.c': adapt_ape, 'item.c': adapt_items,
                 'avdisp_wrap.c': adapt_deferred_whale,
                 'scnplay.c': lambda s: adapt_cutscene(s, 'scnplay.c'),
                 'scnplay_draw.c': lambda s: adapt_cutscene(s, 'scnplay_draw.c')}.get(a.source.name, adapt)
    a.output.write_text(transform(a.source.read_text()))
