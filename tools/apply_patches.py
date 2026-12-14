#!/usr/bin/env python3
"""Apply a unified diff patch to upstream smb2-decomp or smb2-pc sources."""

import argparse
import re
from pathlib import Path

HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def parse_patch(text: str) -> dict[str, list[tuple[int, int, list[str]]]]:
    files: dict[str, list[tuple[int, int, list[str]]]] = {}
    lines = text.splitlines(keepends=True)
    i = 0
    n = len(lines)
    current = None
    while i < n:
        line = lines[i]
        if line.startswith("--- ") and i + 1 < n and lines[i + 1].startswith("+++ "):
            to_path = lines[i + 1][4:].strip().split("\t", 1)[0]
            if to_path.startswith("b/"):
                to_path = to_path[2:]
            current = to_path
            files.setdefault(current, [])
            i += 2
            continue
        if current is not None and line.startswith("@@ "):
            m = HUNK_RE.match(line)
            if not m:
                raise ValueError(f"Malformed hunk header in {current}: {line!r}")
            old_start = int(m.group(1))
            old_count = int(m.group(2)) if m.group(2) is not None else 1
            i += 1
            body = []
            while i < n and not lines[i].startswith(("@@ ", "--- ")):
                if lines[i].startswith("\\ No newline at end of file"):
                    i += 1
                    continue
                body.append(lines[i])
                i += 1
            files[current].append((old_start, old_count, body))
            continue
        i += 1
    return files


def apply_hunks(rel: str, orig_lines: list[str], hunks: list[tuple[int, int, list[str]]]) -> str:
    out: list[str] = []
    pos = 0
    for old_start, _old_count, body in hunks:
        target = max(old_start - 1, 0)
        if target < pos or target > len(orig_lines):
            raise ValueError(f"{rel}: hunk offset {old_start} out of range (at line {pos + 1})")
        out.extend(orig_lines[pos:target])
        pos = target
        for hline in body:
            tag = hline[:1]
            content = hline[1:]
            if tag == " ":
                if pos >= len(orig_lines) or orig_lines[pos] != content:
                    got = orig_lines[pos] if pos < len(orig_lines) else "<EOF>"
                    raise ValueError(f"{rel}:{pos + 1}: context mismatch\n  expected: {content!r}\n  got:      {got!r}")
                out.append(orig_lines[pos])
                pos += 1
            elif tag == "-":
                if pos >= len(orig_lines) or orig_lines[pos] != content:
                    got = orig_lines[pos] if pos < len(orig_lines) else "<EOF>"
                    raise ValueError(f"{rel}:{pos + 1}: removal mismatch\n  expected: {content!r}\n  got:      {got!r}")
                pos += 1
            elif tag == "+":
                out.append(content)
            else:
                raise ValueError(f"{rel}: unexpected diff line {hline!r}")
    out.extend(orig_lines[pos:])
    return "".join(out)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--patch", type=Path, required=True)
    ap.add_argument("--list", action="store_true", help="Print relative paths touched by the patch")
    ap.add_argument("--src-dir", type=Path)
    ap.add_argument("--overlay-dir", type=Path)
    ap.add_argument("--out-dir", type=Path)
    ap.add_argument("--file", dest="only_file", help="Apply only this relative path from the patch")
    ap.add_argument("--out", type=Path, help="Write single-file output to this exact path")
    args = ap.parse_args()

    parsed = parse_patch(args.patch.read_text(encoding="utf-8"))
    if args.list:
        for rel in sorted(parsed):
            print(rel)
        return

    if not args.src_dir:
        ap.error("--src-dir is required unless --list is used")

    targets = [args.only_file] if args.only_file else sorted(parsed)
    for rel in targets:
        if rel not in parsed:
            raise SystemExit(f"Patch {args.patch} does not contain {rel}")
        src = args.overlay_dir / rel if (args.overlay_dir and (args.overlay_dir / rel).is_file()) else args.src_dir / rel
        orig_lines = src.read_bytes().decode("utf-8").splitlines(keepends=True)
        patched = apply_hunks(rel, orig_lines, parsed[rel])
        if args.out and args.only_file:
            dest = args.out
        elif args.out_dir:
            dest = args.out_dir / rel
        else:
            ap.error("Provide --out-dir (or --file with --out)")
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(patched.encode("utf-8"))


if __name__ == "__main__":
    main()
