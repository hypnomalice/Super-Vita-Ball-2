#include "gx_program.h"
#include "gx_shader_strings.h"
#include "vita_config.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static FILE *compiler_report;
static void compiler_message(const char *message,shark_log_level level,int line){
    if(compiler_report){fprintf(compiler_report,"Cg level=%d line=%d %s\n",level,line,message);fflush(compiler_report);}
}
static uint64_t fnv1a64(uint64_t h,const char *s){
    for(const unsigned char *p=(const unsigned char *)s;*p;++p){h^=(uint64_t)*p;h*=1099511628211ULL;}
    return h;
}
static GLuint load_cached_program(FILE *report,const char *tag,const char *vsrc,const char *fsrc,char *out_path,size_t out_path_sz){
    uint64_t h=14695981039346656037ULL;
    h=fnv1a64(h,"smbita_gxp_v1:");h=fnv1a64(h,tag);h=fnv1a64(h,vsrc);h=fnv1a64(h,fsrc);
    snprintf(out_path,out_path_sz,SMBITA_DATA_DIR "/sc_%s_%016llx.bin",tag,(unsigned long long)h);
    FILE *f=fopen(out_path,"rb");
    if(!f)return 0;
    if(fseek(f,0,SEEK_END)!=0){fclose(f);return 0;}
    long sz=ftell(f);
    if(sz<=0 || sz>1024*1024){fclose(f);return 0;}
    rewind(f);
    void *buf=malloc((size_t)sz);
    if(!buf){fclose(f);return 0;}
    size_t got=fread(buf,1,(size_t)sz,f);
    fclose(f);
    if(got!=(size_t)sz){free(buf);return 0;}
    GLuint program=glCreateProgram();
    glProgramBinary(program,0,buf,(GLsizei)sz);
    free(buf);
    GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    if(!linked){glDeleteProgram(program);return 0;}
    fprintf(report,"VitaGL %s loaded from shader cache (%ld bytes)\n",tag,sz);fflush(report);
    return program;
}
static void save_cached_program(FILE *report,const char *tag,const char *path,GLuint program){
    const size_t cap=512*1024;
    void *buf=malloc(cap);
    if(!buf)return;
    GLsizei len=0;GLenum fmt=0;
    glGetProgramBinary(program,(GLsizei)cap,&len,&fmt,buf);
    if(len>0 && (size_t)len<=cap){
        FILE *f=fopen(path,"wb");
        if(f){fwrite(buf,1,(size_t)len,f);fclose(f);fprintf(report,"VitaGL %s saved to shader cache (%d bytes)\n",tag,(int)len);fflush(report);}
    }
    free(buf);
}
static GLuint compile(FILE *report,GLenum type,const char *source,const char *name){
    GLuint shader=glCreateShader(type);glShaderSource(shader,1,&source,NULL);glCompileShader(shader);
    GLint status=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&status);
    char message[8192]={0};glGetShaderInfoLog(shader,sizeof message,NULL,message);
    fprintf(report,"VitaGL %s prelink_status=%d log=%s\n",name,status,message);fflush(report);
    if(!status){glDeleteShader(shader);return 0;}return shader;
}
int smbita_vgl_init(FILE *report){
    static int initialized;
    if(initialized)return 0;
    fprintf(report,"VitaGL shader probe starting; no game draws\n");fflush(report);
    /* Enable fastmath + fastprecision (FP16 fragment ALU on SGX543 = 2-4x GPU
     * speedup); keep fastint=0 so 32-bit GX bitfields never overflow. */
    vglSetupRuntimeShaderCompiler(SHARK_OPT_FAST,1,1,0);
    /* Generous GXM parameter & uniform circular pools prevent GPUCRASH on 400+ draw scenes. */
    vglSetParamBufferSize(4*1024*1024);
    vglSetCircularPoolSize(8*1024*1024);
    /* Keep uncached GPU mempools (GL_FALSE): cached mem causes multi-second
     * cache-flush stalls during texture/buffer uploads on VitaGL. */
    vglUseCachedMem(GL_FALSE);
    /* Triple buffering overlaps CPU Frame N+1 with SGX543 Frame N (cuts swap wait). */
    vglUseTripleBuffering(GL_TRUE);
    /* 720x408 is a native Vita display-scaler 16:9 mode (44% fewer pixels). */
    GLboolean fallback=vglInitExtended(0,SMBITA_SCREEN_WIDTH,SMBITA_SCREEN_HEIGHT,16*1024*1024,SCE_GXM_MULTISAMPLE_NONE);
    GLint viewport[4]={0};glGetIntegerv(GL_VIEWPORT,viewport);
    fprintf(report,"VitaGL fallback=%d viewport=%d,%d,%d,%d\n",fallback,viewport[0],viewport[1],viewport[2],viewport[3]);
    if(viewport[2]!=SMBITA_SCREEN_WIDTH || viewport[3]!=SMBITA_SCREEN_HEIGHT)return 1;

    GLint varyings=0;glGetIntegerv(GL_MAX_VARYING_FLOATS,&varyings);
    fprintf(report,"VitaGL varying float limit=%d\n",varyings);fflush(report);
    initialized=1;return 0;
}
GLuint smbita_gx_create_program(FILE *report){
    char cpath[256];
    GLuint cached=load_cached_program(report,"uber",smbita_vertex_shader,smbita_fragment_shader,cpath,sizeof cpath);
    if(cached)return cached;
    compiler_report=report;shark_install_log_cb(compiler_message);shark_set_warnings_level(SHARK_WARN_HIGH);
    GLuint vertex=compile(report,GL_VERTEX_SHADER,smbita_vertex_shader,"GX vertex");
    GLuint fragment=compile(report,GL_FRAGMENT_SHADER,smbita_fragment_shader,"GX fragment");
    if(!vertex || !fragment){
        if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);
        shark_install_log_cb(NULL);compiler_report=NULL;return 0;
    }
    GLuint program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);
    const char *attributes[]={"a_position","a_normal","a_color","a_texcoord0","a_texcoord1","a_texcoord2","a_texcoord3","a_uvrect"};
    for(unsigned i=0;i<8;++i)glBindAttribLocation(program,i,attributes[i]);
    glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    GLuint shaders[]={vertex,fragment};
    for(unsigned i=0;i<2;++i){
        GLint compiled=0;char info[8192]={0};glGetShaderiv(shaders[i],GL_COMPILE_STATUS,&compiled);
        glGetShaderInfoLog(shaders[i],sizeof info,NULL,info);
        fprintf(report,"VitaGL postlink %s compiled=%d log=%s\n",i?"fragment":"vertex",compiled,info);
    }
    char log[8192]={0};glGetProgramInfoLog(program,sizeof log,NULL,log);
    fprintf(report,"VitaGL GX shader link=%d log=%s error=%u; no rendered equivalence approval\n",linked,log,(unsigned)glGetError());
    glDeleteShader(vertex);glDeleteShader(fragment);
    shark_install_log_cb(NULL);compiler_report=NULL;
    if(!linked){glDeleteProgram(program);return 0;}
    save_cached_program(report,"uber",cpath,program);
    return program;
}


/* Lightweight fast-path shader for UI draws (u_gx_mode==0) and 1-stage
 * non-indirect TEV draws (tev_n==1, ind_on==0, tex<=0, swap==0, uvclamp==0).
 * Uses only 2 varyings and zero multi-stage/indirect loops on SGX543. */
