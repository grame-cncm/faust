#!/usr/bin/env python3
"""Regression test: nested abstractions propagate in linear time, and to the right signals.

An abstraction left in the diagram (\\(x).(body) that receives its argument by a connection)
propagates its body in an environment that binds the slot x. The memo of propagate() had the
whole environment in its key : a box in the bodies of nested abstractions was propagated again
in each of them, even when it refers to no slot, and the time was exponential in the nesting.
The environment is now reduced to the slots that occur free in the box.

Every case is written twice : with abstractions, and in an equivalent form without any (the
argument is given by an application, which the evaluator reduces). The two forms must
give the same code, with cpp and ocpp. The first two cases are deep nestings, which the
exponential propagation does not finish : they must compile within TIMEOUT seconds. The others
are shallow, and would read a wrong or an unbound slot if the reduced environment lost
one, or if two environments were taken for each other.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

TIMEOUT = 10  # a tenth of a second is expected ; the exponential form fills gigabytes in seconds

SELECTN = """
selectn(N,i) = S(N,0) with {
    S(1,offset) = _;
    S(n,offset) = S(left, offset), S(right, offset+left) : sel(i, offset+left)
        with { right = int(n/2); left = n-right; };
};
x(0) = nentry("i", 0, 0, 3, 1) : int;
x(n) = (n, 1, 2, 3 : selectn(4, x(n-1))) : int;
process = x(30);
"""

UI = """
a = hslider("a", 0.5, 0, 1, 0.01);
b = hslider("b", 0.5, 0, 1, 0.01);
"""

# name : (with abstractions, without)
CASES = {
    # the same box in the body of every abstraction and in its argument
    "chain": (
        'f(0) = button("g"); f(n) = f(n-1) : \\(z).(z * (f(n-1) + n)); process = f(60);',
        'f(0) = button("g"); f(n) = f(n-1) * (f(n-1) + n); process = f(60);'),
    # the partial application of ba.selectn, nested in its own index
    "selectn": (SELECTN + "sel(i,j,x,y) = select2(i >= j, x, y);",
                SELECTN + "sel(i,j) = select2(i >= j);"),
    # the inner bodies read the slots of the outer abstractions
    "outer-slots": (
        UI + "process = a : \\(x).(b : \\(y).(x - y : \\(z).(x * z + sin(y))));",
        UI + "f(x) = g(b) with { g(y) = h(x - y) with { h(z) = x * z + sin(y); }; }; process = f(a);"),
    # one abstraction, two arguments : its body is propagated in two environments
    "two-arguments": (
        UI + "F = \\(x).(x * x + cos(x)); process = (a : F), (b : F), (a + b : F);",
        UI + "F(x) = x * x + cos(x); process = F(a), F(b), F(a + b);"),
    # the arguments exchanged : the same slots bound to the same signals, the other way round
    "exchanged": (
        UI + "F = \\(x,y).(x - 2 * y); process = (a, b : F), (b, a : F);",
        UI + "F(x,y) = x - 2 * y; process = F(a, b), F(b, a);"),
    # an abstraction met first alone, then under another one : its slot is the older of the two
    "older-slot": (
        UI + "F = \\(y).(y * y + sin(y)); process = (a : F), (b : \\(x).((a + x : F) * x));",
        UI + "F(y) = y * y + sin(y); process = F(a), F(a + b) * b;"),
    # slots read inside recursions, where the environment is lifted
    "recursion": (
        UI + "process = a, _ : \\(x,u).(b : \\(y).(u : (+ : *(x)) ~ (*(y) : + ~ *(x))));",
        UI + "process = (+ : *(a)) ~ (*(b) : + ~ *(a));"),
    # a slot bound to a signal of the enclosing recursion
    "recursive-argument": (
        UI + "process = (+ : \\(x).((x : + ~ *(a)) + x * b)) ~ _;",
        UI + "process = (+ <: (+ ~ *(a)), *(b) :> _) ~ _;"),
    # the same box and the same environment under two group paths
    "groups": (
        UI + 'F = \\(x).(x * hslider("s", 0, 0, 1, 0.01)); '
             'process = (a : vgroup("A", F)), (a : hgroup("B", F));',
        UI + 'F(x) = x * hslider("s", 0, 0, 1, 0.01); '
             'process = (a <: vgroup("A", *(hslider("s", 0, 0, 1, 0.01)))), '
             '(a <: hgroup("B", *(hslider("s", 0, 0, 1, 0.01))));'),
    # slots inside a split, a merge and the inputs of a route
    "compositions": (
        UI + "process = a : \\(x).(b : \\(y).((x, y <: x, _, y, _ :> _, *(x)), "
             "(x, y : route(2, 2, 1,2, 2,1))));",
        UI + "process = (a, b <: a, _, b, _ :> _, *(a)), (a, b : route(2, 2, 1,2, 2,1));"),
}


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-nested-abstractions-") as temp:
        for name, forms in CASES.items():
            for lang in ("cpp", "ocpp"):
                codes, problem = [], None
                for form, dsp in zip(("abstractions", "direct"), forms):
                    # the same file name, which the code quotes, in two folders
                    work = Path(temp) / form
                    work.mkdir(exist_ok=True)
                    (work / f"{name}.dsp").write_text(dsp)
                    try:
                        r = subprocess.run([faust, "-lang", lang, f"{name}.dsp"], cwd=work,
                                           capture_output=True, text=True, timeout=TIMEOUT)
                    except subprocess.TimeoutExpired:
                        problem = f"{form} : not compiled within {TIMEOUT} s"
                        break
                    if r.returncode != 0:
                        problem = f"{form} : faust failed : {r.stderr.strip()}"
                        break
                    codes.append(r.stdout)
                if problem is None and codes[0] != codes[1]:
                    problem = "the two forms give different codes"
                print(f"{name} {lang} : {problem or 'ok'}")
                failures += problem is not None
    print("all programs passed" if failures == 0 else f"{failures} leg(s) FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
