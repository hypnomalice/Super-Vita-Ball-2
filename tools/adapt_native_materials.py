"""Submit complete TEV stages in one native operation, retaining partial stages."""
from adapt_gx_state_guards import function_span


def adapt_avdisp(source):
    start, _, end = function_span(source, 'tev_stage_simple')
    source = source[:start] + '''extern void smbita_gx_tev_stage(int, int, int, const int *, const int *,
                                 const int *, const int *);
static void tev_stage_simple(int stage, int coord, int map, int cin[4],
                             int ain[4], int out) {
    const int op[4] = {0, 0, 0, 1 | ((out & 3) << 1)};
    smbita_gx_tev_stage(stage, coord, map, cin, ain, op, op);
}''' + source[end:]
    start, _, end = function_span(source, 'build_diffuse_layer')
    old = source[start:end].replace('build_diffuse_layer(', 'smbita_diffuse_partial(', 1)
    new = r'''
static void build_diffuse_layer(struct TevStageInfo *tev,
                               struct GMATevLayer *layer, int colorIn, int alphaIn) {
    unsigned cm = layer->blendMode[3] & 15u, am = layer->blendMode[3] >> 4;
    if (cm > 4 || am > 5) {
        /* These modes intentionally inherit inputs. Keep the original setters. */
        smbita_diffuse_partial(tev, layer, colorIn, alphaIn);
        return;
    }
    /* Prepared native stage templates: no per-material GX setter replay. */
    static const int color[5][4] = {
        {15,8,-1,15}, {15,8,12,-1}, {15,8,12,-1},
        {15,15,15,-1}, {0,6,9,15}
    };
    static const int alpha[6][4] = {
        {7,4,-1,7}, {4,7,7,-1}, {4,7,7,-1},
        {7,7,7,-1}, {7,7,7,4}, {7,7,7,6}
    };
    int c[4], a[4], cop[4] = {cm == 2,0,0,1}, aop[4] = {am == 2,0,0,1};
    for (unsigned j = 0; j < 4; ++j) {
        c[j] = color[cm][j] < 0 ? colorIn : color[cm][j];
        a[j] = alpha[am][j] < 0 ? alphaIn : alpha[am][j];
    }
    if (cm == 4) {
        const int first_c[4] = {15,8,10,15}, first_a[4] = {7,7,7,alphaIn};
        const int first_cop[4] = {0,0,0,7}, first_aop[4] = {0,0,0,1};
        smbita_gx_tev_stage(tev->tevStage++, tev->texCoordId, tev->texMapId,
                           first_c, first_a, first_cop, first_aop);
    }
    if (am == 5) GXSetTevKAlphaSel_cached(tev->tevStage, 0);
    smbita_gx_tev_stage(tev->tevStage++, tev->texCoordId++, tev->texMapId,
                       c, a, cop, aop);
}
'''
    return source[:start] + old + '\n' + new + source[end:]


CORE_STAGE = r'''
/* All five setters configure the same complete stage. Compare once and flush
 * once, before any assignment, so deferred vertices retain their old state. */
unsigned g_smbita_material_packets;
void smbita_gx_tev_stage(int stage, int coord, int map, const int *cin,
                         const int *ain, const int *cop, const int *aop) {
    if (stage < 0 || stage >= 16) return;
    const int order[3] = {(coord >= 0 && coord < 8) ? coord : 0,
                         (map >= 0 && map < 8) ? map : -1, 1};
    ++g_smbita_material_packets;
    if (smbita_gx_configured() &&
        !memcmp(s_gx.ord[stage], order, sizeof order) &&
        !memcmp(s_gx.cin[stage], cin, sizeof s_gx.cin[stage]) &&
        !memcmp(s_gx.ain[stage], ain, sizeof s_gx.ain[stage]) &&
        !memcmp(s_gx.cop[stage], cop, sizeof s_gx.cop[stage]) &&
        !memcmp(s_gx.aop[stage], aop, sizeof s_gx.aop[stage])) return;
    gxfx_enter();
    memcpy(s_gx.ord[stage], order, sizeof order);
    memcpy(s_gx.cin[stage], cin, sizeof s_gx.cin[stage]);
    memcpy(s_gx.ain[stage], ain, sizeof s_gx.ain[stage]);
    memcpy(s_gx.cop[stage], cop, sizeof s_gx.cop[stage]);
    memcpy(s_gx.aop[stage], aop, sizeof s_gx.aop[stage]);
}
'''


