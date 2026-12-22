#!/usr/bin/env python3
"""The table of the weights from the measures of unit-costs.py on several judges (LES-POIDS-MESURES).

Each judge gives, for each construction, size and kind of unit, the cost of a unit in its own
unit : 1/34 of a butterfly fwd4 of spectral at the size 1024, measured in the same run. The
common weight is the geometric mean over the judges named by --judge (the three clang), rounded
to an integer ; the judges of --guard (g++) are reported against it but do not enter it. For each
weight the report gives the ratio of each judge to the common weight, and the largest of these
ratios over the clang judges (its spread : 1.25 is a judge that sees the unit 25 % dearer, or
cheaper, than the table).

With --current, the weights the compiler uses today, for the same kinds, and the ratio of the
common weight to them.
"""

import argparse
import json
import math
import sys

CURRENT = {
    "spectral": {"fwd4": 34, "fwd4q1": 16, "r2": 4, "split": 28, "merge": 28, "inv4": 34, "inv4q1": 16},
    "convolve": {"fwd4": 34, "fwd4q1": 16, "r2": 4, "split": 28, "cmul": 6, "cmac": 8, "merge": 28, "inv4": 34, "inv4q1": 16},
}
ORDER = ["fwd4", "fwd4q1", "r2", "split", "cmul", "cmac", "merge", "inv4", "inv4q1"]


def load(arg):
    name, path = arg.split("=", 1)
    d = json.load(open(path))
    w = {}
    for r in d["rows"]:
        if r["stage"] != -1:
            continue
        w[(r["cons"], r["size"], r["kind"])] = r["ns"] / d["unit_ns"]
    return name, d, w


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--judge", action="append", default=[], help="name=measures.json, enters the table")
    ap.add_argument("--guard", action="append", default=[], help="name=measures.json, reported only")
    ap.add_argument("--current", action="store_true", help="compare with the weights of the compiler today")
    ap.add_argument("--json", help="write the common table there")
    args = ap.parse_args()
    judges = [load(a) for a in args.judge]
    guards = [load(a) for a in args.guard]
    if not judges:
        raise SystemExit("no --judge")
    for name, d, _ in judges + guards:
        print(f"# {name} : {d['commit']} ; {d['cxx']} ; {d['cxxflags']} ; unit {d['unit_ns'] * 1000:.2f} ps")
    keys = sorted(set().union(*[set(w) for _, _, w in judges]),
                  key=lambda k: (k[0] != "spectral", ORDER.index(k[2]), k[1]))
    cols = [n for n, _, _ in judges] + [n for n, _, _ in guards]
    head = ["construction", "kind", "size", "weight"] + [f"{c} / weight" for c in cols] + ["spread (clang)"]
    if args.current:
        head += ["today", "weight / today"]
    print("\t".join(head))
    table = {}
    for k in keys:
        vals = [w[k] for _, _, w in judges if k in w]
        if len(vals) != len(judges):
            continue
        g = math.exp(sum(math.log(v) for v in vals) / len(vals))
        wt = max(1, round(g))
        table.setdefault(k[0], {}).setdefault(k[2], {})[k[1]] = wt
        ratios = [w[k] / g if k in w else float("nan") for _, _, w in judges + guards]
        spread = max(max(v / g, g / v) for v in vals)
        line = [k[0], k[2], str(k[1]), str(wt)] + [f"{r:.2f}" for r in ratios] + [f"{spread:.2f}"]
        if args.current:
            cur = CURRENT[k[0]].get(k[2])
            line += [str(cur), f"{g / cur:.2f}" if cur else "-"]
        print("\t".join(line))
    if args.json:
        json.dump(dict(judges=[n for n, _, _ in judges], guards=[n for n, _, _ in guards], table=table),
                  open(args.json, "w"), indent=1)


if __name__ == "__main__":
    main()
