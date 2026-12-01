#!/usr/bin/env python3
"""The loop of a sum family is written for every family that ocpp plans.

A sum of terms of one shape is a family (LES-FAMILLES-DE-LA-FORME-DE-CALCUL), which ocpp
computes in a loop over arrays, by default. The family is planned on the shapes of its
members, and its private nodes then leave the scalar code : a loop that cannot be written
afterwards ended the compilation on an assertion.

1. A recursive group whose definition reads another definition of the group at the current
   sample, as the normal form writes a section of a near-field compensation filter
   (y = x - c1.A - c2.B, A and B integrators of the past of y and A) : the loop writes the
   definitions in the order of their dependencies. A sum of such sections is computed in the
   loop of its family, and its outputs are those of -nofam, in single and in double precision.
2. Members fed by a sum of the inputs, by a noise or by a filter : a family whose loop the
   writing refuses (an input read where the loop expects a slot, the history of a node that
   is not a state) is tried when the families are planned, and dismantled before the
   schedule ; the program compiles, in single and in double precision.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

HEAD = ('import("stdfaust.lib");\n'
        'c(j) = hslider("c%j", 0.1, 0, 0.5, 0.01);\n'
        'int1 = +~_;\n'
        r"nfc(c1, c2) = (\(fb, x).(x - fb)) ~ (int1 <: (mem : int1 : *(c2)), *(c1) :> _);" "\n"
        'nf(a, b) = (- ~ (_ <: (int1 : mem <: (*(b), (int1 : mem : *(a)))) :> _));\n')

WRITTEN = [
    ("sections", "process = _ <: par(j, 4, nfc(c(j), 0.2 * c(j))) :> _;"),
    ("scaled sections", "process = _ <: par(j, 4, *(1 + c(j)) : nfc(c(j), 0.2 * c(j))) :> _;"),
    ("sections of a sum of inputs", "process = _, _ : + <: par(j, 4, nfc(c(j), 0.2 * c(j))) :> _;"),
    ("sections of a filtered input", "process = fi.lowpass(1, 1000) <: par(j, 4, nfc(c(j), 0.2 * c(j))) :> _;"),
    ("two sections in a member", "process = _ <: par(j, 4, *(1 + c(j)) : nfc(c(j), 0.2 * c(j)) : nfc(0.5 * c(j), 0.1 * c(j))) :> _;"),
    ("8 sections", "process = _ <: par(j, 8, *(c(j)) : nfc(0.3 + c(j), 0.2 * c(j))) :> _;"),
]

COMPILED = [
    ("members of a sum of inputs", "process = _, _ : + <: par(j, 4, nf(c(j), 0.2 * c(j))) :> _;"),
    ("members of a noise", "process = no.noise <: par(j, 4, nf(c(j), 0.2 * c(j))) :> _;"),
    ("members of a filtered input", "process = fi.lowpass(1, 1000) <: par(j, 4, nf(c(j), 0.2 * c(j))) :> _;"),
    ("scaled members", "process = _ <: par(j, 4, nf(c(j), 0.2 * c(j)) : *(c(j))) :> _;"),
]

RUNNER = r"""
#include <cmath>
#include <cstdio>
#include <vector>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <faust/gui/DecoratorUI.h>
#include "generated.cpp"

// every slider at a value of its range, the same for both compilations
struct SetUI : GenericUI {
    int n = 0;
    void set(FAUSTFLOAT* z, FAUSTFLOAT lo, FAUSTFLOAT hi)
    {
        *z = FAUSTFLOAT(lo + (hi - lo) * std::fmod(0.37 + 0.6180339887 * (++n), 1.0));
    }
    void addHorizontalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT) override { set(z, lo, hi); }
    void addVerticalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT) override { set(z, lo, hi); }
    void addNumEntry(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT) override { set(z, lo, hi); }
};