def adapt_core(source):
    # The helper uses owner state after the existing configured-mode guards.
    boundary = '/* ====================== end GXFX ===================================== */'
    if source.count(boundary) != 1:
        raise ValueError('Review native material stage boundary')
    source = source.replace(boundary, CORE_STAGE + '\n' + boundary, 1)
    start, _, end = function_span(source, 'gx_build_matrices')
    body = source[start:end]
    body = body.replace('mtx44_to_gl(gl->projection_matrix, s_dc.proj);', '''
    if (!(s_smbita_matrices.valid & 1u) ||
        memcmp(s_smbita_matrices.projection, gl->projection_matrix, sizeof(Mtx44))) {
        memcpy(s_smbita_matrices.projection, gl->projection_matrix, sizeof(Mtx44));
        mtx44_to_gl(gl->projection_matrix, s_dc.proj);
        s_smbita_matrices.valid |= 1u;
    } else ++g_smbita_matrix_reused;''', 1)
    body = body.replace('mtx34_to_gl(gl->modelview_matrices[mv], s_dc.mv);',
        'smbita_mtx34_cached(gl->modelview_matrices[mv], s_dc.mv, s_smbita_matrices.modelview, 2u);', 1)
    texture_start = body.index('    static const float s_gl_id[16]')
    view_body = body[:texture_start].replace('gx_build_matrices(', 'smbita_build_view_matrices(', 1) + '}\n'
    body = '''static void gx_build_matrices(GxCore *gl) {
    smbita_build_view_matrices(gl);
''' + r'''
    static const Mtx identity = {{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    static const float gl_identity[16] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for (unsigned i = 0; i < 8; ++i) {
        unsigned bit = 4u << i;
        int id = gl->current_tex_coord_gen[i];
        if (id >= 30 && id < 60) {
            smbita_mtx34_cached(gl->texture_matrices[(id-30)/3], s_dc.texmtx[i],
                                s_smbita_matrices.texture[i], bit);
            s_smbita_matrices.identity &= ~bit;
        } else if (!(s_smbita_matrices.valid & bit) || !(s_smbita_matrices.identity & bit)) {
            memcpy(s_dc.texmtx[i], gl_identity, sizeof gl_identity);
            memcpy(s_smbita_matrices.texture[i], identity, sizeof identity);
            s_smbita_matrices.valid |= bit;
            s_smbita_matrices.identity |= bit;
        } else ++g_smbita_matrix_reused;
    }
}'''
    prefix = r'''
static struct {
    unsigned valid, identity;
    Mtx44 projection;
    Mtx modelview, texture[8], normal;
} s_smbita_matrices;
unsigned g_smbita_matrix_reused;
static void smbita_mtx34_cached(const Mtx m, float out[16], Mtx previous, unsigned bit) {
    if (!(s_smbita_matrices.valid & bit) || memcmp(previous, m, sizeof(Mtx))) {
        memcpy(previous, m, sizeof(Mtx));
        mtx34_to_gl(m, out);
        s_smbita_matrices.valid |= bit;
    } else ++g_smbita_matrix_reused;
}
'''
    source = source[:start] + prefix + view_body + body + source[end:]
    old = 'mtx34_to_gl(s_gx.nrm[mv], s_dc.nrm);'
    if source.count(old) != 1:
        raise ValueError('Review normal constant ownership')
    return source.replace(old,
        'smbita_mtx34_cached(s_gx.nrm[mv], s_dc.nrm, s_smbita_matrices.normal, 1024u);', 1)
