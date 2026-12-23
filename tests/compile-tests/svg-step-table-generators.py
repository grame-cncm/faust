#!/usr/bin/env python3
"""Regression test: -svg -sst draws a table whose generator the renderer cannot compute.

The step mode of the diagrams (-sst <n>) computes the values of the wires with the
interpreter of the signals, and leaves without values the signals that depend on a foreign
function (except those of the C math library), a foreign constant or a soundfile. The check
did not visit the generators of the tables, which the interpreter computes to fill them : a
foreign function or constant there stopped the compiler on an assertion (modalBar.dsp of
faust-stk, whose excitation table is filled by readMarmstk1).

Each program has two outputs : the read of a table, and a slider. The drawing must succeed,
the slider must have its values, and the table must have none when its generator needs a
foreign function or constant, directly or through another table ; it must keep its values
when the generator can be computed. The diagrams are drawn in single and double precision.
"""

import argparse
import json
import math
from pathlib import Path
import re
import subprocess
import sys
import tempfile

STEPS = 4
SLIDER = 3  # the value of the slider, which is also the index read in the tables

HEADER = """
s = hslider("s", 3, 0, 7, 1);
i = int(s);
counter = 1 : + ~ _;
foreign = ffunction(float myRead(int), <my.h>, "");
constant = fconstant(float myConst, <my.h>);
csinh = ffunction(float sinhf|sinh|sinhl(float), <math.h>, "");
"""

# name : (the first output, its value or None when it cannot be computed)
CASES = {
    "foreign-function": ("rdtable(8, foreign(counter), i)", None),
    "foreign-constant": ("rdtable(8, constant * sin(counter), i)", None),
    "written-table": ("rwtable(8, foreign(counter), i, 1.0, i)", None),
    "table-in-generator": ("rdtable(8, rdtable(8, foreign(counter), counter & 7), i)", None),
    "math-function": ("rdtable(8, csinh(0.5), i)", math.sinh(0.5)),
    "waveform": ("rdtable(waveform{10, 20, 30, 40, 50, 60, 70, 80}, i)", 40),
}


def outputs(svg):
    """The values of the outputs of process, None for an output without values."""
    data = re.search(r'class="faust-svg-step-data">(.*?)</script>', svg, re.S)
    use = json.loads(data.group(1))["ctx"][0]
    return [use["s"][k].get("v") for k in use["out"]]


def same(values, expected):
    if values is None or expected is None:
        return values is None and expected is None
    return len(values) == STEPS and all(abs(v - expected) <= 1e-6 * abs(expected) for v in values)


def check(faust, name, options, work):
    expression, expected = CASES[name]
    (work / f"{name}.dsp").write_text(f"{HEADER}process = ({expression}), s;\n")
    r = subprocess.run([faust, "-svg", "-sst", str(STEPS), *options, "-O", work, "-o", "x.cpp",
                        f"{name}.dsp"], cwd=work, capture_output=True, text=True)
    if r.returncode != 0:
        return "faust failed : " + (r.stderr.strip().splitlines() or ["no message"])[0][:200]
    got = outputs((work / f"{name}-svg" / "process.svg").read_text())
    if len(got) != 2:
        return f"{len(got)} outputs in process.svg, expected 2"
    if not same(got[0], expected):
        return f"the table gives {got[0]}, expected {expected or 'no values'}"
    if not same(got[1], SLIDER):
        return f"the slider gives {got[1]}, expected {SLIDER}"
    return None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    for precision in ("-single", "-double"):
        for name in CASES:
            with tempfile.TemporaryDirectory(prefix="faust-svg-step-") as temp:
                problem = check(faust, name, [precision], Path(temp))
            print(f"{name} {precision} : {problem or 'ok'}")
            failures += problem is not None
    print("all programs passed" if failures == 0 else f"{failures} leg(s) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
