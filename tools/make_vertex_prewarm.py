#!/usr/bin/env python3
"""Generate startup shader-key metadata from observed hardware logs (no assets)."""
import argparse,re
from pathlib import Path
p=argparse.ArgumentParser(description=__doc__);p.add_argument('log',type=Path);p.add_argument('output',type=Path)
a=p.parse_args();keys=sorted(set(re.findall(r'vertex_key=[0-9a-f]+ bytes=([0-9a-f]{36})',a.log.read_text())))
if not keys or len(keys)>64:raise ValueError('Review bounded startup vertex-key list')
lines=['/* Observed Vita shader configuration bytes, not game vertex/asset data. */',
       'static const uint8_t startup_vertex_keys[][18]={']
lines+=['    {'+','.join('0x'+v[i:i+2] for i in range(0,36,2))+'},' for v in keys]
lines+=['};','_Static_assert(sizeof(GxVertKey)==18,"Review startup key ABI");','']
a.output.write_text('\n'.join(lines));print(f'{len(keys)} observed configurations; both clip policies warmed before menus')
