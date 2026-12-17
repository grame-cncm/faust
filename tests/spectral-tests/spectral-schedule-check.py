#!/usr/bin/env python3
"""Check the schedule of the transforms of spectral(N, R, d, P) against the transforms in one piece.

The code of spectral(N, R, d, P) spreads the units of the transforms of a frame over the ends of
the grains of the frame ; FAUST_OPT=FAUST_SPECTRAL_ONE_BLOCK runs every unit at the instant of P.
A unit computes the same values whenever it runs, and the samples of the frames are added to
the outputs in the same order : the two programs must give the same samples, bit for bit.

--reference-faust <faust> --reference '' compares two compilers, each program compiled the same
way by both.

--reference FAUST_SPECTRAL_NO_LOOP checks the loop over the bins of P the same way : the bins
1 .. N/2 - 1 of an output computed the same way are written as one loop over their places, and
FAUST_SPECTRAL_NO_LOOP writes each bin on its own ; both compute the same operations.

Each program of spectral-construct-check.py is compiled both ways under a set of options, run on
the same inputs, and its samples are compared exactly. --plant changes one sample of the
distributed run by one unit in the last place : every comparison must then fail.
"""

import argparse
import importlib.util
import os
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("construct", HERE / "spectral-construct-check.py")
construct = importlib.util.module_from_spec(spec)
spec.loader.exec_module(construct)


def run_with(opt, *args):
    saved = os.environ.get("FAUST_OPT")
    if opt:
        os.environ["FAUST_OPT"] = opt
    else:
        os.environ.pop("FAUST_OPT", None)
    try:
        return construct.run(*args)
    finally:
        if saved is None:
            os.environ.pop("FAUST_OPT", None)
        else:
            os.environ["FAUST_OPT"] = saved


def main():
    repo = HERE.parents[1]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O1 -ffp-contract=off")
    parser.add_argument("--options", default="-double", help="options of faust for this leg, e.g. '-double' or '' (float)")
    parser.add_argument("--sizes", default="16,256,1024")
    parser.add_argument("--overlaps", default="1,2,4,8")
    parser.add_argument("--delays", default="0,100,N/2,N")
    parser.add_argument("--programs", default=",".join(construct.PROGRAMS))
    parser.add_argument("--reference", default="FAUST_SPECTRAL_ONE_BLOCK",
                        help="FAUST_OPT of the reference : FAUST_SPECTRAL_ONE_BLOCK (the transforms in one piece) "
                        "or FAUST_SPECTRAL_NO_LOOP (the bins of P without their loop)")
    parser.add_argument("--reference-faust", type=Path,
                        help="the compiler of the reference (--faust otherwise) ; with --reference '' both are "
                        "compiled the same way, and the two compilers are compared")
    parser.add_argument("--plant", action="store_true", help="change one sample, every comparison must fail")
    parser.add_argument("--work", type=Path, help="keep the programs in this directory (a temporary one otherwise)")
    args = parser.parse_args()
    if args.work is None:
        with tempfile.TemporaryDirectory() as tmp:
            args.work = Path(tmp)
            return compare(args, repo)
    return compare(args, repo)


def compare(args, repo):
    options = args.options.split()
    cxxflags = args.cxxflags.split()
    double = "-double" in options
    count, failures = 0, 0
    for N in map(int, args.sizes.split(",")):
        for R in map(int, args.overlaps.split(",")):
            if R > N // 2:
                continue
            for ds in args.delays.split(","):
                if ds.startswith("N/"):
                    d = N // int(ds[2:])
                elif ds.endswith("N"):
                    d = N * int(ds[:-1] or "1")
                else:
                    d = int(ds)
                for name in args.programs.split(","):
                    body, nin, nout, proc = construct.PROGRAMS[name]
                    total = 6 * N + 3 * N // R + d + 37
                    thr = construct.threshold(N, R)
                    text = construct.program_text(N, R, d, body, None)
                    tag = f"N={N} R={R} d={d} {name}"
                    base = args.work / tag.replace(" ", "_").replace("=", "")
                    a = run_with(None, args.faust, args.cxx, repo, base / "spread", text, options, total, cxxflags, thr)
                    b = run_with(args.reference, args.reference_faust or args.faust, args.cxx, repo, base / "reference", text, options,
                                 total, cxxflags, thr)
                    count += 1
                    if isinstance(a, str) or isinstance(b, str):
                        print(f"{tag:48s} {a if isinstance(a, str) else b}   FAIL")
                        failures += 1
                        continue
                    if args.plant:
                        c, i = 0, a.shape[1] - 1 - N // 3
                        a[c, i] = np.nextafter(a[c, i], np.inf if double else np.float32(np.inf))
                        if not double:
                            a[c, i] = float(np.nextafter(np.float32(b[c, i]), np.float32(np.inf)))
                    same = a.shape == b.shape and np.array_equal(a, b)
                    diff = int(np.sum(a != b)) if a.shape == b.shape else -1
                    print(f"{tag:48s} {a.shape[1]} samples x {a.shape[0]}   {'same' if same else f'{diff} differ   FAIL'}")
                    failures += 0 if same else 1
    print(f"# {count} programs compared, {failures} failures")
    if args.plant:
        print("# planted : every comparison must fail" + (" -- they do" if failures == count else " -- SOME PASS"))
        return 0 if failures == count else 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
