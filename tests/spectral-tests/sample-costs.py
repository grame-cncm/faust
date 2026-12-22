#!/usr/bin/env python3
"""The costs per sample that the partition of convolve and the choice of -fftfir read (LES-POIDS-MESURES).

Three programs per family, timed whole by the harness of block-load.py (blocks of --block samples,
the shortest of the passes for each block, the mean over the second half of the run) :

- direct : a FIR of n dense constant coefficients in direct form ;
- head : convolve("a", 1, M) for M up to 128, which has no segment : the head alone ;
- segments : convolve under partitions forced by FAUST_CONV_PARTITION, of 1 to 4 segments ;
- fftfir : the same FIR as direct, computed by the construction whatever its model says.

The unit is the one of unit-costs.py (1/34 of a butterfly of the stage fwd4 of span 256 at the size
1024), measured by it in the same run. The report gives each time, then the costs in units : a
coefficient of the direct form and of the head (the slope of the time on the coefficients), and what is
left of the time of the partitions once the head and the units of their stages, at the weights of the
table, are taken off, fitted on the segments (their input and output) and on their parts (the
spectra of a part come from farther than in the bench of the units), then the ratio of the
construction to the direct form.
"""
import argparse
import json
import os
import random
import re
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import importlib.util
_s = importlib.util.spec_from_file_location("block_load", HERE / "block-load.py")
bl = importlib.util.module_from_spec(_s)
_s.loader.exec_module(bl)


