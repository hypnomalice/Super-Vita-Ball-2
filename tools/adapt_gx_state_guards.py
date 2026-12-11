"""Suppress redundant GX state writes at their owner, without recipe replay."""


def function_span(source, name, return_type='void'):
    import re
    match = re.search(r'^(?:static )?' + re.escape(return_type) + ' ' + name + r'\([^;]+?\)\s*\{', source, re.M)
    if not match:
        raise ValueError('Review GX state function ' + name)
    begin = source.index('{', match.start())
    depth = 1
    end = begin + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return match.start(), begin, end


def adapt(source):
    # These functions explicitly enter configured GX mode, even when their
    # values match. Preserve that transition and the UI flush it entails.
    guards = {
        'gxfx_tev_order': '''
    if (smbita_gx_configured() &&
        s_gx.ord[s][0] == ((coord >= 0 && coord < 8) ? coord : 0) &&
        s_gx.ord[s][1] == ((map >= 0 && map < 8) ? map : -1) &&
        s_gx.ord[s][2] == (color != 0xFF)) { ++g_smbita_gx_state_skips; return; }
''',
        'gxfx_tev_cin': '''
    if (smbita_gx_configured() && s_gx.cin[s][0] == a && s_gx.cin[s][1] == b &&
        s_gx.cin[s][2] == c && s_gx.cin[s][3] == d) { ++g_smbita_gx_state_skips; return; }
''',
        'gxfx_tev_ain': '''
    if (smbita_gx_configured() && s_gx.ain[s][0] == a && s_gx.ain[s][1] == b &&
        s_gx.ain[s][2] == c && s_gx.ain[s][3] == d) { ++g_smbita_gx_state_skips; return; }
''',
        'gxfx_tev_op': '''
    if (smbita_gx_configured() && dst[s][0] == op && dst[s][1] == bias &&
        dst[s][2] == scale && dst[s][3] == ((clamp ? 1 : 0) | ((outReg & 3) << 1))) {
        ++g_smbita_gx_state_skips; return;
    }
''',
    }
    for name, guard in guards.items():
        start, begin, end = function_span(source, name)
        body = source[start:end]
        boundary = '    gxfx_enter();'
        if body.count(boundary) != 1:
            raise ValueError('Review GX enter boundary ' + name)
        source = source[:start] + body.replace(boundary, guard + boundary, 1) + source[end:]
    for name, field in [('GXSetChanMatColor', 'mat'), ('GXSetChanAmbColor', 'amb')]:
        start, begin, end = function_span(source, name)
        body = source[start:end]
        guard = f'''
    if (smbita_gx_configured() &&
        ((chan == 0 && !memcmp(s_gx.{field}, c, 3 * sizeof(float))) ||
         (chan == 2 && s_gx.{field}[3] == c[3]) ||
         (chan == 4 && !memcmp(s_gx.{field}, c, sizeof c)))) {{
        ++g_smbita_gx_state_skips; return;
    }}
'''
        source = source[:start] + body.replace('    gxfx_enter();', guard + '    gxfx_enter();', 1) + source[end:]
    start, begin, end = function_span(source, 'GXSetChanCtrl')
    body = source[start:end]
    guard = '''
    if (smbita_gx_configured() && (chan == 0 || chan == 2 || chan == 4)) {
        int first = chan == 2 ? 1 : 0, last = chan == 0 ? 0 : 1, same = 1;
        for (int j = first; j <= last; ++j) {
            same &= s_gx.chan_enable[j] == (enable != 0) &&
                s_gx.chan_ambsrc[j] == ambSrc && s_gx.chan_matsrc[j] == matSrc &&
                s_gx.chan_mask[j] == (int)(lightMask & 0xFF) &&
                s_gx.chan_diff[j] == diffFn && s_gx.chan_attn[j] == attnFn;
        }
        if (same) { ++g_smbita_gx_state_skips; return; }
    }
'''
    source = source[:start] + body.replace('    gxfx_enter();', guard + '    gxfx_enter();', 1) + source[end:]
    # These setters touch constants but do not enter/leave configured GX mode.
    for name, field in [('gxfx_kcolor', 'kcolor'), ('gxfx_tev_reg', 'reg')]:
        start, begin, end = function_span(source, name)
        body = source[start:end]
        guard = f'''
    float value[4];
    gxfx_color4(value, color);
    if (!memcmp(s_gx.{field}[id], value, sizeof value)) {{ ++g_smbita_gx_state_skips; return; }}
'''
        source = source[:start] + body.replace('    gxfx_touch();', guard + '    gxfx_touch();', 1) + source[end:]
    start, begin, end = function_span(source, 'gxfx_ksel')
    body = source[start:end]
    body = body.replace('    gxfx_touch();', '''
    if ((alpha ? s_gx.kasel[s] : s_gx.ksel[s]) == sel) { ++g_smbita_gx_state_skips; return; }
    gxfx_touch();''', 1)
    source = source[:start] + body + source[end:]
    # Avoid reconverting a normal matrix which has not changed. This setter
    # never changed the TEV serial even in the original implementation.
    start, begin, end = function_span(source, 'gxfx_load_nrm')
    body = source[start:end]
    body = body.replace('    if (g_core) gx_flush_pending(g_core);', '''
    if (!memcmp(s_gx.nrm[id], mtx, sizeof(Mtx))) { ++g_smbita_gx_state_skips; return; }
    if (g_core) gx_flush_pending(g_core);''', 1)
    source = source[:start] + body + source[end:]
    start, _, _ = function_span(source, 'gxfx_touch')
    prefix = '''
unsigned g_smbita_gx_state_skips;
static int smbita_gx_configured(void) {
    return s_gx.mode && (!g_core || !g_core->ui_tev);
}
/* Only avdisp materials proven to overwrite every active channel/TEV stage
 * use this entry. Preserve the indirect/swap reset from gxfx_leave. */
void smbita_gx_material_begin(void) {
    gxind_reset();
    /* Flush through the existing owner before the first change, then reset
     * the remaining owned slots together. No callbacks intervene here. */
    for (int i = 0; i < 16; ++i) if(s_gx.swap[i][0] || s_gx.swap[i][1]) {
        gxfx_swap_mode(i,0,0);
        memset(s_gx.swap,0,sizeof s_gx.swap);
        break;
    }
    if (g_core && g_core->ui_tev) {
        gx_flush_pending(g_core);
        g_core->ui_tev = 0;
        s_gx.dirty = 1;
    }
}
'''
    return source[:start] + prefix + source[start:]
