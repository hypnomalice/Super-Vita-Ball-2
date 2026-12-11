#!/usr/bin/env python3
"""Check adapted skinning against the source and exercise DSP read boundaries."""

import argparse
from pathlib import Path
from tempfile import TemporaryDirectory

from adapt_avdisp_shim import adapt_skinning
from check_cached_draws import ROOT, compile_run
from check_draw_reuse import function


def check_skin(folder, upstream):
    source = (upstream / 'src/game/shim/avdisp_shim.c').read_text()
    reference = function(source, 'skin_transform').replace('skin_transform(', 'skin_reference(', 1)
    header = source.split('struct DeformHeader\n{', 1)[1].split('};', 1)[0]
    adapted = adapt_skinning(function(source, 'skin_transform'))
    compile_run(folder, 'skin', r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define AVDISP_MTX_SLOTS 256
static float *s_mtx_slot[AVDISP_MTX_SLOTS];
static const float s_identity_mtx[12] = {1,0,0,0, 0,1,0,0, 0,0,1,0};
struct DeformHeader {
''' + header + '};\n' + reference + adapted + r'''
enum { VERTICES = 256, BONES = 5 };
typedef struct {
    struct DeformHeader h;
    u8 weights[VERTICES * BONES * 32];
    u8 vertices[VERTICES * 64];
} Model;
static uint32_t random_state = 117;
static float sample(void) {
    random_state = random_state * 1664525u + 1013904223u;
    return (float)((int)(random_state >> 21) - 1024) * 0.001f;
}
int main(void) {
    Model actual, expected;
    float matrices[AVDISP_MTX_SLOTS][12];
    const u16 slots[] = {0, 1, 13, 32, 45, 255, 256, 1024};
    for (unsigned pose = 0; pose < 12; ++pose) {
        memset(&actual, 0x75, sizeof actual);
        actual.h = (struct DeformHeader){VERTICES, offsetof(Model, weights), offsetof(Model, vertices)};
        for (unsigned i = 0; i < AVDISP_MTX_SLOTS; ++i) {
            s_mtx_slot[i] = i % 5 == 1 ? NULL : matrices[i];
            for (unsigned j = 0; j < 12; ++j) matrices[i][j] = sample();
        }
        u8 *src = actual.weights;
        for (unsigned i = 0; i < VERTICES; ++i) {
            u8 bones = i % (BONES + 1);
            actual.vertices[i * 64 + 0x34] = bones;
            for (unsigned j = 0; j < bones; ++j, src += 32) {
                const float values[] = {sample(),sample(),sample(),sample(),sample(),sample()};
                const u16 slot = slots[(i + j + pose) % (sizeof slots / sizeof slots[0])];
                const float weight = sample();
                memcpy(src, values, sizeof values);
                memcpy(src + 24, &slot, sizeof slot);
                memcpy(src + 28, &weight, sizeof weight);
            }
        }
        expected = actual;
        skin_reference((u8 *)&expected);
        skin_transform((u8 *)&actual);
        assert(memcmp(&actual, &expected, sizeof actual) == 0);
    }
}
''', ('-ffp-contract=off', '-fno-strict-aliasing', '-Wno-missing-field-initializers'))


def check_water_pose(folder):
    compile_run(folder, 'water_pose', r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8;
struct GMAModel { unsigned serial; };
struct DeformHeader { unsigned vtxCount, vtxArrayOff; };
static unsigned s_join_generation, frame, built, reused, features = 512;
static int smbita_core0_audit = 1;
static float live_pose;
static unsigned smbita_scene_model_serial(const struct GMAModel *m) { return m->serial; }
static unsigned smbita_render_frame_serial(void) { return frame; }
static int smbita_core0_feature(unsigned mask) { return (features & mask) != 0; }
static void smbita_water_pose_note(int hit, unsigned count) { reused += hit != 0; }
static void skin_transform(u8 *header) {
    const struct DeformHeader *h = (const void *)header;
    ++built;
    for (unsigned i = 0; i < h->vtxCount; ++i) {
        float *v = (void *)(header + h->vtxArrayOff + i * 64);
        for (unsigned j = 0; j < 6; ++j) v[j] = live_pose + (float)j;
    }
}
#include "gx_water_pose.inc"
struct Data { struct DeformHeader header; float verts[2][16]; };
static void draw(struct Data *data, struct GMAModel *model, int *cloth, float pose) {
    live_pose = pose;
    smbita_water_bind_pose(model, cloth);
    skin_water_pose(model, (u8 *)data);
    smbita_water_bind_pose(NULL, NULL);
}
int main(void) {
    struct Data data = {.header = {2, offsetof(struct Data, verts)}};
    struct GMAModel model = {27};
    int sail, rope;
    data.verts[0][6] = 123;
    frame = 12; draw(&data, &model, &sail, 10); draw(&data, &model, &rope, 20);
    assert(built == 2 && reused == 0);
    frame = 13; draw(&data, &model, &sail, 11);
    assert(data.verts[0][0] == 10 && data.verts[0][6] == 123);
    draw(&data, &model, &rope, 21);
    assert(data.verts[0][0] == 20 && built == 2 && reused == 2);
    frame = 14; draw(&data, &model, &sail, 12);
    assert(data.verts[1][0] == 12 && built == 3);
    frame = 15; ++model.serial; draw(&data, &model, &sail, 30);
    assert(data.verts[0][0] == 30 && built == 4);
    ++s_join_generation; draw(&data, &model, &sail, 40);
    assert(data.verts[0][0] == 40 && built == 5);
    features = 0; draw(&data, &model, &sail, 50);
    assert(data.verts[0][0] == 50 && built == 6);
}
''')


def check_water_vertices(folder):
    source = (ROOT / 'src/gx_gxm_thread.inc').read_text()
    start = source.index('enum { RT_WATER_BANKS')
    end = source.index('unsigned smbita_render_frame_serial(', start)
    compile_run(folder, 'water_vertices', r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
typedef uint8_t u8;
static struct { unsigned frame_number, producer_fast; atomic_uint completed_frames; }
    rt = {.producer_fast = 1};
static unsigned core0_features = 2048;
static int rt_on_producer(void) { return 1; }
''' + source[start:end] + r'''
struct GMAModel { unsigned serial; };
struct DrawColor { u8 r, g, b, a; int useVtxColor; };
static struct { const struct GMAModel *model; const void *cloth; } water_pose;
static unsigned s_join_generation;
static float s_postMult[4] = {1, 1, 1, 1}, s_postAdd[4];
static int s_post_in_tev;
static unsigned smbita_scene_model_serial(const struct GMAModel *m) { return m->serial; }
static unsigned smbita_render_frame_serial(void) { return rt.frame_number; }
#include "gx_water_vertices.inc"
int main(void) {
    const struct GMAModel model = {1};
    struct DrawColor color = {255, 255, 255, 255, 0};
    int sail = 0, rope = 0, indices = 0;
    water_pose.model = &model;
    water_pose.cloth = &sail;
    WaterVertexKey sail_key, key;
    water_vertex_key(&sail_key, &indices, 8, 4, &color, 1, 0);
    rt.frame_number = 6;
    float *fresh = NULL;
    const float *saved = water_cached_vertices(&sail_key, &fresh);
    assert(saved && fresh == saved && rt_has_water_verts(saved, 4u * 64));
    assert(!rt_has_water_verts(saved, 4u * 64 + 1));
    fresh[0] = 12;
    rt.frame_number = 7;
    fresh = NULL;
    assert(water_cached_vertices(&sail_key, &fresh) == saved && !fresh && saved[0] == 12);
    water_pose.cloth = &rope;
    water_vertex_key(&key, &indices, 8, 4, &color, 1, 0);
    assert(!water_cached_vertices(&key, &fresh));
    water_pose.cloth = &sail;
    color.a = 254;
    water_vertex_key(&key, &indices, 8, 4, &color, 1, 0);
    assert(!water_cached_vertices(&key, &fresh));
    color.a = 255;
    ++s_join_generation;
    water_vertex_key(&key, &indices, 8, 4, &color, 1, 0);
    assert(!water_cached_vertices(&key, &fresh));
    rt.frame_number = 9;
    assert(!water_cached_vertices(&sail_key, &fresh));
    rt.frame_number = 12;
    atomic_store(&rt.completed_frames, 7);
    assert(!smbita_rt_water_reserve(4) && saved[0] == 12);
    atomic_store(&rt.completed_frames, 8);
    assert(smbita_rt_water_reserve(4) == saved);
}
''', ('-Wno-address',))


def check_stream(folder):
    source = (ROOT / 'src/vita_disc_preload.c').read_text()
    start = source.index('enum { HALF_EMPTY')
    end = source.index('static SceUID preload_fd', start)
    compile_run(folder, 'stream', r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <string.h>
typedef int64_t SceOff;
typedef struct { uint32_t size; bool is_directory; SceOff offset; } ISOFileEntry;
typedef struct { ISOFileEntry entry; } ISOArchive;
#define STREAM_SLOTS 2u
#define STREAM_HALF_BYTES 32u
''' + source[start:end] + r'''
static int preload_thread = 1;
static int preload_wake = 1;
static unsigned schedules;
static bool is_dsp_stream(ISOArchive *archive, int index) { return index == 5 || index == 6; }
static const ISOFileEntry *iso_get_file(ISOArchive *archive, int index) { return &archive->entry; }
static void sceKernelSignalSema(int sema, int count) { schedules += count; }
''' + '\n'.join(function(source, name) for name in ('stream_schedule_half',
                                                    'stream_ready_at', 'stream_cache_copy')) + r'''
int main(void) {
    ISOArchive archive = {{.size = 72}};
    unsigned char data[72], out[16], unchanged[16];
    for (unsigned i = 0; i < sizeof data; ++i) data[i] = i;
    memset(unchanged, 0xff, sizeof unchanged);
    StreamSlot *slot = &stream_slots[0];
    slot->index = 5;
    slot->half[0] = (StreamHalf){.state=HALF_READY,.index=5,.base=0,.valid=32,.data=data};
    slot->half[1] = (StreamHalf){.state=HALF_READY,.index=5,.base=32,.valid=32,.data=data+32};
    assert(stream_cache_copy(&archive, 5, 8, 16, out) && !memcmp(out, data+8, 16));
    assert(schedules == 0);
    assert(stream_cache_copy(&archive, 5, 24, 16, out) && !memcmp(out, data+24, 16));
    assert(schedules == 1 && slot->half[0].base == 64);
    assert(atomic_load(&slot->half[0].state) == HALF_FILLING);
    memcpy(out, unchanged, sizeof out);
    assert(!stream_cache_copy(&archive, 5, 60, 16, out) && !memcmp(out, unchanged, 16));
    slot->half[0] = (StreamHalf){.state=HALF_READY,.index=6,.base=64,.valid=8,.data=data+64};
    assert(!stream_cache_copy(&archive, 5, 60, 16, out) && !memcmp(out, unchanged, 16));
    slot->half[0].index = 5;
    assert(stream_cache_copy(&archive, 5, 60, 16, out) && !memcmp(out, data+60, 12));
    for (unsigned i = 12; i < 16; ++i) assert(out[i] == 0);
    assert(stream_cache_copy(&archive, 5, 72, 16, out));
    for (unsigned i = 0; i < 16; ++i) assert(out[i] == 0);
}
''')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--upstream', required=True, type=Path)
    args = parser.parse_args()
    with TemporaryDirectory() as work:
        check_skin(Path(work), args.upstream)
        check_water_pose(Path(work))
        check_water_vertices(Path(work))
        check_stream(Path(work))
    print('Skinning, Water pose cadence and vertex-bank lifetime, and DSP cache boundary checks passed')
