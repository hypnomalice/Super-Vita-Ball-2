#!/usr/bin/env python3
"""Inventory real ARM archive interfaces without inventing fallback definitions.

This is a whole-archive symbol inventory, not an executable link or reachability
proof. It deliberately includes shared menu references still requiring removal.
"""
import argparse,collections,json,os,subprocess
from pathlib import Path


def symbols(nm,path,defined):
    process=subprocess.run([str(nm),'-g','--defined-only' if defined else '--undefined-only',str(path)],capture_output=True,text=True,check=True)
    text=process.stdout
    result=[]
    for line in text.splitlines():
        parts=line.split()
        if len(parts)>=2 and len(parts[-2])==1 and parts[-2].isalpha():
            result.append((parts[-1],parts[-2]))
    return result


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('build',type=Path);ap.add_argument('--out',type=Path,required=True)
    args=ap.parse_args();sdk=Path(os.environ['VITASDK']);nm=sdk/'bin/arm-vita-eabi-nm'
    archives=[p for p in sorted(args.build.glob('libsmbita_*.a')) if p.name!='libsmbita_asset_manager.a']
    providers=collections.defaultdict(list);users=collections.defaultdict(set);strong=collections.defaultdict(list)
    for archive in archives:
        for name,kind in symbols(nm,archive,True):
            providers[name].append(archive.name)
            if kind not in 'WwVvC':strong[name].append(archive.name)
        for name,kind in symbols(nm,archive,False):
            if kind=='U':users[name].add(archive.name)
    for obj in (args.build/'CMakeFiles/smbita.dir').rglob('gc_memory.c.obj'):
        for name,kind in symbols(nm,obj,True):providers[name].append('native gc_memory object')
    system=sdk/'arm-vita-eabi/lib'
    libraries=[system/name for name in ('libc.a','libm.a','libSceLibKernel_stub.a','libSceIofilemgr_stub.a','libSceCtrl_stub.a','libSceAudio_stub.a')]
    libraries+=list((sdk/'lib/gcc/arm-vita-eabi').glob('*/libgcc.a'))
    system_symbols=set()
    for library in libraries:
        if library.exists():system_symbols.update(name for name,_ in symbols(nm,library,True))
    system_symbols.update({'_init','_end','__bss_start__','__bss_end__'})
    missing={name:sorted(where) for name,where in sorted(users.items()) if name not in providers and name not in system_symbols}
    duplicates={name:where for name,where in sorted(strong.items()) if len(where)>1}
    result={'scope':__doc__,'archives':[p.name for p in archives],
        'missing_count':len(missing),'missing':missing,'duplicate_strong_definitions':duplicates,
        'not_linked':True}
    args.out.parent.mkdir(parents=True,exist_ok=True);args.out.write_text(json.dumps(result,indent=2)+'\n')
    print(json.dumps({'missing_count':len(missing),'duplicates':duplicates,'report':str(args.out)}))
if __name__=='__main__':main()
