#!/usr/bin/env python3
"""The late term of a filter added last (step 3f.5 of the computation form, -nolt keeps the order).

A real FIR outside the cone of the memory decisions adds its taps from the last delay to the
first, the tap of delay 0 (computed in the sample) last ; a real IIR adds its feedback taps
from the last delay to y@1, then its input ; an IIR whose input is such a FIR, read by it
alone, takes the taps of the FIR in its own chain : the taps of the two filters paired by
delay, those of the FIR beyond the order of the IIR in a chain of their own, then the tap of
delay 0. A FIR with 8 taps or more beyond the order of its IIR is not fused : it is computed in
partial sums. The cascades of
biquads below (coefficients of a control, and numbers) and the resonators (a positive y@1
tap, a negative y@2 tap) give FIR and IIR nodes, in cpp, ocpp and ocpp -ls, single and double
precision.

The third program has a FIR read by its IIR alone (fused), a FIR shared by its IIR and an
output, a FIR read by two IIRs, and a FIR read by its IIR and at a delay (none fused : each
is computed once, and its IIRs read it).

1. The code : the default and -nolt differ, and compute() counts as many multiplications
   and additions in both : the fusion computes nothing twice.
2. The values : the default and -nolt compute the same outputs, up to the rounding of a
   reassociation : over 2 000 samples of a deterministic input, the largest difference is
   below 1e-5 (single) or 1e-12 (double) of the largest output. A tap subtracted instead of
   added, or lost, is far beyond.
3. The recurrence, in the scalar code of ocpp : y@1 goes through a bounded number of additions
   to y, whatever the length of the FIR read by the IIR ; and when no FIR is fused into an IIR
   of order 2, the product of y@1 is the left operand of its addition to the one of y@2 : the
   one a C++ compiler contracts into a fused multiply-add.
"""

import argparse
import math
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DSP = {
    "biquads": """
g = hslider("gain", 0.3, 0, 1, 0.001);
bq(b0, b1, b2, a1, a2) = (+ ~ (_ <: *(0-a1), (_' : *(0-a2)) :> _)) <: *(b0), (_' : *(b1)), (_'' : *(b2)) :> _;
process = bq(0.2 + g, 0.4, 0.2, -0.5 * g, 0.25) : bq(0.3, -0.1 * g, 0.2, 0.3, 0.1 + 0.2 * g)
        : bq(0.25, 0.5, 0.25, -0.9, 0.4 * g) : bq(1, -2 * g, 1, -1.2 * g, 0.5)
        <: _, (_ : bq(0.5, 0, -0.5, 0.1, -0.3));
""",
    "shared": """
g = hslider("gain", 0.3, 0, 1, 0.001);
fir(b0, b1, b2) = _ <: *(b0), (_' : *(b1)), (_'' : *(b2)) :> _;
iir(a1, a2) = + ~ (_ <: *(0-a1), (_' : *(0-a2)) :> _);
alone = fir(0.2 + g, 0.4, 0.2) : iir(-0.5 * g, 0.25);
output = fir(0.3, -0.1 * g, 0.2) <: iir(0.3, 0.1 + 0.2 * g), _;
twoiirs = fir(0.25, 0.5 * g, 0.25) <: iir(-0.9, 0.4 * g), iir(0.2 * g, -0.3);
delayed = fir(1, -2 * g, 1) <: iir(-1.2 * g, 0.5), @(3);
process = _ <: alone, output, twoiirs, delayed;
""",
    "resonators": """
f = hslider("freq", 0.1, 0.01, 0.5, 0.001);
r = 0.95;
res(k) = + ~ (_ <: *(2 * r * cos(f * (k + 1))), (_' : *(0 - r * r)) :> _) : *(1 - r);
process = _ <: par(k, 4, res(k)) :> _ <: _, (_ <: _, _' :> *(0.5));
""",
}
# a FIR longer than the IIR that reads it : (the program, the most additions from y@1 to y,
# whether y@1 is on the left of the first)
LONG = """
fir(n) = _ <: par(k, n, @(k) * (0.9 - 0.23 * k + 0.017 * k * k)) :> _;
gap(n) = _ <: par(k, n, @(3 * k) * (0.4 - 0.13 * k)) :> _;
pole(a) = + ~ *(a);
iir(a1, a2) = + ~ (_ <: *(0-a1), (_' : *(0-a2)) :> _);
"""
RECURRENCE = {
    "fir5 pole": (LONG + "process = fir(5) : pole(0.5);", 3, False),
    "fir8 pole": (LONG + "process = fir(8) : pole(-0.5);", 3, False),
    "fir9 iir2": (LONG + "process = fir(9) : iir(-1.2, 0.7);", 4, False),
    "gap5 iir2": (LONG + "process = gap(5) : iir(0.3, 0.2);", 4, False),
    "fir12 pole": (LONG + "process = fir(12) : pole(0.5);", 1, False),
    "fir40 iir2": (LONG + "process = fir(40) : iir(-1.2, 0.7);", 2, True),
    "iir2": (LONG + "process = iir(-1.2, 0.7);", 2, True),
    "iir2 minus": (LONG + 'g = hslider("g", 0.3, 0, 1, 0.01);\nprocess = iir(g, 0.2 * g);', 2, True),
    "iir2 signs": (LONG + 'g = hslider("g", 0.3, 0, 1, 0.01);\nprocess = iir(0 - g, 0.2 * g);', 2, True),
}
DSP.update({name: src for name, (src, _, _) in RECURRENCE.items()})