static const char *smbita_fast_vertex_shader =
    "#version 130\n"
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec4 a_color;\n"
    "attribute vec2 a_texcoord0;\n"
    "attribute vec2 a_texcoord1;\n"
    "attribute vec2 a_texcoord2;\n"
    "uniform mat4 u_projection;\n"
    "uniform mat4 u_modelview;\n"
    "uniform mat4 u_gx_nrm;\n"
    "uniform mat4 u_texmatrix0;\n"
    "uniform mat4 u_tg_post0;\n"
    "uniform int u_gx_mode;\n"
    "uniform int u_depth_clamp;\n"
    "uniform int u_tg_posmask;\n"
    "uniform int u_tg_srcsel;\n"
    "uniform int u_tg_nrmmask;\n"
    "uniform int u_tg_normmask;\n"
    "uniform int u_tg_postmask;\n"
    "uniform int u_tg_q1mask;\n"
    "uniform ivec4 u_gx_chan[2];\n"
    "uniform ivec4 u_gx_chanfn[2];\n"
    "uniform vec4 u_gx_mat;\n"
    "uniform vec4 u_gx_amb;\n"
    "uniform vec4 u_gx_lpos[8];\n"
    "uniform vec4 u_gx_ldir[8];\n"
    "uniform vec4 u_gx_lcos[8];\n"
    "uniform vec4 u_gx_ldist[8];\n"
    "uniform vec4 u_gx_lcol[8];\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_tc0;\n"
    "varying vec3 v_uv_eyez;\n"
    "vec4 gx_chan(int ch, vec3 P, vec3 N) {\n"
    "    ivec4 c = u_gx_chan[ch];\n"
    "    vec4 mat = (c.y != 0) ? a_color : u_gx_mat;\n"
    "    if (c.x == 0) return mat;\n"
    "    vec4 acc = (c.z != 0) ? a_color : u_gx_amb;\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        if ((c.w & (1 << i)) == 0) continue;\n"
    "        vec3 L = u_gx_lpos[i].xyz - P;\n"
    "        float d2 = dot(L, L);\n"
    "        float d = sqrt(d2);\n"
    "        L = L / max(d, 1e-6);\n"
    "        float nl = dot(L, N);\n"
    "        float diff = (u_gx_chanfn[ch].x == 0) ? 1.0 : ((u_gx_chanfn[ch].x == 1) ? nl : max(nl, 0.0));\n"
    "        float attn = 1.0;\n"
    "        vec3 a = u_gx_lcos[i].xyz, k = u_gx_ldist[i].xyz;\n"
    "        if (u_gx_chanfn[ch].y == 1) {\n"
    "            float cs = max(0.0, dot(L, u_gx_ldir[i].xyz));\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(dot(k, vec3(1.0, d, d2)), 1e-6);\n"
    "        } else if (u_gx_chanfn[ch].y == 0) {\n"
    "            float cs = (nl >= 0.0) ? max(0.0, dot(N, u_gx_ldir[i].xyz)) : 0.0;\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(k.x + k.y * cs + k.z * cs * cs, 1e-6);\n"
    "        }\n"
    "        acc += diff * attn * u_gx_lcol[i];\n"
    "    }\n"
    "    return mat * clamp(acc, 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec4 pos = u_modelview * vec4(a_position, 1.0);\n"
    "    gl_Position = u_projection * pos;\n"
    "    gl_Position.z = 2.0 * gl_Position.z + gl_Position.w;\n"
    "    if (u_depth_clamp != 0) gl_Position.z = clamp(gl_Position.z, -gl_Position.w, gl_Position.w);\n"
    "    v_color = a_color;\n"
    "    if (u_gx_mode != 0) {\n"
    "        vec3 N = mat3(u_gx_nrm) * a_normal;\n"
    "        N = (dot(N, N) > 0.0) ? normalize(N) : vec3(0.0, 0.0, 1.0);\n"
    "        v_color = vec4(gx_chan(0, pos.xyz, N).rgb, gx_chan(1, pos.xyz, N).a);\n"
    "    }\n"
    "    int tsel = u_tg_srcsel & 3;\n"
    "    vec2 tsrc = (tsel == 1) ? a_texcoord1 : ((tsel == 2) ? a_texcoord2 : a_texcoord0);\n"
    "    vec2 uv0 = (u_texmatrix0 * vec4(tsrc, 0.0, 1.0)).xy;\n"
    "    vec3 tcq;\n"
    "    if ((u_tg_posmask & 1) != 0) {\n"
    "        tcq = (u_texmatrix0 * vec4(a_position, 1.0)).xyz;\n"
    "        if ((u_tg_q1mask & 1) != 0) tcq.z = 1.0;\n"
    "        if (u_gx_mode == 0) uv0 = a_texcoord0;\n"
    "    } else if ((u_tg_nrmmask & 1) != 0) {\n"
    "        vec3 t = (u_texmatrix0 * vec4(a_normal, 1.0)).xyz;\n"
    "        if ((u_tg_q1mask & 1) != 0) t.z = 1.0;\n"
    "        if ((u_tg_normmask & 1) != 0 && dot(t, t) > 0.0) t = normalize(t);\n"
    "        if ((u_tg_postmask & 1) != 0) t = (u_tg_post0 * vec4(t, 1.0)).xyz;\n"
    "        tcq = t;\n"
    "        if (u_gx_mode == 0) uv0 = a_texcoord0;\n"
    "    } else {\n"
    "        tcq = vec3(uv0, 1.0);\n"
    "    }\n"
    "    v_tc0 = vec4(tcq, 0.0);\n"
    "    v_uv_eyez = vec3(uv0, -pos.z);\n"
    "}\n";

