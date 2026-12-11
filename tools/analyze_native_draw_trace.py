"""Count adjacent 3D draw candidates in a Vita GXM diagnostic trace.

These counts are upper bounds. A match omits shader uniform values and cannot
authorize a production merge. A 2D draw or a frame change breaks adjacency.
"""
import argparse
import json
import re
from collections import Counter
from pathlib import Path


FIELD = re.compile(r"(\w+)=(\S+)")
STATE = ("pipeline", "prim", "blend", "gxm_blend", "alpha", "refs", "scissor",
         "frag", "gxp", "samplers", "color_mask", "depth", "cull", "no_cull",
         "menu_pass", "projection")


def draws(lines):
    record = None
    pipeline = None
    for line in lines:
        line = line.strip()
        if line.startswith("pipeline_key="):
            pipeline = line.partition("=")[2]
        elif line.startswith("frame="):
            if record is not None:
                yield record
            record = dict(FIELD.findall(line))
            record.update(pipeline=pipeline, textures=[])
            pipeline = None
        elif record is not None:
            if line.startswith("geometry "):
                record.update(FIELD.findall(line))
            elif line.startswith("sampler="):
                record["textures"].append(line)
            elif line.startswith(("modelview ", "projection ")):
                name, _, matrix = line.partition(" ")
                record[name] = matrix
    if record is not None:
        yield record


def analyze(lines):
    counts = Counter()
    previous = None
    states = set()
    geometry = set()
    for draw in draws(lines):
        counts["all_draws"] += 1
        if draw.get("mode") != "1/0" or draw.get("menu_pass") == "2":
            previous = None
            continue
        counts["world_draws"] += 1
        if any(draw.get(k) is None for k in (*STATE, "modelview", "stream", "verts")):
            counts["incomplete_world_draws"] += 1
            previous = None
            continue
        state = tuple(draw[k] for k in STATE) + (tuple(draw["textures"]),)
        mesh = (draw["stream"], draw["verts"])
        current = (draw["frame"], state, mesh, draw["modelview"])
        if previous is not None and previous[0] == current[0]:
            counts["adjacent_world_pairs"] += 1
            if previous[1] == state:
                counts["adjacent_equal_listed_state"] += 1
                if previous[3] == current[3]:
                    counts["adjacent_equal_state_and_transform"] += 1
                elif previous[2] == mesh:
                    counts["adjacent_equal_state_and_mesh_distinct_transform"] += 1
        states.add(state)
        geometry.add(mesh)
        previous = current
    return dict(counts, distinct_listed_states=len(states), distinct_stream_and_count=len(geometry))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    args = parser.parse_args()
    with args.trace.open(errors="replace") as stream:
        print(json.dumps(analyze(stream), indent=2))
