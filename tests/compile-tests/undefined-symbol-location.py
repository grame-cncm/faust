#!/usr/bin/env python3
"""Regression test: an undefined symbol is reported where it is used.

A name that is not visible where it is used may still be defined elsewhere,
for instance inside an environment of a library. The evaluator then gave the
location of that definition and nothing else: `os.oscc` was answered by a line
of oscillators.lib, and never by the line of the program to correct.

The error must be `undefined symbol`, at the line of the use. The definition
found in another scope comes after it, as a hint.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

# `deep` is only visible inside `inner`
LIBRARY = """\
f(x) = x;
inner = environment {
    deep(x) = x;
    other = deep(1);
};
"""

# `missing` is used by the library itself
BROKEN_LIBRARY = """\
g(x) = x;
h(x) = x + missing;
"""

HINT = "deep is defined in another scope : m.lib:3"

# (description, program, expected exit code, texts expected in the error)
CASES = [
    (
        "a member defined deeper in the library",
        'm = library("m.lib");\n\nprocess = m.deep(1);\n',
        1,
        ["t.dsp:3 : ERROR : undefined symbol : m.deep", HINT],
    ),
    (
        "a member defined nowhere",
        'm = library("m.lib");\n\nprocess = m.nope(1);\n',
        1,
        ["t.dsp:3 : ERROR : undefined symbol : m.nope"],
    ),
    (
        "the same member name used correctly on a later line",
        'm = library("m.lib");\nbad = m.deep(1);\ngood = m.inner.deep(1);\nprocess = bad, good;\n',
        1,
        ["t.dsp:2 : ERROR : undefined symbol : m.deep", HINT],
    ),
    (
        "a member of a nested environment",
        'm = library("m.lib");\nprocess = f(1),\n    m.inner.f2(1);\nf(x) = x;\n',
        1,
        ["t.dsp:3 : ERROR : undefined symbol : m.inner.f2"],
    ),
    (
        "a name of an imported library that is not visible",
        'import("m.lib");\n\nprocess = deep(1);\n',
        1,
        ["t.dsp:3 : ERROR : undefined symbol : deep", HINT],
    ),
    (
        "a name defined nowhere",
        'import("m.lib");\nprocess = nope(1);\n',
        1,
        ["t.dsp:2 : ERROR : undefined symbol : nope"],
    ),
    (
        "an undefined name used by the library",
        'b = library("b.lib");\nprocess = b.h(1);\n',
        1,
        ["b.lib:2 : ERROR : undefined symbol : missing"],
    ),
    # a definition, a parameter or an iteration variable is not a use
    (
        "a name defined in another scope after its use",
        "process = deep(1);\ne = environment { deep(x) = x; };\n",
        1,
        ["t.dsp:1 : ERROR : undefined symbol : deep", "deep is defined in another scope : t.dsp:2"],
    ),
    (
        "an undefined name of the library, also a parameter of the program",
        'b = library("b.lib");\nprocess = \\(missing).(b.h(1)), par(missing, 2, b.h(1));\n',
        1,
        ["b.lib:2 : ERROR : undefined symbol : missing"],
    ),
    (
        "a name after a minus sign",
        "a = 1;\nprocess = -nope;\nb = 2;\n",
        1,
        ["t.dsp:2 : ERROR : undefined symbol : nope"],
    ),
    (
        "an access to something that is not an environment",
        "a = 1;\nprocess = a.b;\n",
        1,
        ["t.dsp:2 : ERROR : no environment to access : a.b"],
    ),
    # what is visible still compiles
    (
        "members that exist",
        'm = library("m.lib");\nprocess = m.f(1), m.inner.deep(2), m.inner.other;\n',
        0,
        [],
    ),
]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    args = parser.parse_args()
    faust = args.faust.resolve()

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-undefined-symbol-") as temp:
        work = Path(temp)
        (work / "m.lib").write_text(LIBRARY)
        (work / "b.lib").write_text(BROKEN_LIBRARY)
        for description, program, code, expected in CASES:
            (work / "t.dsp").write_text(program)
            r = subprocess.run([str(faust), "t.dsp"], cwd=work, capture_output=True, text=True)
            absent = [text for text in expected if text not in r.stderr]
            if r.returncode != code or absent:
                failures += 1
                print(f"FAIL {description}: exit {r.returncode}, expected {code}, absent: {absent}")
                print(f"    {r.stderr.strip()[:300]}")
            else:
                print(f"PASS {description}")
    print(f"{len(CASES)} programs, {failures} failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
