#!/usr/bin/env python3
"""Regression test: an affine sum keeps its exact root (LA-RACINE-DES-SOMMES-AFFINES).

The normal form distributed a number over a sum : (h - 20) / 230 became
fl(1/230) * h - fl(20/230), two numbers rounded apart. At h = 20, the default of the slider,
the code then computed -7.5e-9 in float instead of 0 : sqrt gave NaN, and the comparison
(h - 20) / 230 < 0 was true. The sum is now written 0.004347826 * (-20 + h), which is 0 at
h = 20 whatever the contraction of its operations, and a comparison of an affine sum with a
number is decided on h. Each program is compiled in float and double, with the contraction
of the C++ compiler at its most (-ffp-contract=fast) and without it (-ffp-contract=off), run
at the default of its slider, and must give its exact value there.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

SLIDER = 'h = hslider("h", 20, 20, 250, 1);\n'
PROGRAMS = {
    "the sum at its root": (SLIDER + "process = (h - 20) / 230;\n", 0.0),
    "the square root at the root": (SLIDER + "process = sqrt((h - 20) / 230);\n", 0.0),
    "the square root, divided by 232": (SLIDER + "process = sqrt((h - 20) / 232);\n", 0.0),
    "the comparison > 0 at the root": (SLIDER + "process = ((h - 20) / 230 > 0) : float;\n", 0.0),
    "the comparison < 0 at the root": (SLIDER + "process = ((h - 20) / 230 < 0) : float;\n", 0.0),
    "the comparison >= 0 at the root": (SLIDER + "process = ((h - 20) / 230 >= 0) : float;\n", 1.0),
}

HARNESS = r"""
#include <cmath>
#include <cstdio>
#include "faust/gui/meta.h"
#include "faust/gui/UI.h"
#include "faust/dsp/dsp.h"

<<includeIntrinsic>>
<<includeclass>>

// the sliders keep the default init gives them
struct NoUI : public UI {
    void openTabBox(const char*) {}
    void openHorizontalBox(const char*) {}
    void openVerticalBox(const char*) {}
    void closeBox() {}
    void addButton(const char*, FAUSTFLOAT*) {}
    void addCheckButton(const char*, FAUSTFLOAT*) {}
    void addVerticalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) {}
    void addHorizontalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) {}
    void addNumEntry(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) {}
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) {}
    void addSoundfile(const char*, const char*, Soundfile**) {}
    void declare(FAUSTFLOAT*, const char*, const char*) {}
};

int main()
{
    mydsp d;
    NoUI  ui;
    d.buildUserInterface(&ui);
    d.init(44100);
    FAUSTFLOAT out[4];
    FAUSTFLOAT* outs[1] = {out};
    d.compute(4, nullptr, outs);
    for (int i = 0; i < 4; i++) std::printf("%a\n", double(out[i]));
    return 0;
}
"""


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()

    failures = 0
    for name, (source, expected) in PROGRAMS.items():
        for precision, options, define in (("float", [], []), ("double", ["-double"], ["-DFAUSTFLOAT=double"])):
            with tempfile.TemporaryDirectory(prefix="faust-affine-root-") as temp:
                work = Path(temp)
                (work / "p.dsp").write_text(source)
                (work / "arch.cpp").write_text(HARNESS)
                r = subprocess.run([str(args.faust), *options, "-a", str(work / "arch.cpp"), str(work / "p.dsp"),
                                    "-o", str(work / "p.cpp")], capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL [{name}, {precision}]: faust failed: {r.stderr.strip()}")
                    failures += 1
                    continue
                for contraction in ("fast", "off"):
                    label = f"{name}, {precision}, -ffp-contract={contraction}"
                    exe = work / f"p-{contraction}"
                    r = subprocess.run([args.cxx, "-std=c++11", "-O2", f"-ffp-contract={contraction}", *define,
                                        "-I", str(repo / "architecture"), str(work / "p.cpp"), "-o", str(exe)],
                                       capture_output=True, text=True)
                    if r.returncode != 0:
                        print(f"FAIL [{label}]: the C++ compiler failed: {r.stderr.strip()[:400]}")
                        failures += 1
                        continue
                    r = subprocess.run([str(exe)], capture_output=True, text=True)
                    values = [float.fromhex(v) for v in r.stdout.split()]
                    if r.returncode != 0 or len(values) != 4 or any(v != expected for v in values):
                        print(f"FAIL [{label}]: output {values}, expected {expected} four times")
                        failures += 1
                        continue
                    print(f"ok   [{label}]")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
