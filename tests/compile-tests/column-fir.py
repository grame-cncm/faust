#!/usr/bin/env python3
"""The FIR to compute by columns, found and its loop partitioned (-lang ocpp -fircol).

The option names in the code the longest FIR that may be computed several outputs at once, the
number of nodes of the loop before and after it, and the values that pass from the first part to
the last in a buffer ; or it says what refuses the longest FIR of the program.

1. The choice : each program below gives the report written with it, in single and double precision.
2. The code : without its report, the code is the one compiled without the option.
"""

import argparse
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile

HEAD = """
pole(a) = + ~ *(a);
"""


def fir(n, seed=1, delay=0):
    """a FIR of n distinct coefficients, the first one at the given delay"""
    r = random.Random(seed)
    cs = r.sample(range(1, 2**20), n)
    return "(_ <: " + ", ".join(f"(@({i + delay}) : *({c / 2**20!r}))" for i, c in enumerate(cs)) + " :> _)"


def symmetric(n):
    r = random.Random(3)
    half = r.sample(range(1, 2**20), (n + 1) // 2)
    cs = [half[min(i, n - 1 - i)] for i in range(n)]
    return "(_ <: " + ", ".join(f"(@({i}) : *({c / 2**20!r}))" for i, c in enumerate(cs)) + " :> _)"


ADMITTED = r"FIR of {} coefficients over {} samples, \d+ nodes before, {} after, {}$"
REFUSED = r"none, FIR of {} coefficients over {} samples : {}"

# name : the program, the report
PROGRAMS = {
    # the filter alone : nothing after it, no buffer
    "input": (f"process = {fir(128)};", ADMITTED.format(128, 128, 0, "0 buffers")),
    "end of the program": (f"process = pole(0.5) : {fir(128)};", ADMITTED.format(128, 128, 0, "0 buffers")),
    "between two recursions": (f"process = pole(0.5) : {fir(128)} : pole(0.25);",
                               ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "80 coefficients": (f"process = {fir(80)} : pole(0.25);", ADMITTED.format(80, 80, r"\d+", "0 buffers")),
    "odd length": (f"process = {fir(81)} : pole(0.25);", ADMITTED.format(81, 81, r"\d+", "0 buffers")),
    "equal coefficients": (f"process = pole(0.5) : {symmetric(128)} : pole(0.25);",
                           ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "no term at delay 0": (f"process = pole(0.5) : {fir(100, delay=1)} : pole(0.25);",
                           ADMITTED.format(100, 101, r"\d+", "0 buffers")),
    # the input of the filter, delayed or not, is read in its line
    "dry signal": (f"process = pole(0.5) <: {fir(128)}, @(3) : * : pole(0.25);",
                   ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    # what neither feeds the filter nor reads it goes where the fewest values need a buffer : a
    # value read after the filter is computed after it, and so is a whole bank
    "free value": (f"process = _ <: (pole(0.5) : {fir(128)}), pole(0.9) : * : pole(0.25);",
                   ADMITTED.format(128, 128, r"\d", "0 buffers")),
    "free bank": (f"ph(k) = (+(0.001 * (k + 1)) : \\(x).(x - floor(x))) ~ _;\n"
                  f"process = pole(0.5) : {fir(128)} : pole(0.25) : +(sum(k, 64, ph(k) / (k + 1)));",
                  ADMITTED.format(128, 128, r"\d{3}", "0 buffers")),
    # (the input is a product : the normal form writes the term at delay 0 of the filter as a product
    # of the sum that reads it, and the filter keeps 127 coefficients)
    "bank before": (f"ph(k) = (+(0.001 * (k + 1)) : \\(x).(x - floor(x))) ~ _;\n"
                    f"process = *(sum(k, 64, ph(k) / (k + 1))) : {fir(128)} : pole(0.25);",
                    ADMITTED.format(127, 128, r"\d", "0 buffers")),
    # an output that does not read the filter is written before it
    "another output": (f"process = _ <: (pole(0.5) : {fir(128)}), pole(0.9);",
                       ADMITTED.format(128, 128, 0, "0 buffers")),
    # a value slower than the sample needs no buffer
    "gain": (f'process = pole(0.5) : {fir(128)} : *(hslider("g", 0.5, 0, 1, 0.01)) : pole(0.25);',
             ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "the longest of two": (f"process = _ <: (pole(0.5) : {fir(90)}), (pole(0.9) : {fir(100, 2)}) : +;",
                           ADMITTED.format(100, 100, r"\d+", "0 buffers")),
    # the longest filter is refused, the next one is admitted
    "the second one": (f"process = _ <: {fir(90)}, (+ ~ ({fir(100, 2)} : *(0.001))) : +;",
                       ADMITTED.format(90, 90, r"\d+", r"\d buffers?")),
    # a value that feeds the filter stays before it, its reads after the filter need a buffer
    "shared input": (f"process = pole(0.5) <: (sin : {fir(128)}), _ : * : pole(0.25);",
                     ADMITTED.format(128, 128, r"\d", "1 buffer")),
    # the delayed reads of a signal are in the loop that writes its line
    "shared line": (f"process = pole(0.5) <: (sin : {fir(128)}), @(200), @(300) : _, + : * : pole(0.25);",
                    ADMITTED.format(128, 128, r"\d", "1 buffer")),
    # the output of the filter, read with a delay
    "delayed output": (f"process = pole(0.5) : {fir(128)} <: _, (@(500) : sin) : + : pole(0.25);",
                       ADMITTED.format(128, 128, r"\d", "0 buffers")),
    # a table written and read : its reads are in one loop
    "table": (f"process = pole(0.5) <: {fir(128)}, (rwtable(64, 0.0, idx, _, (idx + 7) % 64) <: *(2), sin) : _, * : "
              f"+ : pole(0.25) with {{ idx = (+(1) ~ _) % 64; }};",
              ADMITTED.format(128, 128, r"\d+", "0 buffers")),
    "79 coefficients": (f"process = {fir(79)} : pole(0.25);",
                        "none, the longest FIR has 79 coefficients, fewer than 80$"),
    "no filter": ("process = *(0.5);", "none, no FIR at the sample rate$"),
    "feedback loop": (f"process = + ~ ({fir(100)} : *(0.001) : sin);",
                      REFUSED.format(100, r"\d+", "its input depends on its output")),
    # a definition of the group that holds the input reads the filter : the group is whole
    "group": (f"process = (\\(a, b, x).(b * 0.1 + x, a * 0.1 + (a : {fir(100)} : *(0.001) : sin))) ~ si2 : _, _ "
              "with { si2 = _, _; };", REFUSED.format(100, r"\d+", "its input depends on its output")),
    "integers": ("process = int(_ * 100) <: " + ", ".join(f"(@({i}) : *({3 * i + 2}))" for i in range(100)) + " :> _;",
                 REFUSED.format(100, 100, "computed in integers")),
    "slow coefficient": ('process = _ <: ' + ", ".join(f'(@({i}) : *(hslider("g", 0.5, 0, 1, 0.01) + {i}))'
                                                       for i in range(100)) + " :> _;",
                         REFUSED.format(100, 100, "a coefficient is not a number")),
    "delay amount": (f"process = _ <: _, ({fir(100)} : abs : min(50) : int) : @;",
                     REFUSED.format(100, 100, "its value reaches a delay")),
    # the input, a recursive filter, reads its own line at delay 1
    "ring": ("process = pole(0.5) <: " + ", ".join(f"(@({i * 4}) : *({i * i + 0.5}))" for i in range(100)) + " :> _;",
             REFUSED.format(100, 397, "the line of its input is not dense, 100 delays read, the longest 396")),
    "too long": (f"process = pole(0.5) : {fir(1100)};",
                 REFUSED.format(1100, 1100, "the line of its input is not dense, 1099 delays read, the longest 1099")),
    "long delay of the input": (f"process = pole(0.5) <: {fir(100)}, (@(5000) : sin) : +;",
                                REFUSED.format(100, 100, "the line of its input is not dense")),
}


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args, _ = parser.parse_known_args()
    args.faust = args.faust.resolve()
    fails = []
    with tempfile.TemporaryDirectory(prefix="faust-column-fir-") as temp:
        source = Path(temp) / "program.dsp"

        def compile_(prec, *options):
            p = subprocess.run([str(args.faust), "-lang", "ocpp", prec, *options, str(source)],
                               capture_output=True, text=True)
            return p.stdout if p.returncode == 0 else f"// fircol: compilation failed, {p.stderr.strip()}"

        for name, (program, report) in PROGRAMS.items():
            source.write_text(HEAD + program + "\n")
            for prec in ("-single", "-double"):
                without, with_ = compile_(prec), compile_(prec, "-fircol")
                found = re.findall(r"// fircol: (.*)", with_)
                bare = "\n".join(l for l in with_.replace("-fircol ", "").splitlines() if "// fircol:" not in l)
                chosen = len(found) == 1 and re.match(report, found[0]) is not None
                same = bare.rstrip("\n") == without.rstrip("\n")
                print(f"{'ok  ' if chosen and same else 'FAIL'} {name}, {prec[1:]} : {'; '.join(found)}"
                      f"{'' if chosen else f' (expected : {report})'}{'' if same else ', the code changed'}")
                if not (chosen and same):
                    fails.append(f"{name}, {prec[1:]}")
    if fails:
        print(f"{len(fails)} failures : {'; '.join(fails)}")
        sys.exit(1)
    print(f"The FIR to compute by columns is the one expected in {len(PROGRAMS)} programs, two precisions.")


if __name__ == "__main__":
    main()
