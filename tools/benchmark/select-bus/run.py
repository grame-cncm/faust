#!/usr/bin/env python3
"""Benchmark two Faust C++ compilers on a shared audio-rate bus selector."""

import argparse
import csv
import os
from pathlib import Path
import platform
import shlex
from statistics import median
import subprocess

WIDTHS = (8, 32, 64, 128)
MODES = {
    "scalar": [],
    "vec32": ["-vec", "-vs", "32"],
    "vec128": ["-vec", "-vs", "128"],
    "vecLoop": ["-vec", "-vs", "128", "-lv", "1"],
}


def generate(args):
    definitions = []
    registrations = {n: [] for n in WIDTHS}
    for prefix, faust in [("", args.stock.resolve()), ("new_", args.candidate.resolve())]:
        print(*subprocess.check_output([faust, "--version"], text=True).splitlines()[:2])
        for n in WIDTHS:
            dsp = args.out / f"bus{n}.dsp"
            dsp.write_text('ba = library("basics.lib");\nsi = library("signals.lib");\n'
                           f'process = si.bus({2*n+1}) : \\(id).(ba.selectbus({n}, 2, id));\n')
            for mode, options in MODES.items():
                cmd = [faust, "-I", args.lib, "-single", "-lang", "cpp", *options, dsp]
                cpp = subprocess.check_output(cmd, text=True)
                # Only time the stateless compute method. Keep the loop body intact.
                start = cpp.index("void compute(int count")
                stop = cpp.index("\n\t}", start) + 3
                method = cpp[start:stop]
                label = prefix + mode
                name = label + str(n)
                if ("const bool takeB" in method) != (bool(prefix) and n >= 32):
                    raise RuntimeError(f"Unexpected routing loop in {name}. Check the two binaries.")
                definitions.append('extern "C" NOINLINE ' +
                                   method.replace("void compute(", f"void {name}(", 1))
                registrations[n].append(f'fs.emplace_back("{label}", {name});')
    for n in WIDTHS:
        definitions.append(f"template<> void add_faust<{n}>(List &fs) {{")
        definitions.extend(registrations[n])
        definitions.append("}")
    (args.out / "kernels.h").write_text("\n".join(definitions) + "\n")


def summarize(files):
    samples = {}
    for path in files:
        with path.open() as f:
            for row in csv.DictReader(f):
                key = tuple(row[k] for k in ("buffers", "width", "frames", "switch"))
                samples.setdefault(key, {}).setdefault(row["kernel"], []).append(float(row["ns"]))
    speedups = []
    for key, groups in samples.items():
        if int(key[1]) < 32:
            continue  # eight-channel fallback control
        times = {name: median(values) for name, values in groups.items()}
        base = times["scalar"]
        best = min(times[name] for name in MODES)
        candidate = times["new_scalar"]
        speedups.append((base / candidate, best / candidate))
        if key == ("warm", "64", "256", "random"):
            print("64 channels, 256 frames, random selector, reused buffers (us/block)")
            for name, ns in times.items():
                print(f"  {name:16s} {ns/1000:.3f}")
    if len(speedups) != 42:
        raise RuntimeError("Incomplete benchmark")
    for label, values in zip(["stock default", "best stock mode"], zip(*speedups)):
        print(f"Candidate default vs {label}, median {median(values):.2f}x, "
              f"range {min(values):.2f}x to {max(values):.2f}x")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--lib", type=Path, default=Path(__file__).resolve().parents[3] / "libraries")
    parser.add_argument("--out", type=Path, required=True, help="new directory for generated files")
    parser.add_argument("--rounds", type=int, nargs="+", default=[11, 9])
    args = parser.parse_args()
    if min(args.rounds) < 1 or not (args.lib / "basics.lib").is_file():
        parser.error("Use positive round counts and a Faust libraries checkout")
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    os.environ["FAUST_LIB_PATH"] = str(args.lib.resolve())
    generate(args)
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    arch = "-mcpu=native" if platform.machine() in ("arm64", "aarch64") else "-march=native"
    exe = args.out / "bench"
    cmd = [*cxx, "-std=c++20", "-O3", arch, "-ffp-contract=off", "-fno-fast-math",
           "-I", str(args.out), str(Path(__file__).with_name("bench.cpp")), "-o", str(exe)]
    print(subprocess.check_output([*cxx, "--version"], text=True).splitlines()[0])
    print(shlex.join(cmd), flush=True)
    subprocess.run(cmd, check=True)
    files = []
    for index, rounds in enumerate(args.rounds, 1):
        path = args.out / f"run{index}.csv"
        with path.open("w") as f:
            subprocess.run([exe, str(rounds)], stdout=f, check=True)
        files.append(path)
    summarize(files)


if __name__ == "__main__":
    main()
