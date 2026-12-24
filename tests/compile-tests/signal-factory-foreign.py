#!/usr/bin/env python3
"""Regression test: the interpreter of the signals refuses a foreign function in a table.

createSignalDSPFactoryFromString and createSignalDSPFactoryFromFile (libfaust, signal-dsp.h)
refuse a program that calls a foreign function outside the C math library, or reads a foreign
constant (except the sample rate) or variable : no factory, and an error message. The check
did not visit the generators of the tables, which the interpreter computes to fill them : the
factory was created, then the init of the instance threw an exception that the public header
does not declare, and the host program stopped.

Each program is given to the two functions, in a process of its own, in single and double
precision. A refused program must give no factory and a message that names the foreign symbol ;
the same process then compiles a program that can be interpreted, which must still give its
value. A program whose generator can be computed (a function of the C math library, the sample
rate, a waveform) must be accepted, and give its value.

The interpreter is part of libfaust : the runner is linked with the static library of the same
build as faust, build/lib/libfaust.a by default (--libfaust), and with the LLVM libraries of
llvm-config (--llvm-config) when it does not link without them.
"""

import argparse
import math
from pathlib import Path
import subprocess
import sys
import tempfile

SAMPLE_RATE = 48000

HEADER = """
i = int(hslider("i", 3, 0, 7, 1));
counter = 1 : + ~ _;
foreign = ffunction(float myRead(int), <my.h>, "");
constant = fconstant(float myConst, <my.h>);
variable = fvariable(float myVar, <my.h>);
rate = fconstant(int fSamplingFreq, <math.h>);
csinh = ffunction(float sinhf|sinh|sinhl(float), <math.h>, "");
"""

# name : (process, what the message must contain : the foreign symbol, except for a table filled
# from a foreign variable, which the typing already refuses with a message of its own)
REFUSED = {
    "function": ("foreign(i)", "myRead"),
    "function-in-table": ("rdtable(8, foreign(counter), i)", "myRead"),
    "function-in-written-table": ("rwtable(8, foreign(counter), i, 1.0, i)", "myRead"),
    "function-in-nested-table": ("rdtable(8, rdtable(8, foreign(counter), counter & 7), i)", "myRead"),
    "constant": ("constant * i", "myConst"),
    "constant-in-table": ("rdtable(8, constant * sin(counter), i)", "myConst"),
    "variable": ("variable * i", "myVar"),
    "variable-in-table": ("rdtable(8, variable * sin(counter), i)", "ERROR"),
}

# name : (process, its first sample)
ACCEPTED = {
    "math-function-in-table": ("rdtable(8, csinh(0.5), i)", math.sinh(0.5)),
    "sample-rate-in-table": ("rdtable(8, rate * 0.5, i)", SAMPLE_RATE * 0.5),
    "waveform": ("rdtable(waveform{10, 20, 30, 40, 50, 60, 70, 80}, i)", 40),
}

RUNNER = r"""
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include "faust/dsp/signal-dsp.h"
// runner string|file -single|-double <program>.dsp... : one line for each program, in one process
int main(int argc, char* argv[])
{
    const char* options[] = {argv[2]};
    for (int k = 3; k < argc; k++) {
        std::string          error;
        signal_dsp_factory*  factory;
        if (!strcmp(argv[1], "file")) {
            factory = createSignalDSPFactoryFromFile(argv[k], 1, options, error);
        } else {
            std::ifstream     in(argv[k]);
            std::stringstream text;
            text << in.rdbuf();
            factory = createSignalDSPFactoryFromString("test", text.str(), 1, options, error);
        }
        if (!factory) {
            while (!error.empty() && error.back() == '\n') error.pop_back();
            printf("refused %s\n", error.c_str());
        } else {
            printf("accepted ");
            fflush(stdout);
            dsp* d = factory->createDSPInstance();
            d->init(%RATE%);
            FAUSTFLOAT  out[1];
            FAUSTFLOAT* outs[1] = {out};
            d->compute(1, nullptr, outs);
            printf("%.9g\n", double(out[0]));
            delete d;
            deleteSignalDSPFactory(factory);
        }
        fflush(stdout);
    }
    return 0;
}
""".replace("%RATE%", str(SAMPLE_RATE))


