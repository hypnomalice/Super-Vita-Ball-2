#!/usr/bin/env python3
"""Execute actual native-adapter C code with sanitizer and negative HFR check."""
import argparse,json,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pc-dir',type=Path,required=True);ap.add_argument('--out',type=Path,required=True)
    args=ap.parse_args();pc=args.pc_dir.resolve()
    with tempfile.TemporaryDirectory(prefix='smbita-runtime-') as folder:
        binary=Path(folder)/'probe'
        files=[ROOT/'tools/runtime_host.c']+[ROOT/f'src/{name}.c' for name in ('runtime_probe','vita_input','gx_hfr_60','gc_clock')]+[pc/'src/input/gc_stick.c']
        subprocess.run(['cc','-std=c11','-O1','-g','-ffp-contract=off','-D_POSIX_C_SOURCE=200809L',
            '-fsanitize=address,undefined','-I',str(ROOT/'src'),'-I',str(pc/'include'),'-I',str(pc/'src/render'),
            *map(str,files),'-lm','-o',str(binary)],check=True)
        passed=subprocess.check_output([str(binary)],text=True)
        negative=subprocess.run([str(binary),'replay'],capture_output=True,text=True)
        if negative.returncode==0 or 'HFR replay requested' not in negative.stderr:
            raise ValueError('Fixed-60 boundary silently accepted unsupported replay')
    result={'scope':'Host adapter execution, not physical controls or game behavior','sanitizers':'address,undefined',
        'output':passed,'unsupported_hfr_rejected':True}
    args.out.parent.mkdir(parents=True,exist_ok=True);args.out.write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result))
if __name__=='__main__':main()
