#!/usr/bin/env python3
"""Regression test: the ocpp backend refuses the OpenMP and scheduler modes.

The OpenMP emission of ocpp was printed around the loops of -ls: it declared the
block buffers inside an 'omp single' block and used them after it, so the C++
did not compile, on every program of the impulse suite, and without a
work-sharing construct every thread would have run the whole block on the same
buffers. ocpp now refuses -omp with a message, as it refuses -sch. The cpp
backend keeps both modes, and ocpp keeps -vec, which it routes to -ls.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

PROGRAM = 'import("stdfaust.lib");\nprocess = _ : + ~ (@(7) : *(0.5)) : fi.lowpass(2, 1000);\n'

# (backend and options, expected exit code, expected text in the generated C++ or the error)
CASES = [
    (["-lang", "ocpp", "-omp"], 1, "the OpenMP (-omp) mode is not supported by the 'ocpp' backend"),
    (["-lang", "ocpp", "-omp", "-pl"], 1, "the OpenMP (-omp) mode is not supported by the 'ocpp' backend"),
    (["-lang", "ocpp", "-sch"], 1, "the scheduler (-sch) mode is not supported by the 'ocpp' backend"),
    (["-lang", "ocpp", "-vec"], 0, "virtual void compute"),
    (["-lang", "ocpp"], 0, "virtual void compute"),
    (["-lang", "cpp", "-omp"], 0, "#pragma omp"),
    (["-lang", "cpp", "-sch"], 0, "virtual void compute"),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-ocpp-parallel-") as temp:
        work = Path(temp)
        (work / "t.dsp").write_text(PROGRAM)
        for options, code, expected in CASES:
            r = subprocess.run([str(faust), *options, "t.dsp"], cwd=work, capture_output=True, text=True)
            text = r.stdout if code == 0 else r.stderr
            name = " ".join(options)
            if r.returncode != code:
                failures += 1
                print(f"FAIL {name}: exit {r.returncode}, expected {code}\n    {r.stderr.strip()[:300]}")
            elif expected not in text:
                failures += 1
                print(f"FAIL {name}: {expected!r} not in the output")
            else:
                print(f"PASS {name}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
