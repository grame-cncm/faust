#!/usr/bin/env python3
"""Regression test: a function written by rules is an argument like another.

Before it binds an argument, the evaluator asks whether it is a number
(isBoxNumeric), and so does the pattern matcher before a rule on a number.
The question was answered through a2sb, which turns rules into a symbolic
box by applying them to a slot. No rule on a number matches a slot, and
recursive rules never end on one: the compilation stopped with `pattern
matching failed` or `stack overflow in eval`, although the function was
only passed, to be applied later to its real arguments.

Rules that wait for their arguments are not a number, nor is a list that
holds them: the answer needs no a2sb. Rules left unapplied in the block
diagram itself are still refused, and an expression that applies rules by
`:` still folds to its number.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def constant(value):
    return f"output0[i0] = static_cast<FAUSTFLOAT>({value});"


# (description, program, expected exit code, expected text in the generated C++ or the error)
CASES = [
    (
        "rules on numbers, given to a function of one definition",
        "D(0, j) = 1; D(1, j) = 2; f(M) = M(0, 0) + M(1, 0); process = f(D);",
        0,
        constant(3),
    ),
    (
        "one argument",
        "sel(0) = 10; sel(1) = 20; g(F) = F(0) + F(1); process = g(sel);",
        0,
        constant(30),
    ),
    (
        "recursive rules",
        "fact(0) = 1; fact(n) = n * fact(n - 1); apply(f, x) = f(x); process = apply(fact, 4);",
        0,
        constant(24),
    ),
    (
        "matched against a rule on a number, then a variable",
        "D(0) = 1; D(1) = 2; h(0) = 100; h(F) = F(1); process = h(D);",
        0,
        constant(2),
    ),
    (
        "a list of two",
        "D(0) = 1; D(1) = 2; E(0) = 3; E(1) = 4; first((a, b)) = a; second((a, b)) = b; "
        "f(L) = first(L)(0) + second(L)(1); process = f((D, E));",
        0,
        constant(5),
    ),
    (
        "a list of a number and rules",
        "D(0) = 1; D(1) = 2; first((a, b)) = a; second((a, b)) = b; "
        "f(L) = first(L) + second(L)(1); process = f((7, D));",
        0,
        constant(9),
    ),
    (
        "read in an environment",
        "e = environment { D(0) = 1; D(1) = 2; }; f(M) = M(0) + M(1); process = f(e.D);",
        0,
        constant(3),
    ),
    # what already compiled
    (
        "rules with a variable everywhere",
        "D(i, j) = i + j; D(i, 0) = i; f(M) = M(1, 2); process = f(D);",
        0,
        constant(3),
    ),
    (
        "a lambda",
        "D = \\(i, j).(i + 1); f(M) = M(0, 0) + M(1, 0); process = f(D);",
        0,
        constant(3),
    ),
    (
        "the receiver written by rules",
        "D(0, j) = 1; D(1, j) = 2; f(M, 0) = M(0, 0); f(M, n) = M(1, 0) + f(M, n - 1); process = f(D, 2);",
        0,
        constant(5),
    ),
    # an argument that applies rules by `:` is still a number : 5 : D is 2, f(2) is 10
    (
        "rules applied by a sequential composition",
        "D(0) = 1; D(n) = 2; f(2) = 10; f(k) = 20; process = f(5 : D);",
        0,
        constant(10),
    ),
    # rules on numbers have no symbolic box : left unapplied, they are still an error
    (
        "rules left unapplied",
        "D(0) = 1; D(1) = 2; process = D;",
        1,
        "pattern matching failed",
    ),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-rules-as-argument-") as temp:
        work = Path(temp)
        for description, program, code, expected in CASES:
            (work / "t.dsp").write_text(program + "\n")
            r = subprocess.run([str(faust), "t.dsp"], cwd=work, capture_output=True, text=True)
            text = r.stdout if code == 0 else r.stderr
            if r.returncode != code:
                failures += 1
                print(f"FAIL {description}: exit {r.returncode}, expected {code}\n    {r.stderr.strip()[:300]}")
            elif expected not in text:
                failures += 1
                print(f"FAIL {description}: {expected!r} not in the output")
            else:
                print(f"PASS {description}")
    print(f"{len(CASES)} programs, {failures} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
