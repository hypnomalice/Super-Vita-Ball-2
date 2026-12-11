#!/usr/bin/env python3
"""Read original st001 metadata directly from a local disc, without extraction."""
import argparse,struct
from pathlib import Path
def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('iso',type=Path);args=ap.parse_args()
    with args.iso.open('rb') as f:
        f.seek(0x424);fst,size=struct.unpack('>II',f.read(8));f.seek(fst);table=f.read(size)
        data=[]
        for index in (1809,1810):
            _,offset,length=struct.unpack_from('>III',table,index*12);f.seek(offset);data.append(f.read(length))
    g,t=data;n,base=struct.unpack_from('>II',g);names=8+n*8
    print('GMA',len(g),'models',n,'base',base,'names',names)
    for i in range(n):
        off,name=struct.unpack_from('>II',g,8+i*8)
        if off==0xffffffff:continue
        m=g[base+off:];at=names+name;end=g.find(b'\0',at)
        flags=struct.unpack_from('>I',m,4)[0];layers,op,tr=struct.unpack_from('>HHH',m,0x18);header=struct.unpack_from('>I',m,0x20)[0]
        print(i,g[at:end].decode(errors='replace'),'offset',off,'flags',hex(flags),'layers',layers,'shapes',op,tr,'header',header,'matrix_count',m[0x1e])
        p=header
        for j in range(op+tr):
            s=m[p:];a,b=struct.unpack_from('>II',s,0x28);print(' shape',j,'offset',p,'dlflags',hex(s[0x13]),'bytes',a,b)
            p+=0x60+(a if s[0x13]&1 else 0)+(b if s[0x13]&2 else 0)
            if s[0x13]&12:
                x,y=struct.unpack_from('>II',m,p+8);p+=0x20+x+y
        print(' model_end',p)
    n=struct.unpack_from('>I',t)[0];print('TPL',len(t),'textures',n)
    for i in range(n):print(i,struct.unpack_from('>IIHHHH',t,4+i*16))
if __name__=='__main__':main()
