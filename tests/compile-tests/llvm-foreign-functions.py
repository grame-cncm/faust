#!/usr/bin/env python3
"""Regression test: the foreign functions, constants and variables of the LLVM backend.

libfaust JIT-compiles a program with LLVM and links each foreign function by its
name among the symbols of the host process. The compiler used to accept any
function whose declaration named the header `<math.h>`, `<cmath>` or
`<stdlib.h>`; the program writes that header itself, so
`ffunction(int _exit(int), <stdlib.h>, "")(42)` made the host exit with code 42.
The LLVM backend now checks the name of the function: the <math.h> functions
whose parameters are all numbers (with their f and l suffixes), the POSIX Bessel
functions, abs, labs, llabs, rand, random and arc4random, the internal math
functions, and those the host registers with registerForeignFunction. A function
with a pointer parameter (frexp, modf) stays refused: a Faust argument passed to
it would be an address chosen by the program.

A foreign constant or variable is never linked to the host: the LLVM backend
made it a global of the module, initialized to 0, and a program reading
`fconstant(int myconst, <foo.h>)` silently got 0. Both are now refused, as in
the interpreter, but the sample rate (`fconstant(int fSamplingFreq, ...)`,
`ma.SR`) and the block size (`fvariable(int count, ...)`, `ma.BS`).

Each case compiles with `-lang llvm`, in single and double precision (the name
of the function follows the precision). The C++ backend, whose code its author
compiles and links, keeps accepting any foreign function, constant and variable.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def fun(single, double=None):
    """the refusal of a foreign function, by its name in single and double precision"""
    return tuple(f"calling foreign function '{n}' is not allowed" for n in (single, double or single))


def const(name):
    return (f"accessing foreign constant '{name}' is not allowed",) * 2


def var(name):
    return (f"accessing foreign variable '{name}' is not allowed",) * 2


# (program, accepted, (error in single precision, error in double precision) when refused)
CASES = [
    # functions that act on the host, whatever header the program names
    ('process = ffunction(int _exit(int), <stdlib.h>, "")(42);', False, fun("_exit")),
    ('process = ffunction(int exit(int), <stdlib.h>, "")(42);', False, fun("exit")),
    ('process = ffunction(int abort(), <math.h>, "");', False, fun("abort")),
    ('process = ffunction(int kill(int, int), <cmath>, "")(1, 9);', False, fun("kill")),
    # a pointer parameter : the int would be an address the function writes to
    ('process = ffunction(float frexpf|frexp|frexpl(float, int), <math.h>, "")(0.5, 4096);', False,
     fun("frexpf", "frexp")),
    ('process = ffunction(float modff|modf|modfl(float, int), <math.h>, "")(0.5, 4096);', False,
     fun("modff", "modf")),
    # a function the host did not register
    ('process = ffunction(float myfun(float), <math.h>, "");', False, fun("myfun")),
    # the C library functions of the list, whatever header the program names
    ('process = ffunction(float cbrtf|cbrt|cbrtl(float), <math.h>, "");', True, None),
    ('process = ffunction(float cbrtf|cbrt|cbrtl(float), <other.h>, "");', True, None),
    ('process = ffunction(float hypotf|hypot|hypotl(float, float), <cmath>, "");', True, None),
    ('process = ffunction(float ldexpf|ldexp|ldexpl(float, int), <math.h>, "");', True, None),
    ('process = ffunction(float j0(float), <math.h>, "");', True, None),
    ('process = ffunction(int arc4random(), <stdlib.h>, "");', True, None),
    ('process = ffunction(int random(), <stdlib.h>, "");', True, None),
    # an internal math function
    ('process = ffunction(int isnanf|isnan|isnanl(float), <math.h>, "");', True, None),
    # the library functions built on foreign functions
    ('import("stdfaust.lib"); process = ma.cbrt, ma.erf, ma.hypot;', True, None),
    ('import("stdfaust.lib"); process = no.rnoise;', True, None),
    # a foreign constant or variable would read 0, whatever global the host holds
    ('process = fconstant(int myconst, <foo.h>);', False, const("myconst")),
    ('process = fconstant(float M_PI, <math.h>);', False, const("M_PI")),
    ('process = fvariable(int myvar, <foo.h>);', False, var("myvar")),
    ('process = fvariable(float errno, <errno.h>);', False, var("errno")),
    # but the sample rate and the block size
    ('process = fconstant(int fSamplingFreq, <math.h>), fvariable(int count, <math.h>);', True, None),
    ('import("stdfaust.lib"); process = ma.SR, ma.BS;', True, None),
]

PRECISIONS = [("single", []), ("double", ["-double"])]

# (program, text of the generated C++)
CPP_CASES = [
    ('process = ffunction(int _exit(int), <stdlib.h>, "")(42);', "_exit(42)"),
    ('process = fconstant(int myconst, <foo.h>);', "myconst"),
    ('process = fvariable(int myvar, <foo.h>);', "myvar"),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    version = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout
    has_llvm = "DSP to LLVM IR" in version
    if not has_llvm:
        print(f"skip llvm : {faust} has no LLVM backend (the default build), only the C++ case runs")

    failures = 0
    count = 0
    with tempfile.TemporaryDirectory(prefix="faust-llvm-ffun-") as temp:
        work = Path(temp)
        for program, accepted, errors in CASES if has_llvm else []:
            (work / "t.dsp").write_text(program + "\n")
            for index, (precision, options) in enumerate(PRECISIONS):
                count += 1
                cmd = [str(faust), "-lang", "llvm", *options, "t.dsp", "-o", "t.bc"]
                r = subprocess.run(cmd, cwd=work, capture_output=True, text=True)
                label = f"{precision}: {program}"
                if accepted:
                    if r.returncode != 0:
                        failures += 1
                        print(f"FAIL {label}: refused\n    {r.stderr.strip()[:300]}")
                    else:
                        print(f"PASS {label}: accepted")
                    continue
                expected = errors[index]
                if r.returncode == 0:
                    failures += 1
                    print(f"FAIL {label}: accepted")
                elif expected not in r.stderr:
                    failures += 1
                    print(f"FAIL {label}: {expected!r} not in the error\n    {r.stderr.strip()[:300]}")
                else:
                    print(f"PASS {label}: refused")

        # the C++ backend keeps any foreign function, constant and variable
        for program, expected in CPP_CASES:
            count += 1
            (work / "t.dsp").write_text(program + "\n")
            r = subprocess.run([str(faust), "t.dsp"], cwd=work, capture_output=True, text=True)
            if r.returncode != 0 or expected not in r.stdout:
                failures += 1
                print(f"FAIL cpp: {program}: must stay accepted, with {expected!r}\n    {r.stderr.strip()[:300]}")
            else:
                print(f"PASS cpp: {program}: accepted")

    print(f"{count} compilations, {failures} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
