#!/usr/bin/env python3
"""Regression test: the values shown by the steppable diagrams (-sst), with and without clock regions.

Each program is drawn with -sst 60, compiled with -lang ocpp and run on the same input, an
impulse :
- the values of the outputs in process.svg must be those of the compiled program ;
- the values shown on a wire inside a region are the last ones computed there : a program whose
  region has one more output, the wire, must give the same values ;
- the number of runs of each region at each sample must be the expected one ;
- the diagram of the circuit of a spectral processing, in its own file, has values.
Plain recursions are compared too : the step mode did not lower their normal form and showed
1, 1, 1... for +(1) ~ _.
"""

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

N = 60
PRE = """s(c) = *(1-c) : + ~ *(c); t = (+(1) ~ _) - 1; x = sin(t*0.37) + 0.3*sin(t*2.1);
tanh = ffunction(float tanhf|tanh|tanhl (float), <math.h>, "");
"""
SPEC = "spectral(8, 2, 0, par(i, 10, s(0.5)))"
OUTPUTS = {
    "recursion": "+(1) ~ _, (_ : s(0.9) : s(0.5)), (x : (+ : tanh) ~ *(0.7))",
    "ondemand": "(t%3 == 0), x : ondemand(s(0.5))",
    "nested": "(t%2 == 0), (t%3 == 0), x : ondemand(ondemand(s(0.5)))",
    "upsampling": "3, x : upsampling(s(0.5))",
    "downsampling": "4, x : downsampling(s(0.5) : sin)",
    "a region read at some instants": "(t%5 == 0), x : ondemand(_ <: (2, _ : downsampling(_)), _@(1) :> _)",
    "a delay read by an inner region": "(t%2 == 0), x : ondemand(\\(v).(2, v@(1) : downsampling(_)))",
    "interleaved": "x, t*0.1 : interleaved(2, 1, par(i, 4, +))",
    "oneof": "int(t/7)%3, x : oneof(1, 1, (s(0.5), mem, cos))",
    "a region in a recursion": "x : + ~ (_ <: (_ > 0), _ : ondemand(*(0.5)))",
    "a selection in a recursion": "x : + ~ (_ <: (_ > 0), _ : oneof(1, 1, (*(0.5), sin)))",
    "a waveform": "(t%3 == 0) : ondemand(waveform{1, 2, 3, 4, 5} : !, _)",
    "a prefix": "(t%5 == 1), x : ondemand((7, _) : prefix)",
    "a written table": "(t%2 == 0), (t%8), x : ondemand(\\(i, v).(rwtable(8, 0.0, i, v, (i+1)%8)))",
    "a region in the generator of a table": "rdtable(16, ((t%2 == 1) : ondemand(+(1) ~ _)), t%16)",
}
SPECTRAL = {
    "spectral": f"x : {SPEC}",
    "spectral with a latency": "x : spectral(16, 4, 4, par(i, 18, s(0.5)))",
    "spectral in a selection": f"t%2, x : oneof(1, 1, ({SPEC}, s(0.3)))",
}
# program, the same one with the wires of its regions as outputs, the runs of the regions at
# each sample : the wires and the runs are read on the blocks named atan and exp
INNER = {
    "wires of ondemand": ("(t%3 == 0), x : ondemand(atan : *(2))", "(t%3 == 0), x : ondemand(atan)",
                          {"atan": lambda n: int(n % 3 == 0)}),
    "wires of upsampling": ("4, x : upsampling(s(0.5) : atan : *(2))", "4, x : upsampling(s(0.5) : atan)",
                            {"atan": lambda n: 4}),
    "wires of nested regions": ("(t%3 == 0), 2, x : ondemand(upsampling(s(0.5) : atan : *(2)))",
                                "(t%3 == 0), 2, x : ondemand(upsampling(s(0.5) : atan))",
                                {"atan": lambda n: 2 * int(n % 3 == 0)}),
    "wires of a selection": ("t%2, x : oneof(1, 1, ((s(0.5) : atan : *(2)), (exp : *(3))))",
                             "((t%2 == 0), x : ondemand(s(0.5) : atan)), ((t%2 == 1), x : ondemand(exp))",
                             {"atan": lambda n: int(n % 2 == 0), "exp": lambda n: int(n % 2 == 1)}),
    "a wire outside": ("3, x : downsampling(_) : atan", "3, x : downsampling(_) : atan", {"atan": lambda n: 1}),
}
MAIN = """#include <cstdio>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "t.cpp"
int main()
{
    static mydsp d;
    d.init(44100);
    static double i[4][%(n)d], o[8][%(n)d];
    double *in[4], *out[8];
    for (int c = 0; c < 4; c++) { in[c] = i[c]; i[c][0] = 1; }
    for (int c = 0; c < 8; c++) { out[c] = o[c]; }
    d.compute(%(n)d, in, out);
    for (int c = 0; c < d.getNumOutputs(); c++) {
        for (int k = 0; k < %(n)d; k++) { printf("%%.17g ", o[c][k]); }
        printf("\\n");
    }
}
"""
failures = 0


