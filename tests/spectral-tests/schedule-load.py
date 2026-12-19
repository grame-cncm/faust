#!/usr/bin/env python3
"""The load of each block predicted by the schedule of spectral(N, R, d, P), against its measured time.

The program is the generated.cpp of a configuration of spectral-processes.py, the times the
.times files of its --dist runs (the time of every block of every run, float, ns). The table of
the schedule is read from the emitted code (the template arguments of FaustSpectral, its table
and the table of the places of the loop of P), and replayed as the code runs it (push, pull and
the slots of the loop, spectral_code.hh) : for each block of the host, the units of each kind of
stage and the places of P that run in it. With blocks of G instants, all the work of a block runs
at its last instant.

The prediction weighs the units by the constants of the compiler (34, 16, 4, 28, 28, 34, 16,
spectral_schedule.cpp, and --pweight per place of P). The measure is the shortest time of each
block over the runs. The comparison : the correlation of the predicted load with the measured
time ; then the least squares fit of the time on the numbers of units of each kind, which gives
the cost of a unit of each kind on the machine, in ns, and their ratios to the constants.

Only the first spectral construction of the program (fSpec0), one input and one output.
"""

import argparse
import re
import sys
from pathlib import Path

import numpy as np

KINDS = ["fwd4", "fwd4q1", "r2", "split", "merge", "inv4", "inv4q1", "p"]
WEIGHT = [34, 16, 4, 28, 28, 34, 16, 0]


def parse(cpp):
    m = re.search(r"FaustSpectral<(\d+), (\d+), (\d+), (\d+), (\d+), (\d+), (\d+), (\d+), \w+> fSpec0;", cpp)
    if not m:
        raise SystemExit("no FaustSpectral fSpec0 in the program")
    N, H, G, DP, D, RIN, FOUT, L = map(int, m.groups())

    def table(name):
        t = re.search(name + r"\(\) \{\s*static const int t\[(\d+)\] = \{([^}]*)\}", cpp)
        if not t:
            return None
        v = [int(x) for x in t.group(2).replace("\n", " ").split(",") if x.strip()]
        if len(v) != int(t.group(1)):
            raise SystemExit(f"{name} : {len(v)} values for {t.group(1)}")
        return v
    tab, places = table("fSpec0Table"), table("fSpec0Places")
    return dict(N=N, H=H, G=G, DP=DP, D=D, RIN=RIN, FOUT=FOUT, L=L, tab=tab, places=places)


