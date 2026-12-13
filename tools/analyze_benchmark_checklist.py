#!/usr/bin/env python3
"""Summarize a SMBITA Vita checklist run from its frame_prof.txt."""

import argparse
import json
import re
from collections import defaultdict
from pathlib import Path
from statistics import mean

FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')
PLAY = "MD_GAME/SMD_GAME_PLAY_MAIN"
REGIONS = ("render_world", "rw_bg", "rw_stage", "rw_graph", "rw_actors",
           "rw_items", "rw_minimap", "render_ui", "efb_copy", "shader_compile",
           "rw_capture")
WORK_REGIONS = ("background", "stage", "graph", "items", "actors", "minimap", "ui", "capture")


def peak(rows):
    measured = [row for row in rows if "peak_us" in row]
    if not measured:
        return None
    row = max(measured, key=lambda row: int(row["peak_us"]))
    result = {
        "frame": int(row["peak_frame"]),
        "ms": int(row["peak_us"]) / 1000,
        "scene": row["peak_scene"],
    }
    for name in ("iso", "shader_compile", "vbo_wait", "display_queue", "efb_copy"):
        value = row.get(f"{name}_us", "").split("/")
        if len(value) == 2:
            result[f"{name}_ms"] = int(value[1]) / 1000
    return result


def play_summary(rows):
    result = {"windows": len(rows), "peak": peak(rows)}
    if rows:
        for name in ("tot", "cpu", "cpu_active", "sw", "draws"):
            values = [float(row[name]) for row in rows if name in row]
            if values:
                result[name] = mean(values)
        if result.get("tot", 0) > 0:
            result["fps"] = 1000 / result["tot"]
        peak_rows = [row for row in rows if "peak_us" in row]
        if peak_rows:
            result["windows_over_16_67ms"] = sum(int(row["peak_us"]) > 16667 for row in peak_rows)
            result["windows_over_20ms"] = sum(int(row["peak_us"]) > 20000 for row in peak_rows)
        read_rows = [row for row in rows if int(row.get("iso_peak_us", "0")) > 0]
        if read_rows:
            read = max(read_rows, key=lambda row: int(row["iso_peak_us"]))
            result["peak_iso_read"] = {
                "ms": int(read["iso_peak_us"]) / 1000,
                "asset": read.get("iso_peak_asset", "").strip('"'),
            }
        if all("err" in row for row in rows):
            result["gxm_errors_last"] = int(rows[-1]["err"])
        if all("shader_compile_us" in row for row in rows):
            steady = [row for row in rows if int(row["shader_compile_us"].split("/")[0]) == 0]
            result["compile_free_windows"] = len(steady)
            if steady:
                result["compile_free_ms"] = {
                    name: mean(float(row[name]) for row in steady)
                    for name in ("tot", "cpu", "sw")
                }
        result["regions_ms"] = {
            region: mean(int(row[f"{region}_us"].split("/")[0]) for row in rows) / 30000
            for region in REGIONS if all(f"{region}_us" in row for row in rows)
        }
        for name in ("prim_trimmed", "prim_skipped"):
            if all(name in row for row in rows):
                result[name] = sum(int(row[name]) for row in rows)
        if all("parallel_placements" in row and "world_draws" in row for row in rows):
            counters = [tuple(map(int, row["world_draws"].split("/"))) for row in rows]
            result["native_world_per_frame"] = {
                label: mean(values) / 30
                for label, values in zip(("ordinary_draws", "shadow_receiver_draws", "receiver_shapes"),
                                         zip(*counters))
            }
            result["native_world_per_frame"]["worker_placements"] = (
                mean(int(row["parallel_placements"]) for row in rows) / 30)
        if "world_vertices" in rows[-1]:
            stage, backdrop = map(int, rows[-1]["world_vertices"].split("/"))
            result["resident_vertices_at_last_sample"] = {"stage": stage, "backdrop": backdrop}
        if "pack_bytes" in rows[-1]:
            result["session_pack_bytes_at_last_sample"] = int(rows[-1]["pack_bytes"])
        if any("prepared_shapes" in row for row in rows):
            result["prepared_material_shapes_per_frame"] = (
                sum(int(row.get("prepared_shapes", 0)) for row in rows) / (30 * len(rows)))
        quality_rows = [row["quality"] for row in rows if "quality" in row]
        if quality_rows:
            counts = [tuple(map(int, row["merges"].split("/"))) for row in quality_rows]
            result["scene_quality"] = {
                "masks": sorted({int(row["mask"]) for row in quality_rows}),
                "merged_per_frame": dict(zip(("stage", "backdrop", "deferred"),
                                             (sum(v) / (30 * len(rows)) for v in zip(*counts)))),
            }
        for name, counters in (
            ("platforms", ("eligible", "batches", "saved", "fallback")),
            ("scenery", ("mesh", "layers", "merged", "hidden")),
            ("distant_liquid", ("draws", "water_materials")),
            ("retained_world", ("eligible", "hits", "captures")),
        ):
            detail = [row[name] for row in rows if name in row]
            if detail:
                result[f"{name}_per_frame"] = {
                    field: mean(int(row.get(field, "0")) for row in detail) / 30
                    for field in counters
                }
        gear = [row["gear"] for row in rows if "gear" in row]
        if gear:
            result["gear_packets"] = {
                "windows": len(gear),
                "modes": sorted({int(row["mode"]) for row in gear}),
                "per_frame": {name: sum(int(row[name]) for row in gear) / (30 * len(rows))
                              for name in ("draws", "worker", "programs", "vertex_blobs",
                                           "fragment_blobs", "batches")},
                "worker_wait_ms_per_frame": sum(int(row["wait_us"]) for row in gear) / (30000 * len(rows)),
                "uniform_mismatches": max(int(row["mismatches"]) for row in gear),
            }
            sampled = [row["gear"] for row in rows
                       if row.get("draw_timing") == "1"
                       and "sampled_issue_us" in row.get("gear", {})]
            if sampled:
                result["gear_packets"]["sampled_issue_ms"] = mean(
                    int(row["sampled_issue_us"]) for row in sampled) / 1000
        if all("map_flat" in row for row in rows):
            result["flat_map_inputs_per_frame"] = mean(int(row["map_flat"]) for row in rows) / 30
        packet_rows = [row["packet"] for row in rows if "packet" in row]
        if packet_rows:
            result["packet_enabled_windows"] = sum(row.get("enabled") == "1" for row in packet_rows)
            for field in ("hits", "misses", "fragment_blobs"):
                result[f"packet_{field}_per_frame"] = mean(int(row[field]) for row in packet_rows) / 30
        work = {}
        for name in WORK_REGIONS:
            region_rows = [row["work"][name] for row in rows if name in row.get("work", {})]
            if not region_rows:
                continue
            region = {
                f"{field}_per_frame": mean(int(row[field]) for row in region_rows) / 30
                for field in ("gpu_s", "gpu_d", "in_s", "in_d", "u_fast", "u_api")
            }
            region["wall_ms"] = mean(int(row["wall_us"]) for row in region_rows) / 30000
            # The backend times draw phases on one frame per window. Wall time
            # and work counts cover all 30 frames.
            timed = [row["work"][name] for row in rows
                     if row.get("draw_timing", "1") == "1" and name in row.get("work", {})]
            if timed:
                region["sampled_frame_ms"] = {
                    phase: mean(int(row[f"{phase}_us"]) for row in timed) / 1000
                    for phase in ("gxc", "dr", "fl", "tv", "dl")
                }
            work[name] = region
        if work:
            result["region_work"] = work
        if "ui" in work:
            ui = work["ui"]
            result["ui_draws_per_frame"] = ui["gpu_s_per_frame"] + ui["gpu_d_per_frame"]
            result["ui_inputs_per_frame"] = ui["in_s_per_frame"] + ui["in_d_per_frame"]
        result["scene_resolutions"] = sorted({row.get("scene_res", "unknown") for row in rows})
    return result


