#!/usr/bin/env python3
"""A nullary foreign function is called once per sample, under the settled regime too.

A foreign function with arguments is pure : it is called when its arguments change, and a call
of constant arguments moves to instanceConstants. A foreign function without arguments is
treated as rand() (its variability is the sample) : it is called once per sample, in order
(the manual, "Foreign functions"). The settled regime (-st, the default in C, C++ and ocpp)
computes once per block the nodes of its cone, stateless functions of slow values and of
smoothers ; a nullary foreign function is not one of them.

The programs, with ffunc() a counter of its calls (the value of the k-th call is k) :

- alone : ffunction(float ffunc(), "", "") ;
- const : ffunc(), and ffunc1(0) of a pure ffunc1(int) ;
- smoother : ffunc(), and si.smoo of a slider (default 0.5, the smoother starts from 0) ;
- product : ffunc() times si.smoo of the slider, and the smoothed value.

They run 4 s at 48 kHz, in blocks of 64, 1, 37, 128 and 16 samples, in cpp, ocpp and c, single
and double. Checked :

1. The code : without a smoother (alone, const), compute() has no settled regime.
2. The calls : the output of ffunc() at the n-th sample is n, and ffunc() was called once per
   sample, no more ; ffunc1(0) is 1000 ; the product is n times the smoothed value.
3. The regime : with a smoother, at least one block was settled (FAUST_SETTLED_COUNT), so that
   the calls were also checked in the settled loop.
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

FF = 'ff = ffunction(float ffunc(), "", "");\n'
G = 'g = hslider("g", 0.5, 0, 1, 0.01) : si.smoo;\n'
DSP = {
    "alone": FF + "process = ff;\n",
    "const": FF + 'f1 = ffunction(float ffunc1(int), "", "");\nprocess = ff, f1(0);\n',
    "smoother": 'import("stdfaust.lib");\n' + FF + G + "process = ff, g;\n",
    "product": 'import("stdfaust.lib");\n' + FF + G + "process = ff * g, g;\n",
}
SETTLING = ("smoother", "product")

SR = 48000
LENGTH = 4 * SR
BLOCKS = [64, 1, 37, 128, 16]

# The runner prints one line : the number of samples, the number of calls of ffunc(), the
# number of settled blocks (-1 without the counter), and the first sample that is wrong (-1
# if none) with its outputs.
BODY = r"""
static int gCalls = 0;
static float ffunc(void) { return (float)(gCalls++); }
static float ffunc1(int x) { return (float)(x + 1000); }

#include GENERATED

static FAUSTFLOAT gOuts[2][128];

