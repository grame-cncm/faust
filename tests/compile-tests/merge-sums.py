#!/usr/bin/env python3
"""Regression test: the additions of a merge ':>' give the code of the same additions written '+'.

A bus of many lines is one n-ary sum for the normal form, which would read a chain of M
additions M times. Written in every merge, that sum cost more than it saved:

  sharing   two recursions are one group only when their trees are the same; 'a+b : f' and
            'a,b :> f' no longer shared theirs;
  factors   the normal form of a chain puts the gains of each level in factor; the sum of all
            the terms at once does not: 186 operations became 544 in oneSourceToStereo.dsp.

Sharing: the program is compiled twice, the additions written ':>' and '+', and must give the
same code. Factors: the operations of oneSourceToStereo.dsp are counted. Time: a merge and a
sum(i, N, C) of 8192 terms must compile within the time limit. Values: the sum of a long bus
is run, in C++, against the value computed here.
"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

F = "f = + ~ (sin : *(0.5));\n"
PAIRS = {
    "sharing, 2 lines": (F + "process(a, b) = f(a+b), (a, b :> f);\n", F + "process(a, b) = f(a+b), f(a+b);\n"),
    "sharing, 3 lines": (F + "process(a, b, c) = f(a+b+c), (a, b, c :> f);\n", F + "process(a, b, c) = f(a+b+c), f(a+b+c);\n"),
}
# the program, relative to the repository, and the most operations its compute() may have :
# 186 with the chains, 544 with one sum per merge
FACTORS = ("examples/ambisonics/oneSourceToStereo.dsp", 230)
LINES = 8192
TIMEOUT = 60
# distinct non-linear terms on 200 lines, integer lines among them
BUS = "process = _ <: par(i, 200, term(i)) :> _ with { term(i) = *(0.001*(i+1)) : \\(x).(x*x + (i%3)); };\n"


def code(faust, source, options, work):
    (work / "p.dsp").write_text(source)
    r = subprocess.run([str(faust), "-t", "0", *options, "p.dsp"], cwd=work, capture_output=True, text=True, timeout=TIMEOUT)
    if r.returncode != 0:
        raise RuntimeError(f"faust failed: {r.stderr.strip()}")
    return "\n".join(l for l in r.stdout.split("\n") if not re.search(r"compile_options|Compilation options", l))


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    faust = args.faust.resolve()
    os.environ.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))

    failures = 0

    def verdict(name, error):
        nonlocal failures
        failures += bool(error)
        print(f"FAIL [{name}]: {error}" if error else f"ok   [{name}]")

    with tempfile.TemporaryDirectory(prefix="faust-merge-") as temp:
        work = Path(temp)
        for lang in ("cpp", "ocpp"):
            options = ["-lang", lang, "-double"]
            for name, (merge, plus) in PAIRS.items():
                try:
                    same = code(faust, merge, options, work) == code(faust, plus, options, work)
                    verdict(f"{name}, {lang}", "" if same else "':>' and '+' give two codes")
                except (RuntimeError, subprocess.TimeoutExpired) as e:
                    verdict(f"{name}, {lang}", str(e))
            try:
                text = code(faust, (repo / FACTORS[0]).read_text(), options, work)
                text = re.sub(r"//.*", "", text[text.index("void compute"):])
                count = len(re.findall(r" [*+/-] ", text))
                verdict(f"factors, {count} operations, {lang}", "" if 0 < count <= FACTORS[1] else f"more than {FACTORS[1]}")
            except (RuntimeError, ValueError, subprocess.TimeoutExpired) as e:
                verdict(f"factors, {lang}", str(e))
            for name, source in (
                (f"time, {LINES} lines", f"process = _ <: par(i, {LINES}, @(i) : *(1.0/(i+3))) :> _;\n"),
                (f"time, sum of {LINES}", f"process(x) = sum(i, {LINES}, x@i * (1.0/(i+3)));\n"),
            ):
                try:
                    code(faust, source, options, work)
                    verdict(f"{name}, {lang}", "")
                except (RuntimeError, subprocess.TimeoutExpired) as e:
                    verdict(f"{name}, {lang}", str(e).split("\n")[0][:200])
            try:
                (work / "bus.cpp").write_text(
                    "#include <cmath>\n#include <cstdio>\n#include <algorithm>\nusing namespace std;\n#define FAUSTFLOAT double\n"
                    "struct Meta { void declare(const char*, const char*) {} };\nstruct UI { void openVerticalBox(const char*) {} void closeBox() {} };\n"
                    "struct dsp { virtual ~dsp() {} };\n" + code(faust, BUS, options, work)
                    + "\nint main() { static mydsp d; d.init(48000); double x[64], y[64]; for (int i = 0; i < 64; i++) x[i] = 1.0 + 0.25*i;\n"
                    "  double* in[] = {x}; double* out[] = {y}; d.compute(64, in, out); for (double v : y) printf(\"%.17g\\n\", v); }\n")
                subprocess.run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", "bus.cpp", "-o", "bus"], cwd=work, check=True,
                               capture_output=True, text=True, timeout=TIMEOUT)
                got = [float(v) for v in subprocess.run(["./bus"], cwd=work, check=True, capture_output=True, text=True, timeout=TIMEOUT).stdout.split()]
                want = [sum((x*0.001*(i+1))**2 + i % 3 for i in range(200)) for x in (1.0 + 0.25*n for n in range(64))]
                far = len(got) != 64 or any(abs(g - w) > 1e-12*abs(w) for g, w in zip(got, want))
                verdict(f"values, 200 lines, {lang}", "the sum is not the expected one" if far else "")
            except (RuntimeError, subprocess.TimeoutExpired, subprocess.CalledProcessError) as e:
                verdict(f"values, 200 lines, {lang}", (getattr(e, "stderr", "") or str(e))[:400])
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
