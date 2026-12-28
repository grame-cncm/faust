#!/usr/bin/env python3
"""assertbounds(lo, hi, x) compiles on every backend, and returns x.

assertbounds gives the interval computation the bounds of a signal. The signal visitor
did not know the node, and every program that kept one stopped the compiler on an
assertion ("unrecognized signal : sigAssertBounds", signalVisitor.cpp), as did a bounded
constant in a sum or a product (mterm.cpp).

1. A bounded input, constant and control compile on every backend of the binary (a
   backend it was built without is reported). VHDL is left out : it implements few
   signals, and refuses attach as well.
2. The C++ and ocpp code is run : the bounds are not a clipping, so a value outside them
   goes through unchanged, for an input, a constant, a control, an integer, inside an
   expression and inside a recursion. The bounded signal can be read again without its
   bounds, and delayed : its delay line is declared and written once. A bounded delay and
   table index give the samples a model computed here gives.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

BACKENDS = ["asc", "c", "cmajor", "codebox", "cpp", "csharp", "dlang", "fir", "interp", "java",
            "jsfx", "julia", "linen", "nnx", "ocpp", "rust", "sdf3", "wasm", "wast"]

COMPILED = [
    ("input", "process = assertbounds(-1, 1, _);"),
    ("constant", "process = assertbounds(-1, 1, 0.5);"),
    ("control", 'process = assertbounds(0, 1, hslider("x", 0.5, 0, 10, 0.1));'),
]

OPTIONS = [["-lang", "cpp"], ["-lang", "cpp", "-double"], ["-lang", "cpp", "-vec"],
           ["-lang", "cpp", "-vec", "-lv", "1"], ["-lang", "ocpp"], ["-lang", "ocpp", "-vec"]]

# the input goes from -8 to 8 : values exact in single precision
X = [(n - 32) / 4 for n in range(65)]
TABLE = [3, 1, 4, 15]


def recursion():
    y, out = 0.0, []
    for x in X[:12]:  # a short run, so that y stays exact in single precision
        y = x + 0.5 * y
        out.append(y)
    return out


# (name, expression of one output, expected samples)
RUN = [
    ("input", "(_ : assertbounds(-1, 1))", X),
    ("constant inside", "(_ : ! : assertbounds(-1, 1, 0.5))", [0.5] * len(X)),
    ("constant outside", "(_ : ! : assertbounds(-1, 1, 5))", [5.0] * len(X)),
    ("constant sum", "(_ + assertbounds(-1, 1, 0.5))", [x + 0.5 for x in X]),
    ("constant product", "(_ * assertbounds(-1, 1, 0.5) * 3)", [1.5 * x for x in X]),
    ("control outside", '(_ : ! : assertbounds(0, 1, hslider("x", 5, 0, 10, 1)))', [5.0] * len(X)),
    ("integer", "(int : assertbounds(0, 3))", [float(int(x)) for x in X]),
    ("expression", "(_ <: 10 * _ - 3 * assertbounds(-1, 2))", [7 * x for x in X]),
    ("recursion", "((+ : assertbounds(-1, 1)) ~ *(0.5))", recursion()),
    ("delay", '(_ @ int(assertbounds(0, 3, hslider("d", 2, 0, 10, 1))))', [0.0, 0.0] + X[:-2]),
    ("shared signal", "(_ <: assertbounds(-1, 1), @(5) : +)", [x + d for x, d in zip(X, [0.0] * 5 + X)]),
    ("delayed", "(_ : assertbounds(-1, 1) : @(3))", [0.0] * 3 + X[:-3]),
    ("delayed twice", "(int : assertbounds(-1, 1) <: _, mem, @(4) :> _)",
     [float(sum(int(X[n - d]) for d in (0, 1, 4) if n >= d)) for n in range(len(X))]),
    ("table index", "(int : &(3) : assertbounds(0, 3) : tab)", [float(TABLE[int(x) & 3]) for x in X]),
]

RUNNER = r"""
#include <cstdio>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include "generated.cpp"

int main()
{
    const int N = 65;
    mydsp     d;
    d.init(48000);
    static FAUSTFLOAT in[N], out[32][N];
    FAUSTFLOAT*       pi[] = {in};
    FAUSTFLOAT*       po[32];
    for (int n = 0; n < N; n++) in[n] = FAUSTFLOAT((n - 32) / 4.0);
    for (int c = 0; c < 32; c++) po[c] = out[c];
    d.compute(N, pi, po);
    for (int c = 0; c < d.getNumOutputs(); c++) {
        for (int n = 0; n < N; n++) std::printf("%.17g ", double(out[c][n]));
        std::printf("\n");
    }
    return 0;
}
"""


def run(command, work):
    return subprocess.run([str(c) for c in command], cwd=work, capture_output=True, text=True,
                          errors="replace")


def last_error(result):
    lines = (result.stderr + result.stdout).strip().splitlines()
    return f"exit {result.returncode} : {" | ".join(lines[:4])[:600] if lines else 'no output'}"


def check_backends(faust, work):
    failures = compiled = 0
    for lang in BACKENDS:
        for name, program in COMPILED:
            (work / "t.dsp").write_text(program + "\n")
            r = run([faust, "-lang", lang, "t.dsp", "-o", f"t.{lang}"], work)
            if r.returncode != 0 and "backend is not built" in r.stderr + r.stdout:
                print(f"NOT BUILT {lang}")
                break
            compiled += 1
            if r.returncode != 0:
                failures += 1
                print(f"FAIL [{name}] {lang}: {last_error(r)}")
            else:
                print(f"PASS [{name}] {lang}")
    if compiled == 0:
        print("FAIL no backend compiled")
        failures += 1
    return failures


def check_values(faust, cxx, repo, work):
    failures = 0
    table = "tab = rdtable(waveform{%s});\n" % ", ".join(map(str, TABLE))
    (work / "v.dsp").write_text(table + "process = _ <: " + ",\n    ".join(e for _, e, _ in RUN) + ";\n")
    (work / "runner.cpp").write_text(RUNNER)
    for options in OPTIONS:
        tag = " ".join(options)
        r = run([faust, *options, "v.dsp", "-o", "generated.cpp"], work)
        if r.returncode == 0:
            r = run([cxx, "-std=c++17", "-O1", "-ffp-contract=off", "-DFAUSTFLOAT=double", "-I",
                     repo / "architecture", "runner.cpp", "-o", "runner"], work)
        if r.returncode == 0:
            r = run([work / "runner"], work)
        if r.returncode != 0:
            failures += 1
            print(f"FAIL {tag}: {last_error(r)}")
            continue
        got = [[float(v) for v in line.split()] for line in r.stdout.splitlines()]
        if len(got) != len(RUN):
            failures += 1
            print(f"FAIL {tag}: {len(got)} outputs, {len(RUN)} expected")
            continue
        for (name, _, want), values in zip(RUN, got):
            if values[:len(want)] != want:
                failures += 1
                n = next(i for i, w in enumerate(want) if values[i] != w)
                print(f"FAIL [{name}] {tag}: sample {n} is {values[n]}, {want[n]} expected")
            else:
                print(f"PASS [{name}] {tag}: {len(want)} samples")
    return failures


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    faust = args.faust.resolve()

    with tempfile.TemporaryDirectory(prefix="faust-assertbounds-") as temp:
        work = Path(temp)
        failures = check_backends(faust, work)
        failures += check_values(faust, args.cxx, repo, work)
    print("all legs passed" if failures == 0 else f"{failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
