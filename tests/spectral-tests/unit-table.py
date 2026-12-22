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

With --stages name=measures-stages.tsv (unit-costs.py --stages), one weight per kind, size and,
for the radix-4 stages with twiddles (fwd4, inv4), span Q : over the stages of a judge with the
same key, spectral and convolve together (one kernel, FaustFFT), the geometric mean, then over the
judges, rounded. --emit-cpp writes these rows as the table of the compiler
(compiler/generator/unit_weights_table.hh), with the command and the judges. --loops adds the
weights of a place of the loops of P (unit-costs.py --loops), and their report.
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


# ---- the weight of a place of a loop of the bins of P (unit-costs.py --loops)
#
# w(place) = max(p access, a arith, d div + s sqrt) + the sum over the calls of the weight of the function :
# the reads and writes of a place, its arithmetic, and the divider (divisions and square roots, one
# unit of the processor) overlap ; a call of the libm is scalar and does not. p : a quarter of the
# median, at M = 1024, of the processes of 4 accesses with few arithmetic operations and nothing else ;
# a : the slope of poly8 to poly16 ; d and s : the cost of div2 and div4, sqrt2 and sqrt4, bound by the
# divider, per division and per root ; a function : its variant fn-* less the model of the other
# operations of its body.
LOOP_CHEAP = ["scale", "poly1", "poly2", "max1", "max2", "base-w", "base-v", "gate", "gate-branch"]


def loop_model(m, r):
    ops = max(m["p"] * r["access"], m["a"] * r["arith"], m["d"] * r["div"] + m["s"] * r["sqrt"])
    calls = 0.0
    if r["functions"] != "-":
        for fn in r["functions"].split(","):
            name, n = fn.split(":")
            calls += int(n) * m["f"].get(name, float("nan"))
    return ops + calls