def units_per_block(c, nblocks, block):
    N, H, G, DP, D, RIN, FOUT, L, tab = (c[k] for k in ("N", "H", "G", "DP", "D", "RIN", "FOUT", "L", "tab"))
    ns, nPre, nPost, ne = tab[0], tab[1], tab[2], tab[3]
    kind = tab[4:4 + ns]
    pre = tab[4 + 2 * ns:4 + 2 * ns + nPre + 1]
    post = tab[4 + 2 * ns + nPre + 1:4 + 2 * ns + nPre + nPost + 2]
    e0 = 4 + 2 * ns + nPre + nPost + 2
    st, b0, b1, k0, k1 = (tab[e0 + i * ne:e0 + (i + 1) * ne] for i in range(5))

    def slot_units(lo, hi, acc):
        for e in range(lo, hi):
            acc[kind[st[e]]] += (b1[e] - b0[e]) * (k1[e] - k0[e])
    pl = c["places"]
    out = np.zeros((nblocks, len(KINDS)))
    started = False   # the flag of the loop : set at the first P
    for b in range(nblocks):
        acc = [0] * len(KINDS)
        for t in range(b * block, (b + 1) * block):
            time = (t + 1) % L
            if time % G == 0:
                base = ((time - G) % L) & ~(H - 1)
                for q in range(RIN):
                    s = (base - q * H) % L
                    r = (time - 1 - s) % L
                    if r > N - 1 + DP:
                        continue
                    if r // G < nPre:
                        slot_units(pre[r // G], pre[r // G + 1], acc)
            # P and the slot 0 of its loop, then the later slots (the guard of the emitted code)
            if pl is not None:
                if time % H == DP % H and t >= N - 1 + DP:
                    started = True
                    acc[7] += sum(pl[pl[0] + 3 + 2 * e] - pl[pl[0] + 2 + 2 * e] for e in range(pl[1], pl[2]))
                elif started and time % G == 0:
                    j = ((time - DP) % H) // G
                    if 0 < j < pl[0]:
                        acc[7] += sum(pl[pl[0] + 3 + 2 * e] - pl[pl[0] + 2 + 2 * e] for e in range(pl[1 + j], pl[2 + j]))
            if time % G == 0:
                base = ((time - DP) % L) & ~(H - 1)
                for q in range(FOUT):
                    u = (base - q * H) % L
                    r = (time - DP - u) % L
                    if r > D - DP + N - 1:
                        continue
                    if r // G < nPost:
                        slot_units(post[r // G], post[r // G + 1], acc)
        out[b] = acc
    return out


def frame_rows(c, pweight):
    """the schedule of one frame, from the tables of the code : for each slot, its instant in the
    frame (the slot i before P at (i + 1) G - 1, the slot j after P at N - 1 + DP + j G), and the
    units and the load of each kind of stage that run in it"""
    N, G, DP, tab, pl = c["N"], c["G"], c["DP"], c["tab"], c["places"]
    ns, nPre, nPost, ne = tab[0], tab[1], tab[2], tab[3]
    kind = tab[4:4 + ns]
    pre = tab[4 + 2 * ns:4 + 2 * ns + nPre + 1]
    post = tab[4 + 2 * ns + nPre + 1:4 + 2 * ns + nPre + nPost + 2]
    e0 = 4 + 2 * ns + nPre + nPost + 2
    st, b0, b1, k0, k1 = (tab[e0 + i * ne:e0 + (i + 1) * ne] for i in range(5))
    rows = []

    def add(t, lo, hi):
        u = [0] * len(KINDS)
        for e in range(lo, hi):
            u[kind[st[e]]] += (b1[e] - b0[e]) * (k1[e] - k0[e])
        return u
    for i in range(nPre):
        rows.append([(i + 1) * G - 1] + add(0, pre[i], pre[i + 1]))
    TP = N - 1 + DP
    for j in range(nPost):
        rows.append([TP + j * G] + add(0, post[j], post[j + 1]))
    if pl is not None:
        for j in range(pl[0]):
            u = [0] * len(KINDS)
            u[7] = sum(pl[pl[0] + 3 + 2 * e] - pl[pl[0] + 2 + 2 * e] for e in range(pl[1 + j], pl[2 + j]))
            rows.append([TP + j * G] + u)
    merged = {}
    for r in rows:
        m = merged.setdefault(r[0], [0] * len(KINDS))
        for k in range(len(KINDS)):
            m[k] += r[1 + k]
    w = WEIGHT[:7] + [pweight]
    return [(t, u, [u[k] * w[k] for k in range(len(KINDS))]) for t, u in sorted(merged.items()) if any(u)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("config", type=Path, help="the work directory of a configuration of spectral-processes.py --dist")
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--samples", type=int, default=1 << 20)
    ap.add_argument("--repeat", type=int, default=7)
    ap.add_argument("--pweight", type=float, default=4, help="the weight of a place of P (4 : the identity)")
    ap.add_argument("--tsv", type=Path, help="writes block, predicted load, measured ns, units of each kind")
    ap.add_argument("--frame-tsv", type=Path, help="writes the schedule of one frame : instant, units and load of each kind")
    args = ap.parse_args()
    c = parse((args.config / "generated.cpp").read_text())
    if args.frame_tsv:
        with open(args.frame_tsv, "w") as f:
            f.write(f"# N {c['N']} H {c['H']} G {c['G']} DP {c['DP']} D {c['D']} ; the weight of a place of P {args.pweight:g}\n")
            f.write("instant\t" + "\t".join(f"{k} units" for k in KINDS) + "\t" + "\t".join(f"{k} load" for k in KINDS) + "\n")
            for t, u, l in frame_rows(c, args.pweight):
                f.write(f"{t}\t" + "\t".join(map(str, u)) + "\t" + "\t".join(f"{x:g}" for x in l) + "\n")
    nb = args.samples // args.block
    times = [np.fromfile(x, dtype=np.float32).reshape(-1, nb) for x in sorted(args.config.glob("faust.r*.times"))]
    if not times:
        raise SystemExit(f"no faust.r*.times in {args.config}")
    t = np.concatenate(times).min(axis=0)
    # the period of the load is the hop, or the span of the loop when it is longer : a few periods suffice
    span = 8 * max(c["H"], c["N"]) // args.block
    first = nb // 32
    lim = min(nb, first + span)
    units = units_per_block(c, lim, args.block)[first:lim]
    meas = t[first:lim]
    w = np.array(WEIGHT[:7] + [args.pweight])
    pred = units @ w
    r = np.corrcoef(pred, meas)[0, 1]
    print(f"# {args.config.name} : N {c['N']} H {c['H']} G {c['G']} DP {c['DP']} D {c['D']} ; blocks {first}..{lim} of {args.block} ;"
          f" the shortest of {len(times)} x {times[0].shape[0]} runs")
    print(f"correlation of the predicted load with the measured time : {r:.3f}")
    used = [k for k in range(len(KINDS)) if units[:, k].any()]
    X = np.column_stack([np.ones(len(meas))] + [units[:, k] for k in used])
    # the blocks of a hop repeat : the fit needs as many distinct blocks as unknowns, and
    # blocks that tell the kinds apart
    distinct = np.unique(X, axis=0)
    rank = np.linalg.matrix_rank(distinct)
    if rank < X.shape[1] or len(distinct) < 2 * X.shape[1]:
        print(f"fit : not determined ({len(distinct)} distinct blocks, rank {rank}, {X.shape[1]} unknowns)")
        if args.tsv:
            with open(args.tsv, "w") as f:
                f.write("block\tpredicted\tmeasured ns\n")
                for b in range(len(meas)):
                    f.write(f"{first + b}\t{pred[b]:.0f}\t{meas[b]:.0f}\n")
        return 0
    coef, *_ = np.linalg.lstsq(X, meas, rcond=None)
    fit = X @ coef
    res = meas - fit
    print(f"fit : time = {coef[0]:.0f} ns + sum of units x cost ; residual rms {np.sqrt(np.mean(res ** 2)):.0f} ns,"
          f" largest {np.max(np.abs(res)):.0f} ns, over a mean of {meas.mean():.0f} ns")
    ref = next((k for k in used if k == 0), used[0])
    cref = coef[1 + used.index(ref)] / (WEIGHT[ref] or args.pweight)
    print("kind\tunits/hop\tcost ns\tweight\tcost / (weight x ns per op of " + KINDS[ref] + ")")
    for i, k in enumerate(used):
        wk = WEIGHT[k] if k < 7 else args.pweight
        print(f"{KINDS[k]}\t{units[:, k].sum() * c['H'] / (args.block * len(meas)):.0f}\t{coef[1 + i]:.2f}\t{wk:g}\t{coef[1 + i] / (wk * cref):.2f}")
    if args.tsv:
        with open(args.tsv, "w") as f:
            f.write("block\tpredicted\tmeasured ns\tfit ns\t" + "\t".join(KINDS) + "\n")
            for b in range(len(meas)):
                f.write(f"{first + b}\t{pred[b]:.0f}\t{meas[b]:.0f}\t{fit[b]:.0f}\t" + "\t".join(f"{u:.0f}" for u in units[b]) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
