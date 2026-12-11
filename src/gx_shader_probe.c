#include "gx_program.h"
#ifdef SMBITA_PROBE_GX_DRAWS
int smbita_gx_draw_probe(FILE *report,GLuint program);
#endif
int smbita_gx_shader_probe(FILE *report){
    if(smbita_vgl_init(report))return 1;
    GLuint program=smbita_gx_create_program(report);if(!program)return 1;
    int result=0;
#ifdef SMBITA_PROBE_GX_DRAWS
    result=smbita_gx_draw_probe(report,program);
#else
    fprintf(report,"GX directed draws not requested; experimental readback fixture remains unresolved\n");
#endif
    glDeleteProgram(program);return result;
}
