"""Compare a physical Vita all-stage checklist with a previous sweep CSV.

Each profiler row covers 30 rendered frames. Require consecutive PLAY endpoints
on the same stage and a PLAY peak to avoid timing READY as gameplay. A clean
sample does not establish frame lock, visual parity or full course completion.
"""
import argparse
import csv
from collections import Counter, defaultdict
from pathlib import Path
from statistics import mean, median

PLAY = 'MD_GAME/SMD_GAME_PLAY_MAIN'


def read_journal(path):
    stages = {}
    for line in path.read_text().splitlines():
        fields = line.split()
        if len(fields) != 8 or fields[0] != 'AS1':
            continue
        if fields[1] == '0':
            stages.clear()
        else:
            stages[int(fields[1])] = fields[2:]
    return stages


def compare(journal, log, baseline):
    samples = defaultdict(list)
    peaks, shader, counters, errors = (Counter() for _ in range(4))
    previous = {}
    with log.open(errors='replace') as source:
        for line in source:
            if not line.startswith('GXM frame='):
                continue
            row = dict(x.split('=', 1) for x in line.split() if '=' in x)
            stage = int(row.get('stage_id', -1))
            shader[stage] += int(row['shader_compile_us'].split('/')[0])
            for key in ('err', 'display_errors', 'log_dropped', 'rt_overflow'):
                if key in row:
                    errors[key] = max(errors[key], int(row[key]))
            if row['scene'] == row['peak_scene'] == PLAY:
                peaks[stage] = max(peaks[stage], int(row['peak_us']))
                if (previous.get('stage_id') == row['stage_id'] and previous['scene'] == PLAY
                        and int(row['frame']) - int(previous['frame']) == 30):
                    samples[stage].append(row)
                    for key, old, new in zip(('underruns', 'dropped ticks', 'queue drops'),
                                             previous['au_s'].split('/'), row['au_s'].split('/')):
                        counters[stage, key] += max(0, int(new) - int(old))
            previous = row
    print('Profiler maxima', dict(errors), 'shader compile ms over entire log', sum(shader.values())/1000)
    rows = []
    for stage, (status, elapsed, ready, play, ticks, faults) in journal.items():
        records = samples[stage]
        prior = baseline.get(stage, {})
        result = {'Stage ID': stage, **{k: prior.get(k, '') for k in ('Stage', 'Course', 'Theme')},
                  'Result': 'Passed' if status == 'D' else status,
                  'FPS': '', 'Prior FPS': prior.get('FPS', ''), 'FPS change': '',
                  'PLAY frames': len(records)*30, 'PLAY ticks': ticks, 'Frame ms': '',
                  'Longest PLAY frame ms': peaks[stage]/1000 if peaks[stage] else '',
                  'Core 0 ms': '', 'Core 1 ms': '', 'Swap ms': '', 'Draws': '',
                  'Time to READY ms': ready, 'Time to PLAY ms': play, 'Elapsed ms': elapsed,
                  'Shader compile ms': shader[stage]/1000, 'Render errors': faults,
                  'Resolution': ', '.join(sorted({row['scene_res'] for row in records}))}
        for key in ('underruns', 'dropped ticks', 'queue drops'):
            result['PLAY ' + key] = counters[stage, key] if records else ''
        if records:
            for col, field in (('Frame ms', 'tot'), ('Core 0 ms', 'core0_ms'),
                               ('Core 1 ms', 'core1_ms'), ('Swap ms', 'sw'), ('Draws', 'draws')):
                result[col] = round(mean(float(x[field]) for x in records), 3)
            result['FPS'] = min(60, round(1000 / mean(float(x['tot']) for x in records), 2))
            if result['Prior FPS']:
                result['FPS change'] = round(result['FPS'] - float(result['Prior FPS']), 2)
        rows.append(result)
    return sorted(rows, key=lambda x: x['FPS'] or 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('journal', 'profiler', 'baseline', 'output'):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    if args.output.resolve() in {p.resolve() for p in (args.journal, args.profiler, args.baseline)}:
        parser.error('Choose a separate output file')
    with args.baseline.open(encoding='utf-8-sig', newline='') as f:
        prior = {int(row['Stage ID']): row for row in csv.DictReader(f)}
    journal = read_journal(args.journal)
    if not journal:
        parser.error('No stage results after the last reset')
    print('Missing IDs vs baseline', sorted(prior.keys() - journal.keys()))
    rows = compare(journal, args.profiler, prior)
    print('Results', Counter(row['Result'] for row in rows))
    print('Sample sizes', Counter(row['PLAY frames'] for row in rows))
    for k in ('PLAY underruns', 'PLAY dropped ticks', 'PLAY queue drops'):
        print(k, sum(row[k] or 0 for row in rows))
    fps = [row['FPS'] for row in rows if row['FPS']]
    if fps:
        print('Median FPS', median(fps), 'below 50', sum(x < 50 for x in fps),
              'at least 59', sum(x >= 59 for x in fps))
    with args.output.open('w', encoding='utf-8-sig', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)


if __name__ == '__main__':
    main()
