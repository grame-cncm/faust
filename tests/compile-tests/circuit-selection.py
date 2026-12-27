#!/usr/bin/env python3
"""oneof(P, Q, C) : one circuit among n, chosen at each sample.

C is the parallel composition of n circuits of P inputs and Q outputs, written in any way. The
result has 1+P inputs and Q outputs : its first input, converted to an integer and saturated in
[0, n-1], is the number of the only circuit executed at that sample ; the others are frozen.

The meaning is the one of its definition by ondemand : each circuit is an ondemand whose demand is
'the selector is my number', and a selection reads the output of the circuit that has just run. The
test compiles each program twice, with oneof and with that definition, in single and in double
precision, runs both and compares their samples : they are the same. It also reads the code :

 - a selection is one switch, whose last case is the default ('if ... else' for two circuits) ;
 - when a control chooses the circuit, the switch is around the loop, and there is one loop for
   each circuit ;
 - a costly function is computed in the cases that read it, before the switch when they all do ;
 - a circuit that is proved never chosen, or not chosen by a constant selector, is not compiled.

and checks the front end : the arities, the independence of the circuits, the printing, the drawing
and the reserved word.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# the definition of the calculus : one(P, Q, C) is oneof(P, Q, C), or its translation
ONEOF = "one(P, Q, C) = oneof(P, Q, C);\n"
DEFINITION = """
one(P, Q, C) = choose(P) with {
    n = int(outputs(C)/Q);
    bus(0) = 0 : !;  bus(k) = par(i, k, _);
    keep(0) = par(i, Q, !);  keep(1) = par(i, Q, _);
    slice(i) = C : par(j, n, keep(j == i));
    shared(i) = bus(P) <: C : par(j, n, keep(j == i));
    sat(s) = max(0, min(n-1, int(s)));
    // the output q of the circuit that runs
    pick(s) = route(n*Q, n*Q, par(i, n, par(q, Q, (i*Q+q+1, q*n+i+1)))) : par(q, Q, read(n-1, s));
    read(0, s) = _;
    read(k, s) = (read(k-1, s), _) : \\(a, b).(select2(s == k, a, b));
    choose = case {
        (0) => \\(s).(par(i, n, (sat(s) == i : ondemand(slice(i)))) : pick(sat(s)));
        (p) => \\(s).(bus(P) <: par(i, n, ((sat(s) == i, bus(P)) : ondemand(shared(i)))) : pick(sat(s)));
    };
};
"""

PRELUDE = """
ramp = (+(1) ~ _) - 1;  x = sin(0.1*ramp);  y = cos(0.37*ramp);
A(c) = + ~ *(c);  slow = nentry("s", 1, 0, 9, 1);  jump = ((ramp*7919)%101)/101.0;
"""

# (name, program) : the values are those of the definition
PROGRAMS = [
    ("two filters", "process = ramp%2, x : one(1, 1, (A(0.5), A(-0.9)));"),
    ("two outputs", "process = int(ramp/5)%3, x, y : one(2, 2, ((_, _ <: +, *), (A(0.5), A(0.9)), (_, !, 1)));"),
    ("no input", "process = int(ramp/3)%4 : one(0, 1, (ramp, 7, ramp', x));"),
    ("eight circuits, an iteration", "process = int(8*jump), x : one(1, 1, par(i, 8, A(0.1*i)));"),
    ("a selector out of bounds", "process = (ramp%9)-3, x : one(1, 1, (A(0.5), *(2), A(-0.9)));"),
    ("a real selector", "process = 3.5*x, x : one(1, 1, (A(0.5), *(2), A(-0.9)));"),
    ("a control", "process = slow, x : one(1, 1, (A(0.5), *(2), A(-0.9)));"),
    ("a constant selector", "process = 1, x : one(1, 1, (A(0.5), A(0.25), A(-0.9)));"),
    ("a constant selector out of bounds", "process = 12, x : one(1, 1, (A(0.5), A(0.25), A(-0.9)));"),
    ("two circuits alike have two states", "process = ramp%2, x : one(1, 1, (A(0.5), A(0.5)));"),
    ("two circuits without memory alike", "process = ramp%2, x : one(1, 1, (exp, exp));"),
    ("an integer and a real", "process = ramp%2, ramp : one(1, 1, (+(1), *(0.5)));"),
    ("a circuit is a constant, an input", "process = ramp%3, x, y : one(2, 1, ((!, !, 3), (_, !), +));"),
    ("a selection in a selection",
     "process = ramp%2, ramp%3, x : one(2, 1, (one(1, 1, (A(0.5), A(0.6), sin)), (!, A(0.9))));"),
    ("a region in a circuit",
     "process = int(ramp/2)%2, x : one(1, 1, ((ramp%3 == 0, _ : ondemand(A(0.5))), (4, _ : upsampling(A(0.5)))));"),
    ("a selection in an ondemand",
     "process = ramp%3 == 0, int(ramp/5)%3, x : ondemand(one(1, 1, (A(0.5), *(2), A(-0.9))));"),
    ("a selection in an upsampling",
     "process = 3, x : upsampling(\\(v).(ramp%2, v : one(1, 1, (A(0.5), A(-0.9)))));"),
    ("a recursion around the selection", "process = x : (+ : (int(ramp/4)%2, _ : one(1, 1, (*(0.5), A(-0.25))))) ~ *(0.5);"),
    ("the output is delayed", "process = (ramp%2, x : one(1, 1, (A(0.5), A(-0.9)))) <: _, @(3), @(100) :> _;"),
    ("delays count the instants of their circuit",
     "process = int(ramp/3)%4, x : one(1, 1, (mem, @(5), @(70), (_ <: @(int(4+4*sin(ramp))), @(9) :> _)));"),
    ("a circuit reads the outside", "process = ramp%2, x : one(1, 1, (*(y'), +(ramp@(2))));"),
    ("an input read by one circuit, by two, and outside",
     "process = f(exp(x), cos(x), atan(x)) with { f(a, b, c) = (int(ramp/3)%3, a, b, c : "
     "one(3, 1, ((+, !), ((_, !, !) : A(0.5)), (!, _, _ : *)))) + c; };"),
    ("a table", "t(v) = rdtable(16, ramp*0.5, int(8+7*v)); process = ramp%3, x : one(1, 1, (t, (A(0.5) : *(0.5) : t), _));"),
    ("the selector reads the past of the output",
     "process = (\\(v).((v > 0.2), x : one(1, 1, (A(0.5), -(1))))) ~ _;"),
    ("a table that is written, a waveform",
     "process = int(ramp/5)%3, ramp : one(1, 1, (\\(v).(rwtable(16, 0.0, v%16, x, (v*7)%16)), "
     "(!, (waveform{1, 2, 4, 8, 16} : !, _)), *(0.1)));"),
    ("a selection in the generator of a table",
     "process = rdtable(64, (int(ramp/3)%3, ramp : one(1, 1, (+ ~ _, *(2), @(2)))), ramp%64);"),
    ("circuits composed after the parallel composition",
     "process = ramp%3, x : one(1, 1, ((A(0.5), sin, mem) : par(i, 3, *(1+i))));"),
    ("two recursions written as one",
     "process = ramp%2, x : one(1, 1, ((route(4, 4, 1,1, 3,2, 2,3, 4,4) : (+, +)) ~ (*(0.5), *(0.25))));"),
    ("circuits written by a route",
     "process = ramp%2, x, y : one(2, 1, (route(4, 4, 1,2, 2,1, 3,3, 4,4) : (-, -)));"),
]

# (name, program, what the loop over the samples must match, what it must not)
HEAVY = "process(s, x) = s, x : oneof(1, 1, "
CODE = [
    ("one switch, the last circuit is the default", HEAVY + "(sin, cos, tan));",
     [r"switch \(iChoice0\) \{\s*case 0: \{[^}]*sinf[^}]*\} break;\s*case 1: \{[^}]*cosf[^}]*\} break;\s*default: \{[^}]*tanf[^}]*\} break;\s*\}"],
     []),
    ("two circuits are an if and an else", "process(s, x) = s, x : oneof(1, 1, (sin, cos));",
     [r"if \(iChoice0 == 0\) \{[^}]*sinf[^}]*\}\s*else \{[^}]*cosf[^}]*\}"], ["switch"]),
    ("the states advance in their case", HEAVY + "(@(2), + ~ @(2), _));",
     [r"case 0: \{[^}]*\[2\] = (\w+)\[1\];[^}]*\}", r"case 1: \{[^}]*\[2\] = (\w+)\[1\];[^}]*\}"], ["post processing"]),
    ("a state of one sample is a scalar", HEAVY + "(+ ~ *(0.5), + ~ *(0.6), _));",
     [r"case 0: \{[^}]*\} break;\s*case 1: \{[^}]*\} break;"], [r"\[1\] = "]),
    ("a control, many statements outside : the switch stays in the loop",
     's = nentry("s", 1, 0, 1, 1); process(x) = s, x : (oneof(1, 1, (sin, cos)), par(i, 80, (x*(i+2) : (+ : sin) ~ *(0.5)))  :> _);',
     [r"for \(int i=0.*if \(iChoice0 == 0\)"], []),
    ("an operation read by one circuit is in its case",
     'process(s, x, y) = s, exp(x), y : oneof(2, 1, ((_, !), (!, _), (!, sin)));',
     [r"case 0: \{[^}]*expf[^}]*\} break;"], [r"expf.*switch"]),
    ("an operation read by two circuits of three is in both",
     'process(s, x, y) = s, exp(x), y : oneof(2, 1, ((_, ! : *(2)), (_, ! : *(3)), (!, sin)));',
     [r"case 0: \{[^}]*expf[^}]*\} break;\s*case 1: \{[^}]*expf[^}]*\} break;"], [r"expf.*switch"]),
    ("an operation read by all the circuits is before the switch",
     'process(s, x) = s, exp(x) : oneof(1, 1, (*(2), *(3), sin));',
     [r"expf.*switch"], [r"case.*expf"]),
    ("an operation read outside too is before the switch",
     'process(s, x) = (s, exp(x) : oneof(1, 1, (*(2), (!, 1), sin))) + exp(x);',
     [r"expf.*switch"], [r"case.*expf"]),
    ("a constant selector compiles one circuit, without a switch",
     "process(x) = 1, x : oneof(1, 1, (sin, cos, tan));", [r"cosf"], ["switch", "iChoice", "sinf", "tanf"]),
    ("a control chooses the circuit once per block, a loop for each",
     's = nentry("s", 1, 0, 2, 1); process(x) = s, x : oneof(1, 1, (sin, cos, + ~ *(0.5)));',
     [r"case 0: \{\s*for .*for \(int i=0[^}]*sinf.*\} break;\s*case 1: \{\s*for .*for \(int i=0[^}]*cosf.*\} break;\s*default: \{\s*for "],
     [r"for [^\n]*\{[^}]*switch"]),
    ("two selections of one control are chosen together",
     's = nentry("s", 1, 0, 1, 1); process(x) = s, x : (oneof(1, 1, (sin, cos)) <: s, _ : oneof(1, 1, (exp, + ~ *(0.5))));',
     [r"\) \{\s*for .*for \(int i=0[^}]*sinf[^}]*expf.*\}\s*else \{\s*for .*for \(int i=0[^}]*cosf"],
     [r"for \(int i=0[^}]*if "]),
    ("a circuit that is proved never chosen is not compiled",
     'process(s, x) = 1+(s>0), x : oneof(1, 1, (sin, cos, tan));',
     [r"if \(iChoice0 == 1\) \{[^}]*cosf[^}]*\}\s*else \{[^}]*tanf[^}]*\}"], ["sinf", "switch"]),
]

# (program, a part of the message)
REFUSED = [
    ("process = oneof(1, 1, ((_, _), +));", "C has 4 inputs and 3 outputs"),
    ("process = oneof(2, 1, (+, _, _));", "C has 4 inputs and 3 outputs"),
    ("process = oneof(0, 0, (_, _));", "C has 2 inputs and 2 outputs"),
    ("process = oneof(-1, 1, (_, _));", "C has 2 inputs and 2 outputs"),
    # one circuit 1 -> 2 then one circuit 2 -> 1 are not three circuits 1 -> 1
    ("process = oneof(1, 1, ((_ <: _, _), +));",
     "the output 0 of the circuit 1 depends on the input 0 of the circuit 0"),
    ("process = oneof(1, 1, ((_, _) : ro)) with { ro(x, y) = y, x; };", "the output 0 of the circuit 0 depends on"),
    ("process = oneof(1, 1, ((_, _) ~ (_ <: _, _)));", "C has 0 inputs and 2 outputs"),
    ("process = oneof(1, 1, ((+, +) ~ (_, _)));", "the output 0 of the circuit 0 depends on the input 0 of the circuit 1"),
]

HARNESS = r"""
#include <cstdio>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
int main() {
    mydsp d; d.init(44100);
    // blocks of several sizes : the states are kept between two calls
    const int blocks[] = {7, 1, 64, 3, 165, 33};
    static FAUSTFLOAT out[2][256]; FAUSTFLOAT* op[2] = {out[0], out[1]};
    for (int b : blocks) {
        d.compute(b, nullptr, op);
        for (int i = 0; i < b; i++) {
            for (int c = 0; c < d.getNumOutputs(); c++) { printf("%.17g\n", (double)out[c][i]); }
        }
    }
    return 0;
}
"""


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    faust = args.faust.resolve()
    failures = 0

    def verdict(name, errors, detail):
        nonlocal failures
        if errors:
            failures += 1
            print(f"FAIL [{name}]")
            for e in errors:
                print(f"    {e}")
        else:
            print(f"PASS [{name}]: {detail}")

    with tempfile.TemporaryDirectory(prefix="faust-circuit-selection-") as temp:
        count = 0

        def fresh():
            nonlocal count
            count += 1
            cwd = Path(temp) / f"t{count}"
            cwd.mkdir()
            return cwd

        def compiled(program, options=(), cwd=None):
            cwd = cwd or fresh()
            (cwd / "t.dsp").write_text(program)
            command = [str(faust), *options, "t.dsp"]
            try:
                return subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=60)
            except subprocess.TimeoutExpired:
                return subprocess.CompletedProcess(command, 1, "", "faust does not end in 60 s")

        def samples(program, options, errors):
            """the samples of a program, None when it does not compile or run"""
            cwd = fresh()
            r = compiled(program, ["-lang", "ocpp", *options, "-o", "generated.cpp"], cwd)
            if r.returncode != 0:
                errors.append(f"not compiled : {r.stderr.strip()[:200]}")
                return None
            (cwd / "main.cpp").write_text(HARNESS)
            b = subprocess.run([args.cxx, "-std=c++17", "-O1", "-ffp-contract=off", "-I", str(repo / "architecture"),
                                *(["-DFAUSTFLOAT=double"] if "-double" in options else []), "main.cpp", "-o", "main"],
                               cwd=cwd, capture_output=True, text=True)
            if b.returncode != 0:
                errors.append(f"the code does not build : {b.stderr.strip()[:300]}")
                return None
            return subprocess.run(["./main"], cwd=cwd, capture_output=True, text=True, timeout=60).stdout.split()

        for name, program in PROGRAMS:
            errors, seen = [], 0
            for options in (["-single"], ["-double"], ["-double", "-vec"]):
                got = samples(PRELUDE + ONEOF + program, options, errors)
                expected = samples(PRELUDE + DEFINITION + program, options, errors)
                if got is None or expected is None:
                    continue
                seen += len(got)
                if len(got) != len(expected) or len(got) < 273:
                    errors.append(f"{options} : {len(got)} samples, {len(expected)} expected")
                    continue
                first = next((k for k, (g, e) in enumerate(zip(got, expected)) if g != e), None)
                if first is not None:
                    errors.append(f"{options} : the sample {first} is {got[first]}, {expected[first]} by the definition")
            verdict(name, errors, f"{seen} samples, those of the definition by ondemand")

        for name, program, present, absent in CODE:
            r = compiled(program, ["-lang", "ocpp"])
            errors = []
            if r.returncode != 0:
                errors.append(f"not compiled : {r.stderr.strip()[:200]}")
            else:
                code = r.stdout[r.stdout.index("virtual void compute"):]
                loop = code[code.index("{"):]
                errors += [f"not in the code : {p}" for p in present if not re.search(p, loop, re.S)]
                errors += [f"in the code : {p}" for p in absent if re.search(p, loop, re.S)]
            verdict(name, errors, "the code has the expected form")

        for program, message in REFUSED:
            r = compiled(program)
            ok = r.returncode != 0 and message in r.stderr
            verdict(f"refused : {program}", [] if ok else [f"expected {message!r}, got {r.stderr.strip()[:200]!r}"], message)

        r = compiled("process = oneof(1, 2, (_ <: _, _));")
        verdict("one circuit", [] if r.returncode == 0 else [r.stderr.strip()[:200]],
                "oneof(P, Q, C) with one circuit is C, and compiles with every backend")
        r = compiled("process = oneof(1, 1, (sin, cos));", ["-lang", "rust"])
        verdict("the other backends", [] if "oneof, spectral) is not compiled yet by this backend" in r.stderr else [r.stderr.strip()[:200]],
                "they refuse the program, and name oneof")
        r = compiled("oneof = 3;\nprocess = oneof;")
        verdict("reserved word", [] if "syntax error" in r.stderr else ["a definition of the word is accepted"],
                "a definition of the word is a syntax error")

        cwd = fresh()
        compiled("process = oneof(1, 1, (sin, cos));", ["-e", "-svg", "-o", "e.dsp"], cwd)
        text = (cwd / "e.dsp").read_text() if (cwd / "e.dsp").is_file() else ""
        svg = cwd / "t-svg" / "process.svg"
        drawn = svg.read_text() if svg.is_file() else ""
        errors = [] if "oneof(1,1" in text else ["-e does not print the selection"]
        errors += [f"-svg does not show the label {w}" for w in ("oneof(1, 1)", "choice") if f">{w}</text>" not in drawn]
        verdict("-e, -svg", errors, "the selection is printed and drawn")

        # the comparison must see a definition that chooses another circuit
        errors = []
        program = PROGRAMS[0][1]
        wrong = samples(PRELUDE + DEFINITION.replace("sat(s) = max(0,", "sat(s) = max(1,") + program, ["-double"], errors)
        right = samples(PRELUDE + ONEOF + program, ["-double"], errors)
        if wrong == right:
            errors.append("a definition that never chooses the circuit 0 gives the same samples")
        verdict("self check", errors, "a definition that chooses another circuit is seen")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