def segment_units(rows, L, P):
    """the weight of all the units of a frame of a segment : the stages of ConvolveSegment"""
    w = lambda k, q=0: bl.weight(rows, k, L, q)
    t, Q = 0, L // 4
    while Q >= 1:
        t += (L // 4) * (w(1) + w(6) if Q == 1 else w(0, Q) + w(5, Q))
        Q //= 4
    if (L.bit_length() - 1) % 2:
        t += (L // 2) * 2 * w(2)
    return t + (L // 2 + 1) * (w(3) + w(4)) + (L + 1) * (w(8) + (P - 1) * w(7))


def main():
    repo = HERE.parents[1]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default=bl.CONTRACT)
    ap.add_argument("--coefficients", default="32,64,96,128,136,144,160,176,192,224,256,320,384,512,768,1024")
    ap.add_argument("--heads", default="8,16,32,48,64,96,128")
    ap.add_argument("--partitions", default="64:2|64:4|64:12|64:4,256:2|64:4,256:7|64:4,256:12|64:12,256:4,1024:3|64:4,256:11,2048:4"
                                            "|64:4,256:11,2048:11,16384:2|64:4,256:11,2048:11,16384:6")
    ap.add_argument("--options", default="-double")
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--samples", type=int, default=1 << 17)
    ap.add_argument("--passes", type=int, default=3)
    ap.add_argument("--rounds", type=int, default=7)
    ap.add_argument("--cpus", default="")
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--json", type=Path)
    args = ap.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FAUST_LIB_PATH=str(repo / "libraries"))
    env.pop("FAUST_OPT", None)
    pin = ["taskset", "-c", args.cpus] if args.cpus else []
    rows = bl.table_rows()
    flt = "double" if "-double" in args.options else "float"
    flags = args.cxxflags.split() + ["-std=c++17", f"-DFAUSTFLOAT={flt}", "-w", "-include", str(HERE / "ftz.h"),
                                     f"-I{repo / 'architecture'}", f"-I{args.work}"]
    rng = random.Random(1)
    coef = [rng.uniform(-1, 1) / 32 for _ in range(4096)]
    fir = lambda n: 'fi = library("filters.lib");\nprocess = fi.fir((%s));\n' % ", ".join(f"{c:.9f}" for c in coef[:n])
    jobs = []  # (family, key, text, options, env, samples)
    for n in [int(x) for x in args.coefficients.split(",") if x]:
        jobs.append(("direct", n, fir(n), [], {}, args.samples))
        if n > 128:
            jobs.append(("fftfir", n, fir(n), ["-fftfir", "1"], {"FAUST_OPT": "FAUST_FFTFIR_NOMODEL"}, args.samples))
    for m in [int(x) for x in args.heads.split(",") if x]:
        jobs.append(("head", m, f'process = convolve("a", 1, {m});\n', [], {}, args.samples))
    for p in args.partitions.split("|"):
        parts = [tuple(map(int, s.split(":"))) for s in p.split(",")]
        m = 128 + sum(L * P for L, P in parts)
        total = max(args.samples, 4 * m)
        jobs.append(("segments", p, f'process = convolve("a", 1, {m});\n', [], {"FAUST_CONV_PARTITION": p}, total - total % args.block))
    exes = []
    for fam, key, text, opts, e, total in jobs:
        tag = fam + "_" + re.sub(r"[^0-9]", "_", str(key))
        (args.work / f"{tag}.dsp").write_text(text)
        bl.run([args.faust, "-lang", "ocpp", *args.options.split(), *opts, args.work / f"{tag}.dsp", "-o", args.work / f"{tag}.cpp"], env=dict(env, **e))
        code = (args.work / f"{tag}.cpp").read_text()
        if fam in ("fftfir", "segments") and "FaustConvSegment" not in code:
            raise SystemExit(f"{tag} : no segment in the code")
        if fam in ("direct",) and "FaustConv" in code:
            raise SystemExit(f"{tag} : not the direct form")
        got = [(int(a), int(b)) for a, b in re.findall(r"typedef FaustConvSegment<T, (\d+), (\d+),", code)]
        if fam == "segments" and got != [tuple(map(int, s.split(":"))) for s in key.split(",")]:
            raise SystemExit(f"{tag} : the partition is {got}")
        h = args.work / f"h_{tag}.cpp"
        h.write_text(bl.HARNESS.replace("PROGRAM", f"{tag}.cpp"))
        bl.run([args.cxx, *flags, h, "-o", h.with_suffix("")])
        exes.append((fam, key, h.with_suffix(""), total, got))
    def unit():
        j = args.work / "unit.json"
        bl.run([*pin, sys.executable, HERE / "unit-costs.py", "--faust", args.faust, "--cxx", args.cxx, f"--cxxflags={args.cxxflags}",
                "--spectral-sizes", "1024", "--convolve-sizes", "", "--work", args.work / "unit", "--json", j])
        return json.loads(j.read_text())["unit_ns"]
    units = [unit()]
    best = {}
    for _ in range(args.rounds):
        for fam, key, exe, total, _g in exes:
            t = np.frombuffer(bl.run([*pin, exe, total, args.block, args.passes], binary=True), dtype=np.float32)
            best[fam, key] = np.minimum(best[fam, key], t) if (fam, key) in best else t
    units.append(unit())
    u = min(units)
    ns = {k: float(v[len(v) // 2:].mean()) / args.block for k, v in best.items()}
    print(f"# {args.faust} ; " + next(l for l in bl.run([args.faust, "--version"]).splitlines() if l.startswith("Source commit")))
    print(f"# {bl.run([args.cxx, '--version']).splitlines()[0]} ; {args.cxxflags} -include ftz.h ; {args.options}")
    print(f"# the unit : {1000 * units[0]:.2f} ps before, {1000 * units[1]:.2f} ps after")
    print("family\tprogram\tns per sample\tunits per sample")
    for (f, k), v in ns.items():
        print(f"{f}\t{k}\t{v:.3f}\t{v / u:.1f}")

    def line(fam, lo=0):
        p = [(k, v / u) for (f, k), v in ns.items() if f == fam and k >= lo]
        b, a = np.polyfit([x for x, _ in p], [y for _, y in p], 1)
        return a, b
    da, db = line("direct", 128)
    ha, hb = line("head", 16)
    print(f"\ndirect, from 128 coefficients : {db:.3f} units per coefficient, {da:.0f} fixed")
    print(f"head : {hb:.3f} units per coefficient, {ha:.0f} fixed")
    A, y, base = [], [], ns["head", 128] / u if ("head", 128) in ns else ha + 128 * hb
    print("\npartition\tmeasured, units per sample\thead alone\tunits of the stages\tleft per segment\tworst block, ns\tmean block, ns")
    for fam, key, _e, _t, got in exes:
        if fam != "segments":
            continue
        s = sum(segment_units(rows, L, P) / L for L, P in got)
        m = ns[fam, key] / u
        y.append(m - base - s)
        A.append((len(got), sum(P for _, P in got)))
        print(f"{key}\t{m:.1f}\t{base:.1f}\t{s:.1f}\t{(m - base - s) / len(got):.1f}\t{best[fam, key][len(best[fam, key]) // 2:].max():.0f}\t{ns[fam, key] * args.block:.0f}")
    seg, part = np.linalg.lstsq(np.array(A, dtype=float), np.array(y), rcond=None)[0]
    res = [m - seg * a - part * b for m, (a, b) in zip(y, A)]
    print(f"fit : {seg:.1f} units per sample per segment, {part:.1f} per part ; residual, largest {max(map(abs, res)):.0f} units per sample")
    print("\ncoefficients\tconstruction / direct")
    for (f, k) in ns:
        if f == "fftfir":
            print(f"{k}\t{ns[f, k] / ns['direct', k]:.3f}")
    if args.json:
        args.json.write_text(json.dumps(dict(unit_ns=u, cxx=args.cxx, direct=db, head=hb, head_fixed=ha, segment=seg, part=part, ns={f"{f} {k}": v for (f, k), v in ns.items()}), indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
