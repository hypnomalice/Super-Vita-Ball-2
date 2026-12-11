#!/usr/bin/env python3
"""List selected local disc FST paths/sizes; never extract assets."""
import argparse,struct
from pathlib import Path
def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('iso',type=Path);ap.add_argument('--match',default='ST001');args=ap.parse_args()
    with args.iso.open('rb') as f:
        f.seek(0x424);offset,size=struct.unpack('>II',f.read(8));f.seek(offset);data=f.read(size)
    count=struct.unpack_from('>I',data,8)[0];names=data[count*12:];stack=[]
    for i in range(1,count):
        while stack and i>=stack[-1][1]:stack.pop()
        tag,where,n=struct.unpack_from('>III',data,i*12);at=tag&0xffffff;end=names.index(0,at)
        name=names[at:end].decode('ascii');path='/'.join([p[0] for p in stack]+[name])
        if args.match.lower() in path.lower():print(i,path,'directory' if tag>>24 else n)
        if tag>>24:stack.append((name,n))
if __name__=='__main__':main()
