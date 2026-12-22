#!/usr/bin/env python3
"""The line of a FIR is chosen by its taps, not by the order in which they are read (-lang ocpp).

A line is dense, contiguous cells and no wrapped index, when the distinct delays at which it is
read are numerous for its length (-mdy). A FIR that holds equal coefficients is factored,
c * (x@1 + x@9) + ..., and reads its taps in the order of the coefficients : the count must not
change. On a ring, each tap of a long FIR becomes a scalar shifted at every sample : a symmetric
FIR of 128 taps took 2 to 5 times longer in double precision.

1. The code : the FIRs of 64 taps below, of distinct coefficients, symmetric, of one pair of
   equal coefficients, of four magnitudes, have a dense line, single and double precision,
   scalar code ; three taps over 100 samples keep a ring.
2. The values : the outputs are those of the sum of the products computed by this script, up to
   the rounding.
"""

import argparse
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile

N = 64
SAMPLES = 400

RUNNER = r"""
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <cmath>
#include <cstdio>
#include "generated.cpp"
int main()
{
    const int n = %d;
    static FAUSTFLOAT input[n], output[n];
    for (int i = 0; i < n; i++) { double v; if (scanf("%%lf", &v) != 1) return 1; input[i] = FAUSTFLOAT(v); }
    mydsp dsp;
    dsp.init(48000);
    // blocks of several lengths : the state crosses them
    for (int i = 0, b = 1; i < n; i += b, b = (b * 5) %% 97 + 1) {
        const int k = b < n - i ? b : n - i;
        FAUSTFLOAT* in[1] = {input + i};
        FAUSTFLOAT* out[1] = {output + i};
        dsp.compute(k, in, out);
    }
    for (int i = 0; i < n; i++) printf("%%a\n", double(output[i]));
    return 0;
}
""" % SAMPLES


def kernels():
    r = random.Random(1)
    distinct = []
    while len(distinct) < N:
        c = r.randint(-(2**20), 2**20) / 2**20  # exact in single precision
        if c != 0 and all(abs(c) != abs(d) for d in distinct):
            distinct.append(c)
    pair = list(distinct)
    pair[N - 5] = pair[3]
    sparse = [0.0] * 100
    sparse[7], sparse[50], sparse[99] = 0.5, 0.25, 0.75
    return {
        "distinct": (distinct, True),
        "symmetric": ([distinct[min(i, N - 1 - i)] for i in range(N)], True),
        "one pair": (pair, True),
        "four magnitudes": ([distinct[i % 4] * (-1) ** (i // 4) for i in range(N)], True),
        "sparse": (sparse, False),
    }


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    r = random.Random(2)
    x = [r.randint(-(2**20), 2**20) / 2**20 for _ in range(SAMPLES)]
    fails = []
    with tempfile.TemporaryDirectory(prefix="faust-dense-line-") as temp:
        work = Path(temp)
        (work / "runner.cpp").write_text(RUNNER)
        for name, (h, dense) in kernels().items():
            (work / "fir.dsp").write_text(
                "process = _ <: " + ", ".join(f"(@({i}) : *({c!r}))" for i, c in enumerate(h) if c) + " :> _;\n")
            want = [sum(c * x[t - i] for i, c in enumerate(h) if t >= i) for t in range(SAMPLES)]
            for prec in ("single", "double"):
                case = f"{name}, {prec}"
                p = subprocess.run([str(args.faust), "-lang", "ocpp", "-" + prec, str(work / "fir.dsp"), "-o",
                                    str(work / "generated.cpp")], capture_output=True, text=True)
                if p.returncode != 0:
                    fails.append(case)
                    print(f"FAIL {case} : {p.stderr.strip()}")
                    continue
                code = (work / "generated.cpp").read_text()
                form = "// Dense Delay" in code and "// Ring Delay" not in code and "fAdj" not in code
                subprocess.run([args.cxx, "-O1", "-ffp-contract=off", "-std=c++17",
                                f"-DFAUSTFLOAT={'float' if prec == 'single' else 'double'}", "-I", str(args.arch),
                                str(work / "runner.cpp"), "-o", str(work / "runner")],
                               check=True, capture_output=True, text=True)
                out = subprocess.run([str(work / "runner")], input="\n".join(map(repr, x)), capture_output=True,
                                     text=True, check=True).stdout.split()
                got = [float.fromhex(v) for v in out]
                diff = max(abs(a - b) for a, b in zip(got, want)) if len(got) == len(want) else math.inf
                tol = 2e-5 if prec == "single" else 1e-13
                ok = form == dense and diff <= tol
                print(f"{'ok  ' if ok else 'FAIL'} {case} : {'dense line' if form else 'ring'}"
                      f"{'' if form == dense else ', the other one expected'}, largest error {diff:.3g} "
                      f"(tolerance {tol:.3g})")
                if not ok:
                    fails.append(case)
    if fails:
        print(f"{len(fails)} failures : {'; '.join(fails)}")
        sys.exit(1)
    print("The line of a FIR does not depend on the order of its taps.")


if __name__ == "__main__":
    main()
