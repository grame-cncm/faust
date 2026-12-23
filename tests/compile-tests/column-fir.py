#!/usr/bin/env python3
"""The FIR computed by columns, the loop cut around it (-lang ocpp -fircol).

The option names in the code the longest FIR computed several outputs at once, the number of nodes
of the loop before and after it, and the values that pass from the first loop to the last in a
buffer ; or it says what refuses the longest FIR of the program.

1. The choice : each program below gives the report written with it, in single and double precision.
2. A program without such a FIR : its code, without the report, is the one compiled without the option.
3. The values : a program cut gives the outputs of the code compiled without the option, up to the
   rounding, by blocks of 1 to 33 samples and of 512 in a shuffled order. --sanitize compiles the
   generated code with the address and undefined behaviour sanitizers.
"""

import argparse
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

HEAD = """
pole(a) = + ~ *(a);
p = 1 - 44.1 / fconstant(int fSamplingFreq, <math.h>);
smoo = *(1 - p) : + ~ *(p);
"""
CONTROL = 'hslider("g", 0.5, 0, 1, 0.01)'

# each code in a file of its own : they have the same names
UNIT = """
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <math.h>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
namespace {
%s
}
dsp* make_%s() { return new mydsp(); }
"""

RUNNER = r"""
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
dsp* make_without();
dsp* make_with();
struct Sliders : UI {
    std::vector<FAUSTFLOAT*> zones;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char*, FAUSTFLOAT* z) override { zones.push_back(z); }
    void addCheckButton(const char*, FAUSTFLOAT* z) override { zones.push_back(z); }
    void addVerticalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { zones.push_back(z); }
    void addHorizontalSlider(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { zones.push_back(z); }
    void addNumEntry(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { zones.push_back(z); }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
};
int main()
{
    dsp* d[2] = {make_without(), make_with()};
    Sliders ui[2];
    for (int k = 0; k < 2; k++) { d[k]->init(48000); d[k]->buildUserInterface(&ui[k]); }
    const int ins = d[0]->getNumInputs(), outs = d[0]->getNumOutputs();
    std::vector<int> blocks;
    for (int n = 1; n <= 33; n++) { for (int c = 0; c < 6; c++) blocks.push_back(n); }
    for (int c = 0; c < 4; c++) blocks.push_back(512);
    unsigned r = 1;
    auto next = [&r]() { r = r * 1664525u + 1013904223u; return r; };
    for (size_t k = blocks.size() - 1; k > 0; k--) std::swap(blocks[k], blocks[(next() >> 8) % (k + 1)]);
    double gap = 0, top = 0;
    bool   finite = true;
    long   samples = 0;
    int    q = 0;
    for (int n : blocks) {
        // arrays of the size of the block : a sanitizer sees any access beyond it
        std::vector<std::vector<FAUSTFLOAT>> x(ins, std::vector<FAUSTFLOAT>(n)), y[2];
        for (auto& v : x) for (auto& s : v) s = FAUSTFLOAT(int(next())) / FAUSTFLOAT(2147483648.0);
        // a control moves, then rests for several blocks (the settled regime)
        if (++q % 40 == 0) for (int k = 0; k < 2; k++) for (FAUSTFLOAT* z : ui[k].zones) *z = FAUSTFLOAT((q / 40) % 3) / 4;
        for (int k = 0; k < 2; k++) {
            y[k].assign(outs, std::vector<FAUSTFLOAT>(n));
            std::vector<FAUSTFLOAT*> in, out;
            for (auto& v : x) in.push_back(v.data());
            for (auto& v : y[k]) out.push_back(v.data());
            d[k]->compute(n, in.data(), out.data());
        }
        for (int c = 0; c < outs; c++) for (int i = 0; i < n; i++) {
            finite = finite && std::isfinite(double(y[0][c][i])) && std::isfinite(double(y[1][c][i]));
            gap = std::max(gap, std::fabs(double(y[0][c][i]) - double(y[1][c][i])));
            top = std::max(top, std::fabs(double(y[0][c][i])));
        }
        samples += n;
    }
    delete d[0];
    delete d[1];
    printf("%ld %g %g\n", samples, top, finite ? gap : INFINITY);
    return 0;
}
"""