def link_runner(build, work, llvm_config):
    """Links the runner with the static libfaust, and again with the LLVM libraries when it does
    not link without them (a libfaust with the LLVM backend)."""
    first = subprocess.run([str(c) for c in build], cwd=work, capture_output=True, text=True)
    if first.returncode == 0:
        return True
    try:
        flags = subprocess.run([llvm_config, "--ldflags", "--libs", "--system-libs"],
                               capture_output=True, text=True, check=True).stdout.split()
        libdir = subprocess.run([llvm_config, "--libdir"], capture_output=True, text=True,
                                check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        flags = None
    if flags is not None:
        second = subprocess.run([str(c) for c in build] + flags + ["-Wl,-rpath," + libdir],
                                cwd=work, capture_output=True, text=True)
        if second.returncode == 0:
            return True
        print(second.stderr.strip()[:2000])
    print("+", " ".join(map(str, build)))
    print(first.stderr.strip()[:2000])
    return False


def value_problem(line, expected):
    words = line.split()
    if words[:1] != ["accepted"]:
        return f"expected a factory, got : {line[:200]}"
    if len(words) != 2:
        return "the host program stopped after the creation of the factory"
    if abs(float(words[1]) - expected) > 1e-6 * abs(expected):
        return f"gives {words[1]}, expected {expected}"
    return None


def check(runner, entry, precision, name, work):
    """None, or what is wrong."""
    good, value = "math-function-in-table", ACCEPTED["math-function-in-table"][1]
    programs = [name] + ([good] if name in REFUSED else [])
    r = subprocess.run([runner, entry, precision, *(f"{p}.dsp" for p in programs)], cwd=work,
                       capture_output=True, text=True)
    lines = r.stdout.splitlines()
    first = lines[0] if lines else "no output"
    if name in ACCEPTED:
        problem = value_problem(first, ACCEPTED[name][1])
    elif not first.startswith("refused"):
        problem = f"not refused : {first}"
    elif REFUSED[name][1] not in first:
        problem = f"the message has no {REFUSED[name][1]} : {first[:200]}"
    else:
        problem = value_problem(lines[1] if len(lines) > 1 else "no output", value)
        problem = problem and "the program compiled after the refusal : " + problem
    if r.returncode != 0:
        end = (r.stderr.strip().splitlines() or ["no message"])[0][:200]
        problem = f"{problem or 'the values are right'} (the host program ends with {r.returncode} : {end})"
    return problem


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust",
                        help="not used : the programs are compiled by libfaust")
    parser.add_argument("--libfaust", type=Path, default=repo / "build/lib/libfaust.a")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--llvm-config", default="llvm-config",
                        help="for the LLVM libraries, when libfaust does not link without them")
    args = parser.parse_args()
    if not args.libfaust.is_file():
        print(f"NOT A VERDICT : no {args.libfaust} (build the static library, or pass --libfaust)")
        sys.exit(2)

    failures = legs = 0
    with tempfile.TemporaryDirectory(prefix="faust-signal-factory-") as temp:
        work = Path(temp)
        (work / "runner.cpp").write_text(RUNNER)
        for name, (process, _) in {**REFUSED, **ACCEPTED}.items():
            (work / f"{name}.dsp").write_text(f"{HEADER}process = {process};\n")
        build = [args.cxx, "-std=c++17", "-O1", "-DFAUSTFLOAT=double", "-I", repo / "architecture", "runner.cpp",
                 args.libfaust.resolve(), "-lpthread", "-ldl", "-o", "runner"]
        if not link_runner(build, work, args.llvm_config):
            print("FAILED")
            sys.exit(1)
        for precision in ("-single", "-double"):
            for entry in ("string", "file"):
                for name in [*REFUSED, *ACCEPTED]:
                    problem = check(work / "runner", entry, precision, name, work)
                    print(f"{name} {entry} {precision} : {problem or 'ok'}")
                    legs += 1
                    failures += problem is not None
    print(f"all {legs} legs passed" if failures == 0 else f"{failures} of {legs} legs FAILED")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