static const char *smbita_fast_fragment_shader =
    "#version 130\n"
    "uniform sampler2D u_texture0;\n"
    "uniform sampler2D u_texture1;\n"
    "uniform sampler2D u_texture7;\n"
    "uniform int u_gx_mode;\n"
    "uniform int u_ui_tev;\n"
    "uniform int u_has_tex;\n"
    "uniform int u_gx_tex_valid;\n"
    "uniform vec4 u_tev_c0;\n"
    "uniform vec4 u_tev_c1;\n"
    "uniform vec4 u_fog;\n"
    "uniform vec4 u_fog_color;\n"
    "uniform ivec4 u_gx_acmp;\n"
    "uniform ivec4 u_gx_ord0;\n"
    "uniform ivec4 u_gx_cin0;\n"
    "uniform ivec4 u_gx_ain0;\n"
    "uniform ivec4 u_gx_cop0;\n"
    "uniform ivec4 u_gx_aop0;\n"
    "uniform vec4 u_gx_konst0;\n"
    "uniform vec4 u_gx_reg[4];\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_tc0;\n"
    "varying vec3 v_uv_eyez;\n"
    "vec3 gx_cin(int i, vec4 r0, vec4 r1, vec4 r2, vec4 r3, vec4 t, vec4 ras, vec4 k) {\n"
    "    if (i == 0) return r0.rgb; if (i == 1) return vec3(r0.a);\n"
    "    if (i == 2) return r1.rgb; if (i == 3) return vec3(r1.a);\n"
    "    if (i == 4) return r2.rgb; if (i == 5) return vec3(r2.a);\n"
    "    if (i == 6) return r3.rgb; if (i == 7) return vec3(r3.a);\n"
    "    if (i == 8) return t.rgb; if (i == 9) return vec3(t.a);\n"
    "    if (i == 10) return ras.rgb; if (i == 11) return vec3(ras.a);\n"
    "    if (i == 12) return vec3(1.0); if (i == 13) return vec3(0.5);\n"
    "    if (i == 14) return k.rgb; return vec3(0.0);\n"
    "}\n"
    "float gx_ain(int i, vec4 r0, vec4 r1, vec4 r2, vec4 r3, vec4 t, vec4 ras, vec4 k) {\n"
    "    if (i == 0) return r0.a; if (i == 1) return r1.a; if (i == 2) return r2.a;\n"
    "    if (i == 3) return r3.a; if (i == 4) return t.a; if (i == 5) return ras.a;\n"
    "    if (i == 6) return k.a; return 0.0;\n"
    "}\n"
    "float gx_bias(int b) { return b == 1 ? 0.5 : (b == 2 ? -0.5 : 0.0); }\n"
    "float gx_scale(int s) { return s == 1 ? 2.0 : (s == 2 ? 4.0 : (s == 3 ? 0.5 : 1.0)); }\n"
    "bool gx_acmp(int f, float a, float ref) {\n"
    "    if (f == 0) return false; if (f == 1) return a < ref; if (f == 2) return a == ref;\n"
    "    if (f == 3) return a <= ref; if (f == 4) return a > ref; if (f == 5) return a != ref;\n"
    "    if (f == 6) return a >= ref; return true;\n"
    "}\n"
    "bool gx_alpha_pass(float a8) {\n"
    "    bool p0 = gx_acmp(u_gx_acmp.x, a8, float(u_gx_acmp.w & 255));\n"
    "    bool p1 = gx_acmp(u_gx_acmp.y, a8, float((u_gx_acmp.w >> 8) & 255));\n"
    "    return (u_gx_acmp.z == 0) ? (p0 && p1) : (u_gx_acmp.z == 1) ? (p0 || p1) :\n"
    "           (u_gx_acmp.z == 2) ? (p0 != p1) : (p0 == p1);\n"
    "}\n"
    "vec4 gx_fog(vec4 c) {\n"
    "    if (u_fog.x < 0.5) return c;\n"
    "    int ft = int(u_fog.x + 0.5) & 7;\n"
    "    float t = clamp((v_uv_eyez.z - u_fog.y) / max(u_fog.z - u_fog.y, 1e-4), 0.0, 1.0);\n"
    "    float f = t;\n"
    "    if (ft == 4) f = 1.0 - exp2(-8.0 * t);\n"
    "    else if (ft == 5) f = 1.0 - exp2(-8.0 * t * t);\n"
    "    else if (ft == 6) f = exp2(-8.0 * (1.0 - t));\n"
    "    else if (ft == 7) f = exp2(-8.0 * (1.0 - t) * (1.0 - t));\n"
    "    return vec4(mix(c.rgb, u_fog_color.rgb, clamp(f, 0.0, 1.0)), c.a);\n"
    "}\n"
    "vec4 gx_swap(vec4 v, int sw) {\n"
    "    int c0=sw&3,c1=(sw>>2)&3,c2=(sw>>4)&3,c3=(sw>>6)&3;\n"
    "    return vec4(c0==0?v.x:c0==1?v.y:c0==2?v.z:v.w, c1==0?v.x:c1==1?v.y:c1==2?v.z:v.w, c2==0?v.x:c2==1?v.y:c2==2?v.z:v.w, c3==0?v.x:c3==1?v.y:c3==2?v.z:v.w);\n"
    "}\n"
    "void main() {\n"
    "    if (u_gx_mode != 0 && u_ui_tev == 0) {\n"
    "        vec2 uv = (abs(v_tc0.z) > 1e-6) ? (v_tc0.xy / v_tc0.z) : v_tc0.xy;\n"
    "        vec4 t = vec4(1.0);\n"
    "        if (u_gx_ord0.y == 0 && (u_gx_tex_valid & 1) != 0) t = texture2D(u_texture0, uv);\n"
    "        else if (u_gx_ord0.y == 1 && (u_gx_tex_valid & 2) != 0) t = texture2D(u_texture1, uv);\n"
    "        else if (u_gx_ord0.y == 7 && (u_gx_tex_valid & 128) != 0) t = texture2D(u_texture7, uv);\n"
    "        vec4 ras = (u_gx_ord0.z != 0) ? v_color : vec4(0.0);\n"
    "        if (u_gx_ord0.w != 0) { t = gx_swap(t, (u_gx_ord0.w & 255) ^ 228); ras = gx_swap(ras, ((u_gx_ord0.w >> 8) & 255) ^ 228); }\n"
    "        vec4 r0 = u_gx_reg[0], r1 = u_gx_reg[1], r2 = u_gx_reg[2], r3 = u_gx_reg[3], k = u_gx_konst0;\n"
    "        vec3 cm = mix(gx_cin(u_gx_cin0.x, r0, r1, r2, r3, t, ras, k),\n"
    "                      gx_cin(u_gx_cin0.y, r0, r1, r2, r3, t, ras, k),\n"
    "                      gx_cin(u_gx_cin0.z, r0, r1, r2, r3, t, ras, k));\n"
    "        float am = mix(gx_ain(u_gx_ain0.x, r0, r1, r2, r3, t, ras, k),\n"
    "                       gx_ain(u_gx_ain0.y, r0, r1, r2, r3, t, ras, k),\n"
    "                       gx_ain(u_gx_ain0.z, r0, r1, r2, r3, t, ras, k));\n"
    "        vec3 cr = (gx_cin(u_gx_cin0.w, r0, r1, r2, r3, t, ras, k) + ((u_gx_cop0.x == 1) ? -cm : cm) + gx_bias(u_gx_cop0.y)) * gx_scale(u_gx_cop0.z);\n"
    "        float ar = (gx_ain(u_gx_ain0.w, r0, r1, r2, r3, t, ras, k) + ((u_gx_aop0.x == 1) ? -am : am) + gx_bias(u_gx_aop0.y)) * gx_scale(u_gx_aop0.z);\n"
    "        vec4 outc = clamp(vec4(cr, ar), 0.0, 1.0);\n"
    "        if (!gx_alpha_pass(floor(outc.a * 255.0 + 0.5))) discard;\n"
    "        gl_FragColor = gx_fog(outc);\n"
    "        return;\n"
    "    }\n"
    "    vec4 col = v_color;\n"
    "    if (u_has_tex != 0) {\n"
    "        vec4 tex = texture2D(u_texture0, v_uv_eyez.xy);\n"
    "        if (u_ui_tev != 0) {\n"
    "            col = clamp(tex * u_tev_c0 + u_tev_c1, 0.0, 1.0);\n"
    "            if (!gx_alpha_pass(floor(col.a * 255.0 + 0.5))) discard;\n"
    "        } else col *= tex;\n"
    "    }\n"
    "    gl_FragColor = gx_fog(col);\n"
    "}\n";

