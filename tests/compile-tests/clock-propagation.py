#!/usr/bin/env python3
"""Regression test: the propagation of ondemand, with its clocks.

The propagation carries a current clock and gives it to every circuit that counts
time. ondemand(C)(h) propagates C under the current clock extended by the cadence
h, and brings each output back with an exit Up; a cadence that is the constant 1
makes no region. The test reads the normal form (-norm), where an operation
written on another clock than the clock of the samples S shows its clock, and
checks it against the trees that the reference interpreter of the clock calculus
gives for the same programs (faust-ondemand-spec, interpreter/).

The clock rules are checked after the propagation and after the normal form:
two deliberate faults (FAUST_OPT=FAUST_CLOCK_FAULT_EXIT, FAUST_OPT=FAUST_CLOCK_FAULT_CLOCK)
check that they see a violation.

A cadence that the normal form simplifies to 1 makes no region. The demand of an
ondemand must be proved to be in [0, 1], on its type in the normal form ; a real
demand, a button, is converted to an integer by the rule of the region.

The scalar code of -lang ocpp compiles a region, by the scalar emission under -vec ;
the other backends and the OpenMP mode refuse it, with a message that names ondemand. clock-code.py runs the code.
"""

import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

# program -> its process in normal form. Each clock of a region shows its occurrence, #n :
# the application of a region to its inputs, numbered in the order of the propagation. The
# demand of each region is a comparison, an
# integer in [0, 1] that the rule of the region leaves as it is : a demand that is a real
# signal is converted, and the conversion of an audio input is long to read.
NORMAL_FORMS = [
    # the exit of a region ; an input is seen from the region without any operation
    ("process = ondemand(_)(_ > 0);", "Up(S.(IN[0]>0.0f)#1, IN[1])"),
    # a delay written in the region counts on the clock of the region
    ("process = ondemand(_')(_ > 0);", "Up(S.(IN[0]>0.0f)#1, Delay(S.(IN[0]>0.0f)#1, IN[1], 1))"),
    ("process = ondemand(@(2))(_ > 0);", "Up(S.(IN[0]>0.0f)#1, Delay(S.(IN[0]>0.0f)#1, IN[1], 2))"),
    # a recursion written in the region closes its loop on the clock of the region
    ("process = ondemand(+(1)~_)(_ > 0);", "Up(S.(IN[0]>0.0f)#1, IIR[S.(IN[0]>0.0f)#1](1; 1))"),
    ("process = ondemand(+ ~ *(0.5))(_ > 0);", "Up(S.(IN[0]>0.0f)#1, IIR[S.(IN[0]>0.0f)#1](IN[1]; 0.5f))"),
    # the taps of a FIR are gathered on the clock of their delays
    ("process = ondemand(_ <: @(1), @(2) :> _)(_ > 0);", "Up(S.(IN[0]>0.0f)#1, FIR[S.(IN[0]>0.0f)#1](IN[1]; 0.0f, 1.0f, 1.0f))"),
    # the same circuit under two clocks : two computations
    ("ramp = +(1)~_; process = ramp, ondemand(ramp)(_ > 0);", "IIR(1; 1), Up(S.(IN[0]>0.0f)#1, IIR[S.(IN[0]>0.0f)#1](1; 1))"),
    # a region in a region : the clock of the inner one derives from the clock of the outer one
    ("process = ondemand(ondemand(_)(_ > 0))(_ > 0);", "Up(S.(IN[0]>0.0f)#1, Up(S.(IN[0]>0.0f)#1.(IN[1]>0.0f)#2, IN[2]))"),
    # a constant comes out of a region as 0, then itself
    ("process = ondemand(1)(_ > 0);", "Up(S.(IN[0]>0.0f)#1, 1)"),
    # the cadence 1 is neutral : no region, no exit
    ("process = ondemand(_)(1);", "IN[0]"),
    ("process = ondemand(_')(1);", "IN[0]'"),
    # the content of a table read in a region is computed outside the region : the
    # recursion of its generator is not on the clock of the region
    ("process = ondemand(rdtable(8, +(1)~_, 3))(_ > 0);", "Up(S.(IN[0]>0.0f)#1, sigRDTbl(WRTbl2p(8, sigGen(IIR(1; 1))), 3))"),
]

# program -> the definition of its recursive group : a recursion through the boundary
THROUGH = ("process(h) = y letrec { 'y = ondemand(+(1))(h > 0, y); };", "R0 = Up(S.(IN[0]>0.0f)#1, 1+R0');")

# program -> the interval of its output : what a region brings out is united with 0
INTERVALS = [
    ("process = ondemand(1);", "[0, 1]"),
    ("process = ondemand(5);", "[0, 5]"),
    ("process = ondemand(-3);", "[-3, 0]"),
]

