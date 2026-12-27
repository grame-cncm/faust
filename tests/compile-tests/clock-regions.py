#!/usr/bin/env python3
"""Regression test: the front end of the clock regions.

ondemand(P), upsampling(P) and downsampling(P) compute P on a clock derived
from the clock of their context. If P has n inputs and m outputs, the region
has 1+n inputs and m outputs: its first input is the rate of the derived
clock. The three words are reserved.

interleaved(n, m, C) computes C once every k instants, on frames of k samples:
C has k*n inputs and k*m outputs, the result has n inputs and m outputs, and k
is deduced from the arities of C. With k = 1 it is C itself. The word is
reserved.

The front end parses the regions, types them, prints them (in the error
messages and with -e) and draws them. ondemand is propagated (see
clock-propagation.py) and refused by the code generation; upsampling,
downsampling and interleaved are refused by the propagation. Each refusal names the
region. The test checks each of these, and that its own checks reject a program
without a region.
"""

import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

REGIONS = ("ondemand", "upsampling", "downsampling")
NOT_YET = "is not supported yet"
# The regions are propagated, compiled by the default backend, -lang cpp, and refused by a backend
# whose code generator does not know them (OTHER). The first input
# of an ondemand is its demand, a signal ; the one of an upsampling or of a downsampling is
# its factor, a constant integer : a signal is refused there by the propagation.
OTHER = ["-lang", "rust"]
NOT_BACKEND = "is not compiled yet by this backend"
REFUSAL = {"ondemand": NOT_BACKEND,
           "upsampling": "the factor of an 'upsampling' must be a constant integer",
           "downsampling": "the factor of an 'downsampling' must be a constant integer"}
LABEL = re.compile(r'<text [^>]*>([^<]*)</text>')


def run(faust, options, program, cwd):
    (cwd / "t.dsp").write_text(program)
    return subprocess.run([str(faust), *options, "t.dsp"], cwd=cwd, capture_output=True, text=True)