GLuint smbita_gx_create_fast_program(FILE *report){
    char cpath[256];
    GLuint cached=load_cached_program(report,"fast",smbita_fast_vertex_shader,smbita_fast_fragment_shader,cpath,sizeof cpath);
    if(cached)return cached;
    compiler_report=report;shark_install_log_cb(compiler_message);shark_set_warnings_level(SHARK_WARN_LOW);
    GLuint vertex=compile(report,GL_VERTEX_SHADER,smbita_fast_vertex_shader,"GX fast vertex");
    GLuint fragment=compile(report,GL_FRAGMENT_SHADER,smbita_fast_fragment_shader,"GX fast fragment");
    if(!vertex || !fragment){
        if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);
        shark_install_log_cb(NULL);compiler_report=NULL;return 0;
    }
    GLuint program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);
    const char *attributes[]={"a_position","a_normal","a_color","a_texcoord0","a_texcoord1","a_texcoord2"};
    for(unsigned i=0;i<6;++i)glBindAttribLocation(program,i,attributes[i]);
    glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    fprintf(report,"VitaGL GX fast shader link=%d error=%u\n",linked,(unsigned)glGetError());fflush(report);
    glDeleteShader(vertex);glDeleteShader(fragment);
    shark_install_log_cb(NULL);compiler_report=NULL;
    if(!linked){glDeleteProgram(program);return 0;}
    save_cached_program(report,"fast",cpath,program);
    return program;
}


/* Unrolled 2-stage non-indirect TEV shader (tev_n==2, ind_on==0, tc<=1, tex<=3, swap==0).
 * Eliminates dynamic TEV loops and ivec4[8] array indexing on SGX543. */
static const char *smbita_fast2_vertex_shader =
    "#version 130\n"
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec4 a_color;\n"
    "attribute vec2 a_texcoord0;\n"
    "attribute vec2 a_texcoord1;\n"
    "attribute vec2 a_texcoord2;\n"
    "uniform mat4 u_projection;\n"
    "uniform mat4 u_modelview;\n"
    "uniform mat4 u_gx_nrm;\n"
    "uniform mat4 u_texmatrix0;\n"
    "uniform mat4 u_texmatrix1;\n"
    "uniform mat4 u_texmatrix2;\n"
    "uniform mat4 u_tg_post0;\n"
    "uniform mat4 u_tg_post1;\n"
    "uniform mat4 u_tg_post2;\n"
    "uniform int u_depth_clamp;\n"
    "uniform int u_tg_posmask;\n"
    "uniform int u_tg_srcsel;\n"
    "uniform int u_tg_nrmmask;\n"
    "uniform int u_tg_normmask;\n"
    "uniform int u_tg_postmask;\n"
    "uniform int u_tg_q1mask;\n"
    "uniform ivec4 u_gx_chan[2];\n"
    "uniform ivec4 u_gx_chanfn[2];\n"
    "uniform vec4 u_gx_mat;\n"
    "uniform vec4 u_gx_amb;\n"
    "uniform vec4 u_gx_lpos[8];\n"
    "uniform vec4 u_gx_ldir[8];\n"
    "uniform vec4 u_gx_lcos[8];\n"
    "uniform vec4 u_gx_ldist[8];\n"
    "uniform vec4 u_gx_lcol[8];\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_tc0;\n"
    "varying vec4 v_tc1;\n"
    "varying vec4 v_tc2;\n"
    "vec4 gx_chan(int ch, vec3 P, vec3 N) {\n"
    "    ivec4 c = u_gx_chan[ch];\n"
    "    vec4 mat = (c.y != 0) ? a_color : u_gx_mat;\n"
    "    if (c.x == 0) return mat;\n"
    "    vec4 acc = (c.z != 0) ? a_color : u_gx_amb;\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "        if ((c.w & (1 << i)) == 0) continue;\n"
    "        vec3 L = u_gx_lpos[i].xyz - P;\n"
    "        float d2 = dot(L, L);\n"
    "        float d = sqrt(d2);\n"
    "        L = L / max(d, 1e-6);\n"
    "        float nl = dot(L, N);\n"
    "        float diff = (u_gx_chanfn[ch].x == 0) ? 1.0 : ((u_gx_chanfn[ch].x == 1) ? nl : max(nl, 0.0));\n"
    "        float attn = 1.0;\n"
    "        vec3 a = u_gx_lcos[i].xyz, k = u_gx_ldist[i].xyz;\n"
    "        if (u_gx_chanfn[ch].y == 1) {\n"
    "            float cs = max(0.0, dot(L, u_gx_ldir[i].xyz));\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(dot(k, vec3(1.0, d, d2)), 1e-6);\n"
    "        } else if (u_gx_chanfn[ch].y == 0) {\n"
    "            float cs = (nl >= 0.0) ? max(0.0, dot(N, u_gx_ldir[i].xyz)) : 0.0;\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(k.x + k.y * cs + k.z * cs * cs, 1e-6);\n"
    "        }\n"
    "        acc += diff * attn * u_gx_lcol[i];\n"
    "    }\n"
    "    return mat * clamp(acc, 0.0, 1.0);\n"
    "}\n"
    "vec3 gen_tc(int idx, mat4 tm, mat4 pm) {\n"
    "    int tsel = (u_tg_srcsel >> (2 * idx)) & 3;\n"
    "    vec2 tsrc = (tsel == 1) ? a_texcoord1 : ((tsel == 2) ? a_texcoord2 : a_texcoord0);\n"
    "    if (((u_tg_posmask >> idx) & 1) != 0) {\n"
    "        vec3 t = (tm * vec4(a_position, 1.0)).xyz;\n"
    "        if (((u_tg_q1mask >> idx) & 1) != 0) t.z = 1.0;\n"
    "        return t;\n"
    "    } else if (((u_tg_nrmmask >> idx) & 1) != 0) {\n"
    "        vec3 t = (tm * vec4(a_normal, 1.0)).xyz;\n"
    "        if (((u_tg_q1mask >> idx) & 1) != 0) t.z = 1.0;\n"
    "        if (((u_tg_normmask >> idx) & 1) != 0 && dot(t, t) > 0.0) t = normalize(t);\n"
    "        if (((u_tg_postmask >> idx) & 1) != 0) t = (pm * vec4(t, 1.0)).xyz;\n"
    "        return t;\n"
    "    }\n"
    "    return vec3((tm * vec4(tsrc, 0.0, 1.0)).xy, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec4 pos = u_modelview * vec4(a_position, 1.0);\n"
    "    gl_Position = u_projection * pos;\n"
    "    gl_Position.z = 2.0 * gl_Position.z + gl_Position.w;\n"
    "    if (u_depth_clamp != 0) gl_Position.z = clamp(gl_Position.z, -gl_Position.w, gl_Position.w);\n"
    "    vec3 N = mat3(u_gx_nrm) * a_normal;\n"
    "    N = (dot(N, N) > 0.0) ? normalize(N) : vec3(0.0, 0.0, 1.0);\n"
    "    v_color = vec4(gx_chan(0, pos.xyz, N).rgb, gx_chan(1, pos.xyz, N).a);\n"
    "    v_tc0 = vec4(gen_tc(0, u_texmatrix0, u_tg_post0), -pos.z);\n"
    "    v_tc1 = vec4(gen_tc(1, u_texmatrix1, u_tg_post1), 0.0);\n"
    "    v_tc2 = vec4(gen_tc(2, u_texmatrix2, u_tg_post2), 0.0);\n"
    "}\n";