int main()
{
    mydsp d;
    d.init(48000);
    SetUI ui;
    d.buildUserInterface(&ui);
    const int ni = d.getNumInputs(), no = d.getNumOutputs(), N = 512, B = 8;
    std::vector<std::vector<FAUSTFLOAT>> in(ni, std::vector<FAUSTFLOAT>(N)), out(no, std::vector<FAUSTFLOAT>(N));
    std::vector<FAUSTFLOAT*> pi(ni), po(no);
    unsigned s = 12345;
    for (int b = 0; b < B; b++) {
        for (int c = 0; c < ni; c++) {
            for (int k = 0; k < N; k++) {
                s        = s * 1103515245u + 12345u;
                in[c][k] = FAUSTFLOAT((((s >> 9) & 0xffff) / 65536.0 - 0.5) * 0.5);
            }
            pi[c] = in[c].data();
        }
        for (int c = 0; c < no; c++) {
            po[c] = out[c].data();
        }
        d.compute(N, pi.data(), po.data());
        for (int k = 0; k < N; k++) {
            for (int c = 0; c < no; c++) {
                std::printf("%a ", double(out[c][k]));
            }
            std::printf("\n");
        }
    }
    return 0;
}
"""


def run(cmd, cwd, timeout=300):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def faust(args, work, process, options):
    (work / "p.dsp").write_text(HEAD + process + "\n")
    r = run([str(args.faust), "-lang", "ocpp", *options, "p.dsp", "-o", "generated.cpp"], work)
    if r.returncode != 0:
        return None, f"faust ocpp {' '.join(options)} failed: {(r.stderr.strip().splitlines() or [''])[0]}"
    return (work / "generated.cpp").read_text(), None


def responses(args, repo, work, precision):
    (work / "runner.cpp").write_text(RUNNER)
    define = ["-DFAUSTFLOAT=double"] if precision == "double" else []
    r = run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", *define, "-I", str(repo / "architecture"),
             "runner.cpp", "-o", "runner"], work)
    if r.returncode != 0:
        return None, f"C++ compilation failed:\n{r.stderr.strip()[:2000]}"
    r = run([str(work / "runner")], work)
    if r.returncode != 0 or not r.stdout:
        return None, f"the runner failed ({r.returncode})"
    return [[float.fromhex(v) for v in line.split()] for line in r.stdout.splitlines()], None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    args.faust = args.faust.resolve()

    failures = 0
    for precision in ["single", "double"]:
        # single precision : the lanes of the family add the members in another order than the
        # scalar code ; double precision : the same rounding for these sums
        tol = 1e-5 if precision == "single" else 1e-12
        for name, process in WRITTEN:
            out = {}
            for fam in [True, False]:
                with tempfile.TemporaryDirectory(prefix="faust-family-writable-") as temp:
                    work = Path(temp)
                    code, err = faust(args, work, process, ["-" + precision] + ([] if fam else ["-nofam"]))
                    if err is None and fam and "fFam" not in code[code.index("virtual void compute"):]:
                        err = "the sum is not computed in the loop of its family"
                    if err is None:
                        out[fam], err = responses(args, repo, work, precision)
                    if err:
                        print(f"FAIL [{name}, {precision}{'' if fam else ' -nofam'}]: {err}")
                        failures += 1
            if out.get(True) is None or out.get(False) is None:
                continue
            a, b = out[True], out[False]
            peak = max((abs(v) for line in b for v in line), default=0.0)
            diff = max((abs(u - v) for la, lb in zip(a, b) for u, v in zip(la, lb)), default=0.0)
            if len(a) != len(b) or peak == 0.0 or not diff <= tol * peak:
                print(f"FAIL [{name}, {precision}]: {len(a)} and {len(b)} samples, peak {peak:.3g}, "
                      f"largest difference with -nofam {diff:.3g}")
                failures += 1
                continue
            print(f"ok   [{name}, {precision}] {len(a)} samples, peak {peak:.3g}, "
                  f"largest difference with -nofam {diff:.3g}")
        for name, process in COMPILED:
            with tempfile.TemporaryDirectory(prefix="faust-family-writable-") as temp:
                _, err = faust(args, Path(temp), process, ["-" + precision])
            if err:
                print(f"FAIL [{name}, {precision}]: {err}")
                failures += 1
            else:
                print(f"ok   [{name}, {precision}] compiled")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