def fit_loops(arg):
    name, path = arg.split("=", 1)
    d = json.load(open(path))
    rows = [dict(r, w=r["ns"] / d["unit_ns"]) for r in d["rows"] if r["cons"] == "loop"]
    for r in rows:  # the bins and the states of a place (the synthetic processes read 2 bins, write 2)
        r["access"] = {"cross synthesis": 6, "freeze": 8, "blur": 6}.get(r["kind"], 4)
    by = {(r["kind"], r["size"]): r for r in rows}
    sizes = sorted({r["size"] for r in rows})
    ref = 1024 if 1024 in sizes else sizes[0]
    med = lambda v: sorted(v)[len(v) // 2]
    m = dict(p=med([by[(k, ref)]["w"] for k in LOOP_CHEAP if (k, ref) in by]) / 4, f={})
    w = lambda k: by[(k, ref)]["w"]
    m["a"] = (w("poly16") - w("poly8")) / 16
    m["d"] = geomean([w(k) / by[(k, ref)]["div"] for k in ("div2", "div4")])
    m["s"] = geomean([w(k) / by[(k, ref)]["sqrt"] for k in ("sqrt2", "sqrt4")])
    for r in rows:
        if r["kind"].startswith("fn-") and r["size"] == ref and r["functions"] != "-":
            fns = r["functions"].split(",")
            if len(fns) == 1 and fns[0].endswith(":1"):
                base = max(m["p"] * r["access"], m["a"] * r["arith"], m["d"] * r["div"] + m["s"] * r["sqrt"])
                m["f"][fns[0].split(":")[0]] = max(0.0, r["w"] - base)
    return name, d, m, rows


def geomean(v):
    return math.exp(sum(map(math.log, v)) / len(v))


def loops_table(args):
    """The common model : the geometric mean over the platforms of that of their judges (the judges of
    one machine share its divider and its libm) ; the divider, the dearest of the platforms : with
    the mean, the worst block of a process with divisions grew on the platform where they are the
    dearest (block-load.py). Its lines of C++, in tenths, and the report against each judge."""
    platform = dict(a.split("=", 1) for a in args.platform)
    fits = [fit_loops(a) for a in args.loops]
    guards = [fit_loops(a) for a in args.guard_loops]
    def common(get, combine=geomean):
        per = {}
        for name, _, mj, _ in fits:
            per.setdefault(platform.get(name, name), []).append(max(0.1, get(mj)))
        return combine([geomean(v) for v in per.values()])
    m = {k: common(lambda mj: mj[k], max if k in "ds" else geomean) for k in "pads"}
    m["f"] = {fn: common(lambda mj: mj["f"][fn]) for fn in sorted(set.intersection(*[set(f[2]["f"]) for f in fits]))}
    # the model as the compiler computes it, in tenths
    t = {k: max(1, round(10 * m[k])) for k in "pads"}
    tf = {fn: round(10 * v) for fn, v in m["f"].items()}
    names = [f[0] for f in fits + guards]
    print("\nthe weights of a place, in units\tcommon\t" + "\t".join(names))
    for k, label in zip("pads", ["access", "arith", "div", "sqrt"]):
        print(f"{label}\t{t[k] / 10:.1f}\t" + "\t".join(f"{f[2][k]:.2f}" for f in fits + guards))
    for fn in m["f"]:
        print(f"{fn}\t{tf[fn] / 10:.1f}\t" + "\t".join(f"{f[2]['f'].get(fn, float('nan')):.1f}" for f in fits + guards))
    print("\nprocess\tM\tmodel\t" + "\t".join(f"{n}, measured / own model\t{n}, measured / common model" for n in names))
    mm = dict({k: t[k] / 10 for k in "pads"}, f={fn: v / 10 for fn, v in tf.items()})
    for r in fits[0][3]:
        line = [r["kind"], str(r["size"]), f"{loop_model(mm, r):.1f}"]
        for _, _, mj, rows in fits + guards:
            q = [x for x in rows if (x["kind"], x["size"]) == (r["kind"], r["size"])]
            line += [f"{q[0]['w'] / loop_model(mj, q[0]):.2f}", f"{q[0]['w'] / loop_model(mm, q[0]):.2f}"] if q else ["-", "-"]
        print("\t".join(line))
    out = ["// A place of a loop of the bins of P, in tenths : an access, an arithmetic operation, a division, a",
           "// square root, then a call of each function"]
    for k, label in zip("pads", ["Access", "Arith", "Div", "Sqrt"]):
        out.append(f"static const int kPlace{label} = {t[k]};")
    out += ["struct FunctionWeight {", "    const char* name;", "    int         tenths;", "};",
            "static const FunctionWeight kFunctionWeights[] = {"]
    out += [f'    {{"{fn}", {v}}},' for fn, v in tf.items()] + ["};"]
    return out


def samples_table(args):
    """The costs per sample (sample-costs.py --json) : the geometric mean over the platforms of that of
    their judges ; direct : the mean cost of a coefficient from 128 to 1024 of them"""
    platform = dict(a.split("=", 1) for a in args.platform)
    KEYS = [("Head", "a coefficient of the head"), ("HeadFixed", "a channel of convolve, whatever its length"),
            ("Direct", "a non-zero coefficient of a FIR in direct form"), ("Segment", "a segment"), ("Part", "a part of a segment")]

    def load_samples(arg):
        name, path = arg.split("=", 1)
        d = json.load(open(path))
        n = [(int(k.split()[1]), v / d["unit_ns"]) for k, v in d["ns"].items() if k.startswith("direct ")]
        return name, dict(Head=d["head"], HeadFixed=d["head_fixed"], Direct=geomean([v / k for k, v in n if k >= 128]), Segment=d["segment"], Part=d["part"])
    judges, guards = [load_samples(a) for a in args.samples], [load_samples(a) for a in args.guard_samples]
    print("\nper sample, in units\tcommon\t" + "\t".join(n for n, _ in judges + guards))
    out = ["// The costs per sample of convolve and of the direct form, in tenths"]
    for k, label in KEYS:
        per = {}
        for name, d in judges:
            per.setdefault(platform.get(name, name), []).append(max(0.1, d[k]))
        w = round(10 * geomean([geomean(v) for v in per.values()]))
        print(f"{label}\t{w / 10}\t" + "\t".join(f"{d[k]:.2f}" for _, d in judges + guards))
        out.append(f"static const int kSample{k} = {w};  // {label}")
    return out


# the kinds of the table of the compiler, in the order of UnitWeights::Kind (unit_weights.hh)
CPP_KINDS = ["fwd4", "fwd4q1", "r2", "split", "merge", "inv4", "inv4q1", "cmac", "cmul"]


def load_stages(arg):
    """name=file.tsv : the header lines (#) and, per key (kind, size, Q), the weights of the stages"""
    name, path = arg.split("=", 1)
    head, w = [], {}
    cols = None
    for line in (l for f in path.split("+") for l in open(f)):  # several files of one judge : a.tsv+b.tsv
        line = line.rstrip("\n")
        if line.startswith("#"):
            head.append(line[2:])
            continue
        f = line.split("\t")
        if f[0] == "construction":
            cols = f
            continue
        if cols is None or len(f) != len(cols) or f[0] not in ("spectral", "convolve") or f[2] == "ref":
            continue
        r = dict(zip(cols, f))
        q = int(r["Q"]) if r["kind"] in ("fwd4", "inv4") else 0
        w.setdefault((r["kind"], int(r["size"]), q), []).append(float(r["weight"]))
    return name, head, {k: math.exp(sum(map(math.log, v)) / len(v)) for k, v in w.items()}


def stages_table(args):
    judges = [load_stages(a) for a in args.stages]
    guards = [load_stages(a) for a in args.guard_stages]
    keys = sorted(set().union(*[set(w) for _, _, w in judges]), key=lambda k: (CPP_KINDS.index(k[0]), k[1], -k[2]))
    print("kind\tsize\tQ\tweight\t" + "\t".join(f"{n} / weight" for n, _, _ in judges + guards) + "\tspread (clang)")
    rows = []
    for k in keys:
        vals = [w[k] for _, _, w in judges if k in w]
        if len(vals) != len(judges):
            continue
        g = math.exp(sum(map(math.log, vals)) / len(vals))
        wt = max(1, round(g))
        rows.append((k, wt))
        ratios = [w[k] / g if k in w else float("nan") for _, _, w in judges + guards]
        print(f"{k[0]}\t{k[1]}\t{k[2]}\t{wt}\t" + "\t".join(f"{r:.2f}" for r in ratios)
              + f"\t{max(max(v / g, g / v) for v in vals):.2f}")
    places = (loops_table(args) if args.loops else []) + (samples_table(args) if args.samples else [])
    if args.emit_cpp:
        out = ["// The weights of the units of the transforms, generated by tests/spectral-tests/unit-table.py",
               "// (LES-POIDS-MESURES) : do not edit. The command :",
               "//   unit-table.py " + " ".join(sys.argv[1:]),
               "// The judges (the geometric mean of their weights, rounded) :"]
        for n, head, _ in judges:
            out.append(f"//   {n} : " + " ; ".join(h for h in head if not h.startswith("/")))
        for n, head, _ in guards:
            out.append(f"//   {n} (guard, not in the table) : " + " ; ".join(h for h in head if not h.startswith("/")))
        out.append("// The rows : {kind, size of the complex FFT, span Q of a radix-4 stage with twiddles (0 : any), weight}")
        out.append("static const int kUnitWeightRows[][4] = {")
        for (kind, size, q), wt in rows:
            out.append(f"    {{{CPP_KINDS.index(kind)}, {size}, {q}, {wt}}},  // {kind}")
        out.append("};")
        out += places
        open(args.emit_cpp, "w").write("\n".join(out) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--judge", action="append", default=[], help="name=measures.json, enters the table")
    ap.add_argument("--guard", action="append", default=[], help="name=measures.json, reported only")
    ap.add_argument("--current", action="store_true", help="compare with the weights of the compiler today")
    ap.add_argument("--json", help="write the common table there")
    ap.add_argument("--stages", action="append", default=[], help="name=measures-stages.tsv, enters the table per stage")
    ap.add_argument("--guard-stages", action="append", default=[], help="name=measures-stages.tsv, reported only")
    ap.add_argument("--loops", action="append", default=[], help="name=measures.json of unit-costs.py --loops, enters the weights of a place")
    ap.add_argument("--guard-loops", action="append", default=[], help="name=measures.json, reported only")
    ap.add_argument("--samples", action="append", default=[], help="name=measures.json of sample-costs.py, enters the costs per sample")
    ap.add_argument("--guard-samples", action="append", default=[], help="name=measures.json, reported only")
    ap.add_argument("--platform", action="append", default=[], help="judge=platform : the judges of one machine")
    ap.add_argument("--emit-cpp", help="with --stages : write the rows of the table of the compiler there")
    args = ap.parse_args()
    if args.stages:
        stages_table(args)
        return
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
