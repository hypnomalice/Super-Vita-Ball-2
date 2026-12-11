#!/usr/bin/env python3
"""Translate upstream GX shader interfaces for a native compiler probe.

Keeps GX math/TEV/lighting/fog operations. This is not a GPU backend or proof
of rendered equivalence. Native compiler failures must be retained.
"""
import argparse,ast,hashlib,json,re
from pathlib import Path
TOKEN=re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|;',re.S)

def extract(source,name):
    marker=f'static const char* {name}_shader_source ='
    if source.count(marker)!=1:raise ValueError('Review original shader definition: '+name)
    chunks=[]
    for m in TOKEN.finditer(source.split(marker,1)[1]):
        token=m.group()
        if token==';':return ''.join(chunks)
        if token.startswith('"'):chunks.append(ast.literal_eval(token))
    raise ValueError('Unterminated C shader string')

def adapt(text,stage):
    text=text.replace('#version 330 core','#version 130')
    text=re.sub(r'layout\(location\s*=\s*\d+\) in ', 'attribute ',text)
    text=text.replace('flat out ','varying ').replace('flat in ','varying ')
    text=re.sub(r'(?m)^(in|out) ', 'varying ',text)
    if stage=='vertex':
        # Only legacy UV0 is used by the fragment stage. Avoid exporting the
        # other seven duplicate 2D varyings alongside all eight projective UVs.
        old='varying vec2 v_texcoord[8];'
        if text.count(old)!=1:raise ValueError('Review vertex UV interface')
        text=text.replace(old,'vec2 v_texcoord[8];\nvarying vec2 v_legacy_uv0;')
        at=text.rfind('}')
        text=text[:at]+'    v_legacy_uv0 = v_texcoord[0];\n'+text[at:]
    else:
        text=text.replace('varying vec2 v_texcoord[8];','varying vec2 v_legacy_uv0;').replace('v_texcoord[0]','v_legacy_uv0')
        text=text.replace('varying vec4 frag_color;','').replace('frag_color','gl_FragColor')
        text=text.replace('uniform sampler2D u_texture[8];','\n'.join(f'uniform sampler2D u_texture{i};\nuniform vec2 u_texture_size{i};' for i in range(8)))
        text=re.sub(r'u_texture\[(\d)\]',r'u_texture\1',text)
        text=re.sub(r'vec2\(textureSize\(u_texture(\d), 0\)\)',r'u_texture_size\1',text)
        text=re.sub(r'\btexture\(', 'texture2D(',text)
        if 'textureSize(' in text or 'u_texture[' in text:raise ValueError('Desktop sampler interface remains')
    # Vita's shader profile allocates a whole varying register per declaration,
    # including each vec3 array member. Pack 8 projective UV triplets, legacy
    # UV0 and eye depth into 7 vec4s; color + clamp rectangle make 9 total.
    # These are identical perspective-interpolated scalars, with no quantizing
    # or dropped texture generators. Keep local names for unchanged GX math.
    for declaration in ('varying vec3 v_tcq[8];','varying vec2 v_legacy_uv0;',
                        'varying float v_eyez;'):
        if text.count(declaration)!=1:raise ValueError('Review packed GX interface: '+declaration)
        text=text.replace(declaration,declaration.replace('varying ','') if stage=='vertex' else '')
    scalars=[f'v_tcq[{i}].{component}' for i in range(8) for component in 'xyz']
    scalars+=['v_legacy_uv0.x','v_legacy_uv0.y','v_eyez']
    declarations='\n'.join(f'varying vec4 v_packed{i};' for i in range(7))+'\n'
    text=text.replace('#version 130\n','#version 130\n'+declarations,1)
    if stage=='vertex':
        local_declarations=[]
        for declaration in ('vec2 v_texcoord[8];','vec3 v_tcq[8];','vec2 v_legacy_uv0;','float v_eyez;'):
            if text.count(declaration)!=1:raise ValueError('Review vertex scratch storage')
            text=text.replace(declaration,'');local_declarations.append(declaration)
        text=text.replace('void main() {','uniform int u_depth_clamp;\nvoid main() {\n'+ '\n'.join(local_declarations)+'\n',1)
        z_line='gl_Position.z = 2.0 * gl_Position.z + gl_Position.w;'
        if text.count(z_line)!=1:raise ValueError('Review vertex Z transform')
        text=text.replace(z_line,z_line+'\n    if (u_depth_clamp != 0) gl_Position.z = clamp(gl_Position.z, -gl_Position.w, gl_Position.w);',1)
        # Avoid +/-1e30 varying overflow on SGX543 smooth interpolation.
        text=text.replace('vec4(-1e30, -1e30, 1e30, 1e30)','vec4(-1024.0, -1024.0, 1024.0, 1024.0)')
        # Give the native compiler constant matrix-array indices. Preserve all
        # eight generators and their complete branch/math bodies.
        loop='for (int i = 0; i < 8; i++) {'
        begin=text.index(loop,text.index('void main() {'));start=begin+len(loop);end=start;depth=1
        while depth:
            if text[end]=='{':depth+=1
            elif text[end]=='}':depth-=1
            end+=1
        body=text[start:end-1]
        text=text[:begin]+''.join('{'+re.sub(r'\bi\b',str(i),body)+'}\n' for i in range(8))+text[end:]
        scalars+=['0.0']
        assignments=''.join(f'    v_packed{i} = vec4('+', '.join(scalars[4*i:4*i+4])+');\n' for i in range(7))
        at=text.rfind('}');text=text[:at]+assignments+text[at:]
    else:
        # Cg treats mutable global arrays differently from GLSL. Read packed
        # inputs directly in helper functions instead of populating a global
        # scratch array in main and relying on cross-function mutation.
        for i in range(8):
            components=[f'v_packed{j//4}.{"xyzw"[j%4]}' for j in range(3*i,3*i+3)]
            text=text.replace(f'v_tcq[{i}]','vec3('+', '.join(components)+')')
        text=re.sub(r'\bv_legacy_uv0\b','v_packed6.xy',text)
        text=re.sub(r'\bv_eyez\b','v_packed6.z',text)
        # Clamp TEV stage count to [0, 8] so a bad uniform can never hang SGX543.
        text=text.replace('for (int s = 0; s < u_gx_tev_n; s++) {',
                          'int tev_n_clamped = (u_gx_tev_n < 0) ? 0 : ((u_gx_tev_n > 8) ? 8 : u_gx_tev_n);\n    for (int s = 0; s < tev_n_clamped; s++) {')
        # Avoid dynamic vec4[int] indexing in gx_swap (miscompiles in Vita Cg).
        text=text.replace('return vec4(v[sw & 3], v[(sw >> 2) & 3], v[(sw >> 4) & 3], v[(sw >> 6) & 3]);',
                          'int c0=sw&3,c1=(sw>>2)&3,c2=(sw>>4)&3,c3=(sw>>6)&3;\n    return vec4(c0==0?v.x:c0==1?v.y:c0==2?v.z:v.w, c1==0?v.x:c1==1?v.y:c1==2?v.z:v.w, c2==0?v.x:c2==1?v.y:c2==2?v.z:v.w, c3==0?v.x:c3==1?v.y:c3==2?v.z:v.w);')
        # Avoid slow per-pixel ivec3 conversions and bitwise ops in gx_ind_uv on SGX543.
        old_ind='''        ivec3 ii = ivec3(floor(gx_tex(io.y, ic).abg * 255.0 + 0.5));
        int mask = (fmt == 0) ? 255 : (fmt == 1) ? 31 : (fmt == 2) ? 15 : 7;
        int badd = (fmt == 0) ? -128 : 1;
        ii &= ivec3(mask);
        if ((bias & 1) != 0) ii.x += badd;
        if ((bias & 2) != 0) ii.y += badd;
        if ((bias & 4) != 0) ii.z += badd;
        ind = vec3(ii);'''
        new_ind='''        vec3 raw = floor(gx_tex(io.y, ic).abg * 255.0 + 0.5);
        if (fmt != 0) {
            float modv = (fmt == 1) ? 32.0 : (fmt == 2) ? 16.0 : 8.0;
            raw = mod(raw, modv);
        }
        float badd = (fmt == 0) ? -128.0 : 1.0;
        if ((bias & 1) != 0) raw.x += badd;
        if ((bias & 2) != 0) raw.y += badd;
        if ((bias & 4) != 0) raw.z += badd;
        ind = raw;'''
        if old_ind in text:
            text=text.replace(old_ind,new_ind,1)
    return text

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('source',type=Path);ap.add_argument('output',type=Path)
    args=ap.parse_args();raw=args.source.read_text();args.output.mkdir(parents=True,exist_ok=True)
    definitions=[];report={'scope':__doc__,'source_sha256':hashlib.sha256(args.source.read_bytes()).hexdigest()}
    for stage in ('vertex','fragment'):
        original=extract(raw,stage);translated=adapt(original,stage)
        (args.output/f'{stage}-original.glsl').write_text(original)
        (args.output/f'{stage}.glsl').write_text(translated)
        definitions.append(f'static const char *smbita_{stage}_shader =\n'+json.dumps(translated)+';\n')
        report[stage]={'original_bytes':len(original),'adapted_bytes':len(translated)}
    (args.output/'gx_shader_strings.h').write_text('\n'.join(definitions))
    (args.output/'adaptation.json').write_text(json.dumps(report,indent=2)+'\n')
if __name__=='__main__':main()