def labels(cwd):
    svg = cwd / "t-svg" / "process.svg"
    return set(LABEL.findall(svg.read_text(encoding="utf-8"))) if svg.is_file() else set()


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

    with tempfile.TemporaryDirectory(prefix="faust-clock-regions-") as temp:
        work = Path(temp)

        def fresh(tag):
            cwd = work / tag
            cwd.mkdir()
            return cwd

        for region in REGIONS:
            # P = + has 2 inputs and 1 output : the region has 3 inputs and 1 output (the
            # first one is its cadence, written as a comparison : an integer, 0 or 1)
            good = run(faust, OTHER, f"process = ((_ > 0),_,_) : {region}(+) : _;", fresh(f"{region}-good"))
            bad = run(faust, [], f"process = (_,_) : {region}(+);", fresh(f"{region}-bad"))
            errors = []
            constant = run(faust, OTHER, f"process = (_,_) : {region}(+)(3) : _;", fresh(f"{region}-constant"))
            default = run(faust, [], f"process = (_,_) : {region}(+)(3) : _;", fresh(f"{region}-default"))
            if region != "ondemand" and default.returncode != 0:
                errors.append(f"refused by the default backend : {default.stderr.strip()[:120]!r}")
            if region != "ondemand" and (constant.returncode == 0 or NOT_BACKEND not in constant.stderr):
                errors.append(f"a constant first input : expected the refusal of {' '.join(OTHER)}, got "
                              f"{constant.stderr.strip()[:120]!r}")
            if good.returncode == 0 or REFUSAL[region] not in good.stderr:
                errors.append(f"3 inputs, 1 output : expected the refusal of the region, got "
                              f"{good.stderr.strip()[:120]!r}")
            if "outputs [2] of A must be equal to the number of inputs [3] of B" not in bad.stderr:
                errors.append(f"2 signals into the region : expected 3 inputs, got {bad.stderr.strip()[:160]!r}")
            if f"B = {region}(+)" not in bad.stderr:
                errors.append(f"the error does not print the region as {region}(+)")
            verdict(f"{region} : type", errors, "1+n inputs, m outputs, printed by its keyword")

            reserved = run(faust, [], f"{region} = 3;\nprocess = {region};", fresh(f"{region}-word"))
            verdict(f"{region} : reserved word",
                    [] if "syntax error" in reserved.stderr else ["a definition of the word is accepted"],
                    "a definition of the word is a syntax error")

        # C = (_,_,_,_) has 4 inputs and 4 outputs : interleaved(1, 1, C) has 1 input and 1 output
        four = "(_,_,_,_)"
        good = run(faust, OTHER, f"process = _ : interleaved(1, 1, {four}) : _;", fresh("interleaved-good"))
        bad = run(faust, [], f"process = (_,_) : interleaved(1, 1, {four});", fresh("interleaved-bad"))
        two = run(faust, OTHER, f"N = 3; process = (_,_) : interleaved(N-1, 1, ({four} :> _,_)) : _;",
                  fresh("interleaved-two"))
        errors = []
        for name, r in (("1 input, 1 output", good), ("2 inputs, 1 output", two)):
            if r.returncode == 0 or NOT_BACKEND not in r.stderr:
                errors.append(f"{name} : expected the refusal of {' '.join(OTHER)}, got {r.stderr.strip()[:120]!r}")
        if "outputs [2] of A must be equal to the number of inputs [1] of B" not in bad.stderr:
            errors.append(f"2 signals into the interleaved circuit : expected 1 input, got {bad.stderr.strip()[:160]!r}")
        if "B = interleaved(1,1," not in bad.stderr:
            errors.append("the error does not print the interleaved circuit as interleaved(1,1,...)")
        verdict("interleaved : type", errors, "n inputs, m outputs, printed by its keyword")

        errors = []
        refused = ("process = interleaved(2, 1, (_,_,_));", f"process = interleaved(1, 2, {four});",
                   f"process = interleaved(0, 1, {four});")
        for i, program in enumerate(refused):
            r = run(faust, [], program, fresh(f"interleaved-arity-{i}"))
            if r.returncode == 0 or "it must have k*" not in r.stderr:
                errors.append(f"{program} : expected the refusal of the arities, got {r.stderr.strip()[:120]!r}")
        verdict("interleaved : arities", errors, "a body without k*n inputs and k*m outputs is refused")

        one = run(faust, [], "process = interleaved(1, 1, + ~ _);", fresh("interleaved-one"))
        verdict("interleaved : frames of one sample",
                [] if one.returncode == 0 else [f"interleaved(1, 1, C) is not C : {one.stderr.strip()[:120]!r}"],
                "interleaved(1, 1, C) with a body of one input and one output is C, and compiles")

        reserved = run(faust, [], "interleaved = 3;\nprocess = interleaved;", fresh("interleaved-word"))
        verdict("interleaved : reserved word",
                [] if "syntax error" in reserved.stderr else ["a definition of the word is accepted"],
                "a definition of the word is a syntax error")

        program = (f"process = ondemand(ondemand(_)), upsampling(+ ~ *(0.5)), downsampling(mem), "
                   f"interleaved(1, 1, {four});")
        cwd = fresh("svg")
        run(faust, ["-svg"], program, cwd)
        expected = {"ondemand", "upsampling", "downsampling", "run", "\u00d7 rate", "\u00f7 rate", "interleaved(1, 1)"}
        found = labels(cwd)
        verdict("-svg", [f"labels missing from process.svg : {sorted(expected - found)}"]
                if expected - found else [], f"the frames are labelled {sorted(expected)}")

        cwd = fresh("expand")
        run(faust, ["-e", "-o", "e.dsp"], program, cwd)
        text = (cwd / "e.dsp").read_text() if (cwd / "e.dsp").is_file() else ""
        missing = [r for r in REGIONS + ("interleaved",) if f"{r}(" not in text]
        verdict("-e", [f"not printed in the expanded program : {missing}"] if missing else [],
                "the three regions and the interleaved circuit are printed in the expanded program")

        # the checks above must fail on a program without a region
        cwd = fresh("self")
        plain = run(faust, ["-svg"], "process = (_,_,_) : (+,_ : +) : _;", cwd)
        blind = []
        if plain.returncode != 0 or NOT_YET in plain.stderr or "is not compiled yet" in plain.stderr:
            blind.append("a program without a region is refused")
        if labels(cwd) & {"ondemand", "upsampling", "downsampling", "run", "\u00d7 rate", "\u00f7 rate", "interleaved(1, 1)"}:
            blind.append("a drawing without a region shows the labels of one")
        verdict("self check", blind, "a program without a region compiles, and its drawing has no frame")

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