static const char *smbita_fast2_fragment_shader =
    "#version 130\n"
    "uniform sampler2D u_texture0;\n"
    "uniform sampler2D u_texture1;\n"
    "uniform sampler2D u_texture2;\n"
    "uniform sampler2D u_texture3;\n"
    "uniform int u_gx_tex_valid;\n"
    "uniform int u_gx_tev_n;\n"
    "uniform vec4 u_fog;\n"
    "uniform vec4 u_fog_color;\n"
    "uniform ivec4 u_gx_acmp;\n"
    "uniform vec2 u_acmp_ref;\n"
    "uniform ivec4 u_gx_ord0;\n"
    "uniform ivec4 u_gx_cin0;\n"
    "uniform ivec4 u_gx_ain0;\n"
    "uniform ivec4 u_gx_cop0;\n"
    "uniform ivec4 u_gx_aop0;\n"
    "uniform vec4 u_gx_konst0;\n"
    "uniform ivec4 u_gx_ord1;\n"
    "uniform ivec4 u_gx_cin1;\n"
    "uniform ivec4 u_gx_ain1;\n"
    "uniform ivec4 u_gx_cop1;\n"
    "uniform ivec4 u_gx_aop1;\n"
    "uniform vec4 u_gx_konst1;\n"
    "uniform ivec4 u_gx_ord2;\n"
    "uniform ivec4 u_gx_cin2;\n"
    "uniform ivec4 u_gx_ain2;\n"
    "uniform ivec4 u_gx_cop2;\n"
    "uniform ivec4 u_gx_aop2;\n"
    "uniform vec4 u_gx_konst2;\n"
    "uniform vec4 u_gx_reg[4];\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_tc0;\n"
    "varying vec4 v_tc1;\n"
    "varying vec4 v_tc2;\n"
    "vec3 gx_cin(int i, vec4 r0, vec4 r1, vec4 r2, vec4 r3, vec4 t, vec4 ras, vec4 k) {\n"
    "    if (i == 0) return r0.rgb; if (i == 1) return vec3(r0.a);\n"
    "    if (i == 2) return r1.rgb; if (i == 3) return vec3(r1.a);\n"
    "    if (i == 4) return r2.rgb; if (i == 5) return vec3(r2.a);\n"
    "    if (i == 6) return r3.rgb; if (i == 7) return vec3(r3.a);\n"
    "    if (i == 8) return t.rgb; if (i == 9) return vec3(t.a);\n"
    "    if (i == 10) return ras.rgb; if (i == 11) return vec3(ras.a);\n"
    "    if (i == 12) return vec3(1.0); if (i == 13) return vec3(0.5);\n"
    "    if (i == 14) return k.rgb; return vec3(0.0);\n"
    "}\n"
    "float gx_ain(int i, vec4 r0, vec4 r1, vec4 r2, vec4 r3, vec4 t, vec4 ras, vec4 k) {\n"
    "    if (i == 0) return r0.a; if (i == 1) return r1.a; if (i == 2) return r2.a;\n"
    "    if (i == 3) return r3.a; if (i == 4) return t.a; if (i == 5) return ras.a;\n"
    "    if (i == 6) return k.a; return 0.0;\n"
    "}\n"
    "float gx_bias(int b) { return b == 1 ? 0.5 : (b == 2 ? -0.5 : 0.0); }\n"
    "float gx_scale(int s) { return s == 1 ? 2.0 : (s == 2 ? 4.0 : (s == 3 ? 0.5 : 1.0)); }\n"
    "bool gx_acmp(int f, float a, float ref) {\n"
    "    if (f == 0) return false; if (f == 1) return a < ref; if (f == 2) return a == ref;\n"
    "    if (f == 3) return a <= ref; if (f == 4) return a > ref; if (f == 5) return a != ref;\n"
    "    if (f == 6) return a >= ref; return true;\n"
    "}\n"
    "bool gx_alpha_pass(float a8) {\n"
    "    bool p0 = gx_acmp(u_gx_acmp.x, a8, u_acmp_ref.x);\n"
    "    bool p1 = gx_acmp(u_gx_acmp.y, a8, u_acmp_ref.y);\n"
    "    return (u_gx_acmp.z == 0) ? (p0 && p1) : (u_gx_acmp.z == 1) ? (p0 || p1) :\n"
    "           (u_gx_acmp.z == 2) ? (p0 != p1) : (p0 == p1);\n"
    "}\n"
    "vec4 sample_tex(int m, vec2 uv) {\n"
    "    if (m == 0 && (u_gx_tex_valid & 1) != 0) return texture2D(u_texture0, uv);\n"
    "    if (m == 1 && (u_gx_tex_valid & 2) != 0) return texture2D(u_texture1, uv);\n"
    "    if (m == 2 && (u_gx_tex_valid & 4) != 0) return texture2D(u_texture2, uv);\n"
    "    if (m == 3 && (u_gx_tex_valid & 8) != 0) return texture2D(u_texture3, uv);\n"
    "    return vec4(1.0);\n"
    "}\n"
    "vec2 get_uv(int idx) {\n"
    "    vec3 q = (idx == 2) ? v_tc2.xyz : ((idx == 1) ? v_tc1.xyz : v_tc0.xyz);\n"
    "    return q.xy / ((abs(q.z) > 1e-6) ? q.z : 1e-6);\n"
    "}\n"
    "vec4 gx_fog(vec4 c) {\n"
    "    if (u_fog.x < 0.5) return c;\n"
    "    float ft = mod(floor(u_fog.x + 0.5), 8.0);\n"
    "    float t = clamp((v_tc0.w - u_fog.y) / max(u_fog.z - u_fog.y, 1e-4), 0.0, 1.0);\n"
    "    float f = t;\n"
    "    if (ft > 3.5 && ft < 4.5) f = 1.0 - exp2(-8.0 * t);\n"
    "    else if (ft > 4.5 && ft < 5.5) f = 1.0 - exp2(-8.0 * t * t);\n"
    "    else if (ft > 5.5 && ft < 6.5) f = exp2(-8.0 * (1.0 - t));\n"
    "    else if (ft > 6.5) f = exp2(-8.0 * (1.0 - t) * (1.0 - t));\n"
    "    return vec4(mix(c.rgb, u_fog_color.rgb, clamp(f, 0.0, 1.0)), c.a);\n"
    "}\n"
    "vec4 gx_swap(vec4 v, int sw) {\n"
    "    int c0=sw&3,c1=(sw>>2)&3,c2=(sw>>4)&3,c3=(sw>>6)&3;\n"
    "    return vec4(c0==0?v.x:c0==1?v.y:c0==2?v.z:v.w, c1==0?v.x:c1==1?v.y:c1==2?v.z:v.w, c2==0?v.x:c2==1?v.y:c2==2?v.z:v.w, c3==0?v.x:c3==1?v.y:c3==2?v.z:v.w);\n"
    "}\n"
    "void main() {\n"
    "    vec4 r0 = u_gx_reg[0], r1 = u_gx_reg[1], r2 = u_gx_reg[2], r3 = u_gx_reg[3];\n"
    "    vec4 t0 = (u_gx_ord0.y >= 0) ? sample_tex(u_gx_ord0.y, get_uv(u_gx_ord0.x)) : vec4(1.0);\n"
    "    vec4 ras0 = (u_gx_ord0.z != 0) ? v_color : vec4(0.0);\n"
    "    if (u_gx_ord0.w != 0) { t0 = gx_swap(t0, (u_gx_ord0.w & 255) ^ 228); ras0 = gx_swap(ras0, ((u_gx_ord0.w >> 8) & 255) ^ 228); }\n"
    "    vec3 cm0 = mix(gx_cin(u_gx_cin0.x, r0, r1, r2, r3, t0, ras0, u_gx_konst0),\n"
    "                   gx_cin(u_gx_cin0.y, r0, r1, r2, r3, t0, ras0, u_gx_konst0),\n"
    "                   gx_cin(u_gx_cin0.z, r0, r1, r2, r3, t0, ras0, u_gx_konst0));\n"
    "    float am0 = mix(gx_ain(u_gx_ain0.x, r0, r1, r2, r3, t0, ras0, u_gx_konst0),\n"
    "                    gx_ain(u_gx_ain0.y, r0, r1, r2, r3, t0, ras0, u_gx_konst0),\n"
    "                    gx_ain(u_gx_ain0.z, r0, r1, r2, r3, t0, ras0, u_gx_konst0));\n"
    "    vec3 cr0 = (gx_cin(u_gx_cin0.w, r0, r1, r2, r3, t0, ras0, u_gx_konst0) + ((u_gx_cop0.x == 1) ? -cm0 : cm0) + gx_bias(u_gx_cop0.y)) * gx_scale(u_gx_cop0.z);\n"
    "    float ar0 = (gx_ain(u_gx_ain0.w, r0, r1, r2, r3, t0, ras0, u_gx_konst0) + ((u_gx_aop0.x == 1) ? -am0 : am0) + gx_bias(u_gx_aop0.y)) * gx_scale(u_gx_aop0.z);\n"
    "    cr0 = ((u_gx_cop0.w & 1) != 0) ? clamp(cr0, 0.0, 1.0) : clamp(cr0, -4.0, 4.0);\n"
    "    ar0 = ((u_gx_aop0.w & 1) != 0) ? clamp(ar0, 0.0, 1.0) : clamp(ar0, -4.0, 4.0);\n"
    "    int cd0 = u_gx_cop0.w >> 1, ad0 = u_gx_aop0.w >> 1;\n"
    "    if (cd0 == 0) r0.rgb = cr0; else if (cd0 == 1) r1.rgb = cr0; else if (cd0 == 2) r2.rgb = cr0; else r3.rgb = cr0;\n"
    "    if (ad0 == 0) r0.a = ar0; else if (ad0 == 1) r1.a = ar0; else if (ad0 == 2) r2.a = ar0; else r3.a = ar0;\n"
    "    vec4 t1 = (u_gx_ord1.y >= 0) ? sample_tex(u_gx_ord1.y, get_uv(u_gx_ord1.x)) : vec4(1.0);\n"
    "    vec4 ras1 = (u_gx_ord1.z != 0) ? v_color : vec4(0.0);\n"
    "    if (u_gx_ord1.w != 0) { t1 = gx_swap(t1, (u_gx_ord1.w & 255) ^ 228); ras1 = gx_swap(ras1, ((u_gx_ord1.w >> 8) & 255) ^ 228); }\n"
    "    vec3 cm1 = mix(gx_cin(u_gx_cin1.x, r0, r1, r2, r3, t1, ras1, u_gx_konst1),\n"
    "                   gx_cin(u_gx_cin1.y, r0, r1, r2, r3, t1, ras1, u_gx_konst1),\n"
    "                   gx_cin(u_gx_cin1.z, r0, r1, r2, r3, t1, ras1, u_gx_konst1));\n"
    "    float am1 = mix(gx_ain(u_gx_ain1.x, r0, r1, r2, r3, t1, ras1, u_gx_konst1),\n"
    "                    gx_ain(u_gx_ain1.y, r0, r1, r2, r3, t1, ras1, u_gx_konst1),\n"
    "                    gx_ain(u_gx_ain1.z, r0, r1, r2, r3, t1, ras1, u_gx_konst1));\n"
    "    vec3 cr1 = (gx_cin(u_gx_cin1.w, r0, r1, r2, r3, t1, ras1, u_gx_konst1) + ((u_gx_cop1.x == 1) ? -cm1 : cm1) + gx_bias(u_gx_cop1.y)) * gx_scale(u_gx_cop1.z);\n"
    "    float ar1 = (gx_ain(u_gx_ain1.w, r0, r1, r2, r3, t1, ras1, u_gx_konst1) + ((u_gx_aop1.x == 1) ? -am1 : am1) + gx_bias(u_gx_aop1.y)) * gx_scale(u_gx_aop1.z);\n"
    "    vec4 outc = vec4(cr1, ar1);\n"
    "    if (u_gx_tev_n > 2) {\n"
    "        cr1 = ((u_gx_cop1.w & 1) != 0) ? clamp(cr1, 0.0, 1.0) : clamp(cr1, -4.0, 4.0);\n"
    "        ar1 = ((u_gx_aop1.w & 1) != 0) ? clamp(ar1, 0.0, 1.0) : clamp(ar1, -4.0, 4.0);\n"
    "        int cd1 = u_gx_cop1.w >> 1, ad1 = u_gx_aop1.w >> 1;\n"
    "        if (cd1 == 0) r0.rgb = cr1; else if (cd1 == 1) r1.rgb = cr1; else if (cd1 == 2) r2.rgb = cr1; else r3.rgb = cr1;\n"
    "        if (ad1 == 0) r0.a = ar1; else if (ad1 == 1) r1.a = ar1; else if (ad1 == 2) r2.a = ar1; else r3.a = ar1;\n"
    "        vec4 t2 = (u_gx_ord2.y >= 0) ? sample_tex(u_gx_ord2.y, get_uv(u_gx_ord2.x)) : vec4(1.0);\n"
    "        vec4 ras2 = (u_gx_ord2.z != 0) ? v_color : vec4(0.0);\n"
    "        if (u_gx_ord2.w != 0) { t2 = gx_swap(t2, (u_gx_ord2.w & 255) ^ 228); ras2 = gx_swap(ras2, ((u_gx_ord2.w >> 8) & 255) ^ 228); }\n"
    "        vec3 cm2 = mix(gx_cin(u_gx_cin2.x, r0, r1, r2, r3, t2, ras2, u_gx_konst2),\n"
    "                       gx_cin(u_gx_cin2.y, r0, r1, r2, r3, t2, ras2, u_gx_konst2),\n"
    "                       gx_cin(u_gx_cin2.z, r0, r1, r2, r3, t2, ras2, u_gx_konst2));\n"
    "        float am2 = mix(gx_ain(u_gx_ain2.x, r0, r1, r2, r3, t2, ras2, u_gx_konst2),\n"
    "                        gx_ain(u_gx_ain2.y, r0, r1, r2, r3, t2, ras2, u_gx_konst2),\n"
    "                        gx_ain(u_gx_ain2.z, r0, r1, r2, r3, t2, ras2, u_gx_konst2));\n"
    "        vec3 cr2 = (gx_cin(u_gx_cin2.w, r0, r1, r2, r3, t2, ras2, u_gx_konst2) + ((u_gx_cop2.x == 1) ? -cm2 : cm2) + gx_bias(u_gx_cop2.y)) * gx_scale(u_gx_cop2.z);\n"
    "        float ar2 = (gx_ain(u_gx_ain2.w, r0, r1, r2, r3, t2, ras2, u_gx_konst2) + ((u_gx_aop2.x == 1) ? -am2 : am2) + gx_bias(u_gx_aop2.y)) * gx_scale(u_gx_aop2.z);\n"
    "        outc = vec4(cr2, ar2);\n"
    "    }\n"
    "    outc = clamp(outc, 0.0, 1.0);\n"
    "    if (!gx_alpha_pass(floor(outc.a * 255.0 + 0.5))) discard;\n"
    "    gl_FragColor = gx_fog(outc);\n"
    "}\n";

