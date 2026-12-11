#!/usr/bin/env python3
"""Prepare a bounded optional GPU-ready cache from a player's local USA image.

Uses the actual production decoder/uploader, including its existing downsample,
alpha format choice, swizzle and mip rules. No asset bytes enter source control.
"""
import argparse,hashlib,json,struct
from pathlib import Path
from tempfile import NamedTemporaryFile
from texture_cache_codec import compile_codec,version

def fingerprint(data):
    h=2166136261
    end=len(data)&~3
    for (word,) in struct.iter_unpack('<I',data[:end]):h=((h^word)*16777619)&0xffffffff
    for b in data[end:]:h=((h^b)*16777619)&0xffffffff
    return h

def fst(image):
    image.seek(0);assert image.read(6)==b'GM2E8P','Expected player-supplied USA image'
    image.seek(0x424);off,size=struct.unpack('>II',image.read(8));image.seek(off);data=image.read(size)
    count=struct.unpack_from('>I',data,8)[0];strings=data[count*12:];stack=[('',count)];files={}
    for i in range(1,count):
        while i>=stack[-1][1]:stack.pop()
        name,offset,size=struct.unpack_from('>III',data,i*12);at=name&0xffffff
        path=stack[-1][0]+strings[at:strings.index(b'\0',at)].decode('ascii')
        if name>>24:stack.append((path+'/',size))
        else:files[path]=(offset,size)
    return files

def raw_bytes(w,h,fmt):
    if not w or not h or max(w,h)>4096 or fmt not in (*range(7),14):return 0
    tw,th=(8,8) if fmt in (0,14) else (8,4) if fmt in (1,2) else (4,4)
    return ((w+tw-1)//tw)*((h+th-1)//th)*(64 if fmt==6 else 32)

def write_cache(path, contents):
    temporary = None
    try:
        with NamedTemporaryFile(dir=path.parent, delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(contents)
        temporary.replace(path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)

def build(pc,iso,out,stage=None,themes=()):
    out.mkdir(parents=True,exist_ok=True);convert=compile_codec(pc,out/'codec')
    # Measured loading offenders first; unrelated stages fall back normally.
    paths=['stage/st003.tpl','init/m_main.tpl','bmp/bmp_sel2.tpl','bmp/bmp_nml.tpl',
           'stage/st001.tpl','bg/bg_jun2.tpl','ape/aiai_h.tpl','bg/bg_jun.tpl','bmp/bmp_how.tpl']
    if stage is not None:
        paths=[f'stage/st{stage:03}.tpl', *(f'bg/{theme}.tpl' for theme in themes)]
    capacity=(4 if stage is not None else 8)*1024*1024
    rows=[];payload=bytearray();seen=set();report=[]
    with iso.open('rb') as image:
        files=fst(image)
        for path in paths:
            if path not in files:report.append({'asset':path,'missing':True});continue
            off,size=files[path];image.seek(off);tpl=image.read(size)
            n=struct.unpack_from('>I',tpl)[0];assert 4+16*n<=len(tpl),(path,n)
            accepted=0;skipped=0;asset_start=len(rows)
            for i in range(n):
                fmt,at,w,h=struct.unpack_from('>IIHH',tpl,4+16*i)
                length=raw_bytes(w,h,fmt)
                if not length or at+length>len(tpl):skipped+=1;continue
                raw=tpl[at:at+length]
                # UI callers use mip=0; stage/background/actor callers use 1.
                # Keep the startup bank spread across menu and gameplay
                # assets. Per-stage banks can use all available headroom.
                for mip in ((0,) if path.startswith(('bmp/','init/')) else (1,)):
                    key=(hashlib.sha256(raw).digest(),w,h,fmt,mip)
                    if key in seen:continue
                    meta,data=convert(raw,w,h,fmt,mip)
                    asset_bytes=sum(r[1]+r[15]+64 for r in rows[asset_start:])
                    total=32+(len(rows)+1)*64+len(payload)+len(raw)+len(data)
                    if total>capacity or (stage is None and asset_bytes+len(raw)+len(data)>1536*1024):
                        skipped+=1;continue
                    source_offset=len(payload);payload+=raw;data_offset=len(payload);payload+=data
                    rows.append([fingerprint(raw),len(raw),w,h,fmt,mip,*meta[:7],source_offset,data_offset,len(data)])
                    seen.add(key);accepted+=1
            report.append({'asset':path,'included_variants':accepted,'fallback_variants':skipped,'raw_bytes':size})
        hot=[{'asset':p,'bytes':files.get(p,(0,0))[1]} for p in ('stage/st003.tpl','ape/aiai_main.mta')]
    prefix=32+len(rows)*64
    for row in rows:row[13]+=prefix;row[14]+=prefix
    index=b''.join(struct.pack('<16I',*row) for row in sorted(rows,key=lambda r:r[0]));body=index+payload
    v=version(pc);header=struct.pack('<4s7I',b'GTC1',len(rows),32+len(body),v&0xffffffff,v>>32,fingerprint(body),0,0)
    if not rows:
        raise ValueError('No matching textures fit the selected cache budget')
    name='texture_cache' if stage is None else f'tex-{stage:03}'
    write_cache(out/f'{name}.gtc',header+body)
    result={'entries':len(rows),'bytes':32+len(body),'conversion_version':f'{v:016x}',
            'sha256':hashlib.sha256(header+body).hexdigest(),'assets':report,'raw_preload_hot':hot,
            'scope':'Exact production conversion; optional bounded startup cache; hardware gains unmeasured'}
    receipt='texture-cache-receipt' if stage is None else f'{name}-receipt'
    (out/f'{receipt}.json').write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('pc',type=Path);p.add_argument('iso',type=Path);p.add_argument('out',type=Path)
    p.add_argument('--stage',type=int,help='Prepare an optional bank for this stage')
    p.add_argument('--theme',action='append',default=[],help='Include a background TPL basename, such as bg_wha2')
    a=p.parse_args()
    if a.stage is not None and not 1 <= a.stage <= 999:
        p.error('--stage must be in 1..999')
    if a.stage is None and a.theme:
        p.error('--theme requires --stage')
    if any(not theme or Path(theme).name!=theme or '.' in theme for theme in a.theme):
        p.error('--theme must be a TPL basename without extension')
    build(a.pc,a.iso,a.out,a.stage,a.theme)
