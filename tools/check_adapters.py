#!/usr/bin/env python3
"""Check source transform boundaries; no game/GPU equivalence claim."""
import argparse,hashlib,json,re
from pathlib import Path
from adapt_game_input import adapt as game_input
from adapt_os_shim import adapt as os_shim
from adapt_dvd_shim import adapt as dvd_shim
from adapt_audio_mixer import adapt as audio
from adapt_gx_shaders import extract,adapt as shader
from adapt_gx_core import adapt as gx_core

def rejected(function,source):
    try:function(source)
    except (ValueError,IndexError):return
    raise AssertionError('Changed source boundary was silently accepted')

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pc-dir',type=Path,required=True);ap.add_argument('--decomp-dir',type=Path,required=True)
    ap.add_argument('--out',type=Path,required=True);args=ap.parse_args();checks=[];hashes={}
    inputs={
        'input':args.decomp_dir/'src/main_loop/input.c',
        'os':args.pc_dir/'src/game/shim/os_shim.c',
        'dvd':args.pc_dir/'src/game/shim/dvd_shim.c',
        'audio':args.pc_dir/'src/audio/audio_miniaudio.c',
        'shader':args.pc_dir/'src/render/render_opengl.c',
        'gx_core':args.pc_dir/'src/render/gx_core.c'}
    original={name:path.read_bytes() for name,path in inputs.items()}
    old=b'buttons[3] = buttons[0] & ~buttons[1];';new=b'buttons[3] = buttons[1] & ~buttons[0];'
    assert game_input(original['input'])==original['input'].replace(old,new)
    rejected(game_input,original['input'].replace(old,new));checks.append('exact input release correction + changed-boundary rejection')
    transformed=os_shim(original['os']);assert b'__ImageBase' not in transformed and b'extern char _init[];' in transformed
    # Every byte outside the intentionally removed time block and image symbol
    # is retained, including original allocator implementations.
    restored=transformed.replace(b'extern char _init[];',b'extern char __ImageBase[];').replace(b'(uintptr_t)_init',b'(uintptr_t)__ImageBase')
    time=re.search(rb'/\* -+ time -+ \*/.*?(?=/\* -+ misc -+ \*/)',original['os'],re.S).group()
    assert restored.replace(b'/* Time/calendar functions are provided by gc_clock.c. */\n\n',time)==original['os']
    rejected(os_shim,original['os'].replace(b'__ImageBase',b'changed_image_base'));checks.append('OS allocator byte preservation + changed-boundary rejection')
    transformed=dvd_shim(original['dvd']);assert transformed.count(b'extern void *DVDGetCurrentDiskID(void);')==1
    rejected(dvd_shim,original['dvd'].replace(b'DVDGetCurrentDiskID',b'ChangedDiskID'));checks.append('DVD ownership boundary rejection')
    transformed=audio(original['audio'].decode())
    assert all(name in transformed for name in ('static void aux_process(', 'void adsp_voice_start(', 'worker_process('))
    rejected(audio,original['audio'].decode().replace('#ifdef SMB2_LINK_GAME\n','#ifdef CHANGED_GAME_BRANCH\n'))
    checks.append('real mixer extraction + missing game-branch rejection')
    raw=original['gx_core'].decode();transformed=gx_core(raw)
    prefix='static void smbita_core_forget_resources(void);\n'
    boundary='    g_gpu->shutdown();'
    inserted=boundary+'\n    smbita_core_forget_resources();'
    assert transformed.startswith(prefix) and transformed.count(inserted)==1
    # Recover every original byte before the appended cleanup implementation.
    body=transformed[len(prefix):len(prefix)+len(raw)+len(inserted)-len(boundary)]
    assert body.replace(inserted,boundary)==raw
    cleanup=transformed[len(prefix)+len(raw)+len(inserted)-len(boundary):]
    assert all(s in cleanup for s in ('free(s_tr)','free(s_tdq)','free(s_line_scratch)','memset(s_tc'))
    assert 'g_gpu->tex_destroy' not in cleanup
    rejected(gx_core,raw.replace(boundary,'    changed_backend_shutdown();'))
    rejected(gx_core,raw+boundary)
    checks.append('GX shutdown byte preservation, cleanup ownership + changed/duplicate boundary rejection')
    for stage in ('vertex','fragment'):
        raw=extract(original['shader'].decode(),stage);transformed=shader(raw,stage)
        assert len(re.findall(r'varying vec4 v_packed\d;',transformed))==7
        assert 'varying vec3 v_tcq[8]' not in transformed
        if stage=='vertex':
            assert 'u_texmatrix[i]' not in transformed
            assert all(f'v_tcq[{i}]' in transformed for i in range(8))
        else:assert all(f'u_texture{i}' in transformed for i in range(8)) and 'v_tcq[' not in transformed
        rejected(lambda x:shader(x,stage),raw.replace('out vec3 v_tcq[8];','out vec3 changed_tcq[8];').replace('in vec3 v_tcq[8];','in vec3 changed_tcq[8];'))
        checks.append(stage+' varying limits, eight-generator preservation + changed-interface rejection')
    for name,path in inputs.items():
        assert path.read_bytes()==original[name],f'Upstream changed during transform check: {path}'
        hashes[str(path)]=hashlib.sha256(original[name]).hexdigest()
    report={'scope':__doc__,'checks':checks,'input_sha256':hashes,'upstream_files_unchanged':True}
    args.out.parent.mkdir(parents=True,exist_ok=True);args.out.write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report))
if __name__=='__main__':main()
