#!/usr/bin/env python3
"""Regression test: the bargraphs of the same name are in a group of that name.

par(i, n, meter) gives n bargraphs of the same name in the same group. They had the same
path: in the JSON of the wasm backend they had the same index, so only one of them could
be read. The compiler puts them in a group of their name (horizontal for vertical bars,
vertical for horizontal ones), named 1, 2, 3... in the order of the inputs their signals
depend on: {} < {1} < {1,2} < {2} < {2,3}, then of their labels (groupBargraphs, uitree.cpp).

The test checks:
- the interface, by its JSON, for 1, 2 and 12 bargraphs, with metadata, without a name, in
  different groups, on the same signal, with the two kinds together;
- in the JSON of the wasm backend, an index per bargraph;
- the order, by running C++ programs: input k receives the value k; the channels are mixed,
  crossed or multiplied after the meter, crossed before it, the meter being beside the
  signal, across it, in a loop, or in a loop shared by the channels; then signals of
  several inputs;
- bargraphs of the same inputs: all there, each once, in the order of the metadata of their
  labels if they have some;
- the numbers skipped when the program has a group of that name with a widget 1, 2...;
- a bargraph met in two contexts on the same signal is one bargraph (examples/analysis/FFT.dsp).
"""

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ATTACHED = '_ <: attach(_, {}bargraph("toto{}", -100, 100))'

ARCH = r"""
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <vector>
#ifndef FAUSTFLOAT
#define FAUSTFLOAT float
#endif
struct Meta { void declare(const char*, const char*) {} };
struct UI {
    std::vector<FAUSTFLOAT*> bars;
    void openTabBox(const char*) {}
    void openHorizontalBox(const char*) {}
    void openVerticalBox(const char*) {}
    void closeBox() {}
    void addHorizontalBargraph(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT) { bars.push_back(z); }
    void addVerticalBargraph(const char*, FAUSTFLOAT* z, FAUSTFLOAT, FAUSTFLOAT) { bars.push_back(z); }
    void declare(FAUSTFLOAT*, const char*, const char*) {}
};
struct dsp { virtual ~dsp() {} };
<<includeIntrinsic>>
<<includeclass>>
int main()
{
    mydsp d;
    UI    ui;
    d.init(48000);
    d.buildUserInterface(&ui);
    const int                            count = 256;
    std::vector<std::vector<FAUSTFLOAT>> in(d.getNumInputs()), out(d.getNumOutputs());
    std::vector<FAUSTFLOAT*>             ins, outs;
    for (size_t c = 0; c < in.size(); c++) {
        in[c].assign(count, FAUSTFLOAT(c + 1));
        ins.push_back(in[c].data());
    }
    for (auto& o : out) {
        o.resize(count);
        outs.push_back(o.data());
    }
    for (int i = 0; i < 20; i++) d.compute(count, ins.data(), outs.data());
    for (FAUSTFLOAT* z : ui.bars) printf("%.6g\n", double(*z));
}
"""

METERS = {
    "beside": '_ <: attach(_, hbargraph("toto", -100, 100))',
    "across": '_ : + ~ *(0.5) : hbargraph("toto", -100, 100)',
    "in a loop": '+ ~ (*(0.5) : hbargraph("toto", -100, 100))',
    "in two loops": '+ ~ (*(0.25) : (+ ~ (*(0.25) : hbargraph("toto", -100, 100))))',
}
MIXES = {
    "apart": "par(i, 8, m)",
    "sum": "par(i, 8, m) :> _",
    "stereo": "par(i, 8, m) :> _, _",
    "crossed after": "par(i, 8, m) : route(8, 8, par(i, 8, (i + 1, 8 - i)))",
    "crossed before": "route(8, 8, par(i, 8, (i + 1, 8 - i))) : par(i, 8, m)",
    "product": "par(i, 8, m) : prod(i, 8, _)",
    "differences": "par(i, 8, m) : par(i, 4, -) :> _",
    "weights": "par(i, 8, m) : par(i, 8, *(1.0 / (i + 1))) :> _",
}
B = 'b = _ <: attach(_, hbargraph("toto", -1000, 1000));\n'
# (name, program, the values expected, in order or not)
VALUES = [
    # the signals of {1}, {1,2}, {2,3}, {3}, written in another order ; input k is k
    ("several inputs", B + "process = _, _, _ <: ((!, !, *(100)), (!, _, _ : + : *(10)), (_, _, ! : +), (_, !, !)) : par(i, 4, b) :> _;", [1, 3, 50, 300], True),
    ("no input first", B + "process = _, 7 : route(2, 2, (1, 1), (2, 2)) : b, b :> _;", [7, 1], True),
    # one loop, in which each channel only depends on itself
    ("shared loop", B + "process = (route(8, 4, par(i, 4, ((i + 1, i + 1), (i + 5, i + 1)))) ~ par(i, 4, *(0.5))) : route(4, 4, par(i, 4, (i + 1, 4 - i))) : par(i, 4, b) :> _;", [2, 4, 6, 8], True),
    # attach(x, y) has the value of x : the total does not make channel 3 depend on the others
    ("total attached to a channel", B + 'process = _, _, _ <: (_, _, _), (+, _ : + : hbargraph("Total", 0, 100)) : _, _, attach : par(i, 3, b);', [6, 1, 2, 3], True),
    ("same input, labels in order", 'b(i) = _ <: attach(_, hbargraph("[%2i]toto", -1000, 1000)); process = _ <: par(i, 12, *(i + 1) : b(i)) :> _;', list(range(1, 13)), True),
    ("same input", B + "process = _ <: par(i, 8, *(i + 1) : b) :> _;", [1, 2, 3, 4, 5, 6, 7, 8], False),
]
OPTIONS = [["-lang", "cpp"], ["-lang", "cpp", "-vec"], ["-lang", "ocpp"], ["-lang", "cpp", "-double", "-ss", "3"]]


