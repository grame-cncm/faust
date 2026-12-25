#!/usr/bin/env python3
"""Regression test: the diagrams of the clock regions.

Each program is drawn with -svg, -ps and -sst 4 (the compilation must succeed, and write
process.svg or a .ps file). In the svg files :
- the frame shows its title and the label of its first input ;
- interleaved(n, m, C) shows the cells 0 .. k-1 of each signal up to 16 samples per frame, and
  beyond a demux or a mux per signal, bundles of k wires, and a link to the file of C ;
- oneof(P, Q, C) shows a demultiplexer and a multiplexer with the numbers of the circuits. Their
  size depends on their wires only : it is the same for small and for large circuits ;
- the output wire of a region reaches the right side of its frame and goes beyond it.
A folded diagram inside a region is drawn with -sst too.
"""

import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys
import tempfile

BIG = "(_ <: par(i, 8, *(i+1)) :> _)"
PROGRAMS = {
    "ondemand": 'process = button("a"), _ : ondemand(sin);',
    "upsampling": "process = 2, _ : upsampling(sin);",
    "downsampling": "process = 3, _ : downsampling(+ ~ _);",
    "frames": "process = interleaved(2, 1, par(i, 4, +));",
    "limit": "process = interleaved(1, 1, par(i, 16, sin));",
    "wide": "fx = par(i, 64, *(i)); process = interleaved(1, 1, fx);",
    "unnamed": "process = interleaved(2, 1, par(i, 32, +));",
    "small": "process = oneof(1, 1, (sin, cos, abs));",
    "large": f"process = oneof(1, 1, ({BIG}, {BIG}, {BIG}));",
    "whole": "process = oneof(1, 1, (sin, cos) : (_, abs));",
    "constants": 'process = nentry("s", 0, 0, 2, 1) : oneof(0, 2, (1, 2, 3, 4, 5, 6));',
    "loop": "process = + ~ (_ <: (>(0), _) : oneof(1, 1, (sin, *(0.5), cos)));",
    "folded": f'f = {BIG} : {BIG} : {BIG}; process = button("a"), _ : ondemand(f);',
}
failures = 0


def verdict(name, errors, ok):
    global failures
    failures += bool(errors)
    print(f"FAIL [{name}]\n    " + "\n    ".join(errors) if errors else f"PASS [{name}]: {ok}")


def texts(svg):
    return Counter(re.findall(r">([^<>]+)</text>", svg))


def polygons(svg):
    """the size of each polygon of the regions, a trapezoid or a cell"""
    sizes = []
    for points in re.findall(r'<polygon fill="#DFE6F0"[^>]*points="([^"]*)"', svg):
        xy = [tuple(map(float, p.split(","))) for p in points.split()]
        xs, ys = zip(*xy)
        sizes.append((round(max(xs) - min(xs), 3), round(max(ys) - min(ys), 3)))
    return sizes


def missing(svg, expected):
    """the texts that are not shown as many times as expected"""
    shown = texts(svg)
    return [f"'{t}' is shown {shown[t]} times, expected {n}" for t, n in expected.items() if shown[t] != n]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    faust = parser.parse_args().faust.resolve()

    with tempfile.TemporaryDirectory(prefix="faust-region-diagrams-") as temp:
        work, svg = Path(temp), {}
        for name, dsp in PROGRAMS.items():
            errors = []
            (work / f"{name}.dsp").write_text(dsp)
            for mode in ("-ps", "-sst 4", "-svg"):  # -svg last : its files are read below
                r = subprocess.run([faust, "-lang", "ocpp", *mode.split(), f"{name}.dsp", "-o", f"{name}.cpp"],
                                   cwd=work, capture_output=True, text=True, timeout=120)
                files = list(work.glob(f"{name}-ps/*.ps" if mode == "-ps" else f"{name}-svg/process.svg"))
                if r.returncode != 0 or not files:
                    errors.append(f"{mode} : code {r.returncode}, {len(files)} file(s) : {r.stderr.strip()[:200]}")
            root = work / f"{name}-svg" / "process.svg"
            svg[name] = root.read_text() if root.exists() else ""
            verdict(name, errors, "drawn by -svg, -ps and -sst")

        def shows(name, **expected):
            verdict(f"{name}, texts", missing(svg[name], expected.get("t")), "the texts of its region")

        shows("ondemand", t={"ondemand": 1, "run": 1})
        shows("upsampling", t={"upsampling": 1, "× rate": 1})
        shows("downsampling", t={"downsampling": 1, "÷ rate": 1})
        shows("frames", t={"interleaved(2, 1)": 1, "0": 3, "1": 3, "2": 3, "3": 3, "4": 0, "demux": 0})
        shows("limit", t={"interleaved(1, 1)": 1, "0": 2, "15": 2, "demux": 0})
        shows("wide", t={"interleaved(1, 1)": 1, "demux": 1, "mux": 1, "64": 2, "fx": 1})
        shows("unnamed", t={"interleaved(2, 1)": 1, "demux": 2, "mux": 1, "32": 3, "C": 1})
        for name in ("small", "large", "loop"):
            shows(name, t={"oneof(1, 1)": 1, "choice": 1, "0": 2 if name != "loop" else 3, "2": 2})
        shows("whole", t={"oneof(1, 1)": 1, "choice": 1, "0": 2, "1": 2, "2": 0})
        shows("constants", t={"oneof(0, 2)": 1, "choice": 1, "0": 1})

        errors = []
        for name in ("wide", "unnamed"):
            out = set(re.findall(r'href="([^"]*)"', svg[name]))
            if len(out) != 1 or not (work / f"{name}-svg" / out.pop()).is_file():
                errors.append(f"{name} : no file for the circuit")
        verdict("the file of C", errors, "a wide frame links to the drawing of its circuit")

        a, b = polygons(svg["small"]), polygons(svg["large"])
        verdict("fixed sizes", [] if a == b and len(a) == 2 else [f"small circuits {a}, large ones {b}"],
                "the multiplexers do not depend on the circuits")

        # the frame of ondemand : its right side is a vertical line, crossed by an horizontal wire
        lines = [tuple(map(float, l)) for l in
                 re.findall(r'<line x1="([\d.]+)" y1="([\d.]+)" x2="([\d.]+)" y2="([\d.]+)"  style="stroke:black', svg["ondemand"])]
        right = max(l[0] for l in lines if l[0] == l[2] and abs(l[1] - l[3]) > 50)
        beyond = [l for l in lines if l[1] == l[3] and min(l[0], l[2]) < right < max(l[0], l[2])]
        verdict("the output wire", [] if beyond else [f"no wire crosses the right side, x = {right}"],
                "it goes beyond the frame")

        # the checks see a wrong drawing
        seen = missing(svg["frames"].replace(">3</text>", ">4</text>"), {"3": 3}) and \
            polygons(svg["small"].replace('points="', 'points="0,0 ', 1)) != a
        verdict("self check", [] if seen else ["a wrong drawing is not seen"], "a wrong drawing is seen")

    print("OK" if not failures else f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
