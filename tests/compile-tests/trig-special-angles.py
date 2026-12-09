#!/usr/bin/env python3
"""Regression test: sin, cos and tan of a constant fold to the exact value at the angles that have one.

A constant angle written from ma.PI by a few rounded operations lies within a few ulps of
k*pi/m. At such an angle the folded sine, cosine or tangent is the exact value when it is
representable (0, +-1/2, +-1), a zero being +0 ; elsewhere it is the library function of the
angle. The recognition was a tolerance of 1e-5 in absolute value, after a reduction modulo 2*pi :

- an angle that is only close to a special one was folded to it : sin(0.000005) was 0, and
  cos(1.5707913267948966) was 0 ;
- a negative angle was not recognized : sin(-ma.PI) was -1.2246467991473532e-16 ;
- multiples of pi/6, pi/3 and pi/4 were not recognized : sin(ma.PI/6) was 0.49999999999999994,
  cos(ma.PI/3) 0.5000000000000001, tan(ma.PI/4) 0.9999999999999999.

Each case is one output of a program compiled with -lang cpp -double ; the constant written in
the code must be the expected double, bit for bit (and +0 for a zero).
"""

import argparse
import math
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# (expression, expected value) : a float is an exact value, a callable gives the library value
CASES = [
    ("sin(ma.PI)", 0.0),
    ("sin(ma.PI/2)", 1.0),
    ("sin(ma.PI/6)", 0.5),
    ("sin(5*ma.PI/6)", 0.5),
    ("sin(0-ma.PI/6)", -0.5),
    ("sin(3*ma.PI/2)", -1.0),
    ("sin(0-ma.PI)", 0.0),
    ("sin(1000*ma.PI)", 0.0),
    ("sin(2*ma.PI*1000/48000*12)", 1.0),
    ("cos(ma.PI)", -1.0),
    ("cos(ma.PI/2)", 0.0),
    ("cos(ma.PI/3)", 0.5),
    ("cos(2*ma.PI/3)", -0.5),
    ("cos(3*ma.PI/2)", 0.0),
    ("tan(ma.PI/4)", 1.0),
    ("tan(0-ma.PI/4)", -1.0),
    ("tan(3*ma.PI/4)", -1.0),
    ("tan(ma.PI)", 0.0),
    # not a special angle, or no representable value : the library function
    ("sin(0.000005)", lambda: math.sin(0.000005)),
    ("cos(1.5707913267948966)", lambda: math.cos(1.5707913267948966)),
    ("sin(1.0471975511965976)", lambda: math.sin(1.0471975511965976)),  # pi/3 : sqrt(3)/2
    ("tan(1.5707963267948966)", lambda: math.tan(1.5707963267948966)),  # pi/2 : a pole
]
TIMEOUT = 60
OUTPUT = re.compile(r"output(\d+)\[i0\] = static_cast<FAUSTFLOAT>\((.*)\);")


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()

    source = 'import("stdfaust.lib");\nprocess = ' + ",\n    ".join(e for e, _ in CASES) + ";\n"
    with tempfile.TemporaryDirectory(prefix="faust-trig-") as temp:
        work = Path(temp)
        (work / "p.dsp").write_text(source)
        try:
            r = subprocess.run([str(args.faust), "-lang", "cpp", "-double", str(work / "p.dsp"), "-o", str(work / "p.cpp")],
                               capture_output=True, text=True, timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            print(f"FAIL: faust did not finish in {TIMEOUT} s")
            sys.exit(1)
        if r.returncode != 0:
            print(f"FAIL: faust failed: {r.stderr.strip()}")
            sys.exit(1)
        written = {int(m.group(1)): m.group(2) for m in OUTPUT.finditer((work / "p.cpp").read_text())}

    failures = 0
    for i, (expr, expected) in enumerate(CASES):
        want = expected() if callable(expected) else expected
        text = written.get(i)
        if text is None:
            print(f"FAIL [{expr}]: output{i} is not a constant in the generated code")
            failures += 1
            continue
        got = float(text)
        same = got == want and math.copysign(1.0, got) == math.copysign(1.0, want)
        print(f"{'ok  ' if same else 'FAIL'} [{expr}]: {text}" + ("" if same else f", expected {want!r}"))
        failures += not same
    print(f"{len(CASES)} cases, {failures} failed")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
