#!/usr/bin/env python3
"""Canonicalise only source-identical programs and warm measured phase keys."""
import argparse,ctypes,json,re,shutil,subprocess
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]

def generator(pc,out,source_override=None):
    source=(source_override if source_override is not None else (ROOT/'src/gx_cg_gen.c').read_text()).split('static uint32_t bank_word(')[0]
    source='\n'.join(l for l in source.splitlines() if not any(x in l for x in
        ('#include "vita_config.h"','#include "vita_load_prof.h"','#include <vitashark.h>','#include <psp2/io/stat.h>')))
    (out/'psp2').mkdir(parents=True,exist_ok=True);(out/'psp2/gxm.h').write_text('typedef struct SceGxmProgram SceGxmProgram;\n')
    source+='\nunsigned key_bytes(void){return sizeof(GxFragKey);}\n'
    (out/'generator.c').write_text(source)
    subprocess.run(['cc','-std=c11','-O2','-shared','-fPIC','-I',str(out),'-I',str(ROOT/'src'),'-I',str(pc/'include'),'-I',str(pc/'src/render'),str(out/'generator.c'),'-o',str(out/'generator.so')],check=True)
    lib=ctypes.CDLL(str(out/'generator.so'));lib.smbita_cg_gen_frag.argtypes=[ctypes.c_void_p,ctypes.c_void_p,ctypes.c_size_t]
    lib.smbita_cg_hash_bytes.argtypes=[ctypes.c_void_p,ctypes.c_size_t];lib.smbita_cg_hash_bytes.restype=ctypes.c_uint64
    lib.smbita_cg_canonical_frag_key.argtypes=[ctypes.c_void_p]
    def canonical(key):
        b=ctypes.create_string_buffer(key,len(key));lib.smbita_cg_canonical_frag_key(b);return b.raw
    def cg(key):
        buf=ctypes.create_string_buffer(65536);n=lib.smbita_cg_gen_frag(key,buf,len(buf));assert n;return buf.raw[:n]
    def hashkey(key):return lib.smbita_cg_hash_bytes(key,len(key))
    return lib.key_bytes(),canonical,cg,hashkey

def prepare(pc,old,out,logs):
    out.mkdir(parents=True,exist_ok=True)
    size,canonical,cg,hashkey=generator(pc,out.parent/'shader-codec')
    for path in old.glob('[vf]5_*.gxp'):shutil.copy2(path,out/path.name)
    measured={}
    for path in logs:
        for h,key in re.findall(r'GXM fragment_key=([0-9a-f]{16}) bytes=([0-9a-f]+)',path.read_text(errors='replace')):
            raw=bytes.fromhex(key);assert len(raw)==size and hashkey(raw)==int(h,16)
            assert not raw[30+26+3],'Withdrawn shared fragment key must not enter bank/warmup'
            measured[raw]=h
    source_to_program={}
    for key,h in measured.items():
        path=old/f'f5_{h}.gxp'
        if path.exists():source_to_program[cg(key)]=path.read_bytes()
    warm=set();comparisons=0
    for key in measured:
        new=canonical(key);assert cg(key)==cg(new);comparisons+=1;warm.add(new)
        # Safe production proof may choose an unconditional pass, or one of
        # the existing half-threshold / neutral-blend strategies. Warm those
        # measured material families before game/audio, never draw ablations.
        if key[0] and not key[1] and not key[13]:
            passed=bytearray(new);passed[5:8]=bytes((7,7,0));passed[33]=0;warm.add(bytes(passed))
            if key[7]==0 and (key[5] in (4,6) or key[6] in (4,6)):
                for strategy in (1,2,3):
                    fast=bytearray(new);fast[33]=strategy;warm.add(bytes(fast))
    aliases=0;missing=[]
    for key in sorted(warm):
        h=hashkey(key);path=out/f'f5_{h:016x}.gxp';source=cg(key)
        if not path.exists() and source in source_to_program:path.write_bytes(source_to_program[source]);aliases+=1
        if not path.exists():missing.append(f'{h:016x}')
    assert len(warm)<=512,'Review startup warmup budget'
    text=f'static const unsigned startup_fragment_count={len(warm)};\nstatic const unsigned char startup_fragment_keys[{len(warm)}][sizeof(GxFragKey)]={{\n'
    text+=''.join('{'+','.join(f'0x{x:02x}' for x in key)+'},\n' for key in sorted(warm))+'};\n'
    (out/'fragment_prewarm.inc').write_text(text)
    result={'measured_material_keys':len(measured),'exact_source_equivalence_checks':comparisons,
            'warm_keys':len(warm),'source_identical_program_aliases':aliases,'startup_compile_if_absent':missing,
            'scope':'Known measured material families only; unseen keys retain original compile/cache path'}
    (out.parent/'shader-variants-receipt.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('pc',type=Path);p.add_argument('old',type=Path);p.add_argument('out',type=Path);p.add_argument('logs',type=Path,nargs='+');a=p.parse_args();prepare(a.pc,a.old,a.out,a.logs)
