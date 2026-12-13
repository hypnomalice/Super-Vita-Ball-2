"""Compare reused transforms and the matrix stack against the original calls."""
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from adapt_gx_state_guards import function_span
from adapt_render_profile import adapt_raycast


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pc', type=Path)
    parser.add_argument('decomp', type=Path)
    args = parser.parse_args()
    shim = args.pc / 'src/game/shim'
    math = (shim / 'mathutil.c').read_text()
    stage = (args.decomp / 'src/main_loop/stage.c').read_text()
    first = stage.index('        mtxa_from_translate(&ig->pos);', stage.index(
        '\nvoid g_advance_stage_animation(void)\n{'))
    end = stage.index('        mtxa_to_mtx(ig->prevTransform);', first)
    original = stage[first:stage.index('\n', end)]
    math_functions = [
        'sin_cos', 'mtx_copy', 'mtx_from_identity', 'mtxa_from_mtx', 'mtxa_to_mtx',
        'mtxa_from_translate_xyz', 'mtxa_from_translate', 'mtxa_translate_xyz',
        'mtxa_translate_neg', 'mtxa_rotate_x_sin_cos', 'mtxa_rotate_y_sin_cos',
        'mtxa_rotate_z_sin_cos', 'mtxa_rotate_x', 'mtxa_rotate_y', 'mtxa_rotate_z',
    ]
    fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
typedef int16_t s16;
typedef uint16_t u16;
typedef uint32_t u32;
typedef struct { float x, y, z; } Vec;
typedef struct { s16 x, y, z; } S16Vec;
typedef float Mtx[3][4];
struct StageCollHeader { Vec initPos; S16Vec initRot; };
struct ItemGroup { Vec pos, prevPos; S16Vec rot, prevRot; Mtx transform, prevTransform; };
struct StageColiTri { Vec pos; S16Vec rot; };
static Mtx MTXA;
extern const uint32_t g_mathutil_sin_table[16385];
'''
    fixture += math[math.index('static float tbl('):math.index('\n/* asm 0x80061E94')]
    for name in math_functions:
        start, _, stop = function_span(math, name)
        fixture += math[start:stop] + '\n'
    fixture += '''
static void original_pose(struct ItemGroup *ig, struct StageCollHeader *coll)
{
''' + original + '\n}\n'
    collision = adapt_raycast((args.decomp / 'src/main_loop/stcoli.c').read_text())
    lo, _, hi = function_span(collision, 'raycast_triangle_matrix')
    fixture += collision[lo:hi] + '\n'
    keyframes = (args.decomp / 'src/main_loop/keyframe.c').read_text()
    lo, _, hi = function_span(keyframes, 'evaluate_stagedef_keyframe', 'float')
    fixture += 'struct StageKeyframe {int easeType; float time, value, tangentIn, tangentOut;};\n'
    fixture += keyframes[lo:hi] + '\n'
    fixture += r'''
#include "vita_stage_pose.inc"
#include "vita_stage_curve.inc"

static u32 state = 31293119u;
static u32 next(void) { state = state * 1664525u + 1013904223u; return state; }
static float coordinate(void) {
    u32 v = next();
    if ((v & 31u) == 0) return -0.0f;
    return (float)(int32_t)v / 2097152.0f;
}
static Vec position(void) {
    Vec result;
    result.x = coordinate(); result.y = coordinate(); result.z = coordinate();
    return result;
}
static S16Vec rotation(void) {
    S16Vec result;
    result.x = (s16)next(); result.y = (s16)next(); result.z = (s16)next();
    return result;
}
int main(void) {
    struct StageKeyframe keys[896];
    for (int n = 1; n <= 896; n += n < 20 ? 1 : 73) {
        for (int k = 0; k < n; ++k)
            keys[k] = (struct StageKeyframe){k % 3, (float)(k - (k % 13 == 7)),
                                             coordinate(), coordinate(), coordinate()};
        for (int i = -1; i <= 8*n; ++i) {
            float t = i / 8.0f;
            float native = evaluate_stagedef_keyframe(t,n,keys);
            float sliced = stage_curve_value(t,n,keys);
            assert(!memcmp(&native, &sliced, sizeof native));
        }
    }
    for (unsigned group = 0; group < 600; ++group) {
        struct StageCollHeader coll = {position(), rotation()};
        struct ItemGroup input = {0};
        for (unsigned frame = 0; frame < 40; ++frame) {
            input.prevPos = input.pos;
            input.prevRot = input.rot;
            if (frame % 3) input.pos = position();
            if (frame % 5) input.rot = rotation();
            if (frame % 7 == 0) input.prevPos.x -= 0.015625f;
            if (frame % 8 == 0) coll.initPos = position();
            if (frame % 11 == 0) coll.initRot = rotation();
            struct ItemGroup reference = input, actual = input;
            Mtx scratch;
            original_pose(&reference, &coll);
            memcpy(scratch, MTXA, sizeof scratch);
            memset(MTXA, 0, sizeof MTXA);
            stage_pose_update(&actual, &coll, group);
            assert(!memcmp(reference.transform, actual.transform, sizeof(Mtx)));
            assert(!memcmp(reference.prevTransform, actual.prevTransform, sizeof(Mtx)));
            assert(!memcmp(scratch, MTXA, sizeof(Mtx)));

            struct StageColiTri tri = {input.pos, input.rot};
            mtxa_from_translate(&tri.pos);
            mtxa_rotate_y(tri.rot.y);
            mtxa_rotate_x(tri.rot.x);
            mtxa_rotate_z(tri.rot.z);
            memcpy(scratch, MTXA, sizeof scratch);
            memset(MTXA, 0, sizeof MTXA);
            raycast_triangle_matrix(&tri);
            assert(!memcmp(scratch, MTXA, sizeof(Mtx)));
        }
    }
}
'''
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / 'stage_pose.c'
        path.write_text(fixture)
        executable = path.with_suffix('')
        include = Path(__file__).resolve().parents[1] / 'src'
        subprocess.run(['cc', '-std=c11', '-O3', '-ffp-contract=off', '-I', str(include),
                        str(path), str(shim / 'mathutil_tables_gen.c'), '-lm', '-o', str(executable)],
                       check=True)
        subprocess.run([str(executable)], check=True)
    print('Keyframe slices, 24,000 stage poses and raycast transforms match bit-for-bit')


if __name__ == '__main__':
    main()