GLuint smbita_gx_create_fast2_program(FILE *report){
    char cpath[256];
    GLuint cached=load_cached_program(report,"fast2",smbita_fast2_vertex_shader,smbita_fast2_fragment_shader,cpath,sizeof cpath);
    if(cached)return cached;
    compiler_report=report;shark_install_log_cb(compiler_message);shark_set_warnings_level(SHARK_WARN_LOW);
    GLuint vertex=compile(report,GL_VERTEX_SHADER,smbita_fast2_vertex_shader,"GX fast2 vertex");
    GLuint fragment=compile(report,GL_FRAGMENT_SHADER,smbita_fast2_fragment_shader,"GX fast2 fragment");
    if(!vertex || !fragment){
        if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);
        shark_install_log_cb(NULL);compiler_report=NULL;return 0;
    }
    GLuint program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);
    const char *attributes[]={"a_position","a_normal","a_color","a_texcoord0","a_texcoord1","a_texcoord2"};
    for(unsigned i=0;i<6;++i)glBindAttribLocation(program,i,attributes[i]);
    glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    fprintf(report,"VitaGL GX fast2 shader link=%d error=%u\n",linked,(unsigned)glGetError());fflush(report);
    glDeleteShader(vertex);glDeleteShader(fragment);
    shark_install_log_cb(NULL);compiler_report=NULL;
    if(!linked){glDeleteProgram(program);return 0;}
    save_cached_program(report,"fast2",cpath,program);
    return program;
}

