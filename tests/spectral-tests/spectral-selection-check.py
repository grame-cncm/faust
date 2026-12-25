#!/usr/bin/env python3
"""oneof and spectral nested in each other, against the definition of oneof.

oneof(P, 1, (C0, C1, ...)) is, by definition, one ondemand per circuit, of demand sel == i, and
the selection of their outputs. Each program is written both ways, compiled with -lang ocpp and
run on 6000 samples by blocks of several sizes : a selection in the bins of a spectral
processing, with and without states, spectral processings among the circuits of a selection, a
selection before and after one. The two outputs must be equal, bit for bit.
"""

import argparse
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile

PRE = """import("stdfaust.lib");
t = (+(1) ~ _) - 1; x = sin(t*0.37) + 0.3*sin(t*2.1);
slow = int(t/77) % 3; fast = int(t*7919) % 3; s(c) = *(1-c) : + ~ *(c); positive = _ <: (_ > 0.1), _;
"""
A = "spectral(32, 2, 0, par(i, 34, *(0.5)))"
B = "spectral(16, 4, 4, par(i, 18, s(0.5)))"
# name, program with ONE in place of the selection, circuits
CASES = [
    ("in the bins", "x : spectral(32, 2, 0, par(i, 34, (positive : ONE)))", ["*(0.5)", "*(2)"]),
    ("states in the bins", "x : spectral(32, 2, 0, par(i, 34, (positive : ONE)))", ["s(0.5)", "s(0.9)"]),
    ("bins with a latency", "x : spectral(32, 4, 24, par(i, 34, (positive : ONE)))", ["_'", "(s(0.9) : sin)", "*(0.1)"]),
    ("among the circuits, slow", "slow, x : ONE", [A, "sin", B]),
    ("among the circuits, fast", "fast, x : ONE", [A, "s(0.9)", B]),
    ("after", "x : spectral(32, 2, 0, par(i, 34, _)) <: (_ > 0), _ : ONE", ["s(0.5)", "cos"]),
    ("before", "fast, x : ONE : spectral(32, 2, 0, par(i, 34, s(0.7)))", ["s(0.5)", "cos", "_@(5)"]),
]
MAIN = """#include <cstdio>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "%s"
int main()
{
    static mydsp d;
    d.init(48000);
    static double o[512];
    double* op[1] = {o};
    const int sizes[] = {7, 1, 64, 3, 512, 165};
    for (int k = 0, n = 0; n < 6000; k++) {
        const int b = sizes[k %% 6];
        d.compute(b, nullptr, op);
        fwrite(o, sizeof(double), b, stdout);
        n += b;
    }
}
"""


def primitive(circuits):
    return f"oneof(1, 1, ({', '.join(circuits)}))"


def definition(circuits):
    n = len(circuits)
    regions = ", ".join(f"((sel == {i}), v : ondemand({c}))" for i, c in enumerate(circuits))
    chosen = "r0"
    for i in range(1, n):
        chosen = f"select2(sel == {i}, {chosen}, r{i})"
    names = ", ".join(f"r{i}" for i in range(n))
    return f"(\\(s0, v).((\\(sel).(({regions}) : \\({names}).({chosen})))(max(0, min({n - 1}, int(s0))))))"


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-std=c++17 -O1 -ffp-contract=off")
    parser.add_argument("--options", default="-double")
    args = parser.parse_args()
    faust = args.faust.resolve()
    failures = 0

    with tempfile.TemporaryDirectory(prefix="faust-spectral-selection-") as temp:
        work = Path(temp)

        def output(name, program):
            (work / f"{name}.dsp").write_text(PRE + f"process = {program};\n")
            (work / f"{name}-main.cpp").write_text(MAIN % f"{name}.cpp")
            steps = [[faust, "-lang", "ocpp", *shlex.split(args.options), f"{name}.dsp", "-o", f"{name}.cpp"],
                     [*shlex.split(args.cxx), *shlex.split(args.cxxflags), "-DFAUSTFLOAT=double",
                      "-I", repo / "architecture", f"{name}-main.cpp", "-o", name], [f"./{name}"]]
            for command in steps:
                r = subprocess.run(command, cwd=work, capture_output=True, timeout=300)
                if r.returncode or (command is steps[2] and r.stderr):
                    return None, r.stderr.decode(errors="replace")[:300]
            return struct.unpack(f"{len(r.stdout) // 8}d", r.stdout), ""

        def verdict(name, program, circuits, other):
            """The largest difference between the primitive and the definition, or an error"""
            u, e = output("p", program.replace("ONE", primitive(circuits)))
            v, f = output("d", program.replace("ONE", definition(other)))
            if u is None or v is None:
                return None, e or f
            if not any(u):
                return None, "the output is null"
            return max(abs(a - b) if a == a and b == b else float("inf") for a, b in zip(u, v)), f"{len(u)} samples"

        for name, program, circuits in CASES:
            gap, text = verdict(name, program, circuits, circuits)
            failures += gap != 0
            print(f"PASS [{name}]: {text}" if gap == 0 else f"FAIL [{name}]: difference {gap}, {text}")
        # the check sees a definition whose circuits are in another order
        gap, text = verdict("self check", CASES[3][1], CASES[3][2], CASES[3][2][::-1])
        failures += not gap
        print("PASS [self check]" if gap else f"FAIL [self check]: another order is not seen, {text}")
    print(f"{len(CASES)} programs, " + ("OK" if not failures else f"{failures} failure(s)"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