def bars(kind, count, label=""):
    return "process = par(i, %d, %s);" % (count, ATTACHED.format(kind, label))


def group(kind, name, *items):
    return [kind, name, list(items)]


# (name, program, the interface expected in the root group: [type, label, items] or [type, label])
INTERFACES = [
    ("alone", bars("v", 1), [["vbargraph", "toto"]]),
    ("two vertical", bars("v", 2), [group("hgroup", "toto", ["vbargraph", "1"], ["vbargraph", "2"])]),
    ("twelve horizontal", bars("h", 12), [group("vgroup", "toto", *[["hbargraph", f"{k}"] for k in range(1, 13)])]),
    ("same signal", 'process = _ <: attach(_, vbargraph("toto", 0, 1)), attach(_, vbargraph("toto", 0, 1));', [["vbargraph", "toto"]]),
    ("two groups", 'm(b) = _ <: attach(_, b); process = m(vgroup("a", vbargraph("t", 0, 1))), m(vgroup("b", vbargraph("t", 0, 1)));',
     [group("vgroup", "a", ["vbargraph", "t"]), group("vgroup", "b", ["vbargraph", "t"])]),
    ("two kinds", 'm(b) = _ <: attach(_, b); process = m(vbargraph("t", 0, 1)), m(hbargraph("t", 0, 2)), m(vbargraph("t", 0, 3));',
     [group("hgroup", "t", ["vbargraph", "1"], ["hbargraph", "2"], ["vbargraph", "3"])]),
    ("two names", 'm(b) = _ <: attach(_, b); process = par(i, 2, m(vbargraph("b", 0, 1)) : m(abs : vbargraph("a", 0, 1)));',
     [group("hgroup", "a", ["vbargraph", "1"], ["vbargraph", "2"]), group("hgroup", "b", ["vbargraph", "1"], ["vbargraph", "2"])]),
    ("a group of that name with a bargraph 1", 'm(b) = _ <: attach(_, b); process = par(i, 2, m(vbargraph("t", 0, 1))), m(vbargraph("v:t/1", 0, 1));',
     [group("vgroup", "t", ["vbargraph", "1"]), group("hgroup", "t", ["vbargraph", "2"], ["vbargraph", "3"])]),
    ("a group of that name with a slider 2", 'm(b) = _ <: attach(_, b); process = par(i, 3, m(vbargraph("t", 0, 1)) : *(hslider("h:[1]t/[5]2[unit:x]", 0, 0, 1, 0.1)));',
     [group("hgroup", "t", ["hslider", "2"]), group("hgroup", "t", ["vbargraph", "1"], ["vbargraph", "3"], ["vbargraph", "4"])]),
    ("order of the labels", 'm(b) = _ <: attach(_, b); process = m(vbargraph("[2]x", 0, 1)), m(vbargraph("[1]x", 0, 1));',
     [group("hgroup", "x", ["vbargraph", "1"], ["vbargraph", "2"])]),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()
    failures = []
    checks = 0

    def check(ok, what):
        nonlocal checks
        checks += 1
        if not ok:
            failures.append(what)
            print("FAIL", what)

    with tempfile.TemporaryDirectory(prefix="faust-bargraphs-") as temp:
        work = Path(temp)

        def run(*command):
            return subprocess.run([str(c) for c in command], cwd=work, capture_output=True, text=True, timeout=120)

        def interface(program, *options):
            (work / "t.dsp").write_text(program + "\n")
            r = run(faust, "-json", *options, "-o", "t.out", "t.dsp")
            if r.returncode:
                raise SystemExit(f"NOT A VERDICT : {program}\n{r.stderr}")
            return json.loads((work / "t.dsp.json").read_text())["ui"][0]["items"], r.stderr

        def shape(items):
            return [[i["type"], i["label"], shape(i["items"])] if "items" in i else [i["type"], i["label"]] for i in items]

        def leaves(items):
            return [x for i in items for x in (leaves(i["items"]) if "items" in i else [i])]

        for name, program, expected in INTERFACES:
            for lang in ("cpp", "ocpp", "c"):
                items, _ = interface(program, "-lang", lang)
                found = shape(items)
                check(found == expected, f"interface, {name}, {lang} : {found}")
                paths = [i["address"] for i in leaves(items)]
                check(len(set(paths)) == len(paths), f"paths, {name}, {lang} : {paths}")

        # the metadata stay those of the program, and nothing is added
        items, _ = interface(bars("v", 2, "[unit:dB][style:led]"), "-lang", "cpp")
        for i in leaves(items):
            metadata = sorted(tuple(*m.items()) for m in i["meta"])
            check(metadata == [("style", "led"), ("unit", "dB")], f"metadata : {metadata}")

        # without a name : a unique one each, as before
        items, _ = interface('process = par(i, 3, _ <: attach(_, vbargraph("", 0, 1)));', "-lang", "cpp")
        check(shape(items) == [["vbargraph", f"vbargraph{k}"] for k in range(3)], f"without a name : {shape(items)}")

        # wasm : each bargraph has its place in the memory
        (work / "t.dsp").write_text(bars("h", 4) + "\n")
        r = run(faust, "-lang", "wasm", "-o", "t.wasm", "t.dsp")
        items = json.loads((work / "t.json").read_text())["ui"][0]["items"]
        places = [i["index"] for i in leaves(items)]
        check(len(set(places)) == 4 and min(places) >= 0, f"wasm : {places}")
        check("already used" not in r.stderr, f"wasm : {r.stderr}")

        # one signal, met in two contexts : one bargraph
        fft = repo / "examples/analysis/FFT.dsp"
        r = run(faust, "-lang", "cpp", "-I", os.environ.get("FAUST_LIB_PATH", repo / "libraries"), fft)
        check(r.returncode == 0 and r.stdout.count('addHorizontalBargraph("Measured') == 1, "FFT.dsp : one bargraph")

        # the order
        (work / "arch.cpp").write_text(ARCH)
        def bargraph_values(program, options):
            (work / "t.dsp").write_text(program)
            r = run(faust, *options, "-a", "arch.cpp", "-o", "t.cpp", "t.dsp")
            if r.returncode == 0:
                r = run(os.environ.get("CXX", "c++"), "-std=c++17", "-O1", "-w", "-ffp-contract=off", "-o", "t", "t.cpp")
            if r.returncode:
                raise SystemExit(f"NOT A VERDICT : {program}\n{r.stderr[:600]}")
            return [float(v) for v in run("./t").stdout.split()]

        for name, program, expected, ordered in VALUES:
            for options in OPTIONS:
                values = bargraph_values(program, options)
                found = values if ordered else sorted(values)
                right = len(found) == len(expected) and all(abs(f - e) < 1e-3 * e for f, e in zip(found, expected))
                check(right, f"values, {name}, {' '.join(options)} : {values}")

        for where, meter in METERS.items():
            for mix, process in MIXES.items():
                for options in OPTIONS:
                    what = f"order, meter {where}, {mix}, {' '.join(options)}"
                    values = bargraph_values(f"m = {meter};\nprocess = {process};\n", options)
                    # the signal of input k is k times that of the first one
                    right = len(values) == 8 and values[0] > 0 and all(
                        abs(v / values[0] - (k + 1)) < 1e-3 for k, v in enumerate(values))
                    check(right, f"{what} : {values}")

    print(f"{checks} checks, {len(failures)} failed")
    return 1 if failures or checks < 100 else 0


if __name__ == "__main__":
    sys.exit(main())