/* Ultra-fast Tier 3 shader for UI draws and standard 1-stage TEV draws
 * (GX_MODULATE, GX_PASSCLR, GX_REPLACE, MODULATE_RGB+RAS_A).
 * Fragment shader is ~8 SGX543 instructions with ZERO gx_cin/gx_ain/gx_acmp
 * integer conversions and per-vertex fog evaluation. */
static const char *smbita_ultra_vertex_shader =
    "#version 130\n"
    "attribute vec3 a_position;\n"
    "attribute vec3 a_normal;\n"
    "attribute vec4 a_color;\n"
    "attribute vec2 a_texcoord0;\n"
    "attribute vec2 a_texcoord1;\n"
    "attribute vec2 a_texcoord2;\n"
    "uniform mat4 u_projection;\n"
    "uniform mat4 u_modelview;\n"
    "uniform mat4 u_gx_nrm;\n"
    "uniform mat4 u_texmatrix0;\n"
    "uniform mat4 u_tg_post0;\n"
    "uniform int u_gx_mode;\n"
    "uniform int u_depth_clamp;\n"
    "uniform int u_tg_posmask;\n"
    "uniform int u_tg_srcsel;\n"
    "uniform int u_tg_nrmmask;\n"
    "uniform int u_tg_normmask;\n"
    "uniform int u_tg_postmask;\n"
    "uniform int u_tg_q1mask;\n"
    "uniform vec4 u_fog;\n"
    "uniform ivec4 u_gx_chan[2];\n"
    "uniform ivec4 u_gx_chanfn[2];\n"
    "uniform vec4 u_gx_mat;\n"
    "uniform vec4 u_gx_amb;\n"
    "uniform vec4 u_gx_lpos[8];\n"
    "uniform vec4 u_gx_ldir[8];\n"
    "uniform vec4 u_gx_lcos[8];\n"
    "uniform vec4 u_gx_ldist[8];\n"
    "uniform vec4 u_gx_lcol[8];\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_uv_fog;\n"
    "vec4 gx_chan(int ch, vec3 P, vec3 N) {\n"
    "    ivec4 c = u_gx_chan[ch];\n"
    "    vec4 mat = (c.y != 0) ? a_color : u_gx_mat;\n"
    "    if (c.x == 0) return mat;\n"
    "    vec4 acc = (c.z != 0) ? a_color : u_gx_amb;\n"
    "    if (c.w == 1) {\n"
    "        vec3 L = u_gx_lpos[0].xyz - P;\n"
    "        float d2 = dot(L, L);\n"
    "        float d = sqrt(d2);\n"
    "        L = L / max(d, 1e-6);\n"
    "        float nl = dot(L, N);\n"
    "        float diff = (u_gx_chanfn[ch].x == 0) ? 1.0 : ((u_gx_chanfn[ch].x == 1) ? nl : max(nl, 0.0));\n"
    "        float attn = 1.0;\n"
    "        vec3 a = u_gx_lcos[0].xyz, k = u_gx_ldist[0].xyz;\n"
    "        if (u_gx_chanfn[ch].y == 1) {\n"
    "            float cs = max(0.0, dot(L, u_gx_ldir[0].xyz));\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(dot(k, vec3(1.0, d, d2)), 1e-6);\n"
    "        } else if (u_gx_chanfn[ch].y == 0) {\n"
    "            float cs = (nl >= 0.0) ? max(0.0, dot(N, u_gx_ldir[0].xyz)) : 0.0;\n"
    "            attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(k.x + k.y * cs + k.z * cs * cs, 1e-6);\n"
    "        }\n"
    "        acc += diff * attn * u_gx_lcol[0];\n"
    "    } else if (c.w != 0) {\n"
    "        for (int i = 0; i < 8; i++) {\n"
    "            if ((c.w & (1 << i)) == 0) continue;\n"
    "            vec3 L = u_gx_lpos[i].xyz - P;\n"
    "            float d2 = dot(L, L);\n"
    "            float d = sqrt(d2);\n"
    "            L = L / max(d, 1e-6);\n"
    "            float nl = dot(L, N);\n"
    "            float diff = (u_gx_chanfn[ch].x == 0) ? 1.0 : ((u_gx_chanfn[ch].x == 1) ? nl : max(nl, 0.0));\n"
    "            float attn = 1.0;\n"
    "            vec3 a = u_gx_lcos[i].xyz, k = u_gx_ldist[i].xyz;\n"
    "            if (u_gx_chanfn[ch].y == 1) {\n"
    "                float cs = max(0.0, dot(L, u_gx_ldir[i].xyz));\n"
    "                attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(dot(k, vec3(1.0, d, d2)), 1e-6);\n"
    "            } else if (u_gx_chanfn[ch].y == 0) {\n"
    "                float cs = (nl >= 0.0) ? max(0.0, dot(N, u_gx_ldir[i].xyz)) : 0.0;\n"
    "                attn = max(0.0, a.x + a.y * cs + a.z * cs * cs) / max(k.x + k.y * cs + k.z * cs * cs, 1e-6);\n"
    "            }\n"
    "            acc += diff * attn * u_gx_lcol[i];\n"
    "        }\n"
    "    }\n"
    "    return mat * clamp(acc, 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec4 pos = u_modelview * vec4(a_position, 1.0);\n"
    "    gl_Position = u_projection * pos;\n"
    "    gl_Position.z = 2.0 * gl_Position.z + gl_Position.w;\n"
    "    if (u_depth_clamp != 0) gl_Position.z = clamp(gl_Position.z, -gl_Position.w, gl_Position.w);\n"
    "    if (u_gx_mode == 0) {\n"
    "        v_color = a_color;\n"
    "        vec2 uv = (u_texmatrix0 * vec4(a_texcoord0, 0.0, 1.0)).xy;\n"
    "        if ((u_tg_posmask & 1) != 0 || (u_tg_nrmmask & 1) != 0) uv = a_texcoord0;\n"
    "        v_uv_fog = vec4(uv, 1.0, 0.0);\n"
    "        return;\n"
    "    }\n"
    "    if (u_gx_chan[0].x == 0 && u_gx_chan[1].x == 0) {\n"
    "        vec4 c0 = (u_gx_chan[0].y != 0) ? a_color : u_gx_mat;\n"
    "        float a1 = (u_gx_chan[1].y != 0) ? a_color.a : u_gx_mat.a;\n"
    "        v_color = vec4(c0.rgb, a1);\n"
    "    } else {\n"
    "        vec3 N = mat3(u_gx_nrm) * a_normal;\n"
    "        N = (dot(N, N) > 0.0) ? normalize(N) : vec3(0.0, 0.0, 1.0);\n"
    "        vec3 rgb = gx_chan(0, pos.xyz, N).rgb;\n"
    "        float al = (u_gx_chan[1].x != 0) ? gx_chan(1, pos.xyz, N).a : ((u_gx_chan[1].y != 0) ? a_color.a : u_gx_mat.a);\n"
    "        v_color = vec4(rgb, al);\n"
    "    }\n"
    "    int tsel = u_tg_srcsel & 3;\n"
    "    vec2 tsrc = (tsel == 1) ? a_texcoord1 : ((tsel == 2) ? a_texcoord2 : a_texcoord0);\n"
    "    vec3 tc;\n"
    "    if ((u_tg_posmask & 1) != 0) {\n"
    "        tc = (u_texmatrix0 * vec4(a_position, 1.0)).xyz;\n"
    "        if ((u_tg_q1mask & 1) != 0) tc.z = 1.0;\n"
    "    } else if ((u_tg_nrmmask & 1) != 0) {\n"
    "        tc = (u_texmatrix0 * vec4(a_normal, 1.0)).xyz;\n"
    "        if ((u_tg_q1mask & 1) != 0) tc.z = 1.0;\n"
    "        if ((u_tg_normmask & 1) != 0 && dot(tc, tc) > 0.0) tc = normalize(tc);\n"
    "        if ((u_tg_postmask & 1) != 0) tc = (u_tg_post0 * vec4(tc, 1.0)).xyz;\n"
    "    } else {\n"
    "        tc = vec3((u_texmatrix0 * vec4(tsrc, 0.0, 1.0)).xy, 1.0);\n"
    "    }\n"
    "    float ff = 0.0;\n"
    "    if (u_fog.x >= 0.5) {\n"
    "        float ft = mod(floor(u_fog.x + 0.5), 8.0);\n"
    "        float t = clamp((-pos.z - u_fog.y) / max(u_fog.z - u_fog.y, 1e-4), 0.0, 1.0);\n"
    "        ff = t;\n"
    "        if (ft > 3.5 && ft < 4.5) ff = 1.0 - exp2(-8.0 * t);\n"
    "        else if (ft > 4.5 && ft < 5.5) ff = 1.0 - exp2(-8.0 * t * t);\n"
    "        else if (ft > 5.5 && ft < 6.5) ff = exp2(-8.0 * (1.0 - t));\n"
    "        else if (ft > 6.5) ff = exp2(-8.0 * (1.0 - t) * (1.0 - t));\n"
    "        ff = clamp(ff, 0.0, 1.0);\n"
    "    }\n"
    "    v_uv_fog = vec4(tc, ff);\n"
    "}\n";