def fir(n, seed=1, delay=0):
    """a FIR of n distinct coefficients, the first one at the given delay"""
    r = random.Random(seed)
    cs = r.sample(range(1, 2**20), n)
    return "(_ <: " + ", ".join(f"(@({i + delay}) : *({c / 2**20!r}))" for i, c in enumerate(cs)) + " :> _)"


def symmetric(n):
    r = random.Random(3)
    half = r.sample(range(1, 2**20), (n + 1) // 2)
    cs = [half[min(i, n - 1 - i)] for i in range(n)]
    return "(_ <: " + ", ".join(f"(@({i}) : *({c / 2**20!r}))" for i, c in enumerate(cs)) + " :> _)"


ADMITTED = r"FIR of {} coefficients over {} samples, \d+ nodes before, {} after, {}$"
REFUSED = r"none, FIR of {} coefficients over {} samples : {}"

# name : the program, the report
PROGRAMS = {
    # the filter alone : nothing after it, no buffer
    "input": (f"process = {fir(128)};", ADMITTED.format(128, 128, 0, "0 buffers")),
    "end of the program": (f"process = pole(0.5) : {fir(128)};", ADMITTED.format(128, 128, 0, "0 buffers")),
    "between two recursions": (f"process = pole(0.5) : {fir(128)} : pole(0.25);",
                               ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "80 coefficients": (f"process = {fir(80)} : pole(0.25);", ADMITTED.format(80, 80, r"\d+", "0 buffers")),
    "odd length": (f"process = {fir(81)} : pole(0.25);", ADMITTED.format(81, 81, r"\d+", "0 buffers")),
    "equal coefficients": (f"process = pole(0.5) : {symmetric(128)} : pole(0.25);",
                           ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "no term at delay 0": (f"process = pole(0.5) : {fir(100, delay=1)} : pole(0.25);",
                           ADMITTED.format(100, 101, r"\d+", "0 buffers")),
    # the input of the filter, delayed or not, is read in its line
    "dry signal": (f"process = pole(0.5) <: {fir(128)}, @(3) : * : pole(0.25);",
                   ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    # what neither feeds the filter nor reads it goes where the fewest values need a buffer : a
    # value read after the filter is computed after it, and so is a whole bank
    "free value": (f"process = _ <: (pole(0.5) : {fir(128)}), pole(0.9) : * : pole(0.25);",
                   ADMITTED.format(128, 128, r"\d", "0 buffers")),
    "free bank": (f"ph(k) = (+(0.001 * (k + 1)) : \\(x).(x - floor(x))) ~ _;\n"
                  f"process = pole(0.5) : {fir(128)} : pole(0.25) : +(sum(k, 64, ph(k) / (k + 1)));",
                  ADMITTED.format(128, 128, r"\d{3}", "0 buffers")),
    # (the input is a product : the normal form writes the term at delay 0 of the filter as a product
    # of the sum that reads it, and the filter keeps 127 coefficients)
    "bank before": (f"ph(k) = (+(0.001 * (k + 1)) : \\(x).(x - floor(x))) ~ _;\n"
                    f"process = *(sum(k, 64, ph(k) / (k + 1))) : {fir(128)} : pole(0.25);",
                    ADMITTED.format(127, 128, r"\d", "0 buffers")),
    # an output that does not read the filter is written before it
    "another output": (f"process = _ <: (pole(0.5) : {fir(128)}), pole(0.9);",
                       ADMITTED.format(128, 128, 0, "0 buffers")),
    # the last loop reads the line of the input at several delays, one of them variable
    "input read after": (f"process = pole(0.5) <: {fir(128)}, (_ <: @(1), @(40), @(int(5 + 3 * abs(_)) : max(0) : min(20)) :> _ : sin) "
                         f": * : pole(0.25);", ADMITTED.format(128, 128, r"\d+", r"\d buffers?")),
    # rings in both loops : each loop advances their index over the slice
    "rings": (f"process = (+ ~ (@(300) : *(0.5))) : {fir(128)} : (+ ~ (@(700) : *(0.5)));",
              ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    # a smoothed control on both sides : the settled regime, its two pairs of loops
    "smoothed": (f"g = {CONTROL} : smoo;\nprocess = *(g) : pole(0.5) : {fir(128)} : *(g + 1) : pole(0.25);",
                 ADMITTED.format(128, 128, r"\d+", r"\d buffers?")),
    "smoothed input": (f"process = ({CONTROL} : smoo : {fir(128)}), _ : * : pole(0.25);",
                       ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    # costly functions of a smoothed control, read on both sides : a settled block computes them once,
    # before its two loops
    "settled": (f"g = {CONTROL} : smoo;\n"
                "f(k) = sin(g * (k + 1.3)) * cos(g + k);\n"
                f"process = *(f(1)) : + ~ *(f(2) * 0.5) : {fir(128)} : *(f(3)) : + ~ *(f(1) * 0.5);",
                ADMITTED.format(128, 128, r"\d+", r"\d buffers?")),
    # a value slower than the sample needs no buffer
    "gain": (f'process = pole(0.5) : {fir(128)} : *(hslider("g", 0.5, 0, 1, 0.01)) : pole(0.25);',
             ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "the longest of two": (f"process = _ <: (pole(0.5) : {fir(90)}), (pole(0.9) : {fir(100, 2)}) : +;",
                           ADMITTED.format(100, 100, r"\d+", "0 buffers")),
    # the longest filter is refused, the next one is admitted
    "the second one": (f"process = _ <: {fir(90)}, (+ ~ ({fir(100, 2)} : *(0.001))) : +;",
                       ADMITTED.format(90, 90, r"\d+", r"\d buffers?")),
    # a value that feeds the filter stays before it, its reads after the filter need a buffer
    "shared input": (f"process = pole(0.5) <: (sin : {fir(128)}), _ : * : pole(0.25);",
                     ADMITTED.format(128, 128, r"\d", "1 buffer")),
    # the delayed reads of a signal are in the loop that writes its line
    "shared line": (f"process = pole(0.5) <: (sin : {fir(128)}), @(200), @(300) : _, + : * : pole(0.25);",
                    ADMITTED.format(128, 128, r"\d", "1 buffer")),
    # the output of the filter, read with a delay
    "delayed output": (f"process = pole(0.5) : {fir(128)} <: _, (@(500) : sin) : + : pole(0.25);",
                       ADMITTED.format(128, 128, r"\d", "0 buffers")),
    # a select2 of a selector computed at each sample : a program whose statements are conditional
    # (-lazyselect, or the primitive enable) is not cut
    "select2": (f"process = pole(0.5) <: ({fir(128)} : sin), (pole(0.9) : cos), _ : \\(a, b, c).(select2(c > 0, a, b));",
                ADMITTED.format(128, 128, r"\d+", r"\d buffers?")),
    "enable": (f"process = pole(0.5) <: ({fir(128)} : sin), (_ > 0) : enable;",
               ADMITTED.format(128, 128, r"\d+", r"\d buffers?")),
    # a table written and read : its reads are in one loop
    "table": (f"process = pole(0.5) <: {fir(128)}, (rwtable(64, 0.0, idx, _, (idx + 7) % 64) <: *(2), sin) : _, * : "
              f"+ : pole(0.25) with {{ idx = (+(1) ~ _) % 64; }};",
              ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "79 coefficients": (f"process = {fir(79)} : pole(0.25);",
                        "none, the longest FIR has 79 coefficients, fewer than 80$"),
    "no filter": ("process = *(0.5);", "none, no FIR at the sample rate$"),
    "feedback loop": (f"process = + ~ ({fir(100)} : *(0.001) : sin);",
                      REFUSED.format(100, r"\d+", "its input depends on its output")),
    # a definition of the group that holds the input reads the filter : the group is whole
    "group": (f"process = (\\(a, b, x).(b * 0.1 + x, a * 0.1 + (a : {fir(100)} : *(0.001) : sin))) ~ si2 : _, _ "
              "with { si2 = _, _; };", REFUSED.format(100, r"\d+", "its input depends on its output")),
    "integers": ("process = int(_ * 100) <: " + ", ".join(f"(@({i}) : *({3 * i + 2}))" for i in range(100)) + " :> _;",
                 REFUSED.format(100, 100, "computed in integers")),
    "slow coefficient": ('process = _ <: ' + ", ".join(f'(@({i}) : *(hslider("g", 0.5, 0, 1, 0.01) + {i}))'
                                                       for i in range(100)) + " :> _;",
                         REFUSED.format(100, 100, "a coefficient is not a number")),
    "delay amount": (f"process = _ <: _, ({fir(100)} : abs : min(50) : int) : @;",
                     REFUSED.format(100, 100, "its value reaches a delay")),
    # the input, a recursive filter, reads its own line at delay 1
    "ring": ("process = pole(0.5) <: " + ", ".join(f"(@({i * 4}) : *({i * i + 0.5}))" for i in range(100)) + " :> _;",
             REFUSED.format(100, 397, "the line of its input is not dense, 100 delays read, the longest 396")),
    "too long": (f"process = pole(0.5) : {fir(1100)};",
                 REFUSED.format(1100, 1100, "the line of its input is not dense, 1099 delays read, the longest 1099")),
    "long delay of the input": (f"process = pole(0.5) <: {fir(100)}, (@(5000) : sin) : +;",
                                REFUSED.format(100, 100, "the line of its input is not dense")),
}


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--arch", type=Path, default=repo / "architecture")
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--flags", default="", help="other options of the C++ compiler")
    parser.add_argument("--options", default="", help="other options of faust")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"] if args.sanitize else ["-O2"]
    fails, cut = [], 0
    with tempfile.TemporaryDirectory(prefix="faust-column-fir-") as temp:
        work = Path(temp)
        source = work / "program.dsp"
        (work / "runner.cpp").write_text(RUNNER)

        def compile_(prec, *options):
            p = subprocess.run([str(args.faust), "-lang", "ocpp", prec, *args.options.split(), *options, str(source)],
                               capture_output=True, text=True)
            return p.stdout if p.returncode == 0 else f"// fircol: compilation failed, {p.stderr.strip()}"

        def values(prec, without, with_):
            """what is wrong with the outputs of the two codes, their largest gap"""
            (work / "without.cpp").write_text(UNIT % (without, "without"))
            (work / "with.cpp").write_text(UNIT % (with_, "with"))
            p = subprocess.run([args.cxx, *flags, "-std=c++17", "-ffp-contract=off", *args.flags.split(),
                                f"-DFAUSTFLOAT={prec}", "-I", str(args.arch), str(work / "runner.cpp"),
                                str(work / "without.cpp"), str(work / "with.cpp"), "-o", str(work / "runner")], capture_output=True, text=True)
            if p.returncode != 0:
                return "the C++ compiler refuses the code : " + p.stderr[:600], ""
            p = subprocess.run([str(work / "runner")], capture_output=True, text=True, timeout=120)
            if p.returncode != 0:
                return "the program stops : " + p.stderr[:600], ""
            samples, top, gap = p.stdout.split()
            relative = float(gap) / max(float(top), 1e-30)
            bound = 1e-13 if prec == "double" else 1e-5
            text = f", {samples} samples, gap {relative:.1e}"
            return ("" if float(top) > 0 and relative <= bound else f"wrong outputs (tolerance {bound:g})"), text

        for name, (program, report) in PROGRAMS.items():
            source.write_text(HEAD + program + "\n")
            for prec, real in (("-single", "float"), ("-double", "double")):
                without, with_ = compile_(prec), compile_(prec, "-fircol")
                found = re.findall(r"// fircol: (.*)", with_)
                wrong, text = "", ""
                if len(found) < 1 or re.match(report, found[0]) is None:
                    wrong = f"expected : {report}"
                elif report.startswith("none"):
                    bare = "\n".join(l for l in with_.replace("-fircol ", "").splitlines() if "// fircol:" not in l)
                    if len(found) != 1 or bare.rstrip("\n") != without.rstrip("\n"):
                        wrong = "the code changed"
                elif len(found) == 2 and found[1] == "not cut, the loop has conditional statements":
                    text = " (not cut)"
                elif len(found) != 2 or not found[1].startswith("two loops") or "faustfircolumns<" not in with_:
                    wrong = "the loop is not cut"
                else:
                    cut += 1
                    wrong, text = values(real, without, with_)
                print(f"{'FAIL' if wrong else 'ok  '} {name}, {prec[1:]} : {'; '.join(found)}{text}"
                      f"{' : ' + wrong if wrong else ''}")
                if wrong:
                    fails.append(f"{name}, {prec[1:]}")
    if fails:
        print(f"{len(fails)} failures : {'; '.join(fails)}")
        sys.exit(1)
    print(f"{len(PROGRAMS)} programs in two precisions : the FIR expected, the outputs of the {cut} codes cut.")


if __name__ == "__main__":
    main()
