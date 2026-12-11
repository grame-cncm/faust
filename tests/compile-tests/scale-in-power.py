#!/usr/bin/env python3
"""Regression test: a power of two multiplying a power is written in it (-sip, rule Échelle of
LA-RACINE-DES-SOMMES-AFFINES).

With x = 2*p - 1 written 2*(p - 0.5) around its root, the normal form writes the square of
a DPW oscillator x * x as 4 * (p - 0.5)^2, and its delay as 4 * (p - 0.5)^2' : one product
more per sample. The computation form writes the power of two back in the power when every
reading of the square is a product by it : pow(2*p - 1, 2), as before the rule of the root.
A product by a power of two is exact : the outputs of -sip and -nosip are identical, bit for
bit. Each program is compiled in float and double, -ffp-contract=off, and run 16384 samples;
the code under -sip has no product by the power of two, the code under -nosip has one, but
for the program whose square is also read without the number, which keeps it under both.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HEAD = 'import("stdfaust.lib");\n'
PROGRAMS = {
    # name : (source, the number the -nosip code multiplies by in float and in double (the
    # phase is an integer in float, a real in double), kept by -sip)
    "sawN(2) at a fixed frequency": (HEAD + 'process = os.sawN(2, hslider("f", 440, 20, 2000, 1));\n', (2.0 ** -46, 4.0), False),
    "a DPW square, modulated": (HEAD + 'p = os.phasor(1, 440 * (1 + 0.5*os.osc(3)));\nx = 2*p - 1;\nprocess = x*x - (x*x)\';\n', (2.0 ** -46, 4.0), False),
    "a DPW square written x^2": (HEAD + 'p = os.phasor(1, 440 * (1 + 0.5*os.osc(3)));\nx = 2*p - 1;\nprocess = x^2 - (x^2)\';\n', (2.0 ** -46, 4.0), False),
    "a square also read without the number": (HEAD + 'p = os.phasor(1, 440 * (1 + 0.5*os.osc(3)));\nx = 2*p - 1;\nprocess = x*x - (x*x)\', (p - 0.5)^2;\n', (2.0 ** -46, 4.0), True),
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
    static FAUSTFLOAT out0[4096], out1[4096];
    FAUSTFLOAT* outs[2] = {out0, out1};
    for (int b = 0; b < 4; b++) {
        d.compute(4096, nullptr, outs);
        for (int i = 0; i < 4096; i++) std::printf("%a %a\n", double(out0[i]), d.getNumOutputs() > 1 ? double(out1[i]) : 0.0);
    }
    return 0;
}
"""


def has_number(code, v, precision):
    """the code multiplies a parenthesis by v : its literal, as the backend prints it"""
    for m in re.finditer(r"(\d+\.\d+(?:e[-+]\d+)?)f? \* \(", code):
        x = float(m.group(1))
        if abs(x - v) <= 1e-6 * v:
            return True
    return False


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()

    failures = 0
    checks = 0
    for name, (source, number, kept) in PROGRAMS.items():
        for precision, options, define in (("float", [], []), ("double", ["-double"], ["-DFAUSTFLOAT=double"])):
            outputs = {}
            for sip in ("-sip", "-nosip"):
                with tempfile.TemporaryDirectory(prefix="faust-scale-in-power-") as temp:
                    work = Path(temp)
                    (work / "p.dsp").write_text(source)
                    (work / "arch.cpp").write_text(HARNESS)
                    r = subprocess.run([str(args.faust), sip, *options, "-a", str(work / "arch.cpp"), str(work / "p.dsp"),
                                        "-o", str(work / "p.cpp")], capture_output=True, text=True)
                    if r.returncode != 0:
                        print(f"FAIL [{name}, {precision}, {sip}]: faust failed: {r.stderr.strip()}")
                        failures += 1
                        continue
                    code = (work / "p.cpp").read_text()
                    loop = code[code.index("virtual void compute"):]
                    want = kept or sip == "-nosip"
                    checks += 1
                    v = number[0] if precision == "float" else number[1]
                    if has_number(loop, v, precision) != want:
                        print(f"FAIL [{name}, {precision}, {sip}]: the product by {v!r} is "
                              f"{'missing' if want else 'still there'}")
                        failures += 1
                    r = subprocess.run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", *define,
                                        "-I", str(repo / "architecture"), str(work / "p.cpp"), "-o", str(work / "p")],
                                       capture_output=True, text=True)
                    if r.returncode != 0:
                        print(f"FAIL [{name}, {precision}, {sip}]: c++ failed: {r.stderr.strip()[:400]}")
                        failures += 1
                        continue
                    r = subprocess.run([str(work / "p")], capture_output=True, text=True, timeout=60)
                    outputs[sip] = r.stdout
            if len(outputs) == 2:
                checks += 1
                lines = outputs["-sip"].splitlines()
                if not lines or outputs["-sip"] != outputs["-nosip"]:
                    first = next((i for i, (a, b) in enumerate(zip(lines, outputs["-nosip"].splitlines())) if a != b), None)
                    print(f"FAIL [{name}, {precision}]: -sip and -nosip differ ({len(lines)} samples, first at {first})")
                    failures += 1
                else:
                    print(f"ok   [{name}, {precision}]: {len(lines)} samples identical")
    print(f"{checks} checks, {failures} failed")
    return 1 if failures or checks == 0 else 0


if __name__ == "__main__":
    sys.exit(main())
