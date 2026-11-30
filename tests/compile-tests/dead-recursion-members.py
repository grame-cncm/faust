#!/usr/bin/env python3
"""Regression test: the members of a recursive group that nobody reads are removed.

The recursive groups are made minimal before the simplifications. A
simplification can then disconnect a member : the unselected branch of a
constant select2 inside a recursion stays in the group of the recursion,
read only by itself, and the backends that compile a whole group (cpp, c,
rust...) computed its states at every sample (issue #1447) :

    lp(a) = *(1 - a) : + ~ *(a);
    hp(a) = _ <: _, lp(a) : -;
    process = (+ <: select2(0, hp(0.99), lp(0.9) : lp(0.8))) ~ (@(100) : *(0.5));

The members nobody reads are collected once no simplification follows. For
each backend and each writing of the constant choice, the loop of compute
must update one state, the one of the selected high-pass.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

FILTERS = """
lp(a) = *(1 - a) : + ~ *(a);
hp(a) = _ <: _, lp(a) : -;
m = 0;
"""

CASES = {
    "select2 of 0": "process = (+ <: select2(0, hp(0.99), lp(0.9) : lp(0.8))) ~ (@(100) : *(0.5));",
    "select2 of m == 1": "process = (+ <: select2(m == 1, hp(0.99), lp(0.9) : lp(0.8))) ~ (@(100) : *(0.5));",
    "weights m == 0, m == 1": "process = (+ <: hp(0.99) * (m == 0) + (lp(0.9) : lp(0.8)) * (m == 1)) ~ (@(100) : *(0.5));",
}

# a state of a recursion is updated as fRecN[0] = ..., in every backend checked here
UPDATE = re.compile(r"\bfRec\d+\[0\]\s*=[^=]")


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--langs", nargs="+", default=["cpp", "c", "rust"])
    args = parser.parse_args()

    failures = 0
    for name, process in CASES.items():
        for lang in args.langs:
            with tempfile.TemporaryDirectory(prefix="faust-dead-members-") as temp:
                dsp = Path(temp) / "dead.dsp"
                dsp.write_text(FILTERS + process + "\n")
                r = subprocess.run([str(args.faust), "-lang", lang, str(dsp)],
                                   capture_output=True, text=True, timeout=60)
                if r.returncode != 0:
                    print(f"FAIL [{name}, {lang}]: faust failed: {r.stderr.strip()}")
                    failures += 1
                    continue
                code = r.stdout
                updates = len(UPDATE.findall(code[code.index("compute"):]))
                if updates != 1:
                    print(f"FAIL [{name}, {lang}]: {updates} state updates in compute, expected 1")
                    failures += 1
                    continue
                print(f"ok   [{name}, {lang}]")
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