def compare_tours(attempts):
    complete = {}
    for attempt in attempts:
        if (attempt["tour"] in (1, 2) and attempt["status"] == "complete" and attempt["play"]["windows"]
                and "compile_free_ms" in attempt["play"]):
            complete[attempt["session"], attempt["stage_id"], attempt["packets"]] = attempt["play"]
    stages = sorted({(session, stage) for session, stage, _ in complete})
    comparisons = []
    for session, stage in stages:
        baseline, packets = complete.get((session, stage, 0)), complete.get((session, stage, 1))
        if not baseline or not packets or baseline["scene_resolutions"] != packets["scene_resolutions"]:
            continue
        comparisons.append({
            "stage_id": stage,
            "session": session,
            "compile_free_delta_ms": {
                name: packets["compile_free_ms"][name] - baseline["compile_free_ms"][name]
                for name in ("tot", "cpu", "sw")
            },
            "packets_hits_per_frame": packets.get("packet_hits_per_frame"),
        })
    return comparisons


def analyze(lines):
    results = []
    phases = defaultdict(list)
    session = previous_frame = 0
    active = None
    packet = {}
    last_frame = {}

    def finish(status):
        nonlocal active
        if active is None:
            return
        active["status"] = status
        active["loading_peak"] = peak(active.pop("loading"))
        active.pop("started")
        active.pop("leading_window")
        active["play"] = play_summary(active["play"])
        results.append(active)
        active = None

    for line in lines:
        if line.startswith("GXM benchmark "):
            fields = dict(FIELD.findall(line))
            event, stage = fields.get("event"), fields.get("stage_id")
            if event == "selected" and stage and stage.isdigit():
                finish("incomplete")
                active = dict(stage_id=int(stage), session=session, loading=[], play=[],
                              tour=int(fields.get("tour", "0")), packets=int(fields.get("packets", "0")),
                              started=False, leading_window=False)
            elif active and str(active["stage_id"]) == stage:
                if event == "start":
                    active["started"] = active["leading_window"] = True
                elif event in ("complete", "interrupted", "save_failed"):
                    finish(event)
        elif line.startswith("GXM packets "):
            packet = dict(FIELD.findall(line))
        elif line.startswith("GXM gear "):
            fields = dict(FIELD.findall(line))
            if fields.get("frame") == last_frame.get("frame"):
                last_frame["gear"] = fields
        elif line.startswith("GXM prepared_material "):
            fields = dict(FIELD.findall(line))
            if fields.get("frame") == last_frame.get("frame") and "shapes" in fields:
                last_frame["prepared_shapes"] = fields["shapes"]
        elif line.startswith("GXM scene_quality "):
            fields = dict(FIELD.findall(line))
            if fields.get("frame") == last_frame.get("frame") and "merges" in fields:
                last_frame["quality"] = fields
        elif line.startswith(("GXM platforms ", "GXM scenery ", "GXM distant_liquid ", "GXM retained_world ")):
            fields = dict(FIELD.findall(line))
            if fields.get("frame") == last_frame.get("frame"):
                last_frame[line.split(maxsplit=2)[1]] = fields
        elif line.startswith("GXM region "):
            region = dict(FIELD.findall(line))
            name = region.get("name")
            if name in WORK_REGIONS and region.get("frame") == last_frame.get("frame"):
                last_frame.setdefault("work", {})[name] = region
        elif line.startswith("GXM frame="):
            row = dict(FIELD.findall(line))
            frame = int(row["frame"])
            last_frame = row
            if packet.get("frame") == row["frame"] and "hits" in packet:
                row["packet"] = packet
            packet = {}
            if previous_frame and frame <= previous_frame:
                finish("incomplete")
                session += 1
            previous_frame = frame
            scene = row.get("peak_scene", "")
            if "/SMD_SEL_" in scene:
                phases[session, "level_select"].append(row)
            elif "/SMD_GAME_GOAL_" in scene:
                phases[session, "finish"].append(row)
            elif "/SMD_GAME_RINGOUT_" in scene:
                phases[session, "ring_out"].append(row)
            if active is None:
                continue
            if not active["started"] or active["leading_window"]:
                active["loading"].append(row)
                active["leading_window"] = False
            elif (row.get("scene") == row.get("peak_scene") == PLAY and
                  row.get("stage_id", str(active["stage_id"])) == str(active["stage_id"])):
                active["play"].append(row)
    finish("incomplete")
    return {
        "attempts": results,
        "matched_tours": compare_tours(results),
        "transition_peaks": [
            dict(session=session, phase=name, peak=peak(rows))
            for (session, name), rows in phases.items()
        ],
    }


