#!/usr/bin/env python3
"""Fix the documented released slot in a generated copy of the game input TU."""
import argparse
from pathlib import Path

def adapt(data):
    old=b'buttons[3] = buttons[0] & ~buttons[1];'
    if data.count(old)!=1:raise ValueError('Analog release site changed; inspect before adapting')
    return data.replace(old,b'buttons[3] = buttons[1] & ~buttons[0];')

if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('source',type=Path);ap.add_argument('output',type=Path)
    args=ap.parse_args();out=adapt(args.source.read_bytes());args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_bytes(out)
