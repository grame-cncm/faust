#!/usr/bin/env python3
"""A FIR whose source is a delay that becomes constant after the normal form.

A delay amount whose interval is a single value (a recursion that is always 0, a slider
with one value) is replaced by this value after the taps of the signal were gathered in a
FIR : FIR[x@n, c0, c1, ...]. The instruction generators read a FIR in the line of its
source and a fixed delay has no line : the compiler stopped, on an assertion for n = 0 (x a
recursive projection) and on a segmentation fault for n > 0. The FIR of a filter fused in
an IIR stopped ocpp as well.

Each program is compiled with cpp, ocpp and c, single and double precision, run, and its
samples are compared, exactly, with those computed by this script.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

N = 300


def delay(x, n):
    return [0.0] * n + x[:len(x) - n]


def taps(x, *cs):
    """the sum of c * x@d for each (d, c)"""
    ds = [(c, delay(x, d)) for d, c in cs]
    return [sum(c * y[i] for c, y in ds) for i in range(len(x))]


def accumulate(x, f):
    """y = f(x, y')"""
    y, out = 0.0, []
    for v in x:
        y = f(v, y)
        out.append(y)
    return out


INPUT = [float((7 * i) % 13 - 6) for i in range(N)]
ABS = accumulate(INPUT, lambda v, y: abs(v + y))

# name : (program, expected samples)
CASES = {
    "zero recursion": ("((+ : abs) ~ _) @ (0 : + ~ _) <: @(2) - @(70)", taps(ABS, (2, 1), (70, -1))),
    "recursion, slider 0": ('((+ : abs) ~ _) @ hslider("d", 0, 0, 0, 1) <: _ - @(3)', taps(ABS, (0, 1), (3, -1))),
    "recursion, slider 3": ('((+ : abs) ~ _) @ hslider("d", 3, 3, 3, 1) <: @(2) - @(70)', taps(ABS, (5, 1), (73, -1))),
    "input, slider 3": ('_ @ hslider("d", 3, 3, 3, 1) <: _ - mem', taps(INPUT, (3, 1), (4, -1))),
    "input, recursion 3": ("_ @ (3 : + ~ *(0)) <: @(2) - @(70)", taps(INPUT, (5, 1), (73, -1))),
    "constant, slider 3": ('1 @ hslider("d", 3, 3, 3, 1) <: @(2) - @(70)', taps([1.0] * N, (5, 1), (73, -1))),
    "branch of a select2": ('_ <: select2(hslider("w", 1, 1, 1, 1), _, @(3)) <: _ - mem', taps(INPUT, (3, 1), (4, -1))),
    "fused in an IIR": ('_ @ hslider("d", 3, 3, 3, 1) <: (_ - 0.5 * mem) : (+ ~ *(0.5))', delay(INPUT, 3)),
}

CPP = r"""
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <cstdio>
#include "generated.h"
#define RUN mydsp* dsp = new mydsp(); dsp->init(48000); dsp->compute(N, inputs, outputs)
"""

C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <faust/gui/CInterface.h>
#include "generated.h"
#define RUN mydsp* dsp = newmydsp(); initmydsp(dsp, 48000); computemydsp(dsp, N, inputs, outputs)
"""

MAIN = r"""
int main()
{
    static FAUSTFLOAT input[N], output[N];
    for (int i = 0; i < N; i++) input[i] = (FAUSTFLOAT)((7 * i) % 13 - 6);
    FAUSTFLOAT* inputs[1]  = {input};
    FAUSTFLOAT* outputs[1] = {output};
    RUN;
    for (int i = 0; i < N; i++) printf("%.17g\n", (double)output[i]);
    return 0;
}
"""


def check(args, work, program, expected, options, prec):
    """None, or the reason of the failure"""
    (work / "test.dsp").write_text(f"process = {program};\n")
    r = subprocess.run([str(args.faust), *options, "-" + prec, "test.dsp", "-o", "generated.h"],
                       cwd=work, capture_output=True, text=True)
    if r.returncode != 0:
        return f"faust stopped ({r.returncode}) : {r.stderr.strip()[:160]}"
    is_c = "c" in options
    main = work / ("main.c" if is_c else "main.cpp")
    main.write_text((C if is_c else CPP) + MAIN)
    r = subprocess.run([args.cc if is_c else args.cxx, "-std=c11" if is_c else "-std=c++17", "-O1", "-w",
                        "-ffp-contract=off", f"-DN={N}", f"-DFAUSTFLOAT={'float' if prec == 'single' else 'double'}",
                        "-I", str(args.arch), str(main), "-o", str(work / "main"), "-lm"],
                       capture_output=True, text=True)
    if r.returncode != 0:
        return f"the generated code does not compile : {r.stderr.strip()[:160]}"
    r = subprocess.run([str(work / "main")], capture_output=True, text=True)
    got = [float(v) for v in r.stdout.split()]
    if r.returncode != 0 or len(got) != N:
        return f"the generated code stopped ({r.returncode}) after {len(got)} samples"
    for i, (g, e) in enumerate(zip(got, expected)):
        if g != e:
            return f"sample {i} is {g}, expected {e}"
    return None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cc", default="cc")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    args.arch = args.arch.resolve()
    count = failed = 0
    with tempfile.TemporaryDirectory(prefix="faust-fir-delayed-source-") as temp:
        for name, (program, expected) in CASES.items():
            for options in (["-lang", "cpp"], ["-lang", "cpp", "-vec"], ["-lang", "ocpp"], ["-lang", "c"]):
                for prec in ("single", "double"):
                    error = check(args, Path(temp), program, expected, options, prec)
                    count += 1
                    failed += error is not None
                    print(f"{'ok  ' if error is None else 'FAIL'} {name}, {' '.join(options[1:])} {prec}"
                          + ("" if error is None else f" : {error}"))
    print(f"{count} checks, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