def verdict(name, errors, ok):
    global failures
    failures += bool(errors)
    print(f"FAIL [{name}]\n    " + "\n    ".join(errors) if errors else f"PASS [{name}]: {ok}")


def differences(shown, wanted, what):
    """the first difference of two lists of values : the diagram has 9 digits"""
    if len(shown) != len(wanted):
        return [f"{what} : {len(shown)} values, expected {len(wanted)}"]
    for n, (a, b) in enumerate(zip(shown, wanted)):
        if abs(float(a) - b) > 1e-8 * max(1, abs(b)):
            return [f"{what} : {a} at the sample {n}, expected {b:.9g}"]
    return []


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    faust = args.faust.resolve()

    with tempfile.TemporaryDirectory(prefix="faust-step-regions-") as temp:
        root, count = Path(temp), 0

        def fresh(program):
            nonlocal count
            count += 1
            work = root / str(count)
            work.mkdir()
            (work / "t.dsp").write_text(PRE + f"process = {program};\n")
            return work

        def diagram(program):
            """the contexts of the files of the steppable diagram, by file name"""
            work = fresh(program)
            r = subprocess.run([faust, "-lang", "ocpp", "-double", "-sst", str(N), "t.dsp", "-o", "t.cpp"],
                               cwd=work, capture_output=True, text=True, timeout=120)
            if r.returncode:
                raise RuntimeError(f"-sst : code {r.returncode} : {r.stderr.strip()[:200]}")
            data = {}
            for f in (work / "t-svg").glob("*.svg"):
                m = re.search(r'faust-svg-step-data">(.*?)</script>', f.read_text(), re.S)
                data[f.name] = json.loads(m.group(1))["ctx"][0]
            return data

        def compiled(program):
            work = fresh(program)
            (work / "main.cpp").write_text(MAIN % {"n": N})
            for command in ([faust, "-lang", "ocpp", "-double", "t.dsp", "-o", "t.cpp"],
                            [args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", "-DFAUSTFLOAT=double",
                             "-I", repo / "architecture", "main.cpp", "-o", "t"], ["./t"]):
                r = subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=120)
                if r.returncode:
                    raise RuntimeError(f"{Path(command[0]).name} : code {r.returncode} : {r.stderr.strip()[:200]}")
            return [[float(v) for v in line.split()] for line in r.stdout.splitlines()]

        def outputs(name, program, reference=None):
            try:
                shown, wanted = diagram(program)["process.svg"], compiled(reference or program)
            except RuntimeError as e:
                return [str(e)]
            errors = [] if len(shown["out"]) == len(wanted) else ["not the same number of outputs"]
            for c, (k, w) in enumerate(zip(shown["out"], wanted)):
                errors += differences(shown["s"][k].get("v", []), w, f"output {c}")
            return errors

        for name, program in {**OUTPUTS, **SPECTRAL}.items():
            verdict(name, outputs(name, program), "the outputs are those of the compiled program")

        for name, (program, wires, runs) in INNER.items():
            try:
                shown, wanted = diagram(program)["process.svg"], compiled(wires)
                errors = []
                for (block, expected), w in zip(runs.items(), wanted):
                    slot = next((s for s in shown["s"] if s["d"] == block), {})
                    errors += differences(slot.get("v", []), w, block)
                    r = shown["r"][slot["r"]] if "r" in slot else [1] * N
                    if r != [expected(n) for n in range(N)]:
                        errors.append(f"{block} : runs {r[:12]}...")
            except RuntimeError as e:
                errors = [str(e)]
            verdict(name, errors, "the last values computed in the region, and its runs")

        try:
            # the circuit and the definitions that it uses have their own files
            inside = [c for f, c in diagram(SPECTRAL["spectral"]).items() if f != "process.svg" and c["r"]]
            errors = [] if any(any(s.get("v", [])) for c in inside for s in c["s"] if "r" in s) else ["no value"]
            if any(r != [int(n % 4 == 3) for n in range(N)] for c in inside for r in c["r"]):
                errors.append("the circuit does not run once per hop")
        except RuntimeError as e:
            errors = [str(e)]
        verdict("the circuit of spectral", errors, "it has values, and runs once per hop")

        seen = outputs("self check", OUTPUTS["ondemand"], OUTPUTS["ondemand"].replace("0.5", "0.4"))
        verdict("self check", [] if seen else ["another program is not seen"], "another program is seen")

    print("OK" if not failures else f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