static const char *smbita_ultra_fragment_shader =
    "#version 130\n"
    "uniform sampler2D u_texture0;\n"
    "uniform sampler2D u_texture1;\n"
    "uniform vec4 u_tev_c0;\n"
    "uniform vec4 u_tev_c1;\n"
    "uniform vec4 u_post_mul;\n"
    "uniform vec4 u_fog_color;\n"
    "uniform float u_alpha_ref;\n"
    "uniform int u_u_mode;\n"
    "varying vec4 v_color;\n"
    "varying vec4 v_uv_fog;\n"
    "void main() {\n"
    "    vec4 col = v_color;\n"
    "    if (u_u_mode == 1) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col *= texture2D(u_texture0, uv);\n"
    "    } else if (u_u_mode == 5) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col *= texture2D(u_texture1, uv);\n"
    "    } else if (u_u_mode == 4) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col.rgb *= texture2D(u_texture0, uv).rgb;\n"
    "    } else if (u_u_mode == 6) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col.rgb *= texture2D(u_texture1, uv).rgb;\n"
    "    } else if (u_u_mode == 2) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col = texture2D(u_texture0, uv);\n"
    "    } else if (u_u_mode == 7) {\n"
    "        vec2 uv = (abs(v_uv_fog.z) > 1e-6) ? (v_uv_fog.xy / v_uv_fog.z) : v_uv_fog.xy;\n"
    "        col = texture2D(u_texture1, uv);\n"
    "    } else if (u_u_mode == 3) {\n"
    "        col = clamp(texture2D(u_texture0, v_uv_fog.xy) * u_tev_c0 + u_tev_c1, 0.0, 1.0);\n"
    "    }\n"
    "    col = clamp(col * u_post_mul, 0.0, 1.0);\n"
    "    if (col.a < u_alpha_ref) discard;\n"
    "    col.rgb = mix(col.rgb, u_fog_color.rgb, v_uv_fog.w);\n"
    "    gl_FragColor = col;\n"
    "}\n";

GLuint smbita_gx_create_ultra_program(FILE *report){
    char cpath[256];
    GLuint cached=load_cached_program(report,"ultra",smbita_ultra_vertex_shader,smbita_ultra_fragment_shader,cpath,sizeof cpath);
    if(cached)return cached;
    compiler_report=report;shark_install_log_cb(compiler_message);shark_set_warnings_level(SHARK_WARN_LOW);
    GLuint vertex=compile(report,GL_VERTEX_SHADER,smbita_ultra_vertex_shader,"GX ultra vertex");
    GLuint fragment=compile(report,GL_FRAGMENT_SHADER,smbita_ultra_fragment_shader,"GX ultra fragment");
    if(!vertex || !fragment){
        if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);
        shark_install_log_cb(NULL);compiler_report=NULL;return 0;
    }
    GLuint program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);
    const char *attributes[]={"a_position","a_normal","a_color","a_texcoord0","a_texcoord1","a_texcoord2"};
    for(unsigned i=0;i<6;++i)glBindAttribLocation(program,i,attributes[i]);
    glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    fprintf(report,"VitaGL GX ultra shader link=%d error=%u\n",linked,(unsigned)glGetError());fflush(report);
    glDeleteShader(vertex);glDeleteShader(fragment);
    shark_install_log_cb(NULL);compiler_report=NULL;
    if(!linked){glDeleteProgram(program);return 0;}
    save_cached_program(report,"ultra",cpath,program);
    return program;
}
