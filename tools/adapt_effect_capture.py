"""Keep the EFB clears and texture objects for render-only blank captures."""

import argparse
from pathlib import Path

from adapt_gx_state_guards import function_span


def edit_function(source, name, transform):
    start, _, end = function_span(source, name)
    return source[:start] + transform(source[start:end]) + source[end:]


def guard(body, first, last, on_skip=None):
    if body.count(first) != 1 or body.count(last) != 1:
        raise ValueError(f"Review capture boundaries for {first.strip()}")
    start = body.index(first)
    end = body.index(last, start)
    indent = first[:len(first) - len(first.lstrip())]
    original = body[start:end]
    result = indent + "if (smbita_capture_effect_pixels()) {\n"
    result += "".join("    " + line if line.strip() else line
                      for line in original.splitlines(keepends=True))
    result += indent + "}\n"
    if on_skip:
        result += indent + "else\n" + indent + "    " + on_skip + "\n"
    return body[:start] + result + body[end:]


def reuse(body, target, texture, clear):
    marker = f"GXCopyTex(work->{target}, {clear});"
    lines = body.splitlines(keepends=True)
    index, = (i for i, line in enumerate(lines) if line.strip() == marker)
    indent = lines[index][:len(lines[index]) - len(lines[index].lstrip())]
    assert lines[index + 1].lstrip().startswith(f"GXInitTexObj(&work->{texture},")
    lines[index:index + 2] = [
        indent + f"if (!smbita_reuse_effect_texture(&work->{texture}, work->{target}, {clear})) {{\n",
        "    " + lines[index],
        "    " + lines[index + 1],
        indent + "}\n",
    ]
    if lines[index + 4].lstrip().startswith(f"GXInitTexObjLOD(&work->{texture},"):
        lines[index + 3:index + 5] = ["    " + lines[index + 4], lines[index + 3]]
    return "".join(lines)


def wormhole(source):
    def tick(body):
        marker = "            work->flashTimer = 0xF0;"
        assert body.count(marker) == 1
        return body.replace(marker, "            if (smbita_log_wormhole_warp) smbita_log_wormhole_warp();\n" + marker)

    def view(body):
        body = guard(body, "    {\n        s8 state = events[EVENT_STAGE].state;",
                     "    fn_1_D57C4(prevShadow);", "fn_1_CCB24();")
        return reuse(body, "viewBuf", "viewTex", 1)

    def particles(body):
        # Count the same visible particles. The empty branch changes both
        # hasRippleTex and the background fill, even without EFB readback.
        body = guard(body, "                load_gx_pos_nrm_mtx(mtxa->mtxA, 0);",
                     "                drawn++;")
        return reuse(body, "rippleBuf", "rippleTex", 1)

    source = edit_function(source, "fn_1_DF5FC", tick)
    source = edit_function(source, "fn_1_E03FC", view)
    source = edit_function(source, "fn_1_E0B10", particles)
    return edit_function(source, "fn_1_E2164", lambda body: reuse(body, "flashBuf", "flashTex", 0))


def mirror(source):
    def flat(body):
        body = guard(body, "    if (events[EVENT_VIEW].state != EV_RUNNING)",
                     "    g_some_render_flag.flags &= ~4;",
                     "if (events[EVENT_VIEW].state != EV_RUNNING) fn_1_CCB24();")
        return reuse(body, "imageBuf", "texObj", 1)

    def wavy(body):
        body = guard(body, "        if (modeCtrl.gameType == 10)\n            fn_14_469C();",
                     "        g_some_render_flag.flags &= ~4;",
                     "if (events[EVENT_VIEW].state != EV_RUNNING) fn_1_CCB24();")
        return reuse(body, "unk28", "unk0", 1)

    def indirect(body):
        body = guard(body, "    if (g_some_draw_var != NULL)",
                     "    GXSetZMode_cached(1, 3, 1);\n    GXSetTexCopySrc_cached")
        return reuse(body, "unkB4", "unk94", 1)

    marker = "    work->imageBuf = OSAllocFromHeap(stage_heap, bufSize);"
    assert source.count(marker) == 1
    source = source.replace(marker, "    memset(&work->texObj, 0, sizeof(work->texObj));\n" + marker)
    source = edit_function(source, "g_reflective_object_draw_handler", flat)
    source = edit_function(source, "fn_1_DC21C", wavy)
    return edit_function(source, "fn_1_DCAD0", indirect)


def ripple(source):
    def reflection(body):
        body = guard(body, "    if (events[EVENT_VIEW].state != EV_RUNNING)",
                     "    g_some_render_flag.flags &= ~4;",
                     "if (events[EVENT_VIEW].state != EV_RUNNING) fn_1_CCB24();")
        return reuse(body, "image", "tex", 1)

    def indirect(body):
        body = guard(body, "    fn_1_DE81C(rendEfc);",
                     "    fn_1_DF174(rendEfc);")
        return reuse(body, "indBuf", "indTex", 1)

    def particles(body):
        # Keep the particle routine's matrices, colour reset and avdisp depth restore.
        marker = "            avdisp_draw_model_culled_sort_never(part->model);"
        assert body.count(marker) == 1
        return body.replace(marker, "            if (smbita_capture_effect_pixels())\n    " + marker)

    source = edit_function(source, "g_smth_with_reflective_models", reflection)
    source = edit_function(source, "fn_1_DF174", particles)
    return edit_function(source, "fn_1_DE6EC", indirect)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    transform = {"rend_efc_wormhole.c": wormhole, "rend_efc_mirror.c": mirror,
                 "rend_efc_ripple.c": ripple}[args.source.name]
    marker = "void GXCopyTex(void *dest, u8 clear);"
    assert source.count(marker) == 1
    source = source.replace(marker, marker + """
void fn_1_CCB24(void);
extern void smbita_log_wormhole_warp(void) __attribute__((weak));
extern int smbita_skip_blank_effect_capture(void) __attribute__((weak));
extern int smbita_repeat_effect_blank(GXTexObj *, void *, int) __attribute__((weak));
static int smbita_capture_effect_pixels(void)
{
    return !smbita_skip_blank_effect_capture || !smbita_skip_blank_effect_capture();
}
static int smbita_reuse_effect_texture(GXTexObj *obj, void *dest, int clear)
{
    return !smbita_capture_effect_pixels() && smbita_repeat_effect_blank &&
           smbita_repeat_effect_blank(obj, dest, clear);
}
""")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(transform(source))