def analyze_stage_sweep(lines):
    names = {"R": "incomplete", "D": "passed", "T": "timeout", "B": "renderer barrier failed",
             "E": "renderer error", "I": "paused", "X": "interrupted"}
    stages = {}
    for line in lines:
        fields = line.split()
        if not line.endswith("\n") or len(fields) != 8 or fields[0] != "AS1":
            continue
        if fields[1:3] == ["0", "N"]:
            stages.clear()
            continue
        if not fields[1].isdecimal() or fields[2] not in names or not all(v.isdecimal() for v in fields[3:]):
            continue
        stage_id = int(fields[1])
        elapsed, ready, play, ticks, errors = map(int, fields[3:])
        stages[stage_id] = dict(stage_id=stage_id, status=names[fields[2]], elapsed_ms=elapsed,
                                ready_ms=ready, play_ms=play, play_ticks=ticks, renderer_errors=errors)
    return {
        "passed": sum(row["status"] == "passed" for row in stages.values()),
        "issues": [row for row in stages.values() if row["status"] not in ("passed", "paused")],
        "stages": list(stages.values()),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--stage-sweep", action="store_true", help="Read an all-stage-checklist.txt journal.")
    args = parser.parse_args()
    with args.log.open(encoding="utf-8", errors="replace") as log:
        print(json.dumps(analyze_stage_sweep(log) if args.stage_sweep else analyze(log), indent=2))
