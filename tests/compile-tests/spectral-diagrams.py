#!/usr/bin/env python3
"""Regression test: the diagrams of spectral(N, R, d, P) and of convolve(label, N, M).

Each program is drawn with -ps, -sst 4 and -svg. spectral shows an FFT per input, an IFFT per
output, bundles of N + 2 wires, a bundle of R frames before the addition when they overlap, and
a link to the file of P. convolve is one block with its text and the picture of a response,
without the metadata of its label.
"""

import argparse
from collections import Counter
from pathlib import Path
import re
import subprocess
import sys
import tempfile

# program, texts and their numbers, number of links
CASES = {
    "two": ("mix = par(i, 66, _), par(i, 66, !); process = spectral(64, 4, 0, mix);",
            {"spectral(64, 4, 0)": 1, "FFT": 2, "IFFT": 1, "66": 3, "4": 1}, 1),
    "loop": ("g = par(i, 34, *(0.5)); process = + ~ spectral(32, 2, 16, g);",
             {"spectral(32, 2, 16)": 1, "FFT": 1, "IFFT": 1, "34": 2, "2": 1, "g": 1}, 1),
    "alone": ("process = spectral(64, 1, 0, par(i, 66, *(0.5)));",
              {"spectral(64, 1, 0)": 1, "FFT": 1, "IFFT": 1, "66": 2, "1": 0, "P": 1}, 1),
    "convolve": ('process = convolve("hall[url:{\'a.wav\'}]", 2, 48000);', {"convolve(hall, 2, 48000)": 1}, 0),
}


def missing(svg, expected):
    shown = Counter(re.findall(r">([^<>]+)</text>", svg))
    return [f"'{t}' is shown {shown[t]} times, expected {n}" for t, n in expected.items() if shown[t] != n]


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    faust = parser.parse_args().faust.resolve()
    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-spectral-diagrams-") as temp:
        work = Path(temp)
        for name, (dsp, shown, count) in CASES.items():
            errors, svg = [], ""
            (work / f"{name}.dsp").write_text(dsp)
            for mode in ("-ps", "-sst 4", "-svg"):  # -svg last : its files are read below
                r = subprocess.run([faust, "-lang", "ocpp", *mode.split(), f"{name}.dsp", "-o", f"{name}.cpp"],
                                   cwd=work, capture_output=True, text=True, timeout=120)
                if r.returncode != 0:
                    errors.append(f"{mode} : code {r.returncode} : {r.stderr.strip()[:200]}")
            root = work / f"{name}-svg" / "process.svg"
            if root.exists():
                svg = root.read_text()
            errors += missing(svg, shown)
            links = set(re.findall(r'href="([^"]*)"', svg))
            if len(links) != count or not all((root.parent / l).is_file() for l in links):
                errors.append(f"links {links}, expected {count}")
            failures += bool(errors)
            print(f"FAIL [{name}]\n    " + "\n    ".join(errors) if errors else f"PASS [{name}]")
        seen = missing(svg.replace("48000", "4800"), shown)
        failures += not seen
        print("PASS [self check]" if seen else "FAIL [self check]\n    a wrong text is not seen")
    print("OK" if not failures else f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
