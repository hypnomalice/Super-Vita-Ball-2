#!/usr/bin/env python3
"""Read stage and packet timings from the latest Vita session."""

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path
from statistics import mean

PLAY = "MD_GAME/SMD_GAME_PLAY_MAIN"
FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')


def analyze(path):
    rows = defaultdict(list)
    results = {}
    packet_rows = {}
    leg = None
    previous_frame = -1
    for line in path.read_text().splitlines():
        if line.startswith("GXM tour "):
            record = dict(FIELD.findall(line))
            key = (record["packets"], record["leg"], record["stage_id"])
            if record["event"] == "start":
                leg = key
                rows[leg] = []
            else:
                results[key] = record["event"]
                leg = None
        elif line.startswith("GXM packets "):
            packet = dict(FIELD.findall(line))
            packet_rows[packet["frame"]] = packet
        elif line.startswith("GXM frame="):
            row = dict(FIELD.findall(line))
            frame = int(row["frame"])
            if previous_frame > frame:
                rows.clear()
                results.clear()
                packet = packet_rows.get(row["frame"])
                packet_rows.clear()
                if packet:
                    packet_rows[row["frame"]] = packet
                leg = None
            previous_frame = frame
            if leg and row.get("stage_id") == leg[2] and row.get("scene") == PLAY:
                rows[leg].append(row)
    out = {}
    for (mode, number, stage), windows in rows.items():
        steady = [r for r in windows if r.get("peak_scene") == PLAY and
                  r.get("shader_compile_us", "0").split("/")[0] == "0"]
        state = {
            "leg": number,
            "completion": results.get((mode, number, stage), "incomplete"),
            "play_windows": len(windows),
            "steady_windows": len(steady),
            "scene_resolutions": sorted({r.get("scene_res", "unknown") for r in windows}),
        }
        if steady:
            for field in ("tot", "cpu", "sw", "dr", "fl", "gxc", "tv", "draws"):
                state[field] = mean(float(r[field]) for r in steady)
            state["fps"] = 1000 / state["tot"]
            state["peak_ms"] = max(int(r.get("peak_us", 0)) for r in steady) / 1000
            state["efb_ms"] = mean(int(r["efb_copy_us"].split("/")[0]) for r in steady) / 30000
            state["packet_rows"] = len([r for r in steady if r["frame"] in packet_rows])
            packet = [packet_rows[r["frame"]] for r in steady if r["frame"] in packet_rows]
            for field in ("hits", "misses", "fragment_blobs"):
                state[field + "_per_frame"] = mean(int(r[field]) for r in packet) / 30 if packet else None
        out.setdefault(stage, {})["packets_on" if mode == "1" else "packets_off"] = state
    return out


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    print(json.dumps(analyze(args.log), indent=2))
