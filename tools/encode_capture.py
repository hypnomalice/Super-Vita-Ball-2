#!/usr/bin/env python3
"""Losslessly encode the native P6 framebuffer dump as PNG, using stdlib only."""
import argparse,binascii,struct,zlib
from pathlib import Path
def chunk(kind,data):
    return struct.pack('>I',len(data))+kind+data+struct.pack('>I',binascii.crc32(kind+data)&0xffffffff)
def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('source',type=Path);ap.add_argument('output',type=Path);args=ap.parse_args()
    magic,size,maximum,rgb=args.source.read_bytes().split(b'\n',3);w,h=map(int,size.split())
    if magic!=b'P6' or maximum!=b'255' or len(rgb)!=w*h*3:raise ValueError('Invalid native RGB capture')
    raw=b''.join(b'\0'+rgb[y*w*3:(y+1)*w*3] for y in range(h))
    png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')
    args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_bytes(png)
    print(f'{w}x{h} RGB; no scaling, retouching or pixel changes; {args.output}')
if __name__=='__main__':main()
