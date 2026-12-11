#!/usr/bin/env python3
"""Keep shared physics math deterministic, selecting native libm in rendering."""
import argparse,re
from pathlib import Path

def adapt(source):
    for name in ('sqrtf','sinf','acosf','sin','cos'):
        if not re.search(r'\b'+name+r'\(',source):raise ValueError('Review shared mathutil '+name)
        source=re.sub(r'\b'+name+r'\(', 'smbita_context_'+name+'(', source)
    return '#include "vita_math_context.h"\n'+source

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('source',type=Path);p.add_argument('output',type=Path)
    a=p.parse_args();a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(adapt(a.source.read_text()))