RUNNER = r"""
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <cmath>
#include <cstdio>

struct InitUI : public UI {
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char*, FAUSTFLOAT* z) override { *z = 0; }
    void addCheckButton(const char*, FAUSTFLOAT* z) override { *z = 0; }
    void addVerticalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addHorizontalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addNumEntry(const char*, FAUSTFLOAT* z, FAUSTFLOAT i, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { *z = i; }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
};

#include "generated.cpp"

int main()
{
    const int n = 2000;
    static FAUSTFLOAT input[n], outs[8][n];
    for (int i = 0; i < n; i++) input[i] = FAUSTFLOAT(std::sin(0.01 * i) + 0.3 * std::cos(0.37 * i));
    FAUSTFLOAT* inputs[1]  = {input};
    FAUSTFLOAT* outputs[8];
    for (int j = 0; j < 8; j++) outputs[j] = outs[j];
    mydsp dsp;
    dsp.init(48000);
    InitUI ui;
    dsp.buildUserInterface(&ui);
    dsp.compute(n, inputs, outputs);
    const int m = dsp.getNumOutputs();
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < m; j++) printf("%a ", double(outs[j][i]));
        printf("\n");
    }
    return 0;
}
"""


def faust(args, dsp, lang, prec, extra, out):
    cmd = [str(args.faust), "-lang", lang, "-" + prec] + extra + [str(dsp), "-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"faust {' '.join(cmd[1:])} : {r.stderr.strip()}")
    return out.read_text()


def operations(text):
    """the multiplications and the additions or subtractions of compute(), its slow part
    included : a fusion rearranges the taps and computes nothing twice"""
    c = text[text.index("virtual void compute"):]
    return (len(re.findall(r" \* ", c)), len(re.findall(r" [-+] ", c)))


def recurrences(text):
    """for each statement of the code of ocpp that defines y and reads y@1 : the additions the
    read goes through, and whether it is in the left operand of the first ; the code of ocpp
    writes every operation between parentheses"""
    found = []
    for line in text[text.index("virtual void compute"):].splitlines():
        m = re.match(r"\s*(?:(?:float|double)\s+)?(\w+)(\[0\])? = (\(.*\));", line)
        if not m:
            continue
        expr = m[3]
        read = re.search(re.escape(m[1]) + (r"\[1\]" if m[2] else r"\b"), expr)
        if not read:
            continue
        additions, left = 0, None
        for i in range(read.start(), -1, -1):
            if expr[i] != "(":
                continue
            depth, op = 0, None
            for j in range(i, len(expr)):
                depth += (expr[j] == "(") - (expr[j] == ")")
                if depth == 1 and op is None and expr[j:j + 3] in (" + ", " - "):
                    op = j
                if depth == 0:
                    break
            if j > read.start() and op is not None:
                additions += 1
                left = read.start() < op if left is None else left
        found.append((additions, left))
    return found


def body(text):
    """the generated code without its header lines"""
    return "\n".join(l for l in text.splitlines()
                     if "Code generated with Faust" not in l and "ompil" not in l)


def run(args, work, cpp, prec):
    d = work / "run"
    d.mkdir(exist_ok=True)
    (d / "generated.cpp").write_text(cpp)
    (d / "runner.cpp").write_text(RUNNER)
    fl = "float" if prec == "single" else "double"
    subprocess.run([args.cxx, "-O1", "-ffp-contract=off", "-std=c++17", f"-DFAUSTFLOAT={fl}",
                    "-I", str(args.arch), str(d / "runner.cpp"), "-o", str(d / "runner")],
                   check=True, capture_output=True, text=True)
    out = subprocess.run([str(d / "runner")], capture_output=True, text=True, check=True).stdout
    return [[float.fromhex(v) for v in line.split()] for line in out.splitlines()]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    fails = []
    with tempfile.TemporaryDirectory(prefix="faust-late-taps-") as temp:
        work = Path(temp)
        for name, src in DSP.items():
            dsp = work / f"{name}.dsp"
            dsp.write_text(src)
            for lang, extra in (("cpp", []), ("ocpp", []), ("ocpp", ["-ls"])):
                for prec in ("single", "double"):
                    case = f"{name} {lang:4s} {' '.join(extra):3s} {prec}"
                    dflt = faust(args, dsp, lang, prec, extra, work / "dflt.cpp")
                    nosl = faust(args, dsp, lang, prec, extra + ["-nolt"], work / "nosl.cpp")
                    if body(dflt) == body(nosl):
                        fails.append(f"{case} : the default code is the code of -nolt")
                        print(f"FAIL {case} : no late tap")
                        continue
                    if operations(dflt) != operations(nosl):
                        fails.append(f"{case} : operations {operations(dflt)} against {operations(nosl)} under -nolt")
                        print(f"FAIL {case} : (multiplications, additions) {operations(dflt)}, under -nolt {operations(nosl)}")
                        continue
                    if name in RECURRENCE and lang == "ocpp" and not extra:
                        most, left = RECURRENCE[name][1:]
                        got = recurrences(dflt)
                        if len(got) != 1 or got[0][0] > most or (left and not got[0][1]):
                            fails.append(f"{case} : (additions from y@1 to y, on the left) {got}")
                            print(f"FAIL {case} : (additions from y@1 to y, on the left) {got}, at most {most}"
                                  f"{', on the left' if left else ''}")
                            continue
                    a, b = run(args, work, dflt, prec), run(args, work, nosl, prec)
                    scale = max(abs(v) for row in b for v in row)
                    diff = max(abs(x - y) for ra, rb in zip(a, b) for x, y in zip(ra, rb))
                    tol = (1e-5 if prec == "single" else 1e-12) * scale
                    ok = len(a) == len(b) and scale > 0 and diff <= tol and not math.isnan(diff)
                    print(f"{'ok  ' if ok else 'FAIL'} {case} : largest output {scale:.3g}, "
                          f"largest difference to -nolt {diff:.3g} (tolerance {tol:.3g})")
                    if not ok:
                        fails.append(case)
    if fails:
        print(f"{len(fails)} failures : {', '.join(fails)}")
        sys.exit(1)
    print("The late taps compute the values of the taps in their order, up to the rounding.")


if __name__ == "__main__":
    main()
