#!/usr/bin/env python3
"""The distributed FFT alone and the construction spectral, measured in the same session.

The same process, a gate on the bins, three programs :

- the prototype of progressive-real.py : the real FFT, the gate and the inverse, scheduled over
  the instants of the frames, with the grain of the construction ;
- the construction spectral(N, R, d, P) with P the gate, compiled by faust -lang ocpp -double ;
- the reference of spectral-processes.py : FFTW (Linux) or vDSP (macOS), a whole frame at the
  end of each hop.

Each program is built by its own script (progressive-real.py, spectral-processes.py, which also
check it), then the three are run in alternation, --rounds times, the best of each kept : a ratio
between two of them is measured in one session, on the same core. The threshold of the gate is
that of each script : N/3 for the prototype, the mean of |X|^2 for the construction (N/3 at
R = 1, N/(3R) otherwise) ; both gates are branchless, and their cost does not depend on it.
"""

import argparse
import math
import os
import platform
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def run(cmd, cwd=None, env=None):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        raise SystemExit(f"{' '.join(map(str, cmd))} fails :\n{r.stdout[-1500:]}\n{r.stderr[-1500:]}")
    return r.stdout


def main():
    repo = HERE.parents[1]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    ap.add_argument("--sizes", default="1024,4096")
    ap.add_argument("--overlaps", default="1,2")
    ap.add_argument("--delays", default="4,1", help="d as fractions of N (the denominators)")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    ap.add_argument("--samples", type=int, default=1 << 20)
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--grain", type=int, default=64)
    ap.add_argument("--repeat", type=int, default=7)
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--cpus", default="", help="taskset -c of the runs (Linux)")
    ap.add_argument("--work", type=Path, required=True)
    args = ap.parse_args()
    py = sys.executable
    pin = ["taskset", "-c", args.cpus] if args.cpus else []
    common = ["--cxx", args.cxx, f"--cxxflags={args.cxxflags}", "--samples", "65536", "--repeat", "1"]
    fv = run([str(args.faust), "--version"])
    commit = next((line for line in fv.splitlines() if line.startswith("Source commit")), "?")
    cxxv = run([args.cxx, "--version"]).splitlines()[0]
    ref = "vDSP" if platform.system() == "Darwin" else "FFTW"
    print(f"# faust {args.faust} : {commit}")
    print(f"# C++ : {cxxv} ; {args.cxxflags} ; machine : {platform.machine()} {platform.platform()} ; cpus {args.cpus or 'any'}")
    print(f"# {args.samples} samples in blocks of {args.block}, best of {args.repeat} runs x {args.rounds} rounds in alternation ; grain {args.grain}")
    print("\t".join(["N", "R", "d", "prototype ns/sample", "spectral ns/sample", f"{ref} ns/sample",
                     "prototype steady worst us", "spectral steady worst us", f"{ref} steady worst us",
                     "spectral / prototype mean", f"prototype / {ref} mean", f"spectral / {ref} mean",
                     "spectral / prototype steady worst", "prototype checks", "spectral check dB"]), flush=True)
    for N in map(int, args.sizes.split(",")):
        thr = math.floor(N / 3 * 8) / 8
        for R in map(int, args.overlaps.split(",")):
            for den in map(int, args.delays.split(",")):
                d = N // den
                pw = args.work / f"proto-R{R}-d{d}"
                out = run([py, str(HERE / "progressive-real.py"), "--sizes", str(N), "--overlap", str(R), "--delays", str(den),
                           "--grain", str(args.grain), "--block", str(args.block), "--work", str(pw), *common])
                rows = [line.split("\t") for line in out.splitlines() if line and not line.startswith(("#", "N\t"))]
                pcheck = rows[0][9]
                if "DIFFERENT" in pcheck:
                    raise SystemExit(f"the prototype is wrong : {pcheck}")
                proto = pw / f"N{N}" / f"progressive{d}"
                sw = args.work / "spectral"
                out = run([py, str(HERE / "spectral-processes.py"), "--faust", str(args.faust), "--processes", "gate",
                           "--sizes", str(N), "--overlaps", str(R), "--delays", str(d), "--block", str(args.block),
                           "--rounds", "1", "--work", str(sw), *common])
                srow = [line.split("\t") for line in out.splitlines() if line and not line.startswith(("#", "process\t"))][0]
                scheck = srow[14]
                if not float(scheck) < -250:
                    raise SystemExit(f"the construction is wrong : {scheck} dB")
                cdir = sw / f"gate-N{N}-R{R}-d{d}-C1"
                best = {}
                for _ in range(args.rounds):
                    for tag, cmd, fields in (
                        ("proto", [str(proto), args.samples, args.block, args.repeat, 0, thr], (0, 3)),
                        ("spectral", [str(cdir / "faust"), args.samples, args.block, args.repeat, 0], (0, 2)),
                        ("ref", [str(cdir / "reference"), args.samples, args.block, args.repeat, 0], (0, 2)),
                    ):
                        v = run([*pin, *map(str, cmd)]).split()
                        m, w = float(v[fields[0]]), float(v[fields[1]])
                        o = best.get(tag, (math.inf, math.inf))
                        best[tag] = (min(o[0], m), min(o[1], w))
                p, s, r = best["proto"], best["spectral"], best["ref"]
                row = [N, R, d, f"{p[0]:.2f}", f"{s[0]:.2f}", f"{r[0]:.2f}", f"{p[1]:.2f}", f"{s[1]:.2f}", f"{r[1]:.2f}",
                       f"{s[0] / p[0]:.2f}", f"{p[0] / r[0]:.2f}", f"{s[0] / r[0]:.2f}", f"{s[1] / p[1]:.2f}", pcheck, scheck]
                print("\t".join(map(str, row)), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
