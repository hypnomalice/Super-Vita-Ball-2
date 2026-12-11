/* Directed GPU fixtures, not a game renderer or performance benchmark. */
#include <vitaGL.h>
#include <stdio.h>
#include <stdlib.h>
static void finish_frame(void){
    /* Start a new scene after flushing this one before CPU readback. The
     * isolated emulator synchronizes the previous target at this boundary. */
    glFlush();glFinish();
}

static void integer(GLuint program,const char *name,int value){glUniform1i(glGetUniformLocation(program,name),value);}
static void vector(GLuint program,const char *name,float x,float y,float z,float w){glUniform4f(glGetUniformLocation(program,name),x,y,z,w);}
static void ivector(GLuint program,const char *name,int x,int y,int z,int w){glUniform4i(glGetUniformLocation(program,name),x,y,z,w);}
static int pixel(FILE *report,int x,int y,int r,int g,int b,int a){
    /* Use a private texture target, avoiding presentation-buffer ownership. */
    unsigned char *actual=vglMalloc(4);const int expected[]={r,g,b,a};
    if(!actual){fprintf(report,"GX readback allocation failed\n");return 1;}
    /* RGB selects the library's synchronized GPU transfer path; follow with
     * mapped RGBA transfer so alpha assertions use that same completed image. */
    glReadPixels(x,y,1,1,GL_RGB,GL_UNSIGNED_BYTE,actual);
    vglReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,actual);
    for(unsigned i=0;i<4;++i)if(abs((int)actual[i]-expected[i])>2){
        fprintf(report,"GX pixel mismatch at %d,%d actual=%u,%u,%u,%u expected=%d,%d,%d,%d\n",
            x,y,actual[0],actual[1],actual[2],actual[3],r,g,b,a);vglFree(actual);return 1;
    }
    vglFree(actual);return 0;
}
int smbita_gx_draw_probe(FILE *report,GLuint program){
    const char *locations[]={"u_texmatrix","u_texmatrix[0]","u_texmatrix[7]","u_tg_posmask","u_gx_mode","u_gx_chan","u_gx_cin","u_texture7"};
    for(unsigned i=0;i<sizeof locations/sizeof locations[0];++i)
        fprintf(report,"GX fixture uniform %s location=%d\n",locations[i],glGetUniformLocation(program,locations[i]));
    const GLfloat identity[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    const GLfloat xy[6][2]={{-1,-1},{1,-1},{1,1},{-1,-1},{1,1},{-1,1}};
    GLfloat vertices[6][22]={0};
    for(unsigned i=0;i<6;++i){
        vertices[i][0]=xy[i][0];vertices[i][1]=xy[i][1];vertices[i][2]=-0.5f;
        vertices[i][5]=1;vertices[i][6]=0.75f;vertices[i][7]=0.25f;vertices[i][8]=0.5f;vertices[i][9]=1;
        for(unsigned j=10;j<18;j+=2){vertices[i][j]=(xy[i][0]+1)*0.5f;vertices[i][j+1]=(xy[i][1]+1)*0.5f;}
        vertices[i][20]=1;vertices[i][21]=1;
    }
    GLuint buffer=0,texture=0,target=0,framebuffer=0;int failed=0,checks=0;
    glGenTextures(1,&target);glBindTexture(GL_TEXTURE_2D,target);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,960,544,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glGenFramebuffers(1,&framebuffer);glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){
        fprintf(report,"GX fixture framebuffer incomplete\n");glBindFramebuffer(GL_FRAMEBUFFER,0);
        glDeleteFramebuffers(1,&framebuffer);glDeleteTextures(1,&target);return 1;
    }
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glUseProgram(program);glGenBuffers(1,&buffer);glBindBuffer(GL_ARRAY_BUFFER,buffer);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_STATIC_DRAW);
    const unsigned offsets[]={0,3,6,10,12,14,16,18};const GLint sizes[]={3,3,4,2,2,2,2,4};
    for(unsigned i=0;i<8;++i){glEnableVertexAttribArray(i);glVertexAttribPointer(i,sizes[i],GL_FLOAT,GL_FALSE,22*sizeof(GLfloat),(const void *)(offsets[i]*sizeof(GLfloat)));}
    glUniformMatrix4fv(glGetUniformLocation(program,"u_projection"),1,GL_FALSE,identity);
    glUniformMatrix4fv(glGetUniformLocation(program,"u_modelview"),1,GL_FALSE,identity);
    glUniformMatrix4fv(glGetUniformLocation(program,"u_gx_nrm"),1,GL_FALSE,identity);
    /* This cached VitaGL omits STRICT_UNIFORMS_COMPLIANCE. Indexed array
     * lookups may return -1; base-name bulk uploads work in both versions. */
    GLfloat texture_matrices[8][16];
    for(unsigned i=0;i<8;++i)for(unsigned j=0;j<16;++j)texture_matrices[i][j]=identity[j];
    glUniformMatrix4fv(glGetUniformLocation(program,"u_texmatrix"),8,GL_FALSE,&texture_matrices[0][0]);
    glDisable(GL_DEPTH_TEST);glDisable(GL_CULL_FACE);glDisable(GL_BLEND);glDisable(GL_SCISSOR_TEST);
    glViewport(0,0,960,544);glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    integer(program,"u_gx_mode",0);integer(program,"u_has_tex",0);integer(program,"u_uvclamp",0);
    vector(program,"u_fog",0,0,1,0);glDrawArrays(GL_TRIANGLES,0,6);finish_frame();
    for(int y=136;y<=408;y+=136)for(int x=240;x<=720;x+=240){failed+=pixel(report,x,y,191,64,128,255);++checks;}
    /* Packed eye depth is 0.5, so linear fog mixes halfway to blue. */
    vector(program,"u_fog",2,0,1,0);vector(program,"u_fog_color",0,0,1,1);
    glDrawArrays(GL_TRIANGLES,0,6);finish_frame();failed+=pixel(report,480,272,96,32,191,255);++checks;
    vector(program,"u_fog",0,0,1,0);
    /* Exercise projective generator7 and texture7 through the actual GX TEV
     * branch, including the final packed components and sampler binding. */
    const GLfloat projective[16]={0.5f,0,0,0, 0,0.5f,0,0, 0,0,0,0, 0.5f,0.5f,1,1};
    for(unsigned j=0;j<16;++j)texture_matrices[7][j]=projective[j];
    glUniformMatrix4fv(glGetUniformLocation(program,"u_texmatrix"),8,GL_FALSE,&texture_matrices[0][0]);
    integer(program,"u_tg_posmask",128);integer(program,"u_gx_mode",1);
    const GLint channels[8]={0,1,0,0,0,1,0,0};
    glUniform4iv(glGetUniformLocation(program,"u_gx_chan"),2,channels);
    integer(program,"u_gx_tev_n",1);integer(program,"u_gx_tex_valid",128);
    ivector(program,"u_gx_cin",15,15,15,8);ivector(program,"u_gx_ain",7,7,7,4);
    ivector(program,"u_gx_cop",0,0,0,1);ivector(program,"u_gx_aop",0,0,0,1);
    ivector(program,"u_gx_ord",7,7,0,0);ivector(program,"u_gx_acmp",7,7,0,0);
    const unsigned char texels[16]={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    glGenTextures(1,&texture);glActiveTexture(GL_TEXTURE7);glBindTexture(GL_TEXTURE_2D,texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,2,2,0,GL_RGBA,GL_UNSIGNED_BYTE,texels);
    /* Unbound samplers must not alias a valid one on this VitaGL revision. */
    for(unsigned i=0;i<8;++i){char name[32];snprintf(name,sizeof name,"u_texture%u",i);integer(program,name,(int)i);}
    glDrawArrays(GL_TRIANGLES,0,6);finish_frame();
    failed+=pixel(report,240,136,255,0,0,255);failed+=pixel(report,720,136,0,255,0,255);
    failed+=pixel(report,240,408,0,0,255,255);failed+=pixel(report,720,408,255,255,255,255);checks+=4;
    /* NEVER alpha comparison must preserve the clear color, not draw black. */
    glClearColor(0.25f,0.5f,0.75f,1);glClear(GL_COLOR_BUFFER_BIT);ivector(program,"u_gx_acmp",0,0,0,0);
    glDrawArrays(GL_TRIANGLES,0,6);finish_frame();failed+=pixel(report,480,272,64,128,191,255);++checks;
    GLenum error=glGetError();if(error){fprintf(report,"GX draw probe GL error=%u\n",(unsigned)error);++failed;}
    for(unsigned i=0;i<8;++i)glDisableVertexAttribArray(i);
    glUseProgram(0);glBindBuffer(GL_ARRAY_BUFFER,0);glDeleteBuffers(1,&buffer);glDeleteTextures(1,&texture);
    glBindFramebuffer(GL_FRAMEBUFFER,0);glDeleteFramebuffers(1,&framebuffer);glDeleteTextures(1,&target);
    fprintf(report,"GX directed draw/readback %s: %d checks, %d failures; not game visuals or performance approval\n",failed?"FAILED":"passed",checks,failed);fflush(report);
    return failed!=0;
}
