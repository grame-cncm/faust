#!/usr/bin/env python3
"""Regression test: a soundfile sample has no assumed range.

A float or double sound file stores any value, and an architecture may fill the buffers of a
soundfile with any data (a table of lengths, offsets, control curves). The intervals gave a
sample the range [-1, 1], so that

    process = 0, 0 : soundfile("s", 1) : !, !, _ : *(0.003) : int : float;

was folded to 0 : |0.003 x| < 1 for every x of [-1, 1]. Each program is compiled in float and
double, run on a soundfile whose samples are all 1000, and must output int(0.003 * 1000) = 3.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

PROGRAMS = {
    "int of a scaled sample": 'process = 0, 0 : soundfile("s", 1) : !, !, _ : *(0.003) : int : float;\n',
    "comparison of a sample": 'process = 0, 0 : soundfile("s", 1) : !, !, _ : >(1) : *(3) : float;\n',
}
EXPECTED = 3.0

HARNESS = r"""
#include <cmath>
#include <cstdio>
#include <cstring>
#include "faust/gui/meta.h"
#include "faust/gui/UI.h"
#include "faust/dsp/dsp.h"
#include "faust/gui/Soundfile.h"

static Soundfile* defaultsound = nullptr;  // what generated code reads before a soundfile is set

<<includeIntrinsic>>
<<includeclass>>

// every part of the soundfile holds 16 frames of 1000
struct FillUI : public UI {
    Soundfile* fSound = nullptr;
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
    void addSoundfile(const char*, const char*, Soundfile** zone)
    {
        const int frames = 16;
        fSound = new Soundfile(1, frames, 1, IS_DOUBLE);
        for (int p = 0; p < MAX_SOUNDFILE_PARTS; p++) {
            fSound->fLength[p] = frames;
            fSound->fSR[p]     = 44100;
            fSound->fOffset[p] = 0;
        }
        for (int i = 0; i < frames; i++) {
            if (IS_DOUBLE) static_cast<double**>(fSound->fBuffers)[0][i] = 1000.0;
            else static_cast<float**>(fSound->fBuffers)[0][i] = 1000.0f;
        }
        *zone = fSound;
    }
    void declare(FAUSTFLOAT*, const char*, const char*) {}
};

int main()
{
    mydsp d;
    FillUI ui;
    d.buildUserInterface(&ui);
    d.init(44100);
    FAUSTFLOAT out[4];
    FAUSTFLOAT* outs[1] = {out};
    d.compute(4, nullptr, outs);
    for (int i = 0; i < 4; i++) std::printf("%g\n", double(out[i]));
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
    for name, source in PROGRAMS.items():
        for precision, options, is_double in (("float", [], "false"), ("double", ["-double"], "true")):
            label = f"{name}, {precision}"
            with tempfile.TemporaryDirectory(prefix="faust-soundfile-") as temp:
                work = Path(temp)
                (work / "p.dsp").write_text(source)
                (work / "arch.cpp").write_text(HARNESS.replace("IS_DOUBLE", is_double))
                r = subprocess.run([str(args.faust), "-t", "0", *options, "-a", str(work / "arch.cpp"),
                                    str(work / "p.dsp"), "-o", str(work / "p.cpp")], capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL [{label}]: faust failed: {r.stderr.strip()}")
                    failures += 1
                    continue
                define = ["-DFAUSTFLOAT=double"] if is_double == "true" else []
                r = subprocess.run([args.cxx, "-std=c++11", "-O1", *define, "-I", str(repo / "architecture"),
                                    str(work / "p.cpp"), "-o", str(work / "p")], capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"FAIL [{label}]: the C++ compiler failed: {r.stderr.strip()[:400]}")
                    failures += 1
                    continue
                r = subprocess.run([str(work / "p")], capture_output=True, text=True)
                values = [float(v) for v in r.stdout.split()]
                if r.returncode != 0 or len(values) != 4 or any(v != EXPECTED for v in values):
                    print(f"FAIL [{label}]: output {values}, expected {EXPECTED} four times")
                    failures += 1
                    continue
                print(f"ok   [{label}]")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
