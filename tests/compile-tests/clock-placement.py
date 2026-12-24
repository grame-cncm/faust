#!/usr/bin/env python3
"""Where the operations without memory of a clock region are computed.

An operation without memory may be computed in the region that reads it or outside : its value is
the same. The scalar code of -lang ocpp computes it in an ondemand or a downsampling, that run
less often than their outside, and outside of an upsampling, that runs more often ; on the side
of the inputs (zones.hh, Zones::settle) as on the side of the outputs (settleExits).

The test reads the blocks of the code : each program calls marker functions of the math library,
once each, and the block of each call is compared with the expected one ('out', the loop over the
samples ; 'if', a selection ; 'for', a subdivision). clock-code.py checks the values.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

PRELUDE = """
A = _ : + ~ *(0.9);  h = >(0.5);
od(C) = ondemand(C);  us(C) = 4, _ : upsampling(C);  ds(C) = 3, _ : downsampling(C);
"""

# (name, program, the block of each function)
PROGRAMS = [
    ("an ondemand takes the inputs that it reads", "process = h, (atan <: _*_ + _) : od(A);", {"atan": "if"}),
    ("an operation written in the region is the same", "process = h, _ : od((atan <: _*_ + _) : A);", {"atan": "if"}),
    ("a downsampling too", "process = (atan <: _*_ + _) : ds(A);", {"atan": "if"}),
    ("read outside too, it stays outside", "process(x, y) = (h(x), t : od(A)) + t with { t = atan(y); };", {"atan": "out"}),
    ("its past is read outside, it stays outside", "process(x, y) = (h(x), t : od(A)) + t' with { t = atan(y); };", {"atan": "out"}),
    ("read by two regions, it stays outside", "process(x, y) = (h(x), t : od(A)) + (h(y), t : od(A)) with { t = atan(y); };", {"atan": "out"}),
    ("the demand is computed outside", "process = (atan : h), exp : od(A);", {"atan": "out", "exp": "if"}),
    ("an upsampling computes its inputs once", "process = us(atan : A);", {"atan": "out"}),
    ("an operation between two states stays", "process = us(A : atan : A);", {"atan": "for"}),
    ("an upsampling computes its outputs once", "process = us(A : atan : exp);", {"atan": "out", "exp": "out"}),
    ("an output read by a state stays", "process = us((A : atan <: _, A :> _));", {"atan": "for"}),
    ("a function of a sum of two states", "process = us((_ <: A, (A : A) : + : atan));", {"atan": "out"}),
    ("an ondemand takes a function of its output, 0 at 0", "process = h, _ : od(A) : *(3) : atan;", {"atan": "if"}),
    ("a function that is not 0 at 0 stays", "process = h, _ : od(A) : exp;", {"exp": "out"}),
    ("a downsampling runs at once and takes it", "process = ds(A) : exp;", {"exp": "if"}),
    ("a control may change between two instants", 'process = h, _ : od(A) : *(hslider("g", 1, 0, 2, 0.1)) : atan;', {"atan": "out"}),
    ("an ondemand in an upsampling", "process = us(\\(x).((A(x) > 0.5), atan(x) : od(A)));", {"atan": "out"}),
]


def blocks(code):
    """the block of each call of a function, in the loop over the samples"""
    found, stack = {}, []
    for line in code[code.index("virtual void compute"):].splitlines():
        text = line.strip()
        if "sample" in stack:
            inside = [b for b in stack[stack.index("sample"):] if b in ("if", "for")]
            for f in re.findall(r"\b(atan|exp)f?\(", text):
                found.setdefault(f, []).append(inside[-1] if inside else "out")
        if text.endswith("{"):
            kind = "sample" if text.startswith("for (int i=0") else text.split(" ")[0]
            stack.append(kind if kind in ("sample", "if", "for") else "other")
        elif text.startswith("}") and stack:
            stack.pop()
    return found


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args, _ = parser.parse_known_args()
    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-clock-placement-") as temp:
        for name, program, expected in PROGRAMS:
            for precision in ("-single", "-double"):
                dsp = Path(temp) / "t.dsp"
                dsp.write_text(PRELUDE + program)
                r = subprocess.run([str(args.faust.resolve()), "-lang", "ocpp", precision, str(dsp)], capture_output=True, text=True)
                if r.returncode != 0:
                    failures += 1
                    print(f"FAIL [{name}, {precision}] not compiled : {r.stderr.strip()[:200]}")
                    continue
                got = blocks(r.stdout)
                if got != {f: [b] for f, b in expected.items()}:
                    failures += 1
                    print(f"FAIL [{name}, {precision}] {program}\n    computed in {got}, expected {expected}")
                else:
                    print(f"PASS [{name}, {precision}]")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