int main(void)
{
    const int blocks[] = {BLOCKS};
    const int nblocks = sizeof(blocks) / sizeof(blocks[0]);
    FAUSTFLOAT* outputs[2] = {gOuts[0], gOuts[1]};
    long n = 0, bad = -1;
    double bad0 = 0, bad1 = 0;
    NEW_DSP;
    for (int b = 0; n < LENGTH; b++) {
        int count = blocks[b % nblocks];
        COMPUTE;
        for (int i = 0; i < count; i++, n++) {
            FAUSTFLOAT k = (FAUSTFLOAT)n;
            int ok = OK;
            if (!ok && bad < 0) {
                bad = n;
                bad0 = (double)gOuts[0][i];
                bad1 = (double)gOuts[1][i];
            }
        }
    }
    printf("%ld %d %d %ld %g %g\n", n, gCalls, SETTLED, bad, bad0, bad1);
    return 0;
}
"""

CXX_HEAD = r"""
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include <cstdio>
// the counter of settled blocks is a field of the class
#define private public
"""

C_HEAD = r"""
#include <stdio.h>
typedef struct Soundfile Soundfile;
#include <faust/gui/CInterface.h>
"""

OK = {
    "alone": "gOuts[0][i] == k",
    "const": "gOuts[0][i] == k && gOuts[1][i] == (FAUSTFLOAT)1000",
    "smoother": "gOuts[0][i] == k",
    "product": "gOuts[0][i] == (FAUSTFLOAT)(k * gOuts[1][i])",
}


def faust(args, dsp, lang, prec, out, count):
    env = dict(os.environ)
    env.pop("FAUST_SETTLED_COUNT", None)
    if count:
        env["FAUST_SETTLED_COUNT"] = "1"
    cmd = [str(args.faust), "-lang", lang, "-" + prec, str(dsp), "-o", str(out)]
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=dsp.parent, env=env)
    if r.returncode != 0:
        raise RuntimeError(f"faust {' '.join(cmd[1:])} : {r.stderr.strip()}")
    return out.read_text()


def compute_part(text, lang):
    return text[text.index("void computemydsp" if lang == "c" else "void compute"):]


def run(args, work, name, lang, prec):
    d = work / f"{name}-{lang}-{prec}"
    d.mkdir()
    gen = d / ("generated.c" if lang == "c" else "generated.cpp")
    count = name in SETTLING
    faust(args, work / f"{name}.dsp", lang, prec, gen, count)
    if lang == "c":
        head = C_HEAD
        new = "mydsp* dsp = newmydsp(); initmydsp(dsp, SR)"
        compute = "computemydsp(dsp, count, NULL, outputs)"
        settled = "dsp->iSettledBlocks" if count else "-1"
    else:
        head = CXX_HEAD
        new = "mydsp* dsp = new mydsp(); dsp->init(SR)"
        compute = "dsp->compute(count, nullptr, outputs)"
        settled = "dsp->iSettledBlocks" if count else "-1"
    src = head + (BODY.replace("GENERATED", f'"{gen.name}"').replace("BLOCKS", ", ".join(map(str, BLOCKS)))
                  .replace("NEW_DSP", new).replace("COMPUTE", compute).replace("SETTLED", settled)
                  .replace("LENGTH", str(LENGTH)).replace("SR", str(SR)).replace("OK", OK[name]))
    runner = d / ("runner.c" if lang == "c" else "runner.cpp")
    runner.write_text(src)
    fl = "float" if prec == "single" else "double"
    cc = args.cc if lang == "c" else args.cxx
    std = ["-std=c11"] if lang == "c" else ["-std=c++17"]
    r = subprocess.run([cc, "-O1", "-ffp-contract=off"] + std + [f"-DFAUSTFLOAT={fl}", "-I", str(args.arch),
                        str(runner), "-o", str(d / "runner"), "-lm"], capture_output=True, text=True, cwd=d)
    if r.returncode != 0:
        raise RuntimeError(f"{cc} {runner.name} : {r.stderr.strip()[-2000:]}")
    out = subprocess.run([str(d / "runner")], capture_output=True, text=True, check=True).stdout.split()
    return int(out[0]), int(out[1]), int(out[2]), int(out[3]), out[4], out[5]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    fails = []
    with tempfile.TemporaryDirectory(prefix="faust-nullary-ffun-") as temp:
        work = Path(temp)
        for name, src in DSP.items():
            (work / f"{name}.dsp").write_text(src)
        for name in DSP:
            for lang in ("cpp", "ocpp", "c"):
                for prec in ("single", "double"):
                    case = f"{name:8s} {lang:4s} {prec}"
                    why = []
                    code = compute_part(faust(args, work / f"{name}.dsp", lang, prec, work / "gen.txt", False), lang)
                    if name not in SETTLING and "iSettled" in code:
                        why.append("a settled regime without a smoother")
                    n, calls, settled, bad, out0, out1 = run(args, work, name, lang, prec)
                    if calls != n:
                        why.append(f"{calls} calls of ffunc() for {n} samples")
                    if bad >= 0:
                        why.append(f"sample {bad} : outputs {out0}, {out1}")
                    if name in SETTLING and settled <= 0:
                        why.append("no settled block : the regime was not exercised")
                    detail = f"{n} samples, {calls} calls" + (f", {settled} settled blocks" if name in SETTLING else "")
                    if why:
                        fails.append(case)
                        print(f"FAIL {case} : {detail} ; {' ; '.join(why)}")
                    else:
                        print(f"ok   {case} : {detail}")
    if fails:
        print(f"{len(fails)} failures : {', '.join(fails)}")
        sys.exit(1)
    print("A nullary foreign function is called once per sample, in order, settled regime or not.")


if __name__ == "__main__":
    main()