NOT_COMPILED = "is not compiled yet by this backend"


def run(faust, options, program, cwd, env=None):
    (cwd / "t.dsp").write_text(program)
    return subprocess.run([str(faust), *options, "t.dsp"], cwd=cwd, capture_output=True, text=True,
                          env=None if env is None else {**os.environ, **env})


def equation(text, name):
    """The right-hand side of the equation 'name = ...;' of a -norm output, and its comment"""
    lines = text.splitlines()
    for k, line in enumerate(lines):
        if line.startswith(name + " = "):
            body, _, comment = line.partition("//")
            if not comment and k > 0 and lines[k - 1].startswith("//"):
                comment = lines[k - 1][2:]  # a long equation has its comment on the line above
            return body[len(name) + 3:].strip().rstrip(";"), comment.strip()
    return None, None


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    faust = parser.parse_args().faust.resolve()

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

    with tempfile.TemporaryDirectory(prefix="faust-clock-propagation-") as temp:
        work = Path(temp)
        count = 0

        def fresh():
            nonlocal count
            count += 1
            cwd = work / f"t{count}"
            cwd.mkdir()
            return cwd

        errors = []
        for program, expected in NORMAL_FORMS:
            out = run(faust, ["-norm"], program, fresh())
            got, _ = equation(out.stdout, "process")
            if got != f"({expected})":
                errors.append(f"{program} : expected ({expected}), got {got!r} {out.stderr.strip()[:120]}")
        verdict("normal forms", errors, f"{len(NORMAL_FORMS)} programs propagated as the reference interpreter does")

        program, expected = THROUGH
        out = run(faust, ["-norm"], program, fresh())
        line = next((l for l in out.stdout.splitlines() if l.startswith("R0 = ")), "")
        verdict("recursion through the boundary",
                [] if line.split("//")[0].strip() == expected else [f"expected {expected}, got {line!r}"],
                "the state of the recursion is outside the region, its increment inside")

        errors = []
        for program, expected in INTERVALS:
            out = run(faust, ["-norm"], program, fresh())
            _, comment = equation(out.stdout, "process")
            if comment is None or expected not in comment:
                errors.append(f"{program} : expected the interval {expected}, got {comment!r}")
        verdict("intervals", errors, "the output of a region is united with 0")

        # the cadence 1 : the code of the program itself
        errors = []
        for body in ("+(1)~_", "_ <: @(1), @(2) :> _", "+ ~ *(0.5)"):
            codes = []
            for program in (f"process = {body};", f"process = ondemand({body})(1);"):
                cwd = fresh()
                r = run(faust, ["-lang", "ocpp", "-o", "t.cpp"], program, cwd)
                codes.append((cwd / "t.cpp").read_text() if r.returncode == 0 else r.stderr)
            if codes[0] != codes[1] or "class mydsp" not in codes[0]:
                errors.append(f"ondemand({body})(1) is not compiled as {body}")
        verdict("cadence 1", errors, "ondemand(C)(1) is compiled as C, the same code")

        # -lang ocpp and the backends of the FIR below compile a region (clock-code.py and
        # backend-regions.py run it) ; the others refuse it with a message that names ondemand
        errors  = []
        program = "process = ondemand(+(1)~_)(_ > 0);"
        cwd = fresh()
        r = run(faust, ["-lang", "ocpp", "-o", "t.cpp"], program, cwd)
        if r.returncode != 0 or "if (iGuard0) {" not in (cwd / "t.cpp").read_text():
            errors.append(f"-lang ocpp : expected the body of the region under its guard, got {r.stderr.strip()[:120]!r}")
        for options in (["-lang", "cpp"], ["-lang", "c"], ["-lang", "wast"]):
            r = run(faust, options, program, fresh())
            if r.returncode != 0:
                errors.append(f"{' '.join(options)} : refused, {r.stderr.strip()[:120]!r}")
        for options in (["-lang", "rust"], ["-lang", "jsfx"]):
            r = run(faust, options, program, fresh())
            if r.returncode == 0 or NOT_COMPILED not in r.stderr:
                errors.append(f"{' '.join(options)} : expected the refusal of the backend, got {r.stderr.strip()[:120]!r}")
        cwd = fresh()
        r = run(faust, ["-lang", "ocpp", "-vec", "-o", "t.cpp"], program, cwd)
        if r.returncode != 0 or "compiles the clock regions by the scalar emission" not in r.stderr:
            errors.append(f"-lang ocpp -vec : expected the scalar emission of the region, got {r.stderr.strip()[:120]!r}")
        # -lang ocpp refuses -omp itself, for any program (and -sch as well), before the regions
        for options in (["-lang", "ocpp", "-omp"],):
            r = run(faust, options, program, fresh())
            if r.returncode == 0 or "the OpenMP (-omp) mode is not supported by the 'ocpp' backend" not in r.stderr:
                errors.append(f"{' '.join(options)} : expected the refusal, got {r.stderr.strip()[:120]!r}")
        verdict("code generation", errors, "a region is compiled by -lang ocpp, by the scalar emission under -vec, refused elsewhere")

        # The clock rules are checked after the propagation and after the normal form. A
        # program cannot violate them (the propagation builds the clocks) : two deliberate
        # faults check that the rules see a violation.
        program = "process = ondemand(_')(_ > 0);"
        errors  = []
        # (after the propagation the conversion of the demand to an integer is still written)
        for fault, expected in (("FAUST_CLOCK_FAULT_EXIT", "an output of the program is on the clock S.(int(IN[0]>0))"),
                                ("FAUST_CLOCK_FAULT_CLOCK", "reads a signal of the clock S.(int(IN[0]>0)), not visible from it")):
            r = run(faust, [], program, fresh(), env={"FAUST_OPT": fault})
            if r.returncode == 0 or "clock rules (after the propagation)" not in r.stderr or expected not in r.stderr:
                errors.append(f"{fault} : expected a violation ({expected}), got {r.stderr.strip()[:160]!r}")
        r = run(faust, [], program, fresh())
        if "clock rules" in r.stderr:
            errors.append(f"without a fault : {r.stderr.strip()[:160]!r}")
        verdict("clock rules", errors, "a signal out of its region without its exit, and an exit on another clock, are refused")

        # A cadence is a signal, that every transformation rewrites : each occurrence of a
        # clock must be rewritten in the same way, or an operation is no longer on the clock
        # of its region. With a recursive cadence, a transformation that leaves a clock as
        # it was shows at once (a recursion is renamed by each rewriting). The rules are
        # checked after each pass of the normal form (FAUST_OPT=FAUST_CLOCK_STAGES).
        half   = "((1-_)~_ : !=(0))"
        errors = []
        for what, body in (("an operation on numbers, folded where it is propagated", "prefix(1,2)"),
                           ("a recursion revealed as an IIR", "+~_"),
                           ("a recursion revealed as a recursive mix", "\\(x).(x*0.1 : + ~ *(0.9))"),
                           ("a member of a recursive group that is a delay of another one",
                            "(\\(a,b,x).(b@2, a+x)) ~ (_,_) : +")):
            r = run(faust, ["-lang", "ocpp", "-o", "t.cpp"], f"process = ondemand({body}){half};", fresh(),
                    env={"FAUST_OPT": "FAUST_CLOCK_STAGES"})
            if r.returncode != 0:
                errors.append(f"{what} : {r.stderr.strip()[:200]!r}")
        verdict("clocks through the normal form", errors, "every pass keeps each operation on the clock of its region")

        # A cadence that the normal form simplifies to 1 : the region is no region, p.1 = p,
        # and its exit disappears with its clock (an exit kept on the clock p would be read
        # as the exit of p towards its own parent).
        errors = []
        for program, expected in (("process = ondemand(_')(_ <: ==);", "IN[1]'"),
                                  ("process = ondemand(ondemand(_')(_ <: ==))(_ > 0);",
                                   "Up(S.(IN[0]>0.0f)#1, Delay(S.(IN[0]>0.0f)#1, IN[2], 1))")):
            out = run(faust, ["-norm"], program, fresh())
            got, _ = equation(out.stdout, "process")
            if got != f"({expected})":
                errors.append(f"{program} : expected ({expected}), got {got!r} {out.stderr.strip()[:120]}")
        verdict("cadence simplified to 1", errors, "the exit of the region disappears with its clock")

        # interleaved(n, m, C) : the entries of a frame, Unbraid, and its exit, Braid, on the clock of
        # the frames, whose cadence is read on a phase that the rule writes
        out = run(faust, ["-norm"], "process = interleaved(1, 1, (_,_));", fresh())
        got, _ = equation(out.stdout, "process")
        phase  = next((l.split("//")[0].strip() for l in out.stdout.splitlines() if l.startswith("R0 = ")), "")
        expected = "(Braid(S.(R0==0)#1, R0; Unbraid(S.(R0==0)#1, IN[0], 0, 2),Unbraid(S.(R0==0)#1, IN[0], 1, 2)))"
        errors = []
        if got != expected or phase != "R0 = (1+R0')%2;":
            errors.append(f"expected {expected} with R0 = (1+R0')%2;, got {got!r} with {phase!r}")
        verdict("frames", errors, "the entries and the exit of a frame are on the clock of the frames")

        # Two regions of the same cadence have the same instants and two clocks : the clock of
        # a region names its place, the application of the region to its inputs. The same
        # region applied twice to the same inputs is one computation, as any expression.
        errors = []
        for program, expected in (("process = _ > 0 <: ondemand(+(1)~_), ondemand(+(2)~_);",
                                   "Up(S.(IN[0]>0.0f)#1, IIR[S.(IN[0]>0.0f)#1](1; 1)), Up(S.(IN[0]>0.0f)#2, IIR[S.(IN[0]>0.0f)#2](2; 1))"),
                                  ("D = ondemand(+(1)~_); process = _ > 0 <: D, D;",
                                   "E0, E0")):  # one signal, printed once
            out = run(faust, ["-norm"], program, fresh())
            got, _ = equation(out.stdout, "process")
            if got != f"({expected})":
                errors.append(f"{program} : expected ({expected}), got {got!r}")
        verdict("occurrences", errors, "two regions of one cadence have two clocks, one region applied twice has one")

        # (clk) : the demand of an ondemand is a signal in [0, 1], an integer or a real signal
        # that the rule of the region converts to an integer. The proof is read on the type
        # of the demand in the normal form, and the compilation fails when it fails.
        errors = []
        for demand in ('button("a")', 'hslider("h", 0, 0, 1, 1)', "_ > 0", 'button("a") != 0', "0", "0.5",
                       "_ : max(0) : min(1)", "int(_) : max(0) : min(1)", "(1-_)~_ : !=(0)", "(1-_)~_"):
            r = run(faust, ["-lang", "ocpp", "-o", "t.cpp"], f"process = ondemand(_')({demand});", fresh())
            if r.returncode != 0:
                errors.append(f"{demand} : expected a proved demand, got {r.stderr.strip()[:160]!r}")
        for demand, why in (("_", "is not proved to be in [0, 1]"), ("int(_)", "is not proved to be in [0, 1]"),
                            ('hslider("h", 0, 0, 2, 1)', "is not proved to be in [0, 1]"),
                            ("2", "it is the constant 2")):
            r = run(faust, [], f"process = ondemand(_')({demand});", fresh())
            if (r.returncode == 0 or "the demand of an 'ondemand' must be a signal in [0, 1]" not in r.stderr
                    or why not in r.stderr):
                errors.append(f"{demand} : expected a refusal ({why}), got {r.stderr.strip()[:200]!r}")
        # a real demand is converted : 1.0 is the cadence 1, that makes no region, and 0.5 is 0
        for demand, expected in (("1.0", "IN[0]'"), ("0.5", "Up(S.(0)#1, Delay(S.(0)#1, IN[0], 1))"),
                                 ('button("a")', 'Up(S.(int(float(button("a")>0.0f)))#1, '
                                                 'Delay(S.(int(float(button("a")>0.0f)))#1, IN[0], 1))')):
            out = run(faust, ["-norm"], f"process = ondemand(_')({demand});", fresh())
            got, _ = equation(out.stdout, "process")
            if got != f"({expected})":
                errors.append(f"{demand} : expected ({expected}), got {got!r}")
        verdict("demands", errors, "a demand proved to be in [0, 1] is accepted, a real one converted, any other refused")

        # the rules judge each signal once : forty recursions in a row are no longer checked
        # in a time that doubles with each one (-t : the compiler gives up after 20 seconds)
        r = run(faust, ["-lang", "ocpp", "-t", "20", "-o", "t.cpp"], f"process = ondemand(seq(i, 40, + ~ *(0.5))){half};", fresh())
        errors = [] if r.returncode == 0 else [f"returned {r.returncode} : {r.stderr.strip()[:160]!r}"]
        verdict("cost of the clock rules", errors, "forty recursions in a row are checked in less than 20 seconds")

        # a foreign function without argument counts time, and has no clock yet
        program = 'r = ffunction(int rand(), <stdlib.h>, ""); process = ondemand(r);'
        r = run(faust, [], program, fresh())
        plain = run(faust, ["-o", "t.cpp"], 'r = ffunction(int rand(), <stdlib.h>, ""); process = r;', fresh())
        errors = []
        if r.returncode == 0 or "has no argument" not in r.stderr:
            errors.append(f"in a region : expected a refusal, got {r.stderr.strip()[:120]!r}")
        if plain.returncode != 0:
            errors.append(f"outside a region : refused, {plain.stderr.strip()[:120]!r}")
        verdict("foreign function without argument", errors, "refused in a region, compiled outside")

        # the checks above must fail on a program without a region
        out = run(faust, ["-norm"], "process = _';", fresh())
        got, _ = equation(out.stdout, "process")
        r = run(faust, ["-lang", "ocpp", "-o", "t.cpp"], "process = _';", fresh())
        blind = []
        if got != "(IN[0]')":
            blind.append(f"a delay on the clock of the samples is printed {got!r}")
        if r.returncode != 0 or NOT_COMPILED in r.stderr:
            blind.append("a program without a region is refused")
        verdict("self check", blind, "a program without a region shows no clock, and compiles")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
