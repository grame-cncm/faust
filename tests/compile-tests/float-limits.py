#!/usr/bin/env python3
"""The bound for all time of a slowly contracting recursion, in single and double precision.

A smoother approaches its limit too slowly for an iteration : the analysis guesses the limit,
a double, and proves the guess. In single precision the guess is no float, and its rounding
outward is no motion past the analysis horizon : the bound holds for all time, as in double.

1. The normal form (-norm) of smoothers held by a max, a min, or a flush to zero (-ftz 1)
   prints bounds that do not move, and a counter modulo a period that depends on such a
   smoother stays within [0, largest period - 1].
2. What does grow past the horizon still moves : a counter of samples, and, in double, an
   accumulator of real numbers (in single precision it stops growing at 2^24).
3. The metronome compiles under -ftz 1 in single precision and counts : each sample is the
   one before plus 1, or starts again.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SLIDER = 'hslider("speed", 240, 120, 480, 0.1)'
METRO = f"""sr = min(192000.0, max(50.0, fconstant(int fSamplingFreq, <math.h>)));
speed = {SLIDER} : *(0.001) : + ~ *(0.999);
process = (+(1) : %(int(60 * sr / speed))) ~ _;"""
STILL = {
    "max": f"process = {SLIDER} * 0.001 : (+ : max(100)) ~ *(0.999);",
    "min": f"process = 0 - {SLIDER} * 0.001 : (+ : min(-100)) ~ *(0.999);",
    "slow pole": f"process = {SLIDER} * 0.0001 : (+ : max(100)) ~ *(0.9999);",
    "metronome": METRO,
}
MOVING = {"counter": "process = 1 : + ~ _;"}
MOVING_DOUBLE = {"accumulator": "process = 0.25 : + ~ _;"}

MAIN = r"""
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
struct Meta { void declare(const char*, const char*) {} };
struct UI {
    void openVerticalBox(const char*) {}
    void closeBox() {}
    template <class T> void addHorizontalSlider(const char*, T*, T, T, T, T) {}
    template <class T> void declare(T*, const char*, const char*) {}
};
struct dsp {};
#define FAUSTFLOAT float
<<includeIntrinsic>>
<<includeclass>>
int main()
{
    static mydsp d;
    d.init(48000);
    static float  o[64];
    float*        out[] = {o};
    for (int b = 0; b < 6000; b++) {
        d.compute(64, nullptr, out);
        for (int i = 0; i < 64; i++) printf("%.9g\n", o[i]);
    }
}
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", required=True)
    ap.add_argument("--cxx", default="c++")
    args = ap.parse_args()
    bad = 0

    def verdict(ok, text):
        nonlocal bad
        print(("ok    " if ok else "FAIL  ") + text)
        bad += not ok

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)

        def norm(code, options):
            (tmp / "p.dsp").write_text(code)
            r = subprocess.run([args.faust, *options, "-norm", str(tmp / "p.dsp"), "-o", os.devnull],
                               capture_output=True, text=True, timeout=60)
            lines = [l for l in r.stdout.splitlines() if l.startswith("process")]
            return lines[0] if lines else "no normal form : " + r.stderr[-120:]

        for options in ([], ["-ftz", "1"], ["-double"], ["-double", "-ftz", "1"]):
            for name, code in STILL.items():
                line = norm(code, options)
                verdict("samp [" in line and "moves" not in line, f"{name} {options} is still : {line[-60:]}")
            for name, code in {**MOVING, **(MOVING_DOUBLE if "-double" in options else {})}.items():
                line = norm(code, options)
                verdict("moves" in line or "overflow" in line, f"{name} {options} moves : {line[-60:]}")
        bounds = re.search(r"samp \[(\S+), (\S+)\]", norm(METRO, ["-ftz", "1"]))
        verdict(bool(bounds) and float(bounds[1]) == 0 and float(bounds[2]) < 192000 * 60 / 0.12,
                "the counter of the metronome stays below its largest period")

        (tmp / "arch.cpp").write_text(MAIN)
        (tmp / "m.dsp").write_text(METRO)
        for options in ([], ["-ftz", "1"]):
            cpp, exe = tmp / "m.cpp", tmp / "m"
            for command in ([args.faust, "-lang", "cpp", *options, "-a", str(tmp / "arch.cpp"), str(tmp / "m.dsp"), "-o", str(cpp)],
                            [args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", str(cpp), "-o", str(exe)]):
                r = subprocess.run(command, capture_output=True, text=True, timeout=120)
                if r.returncode:
                    verdict(False, f"metronome {options} : {r.stderr[:300]}")
                    break
            else:
                out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60).stdout.split()
                v = [int(float(x)) for x in out]
                steps = all(b == a + 1 or 0 <= b <= a for a, b in zip(v, v[1:]))
                starts = sum(b <= a for a, b in zip(v, v[1:]))
                verdict(len(v) == 384000 and steps and starts >= 3 and max(v) < 60 * 48000 / 0.12,
                        f"metronome {options} counts : {len(v)} samples, {starts} new starts, up to {max(v)}")
    print(f"{bad} failed")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
