#ifndef SMBITA_GX_PROGRAM_H
#define SMBITA_GX_PROGRAM_H
#include <stdio.h>
#include <vitaGL.h>
int smbita_vgl_init(FILE *report);
GLuint smbita_gx_create_program(FILE *report);
GLuint smbita_gx_create_fast_program(FILE *report);
GLuint smbita_gx_create_fast2_program(FILE *report);
GLuint smbita_gx_create_ultra_program(FILE *report);
#endif
