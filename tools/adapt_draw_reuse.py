"""Move conservative cached-geometry culling up and version shader structure."""
from adapt_gx_state_guards import function_span

STRUCTURE_PRELUDE = '''
unsigned g_smbita_shader_structure_serial = 1;
static int s_smbita_shader_structure_dirty = 1;
static void smbita_shader_structure_commit(void) {
    if (s_smbita_shader_structure_dirty) {
        ++g_smbita_shader_structure_serial;
        s_smbita_shader_structure_dirty = 0;
    }
}
'''

STRUCTURAL_SETTERS = (
    'gxfx_set_tev_op_inputs', 'gxfx_defaults', 'gxfx_leave', 'GXSetChanCtrl',
    'gxfx_tev_order', 'gxfx_tev_cin', 'gxfx_tev_ain', 'gxfx_tev_op',
    'gxfx_num_stages', 'gxfx_swap_mode', 'gxfx_swap_table', 'gxind_reset',
    'GXSetNumIndStages', 'GXSetIndTexOrder', 'GXSetIndTexCoordScale',
    'GXSetTevIndirect', 'smbita_gx_tev_stage',
)


def structure(source):
    owner = 'static GxTevConsts s_tevc;'
    if source.count(owner) != 1:
        raise ValueError('Review shader constant ownership boundary')
    source = source.replace(owner, owner + '\nconst GxTevConsts *const g_smbita_core_tev_constants = &s_tevc;', 1)
    # Append only after the setter's original flush/mutation. No-change and
    # invalid-index returns bypass this mark; uniform-only setters stay alone.
    for name in STRUCTURAL_SETTERS:
        _, _, end = function_span(source, name)
        source = source[:end-1] + '    s_smbita_shader_structure_dirty = 1;\n' + source[end-1:]
    start, _, end = function_span(source, 'gxfx_build')
    body = source[start:end]
    old = '    if (!s_gx.dirty) return;'
    if body.count(old) != 1:
        raise ValueError('Review shader structure commit boundary')
    body = body.replace(old, old + '\n    smbita_shader_structure_commit();', 1)
    return STRUCTURE_PRELUDE + source[:start] + body + source[end:]


EARLY_HELPER = r'''
/* Material/state setters have already run. Preserve their side effects; only
 * skip the geometry's constant/shader/vertex preparation. Missing metadata and
 * unsupported primitives retain the normal path. */
extern int smbita_gxm_early_visible(const void *, unsigned, const float *, const float *)
    __attribute__((weak));
unsigned g_smbita_early_culled;
static int smbita_early_geometry_visible(GxCore *gl) {
    if (!s_dl_ext_verts || !smbita_gxm_early_visible || !s_gx.mode || gx_ui_tev_eff(gl)) return 1;
    int prim = gl->current_prim_type & 0xF8;
    if (prim != 0x80 && prim != 0x90 && prim != 0x98 && prim != 0xA0) return 1;
    smbita_build_view_matrices(gl);
    if (smbita_gxm_early_visible(s_dl_ext_verts, (unsigned)gl->vertex_count, s_dc.mv, s_dc.proj)) return 1;
    ++g_smbita_early_culled;
    return 0;
}
'''


def early(source):
    start, _, end = function_span(source, 'gx_flush_batch_impl')
    body = source[start:end]
    old = '    if (gl->vertex_count == 0)'
    at = body.index(old)
    # Insert before the existing empty-batch test; the helper is called only
    # for nonempty batches and clears exactly the normal flush's batch fields.
    body = body[:at] + '''    if (gl->vertex_count > 0 && !smbita_early_geometry_visible(gl)) {
        gl->vertex_count = 0;
        gl->batch_has_texcoord = 0;
        s_dl_dup_first = 0;
        return;
    }
''' + body[at:]
    return ('static int smbita_early_geometry_visible(GxCore *gl);\n' +
            source[:start] + body + source[end:] + '\n' + EARLY_HELPER)


def adapt(source):
    # GxCore is declared inside source; place the forward declaration after it.
    result = early(structure(source))
    declaration = 'static int smbita_early_geometry_visible(GxCore *gl);\n'
    if not result.startswith(declaration) or result.count('} GxCore;') != 1:
        raise ValueError('Review early culling type boundary')
    result = result[len(declaration):].replace('} GxCore;', '} GxCore;\n' + declaration, 1)
    return result
