#!/usr/bin/env python3
"""Sanitized execution of the extracted real DSP mixer; no sound device required."""
import argparse,json,subprocess,tempfile
from pathlib import Path
from adapt_audio_mixer import adapt
ROOT=Path(__file__).resolve().parents[1]

def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--pc-dir',type=Path,required=True);ap.add_argument('--out',type=Path,required=True)
    args=ap.parse_args();pc=args.pc_dir.resolve()
    text=adapt((pc/'src/audio/audio_miniaudio.c').read_text())
    with tempfile.TemporaryDirectory(prefix='smbita-audio-') as folder:
        tmp=Path(folder);source=tmp/'mixer.c';source.write_text(text);binary=tmp/'probe'
        subprocess.run(['cc','-std=c11','-O1','-g','-ffp-contract=off','-DSMBITA_AUDIO_LONG_TEST=1',
            '-fsanitize=address,undefined','-fno-sanitize-recover=undefined',
            '-I',str(ROOT/'src'),'-I',str(pc/'include'),
            str(source),str(ROOT/'src/audio_probe.c'),str(ROOT/'tools/audio_host.c'),'-lm','-o',str(binary)],check=True)
        result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=60)
    report={'scope':'Host DSP PCM/directed ADPCM/queue/lifetime, not full-disc/game audio/device/latency approval',
        'sanitizers':'address,undefined','returncode':result.returncode,'stdout':result.stdout,'stderr':result.stderr}
    args.out.parent.mkdir(parents=True,exist_ok=True);args.out.write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(report))
    if result.returncode:raise ValueError('DSP mixer check failed; inspect preserved result')
if __name__=='__main__':main()
