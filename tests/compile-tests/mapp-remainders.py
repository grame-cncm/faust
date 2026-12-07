#!/usr/bin/env python3
"""Regression test: under -mapp, fmod and remainder stay exact where they reach a decision.

-mapp writes fmod(x, y) as x - y * T(int(x / y)) and remainder(x, y) as
x - y * T(int(rint(x / y))). The quotient is a division rounded once, and the
conversion moves the result by a whole y when that rounding crosses an integer.
Written when the signals were built, the approximation reached the normal form,
which distributes the division over a sum : the read index of table2,
(x + 2) % 7 with x = +(0.1) ~ _, became 2 - 7 * int(fl(2/7) + fl(1/7) * x) + x,
and at x = 19 the integer part was 2 instead of 3, the table read one cell off.

fmod and remainder now stay nodes through the normal form, and the computing
form writes the approximation only outside the cone of the decisions (the amount
of a delay, an integer conversion, a table index, a comparison...).

Two checks, in cpp and ocpp, single and double :
- the outputs that are decisions (table reads at an index computed by fmod, int()
  of fmod and of remainder) are the same, bit for bit, with and without -mapp,
  over 3000 samples ;
- the code : an fmod or a remainder that reaches no decision is written without a
  call to fmod or remainder under -mapp, and the same operation under int() keeps its
  exact function.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

DECISIONS = """
rw(n, x) = rwtable(n, x, (x + 1) % n, 1.24 * x, (x + 2) % n);
x = +(0.1) ~ _;
z = x - 150;
process = rw(7, x), rw(10, x * 0.7), int((x + 2) % 7), int(fmod(z, 7)), int(remainder(z, 7)),
          int(remainder(x - 3, 2.5));
"""

RUNNER = """
#include <cstdio>
#include <vector>
#include <faust/dsp/dsp.h>
#include <faust/gui/meta.h>
#include <faust/gui/UI.h>
#include "generated.cpp"

int main()
{
    mydsp dsp;
    dsp.init(48000);
    const int outs = dsp.getNumOutputs(), N = 3000;
    std::vector<std::vector<FAUSTFLOAT>> buf(outs, std::vector<FAUSTFLOAT>(N));
    std::vector<FAUSTFLOAT*> ptr(outs);
    for (int o = 0; o < outs; o++) ptr[o] = buf[o].data();
    dsp.compute(N, nullptr, ptr.data());
    for (int i = 0; i < N; i++) {
        for (int o = 0; o < outs; o++) std::printf("%a ", double(buf[o][i]));
        std::printf("\\n");
    }
    return 0;
}
"""

# (name, process, the approximation expected in compute under -mapp)
CODE_CASES = [
    ("fmod, no decision", "process = fmod(os.osc(440) * 10, 3.0);", True),
    ("remainder, no decision", "process = remainder(os.osc(440) * 10, 3.0);", True),
    ("int of fmod", "process = int(fmod(os.osc(440) * 10, 3.0));", False),
    ("int of remainder", "process = int(remainder(os.osc(440) * 10, 3.0));", False),
    ("fmod by a divisor that may be 0", 'process = fmod(os.osc(440), hslider("y", 1, -1, 1, 0.1));', False),
]

CALL = re.compile(r"\b(faustfmodf?|fmodf?|std::fmod|remainderf?|std::remainder)\s*\(")


def run(cmd, cwd, timeout=300):
    return subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)


def responses(args, repo, lang, precision, mapp, work):
    opts = ["-lang", lang, "-" + precision] + (["-mapp"] if mapp else [])
    r = run([str(args.faust), *opts, "decisions.dsp", "-o", "generated.cpp"], work)
    if r.returncode != 0:
        return None, f"faust {' '.join(opts)} failed: {r.stderr.strip()}"
    (work / "runner.cpp").write_text(RUNNER)
    define = ["-DFAUSTFLOAT=double"] if precision == "double" else []
    r = run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", *define, "-I", str(repo / "architecture"),
             "runner.cpp", "-o", "runner"], work)
    if r.returncode != 0:
        return None, f"C++ compilation failed:\n{r.stderr.strip()[:2000]}"
    r = run([str(work / "runner")], work)
    if r.returncode != 0 or not r.stdout:
        return None, f"the runner failed ({r.returncode})"
    return r.stdout.splitlines(), None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--langs", nargs="+", default=["cpp", "ocpp"])
    args = parser.parse_args()

    failures = 0
    for lang in args.langs:
        for precision in ["single", "double"]:
            out = {}
            for mapp in [False, True]:
                with tempfile.TemporaryDirectory(prefix="faust-mapp-remainders-") as temp:
                    work = Path(temp)
                    (work / "decisions.dsp").write_text(DECISIONS)
                    out[mapp], err = responses(args, repo, lang, precision, mapp, work)
                    if err:
                        print(f"FAIL [decisions, {lang} {precision}{' -mapp' if mapp else ''}]: {err}")
                        failures += 1
            if out.get(False) is None or out.get(True) is None:
                continue
            bad = [i for i, (a, b) in enumerate(zip(out[False], out[True])) if a != b]
            if bad or len(out[False]) != len(out[True]):
                i = bad[0] if bad else min(len(out[False]), len(out[True]))
                print(f"FAIL [decisions, {lang} {precision}]: {len(bad)} samples differ with -mapp, first {i}")
                failures += 1
                continue
            print(f"ok   [decisions, {lang} {precision}] {len(out[False])} samples identical with -mapp")

        for name, process, approx in CODE_CASES:
            with tempfile.TemporaryDirectory(prefix="faust-mapp-remainders-") as temp:
                work = Path(temp)
                (work / "code.dsp").write_text('import("stdfaust.lib");\n' + process + "\n")
                r = run([str(args.faust), "-lang", lang, "-mapp", "code.dsp"], work, 60)
                if r.returncode != 0:
                    print(f"FAIL [{name}, {lang}]: faust failed: {r.stderr.strip()}")
                    failures += 1
                    continue
                code = r.stdout[r.stdout.index("virtual void compute"):]
                calls = len(CALL.findall(code))
                if approx and calls != 0:
                    print(f"FAIL [{name}, {lang}]: {calls} calls in compute, expected the approximation")
                    failures += 1
                elif not approx and calls == 0:
                    print(f"FAIL [{name}, {lang}]: no exact function in compute")
                    failures += 1
                else:
                    print(f"ok   [{name}, {lang}]")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
