#!/usr/bin/env python3
"""The time of each block under two placements, and the load that each placement predicts.

Two compilers (--faust-a, the one of the comparison, and --faust-b) compile the same programs :
spectral(N, R, d, P) for processes of spectral-processes.py and a phase vocoder round trip (atan2,
cos, sin), and convolve("a", 1, M) with one response. For each program, the two codes run in
alternation, --rounds times --passes passes over the same input, from the same cleared state, by
blocks of --block samples ; the time of a block is the shortest of its passes. The report gives
the worst block and the mean block of each, over the second half of the run, and the ratios b / a.

The load of a block is counted in the code itself : a second build of each program counts, in
each block, the units of each kind, size and span that FaustFFT, the products of convolve and the
loops of P run. The load weighs them by the table of the compiler b (unit_weights_table.hh and
the comment of each loop), and, for the compiler a, by the weights before the table (--old-a) or
by the same table. The report gives the correlation of the load with the time, then the least
squares fit of the time of the blocks of b on the load of each kind : the cost of a weight of the
kind, over that of the radix-4 stages (1 : the weight is right).
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
CONTRACT = "-O3 -march=native -fno-fast-math -ffp-contract=fast -fno-math-errno -fno-trapping-math"
KINDS = ["fwd4", "fwd4q1", "r2", "split", "merge", "inv4", "inv4q1", "cmac", "cmul", "place"]
OLD = [34, 16, 4, 28, 28, 34, 16, 8, 6]


def load_module(name):
    import importlib.util
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), HERE / f"{name}.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


HARNESS = r"""
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <tuple>
#include <vector>
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "faust/dsp/dsp.h"
#ifdef COUNT
static std::map<std::tuple<int, int, int>, long> counts;
static inline void faust_count(int kind, int size, int q, long n) { counts[std::make_tuple(kind, size, q)] += n; }
#endif
#include "PROGRAM"
struct Zone { Convolve* zone; int n, m; size_t bytes; };
struct BUI : public UI {
    std::vector<Zone> zones;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char*, FAUSTFLOAT*) override {}
    void addCheckButton(const char*, FAUSTFLOAT*) override {}
    void addVerticalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addHorizontalSlider(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addNumEntry(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
    void addConvolve(const char*, const char*, int channels, int length, size_t b, Convolve* z) override { zones.push_back(Zone{z, channels, length, b}); }
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
int main(int argc, char** argv)
{
    const long total = std::atol(argv[1]); const int block = std::atoi(argv[2]), passes = std::atoi(argv[3]);
    mydsp* d = new mydsp();
    BUI    ui;
    d->init(48000);
    d->buildUserInterface(&ui);
    unsigned r = 1u;
    auto     rnd = [&]() { r = r * 1664525u + 1013904223u; return double(r >> 8) / 8388608.0 - 1.0; };
    for (Zone& z : ui.zones) {
        void* data = nullptr;
        if (posix_memalign(&data, 64, z.bytes)) return 1;
        std::vector<double> h(size_t(z.n) * z.m);
        for (double& v : h) v = rnd() / 32;
        if (!d->prepare(z.zone, h.data(), (char*)data)) { std::fprintf(stderr, "prepare refuses the zone\n"); return 1; }
        z.zone->fData = data; z.zone->fCount = 1; z.zone->fCurrent = 0;
    }
    const int ni = d->getNumInputs(), no = d->getNumOutputs();
    std::vector<std::vector<FAUSTFLOAT>> in(ni, std::vector<FAUSTFLOAT>(total)), out(no, std::vector<FAUSTFLOAT>(block));
    for (auto& c : in) for (auto& v : c) v = FAUSTFLOAT(rnd());
    std::vector<FAUSTFLOAT*> ip(ni), op(no);
    for (int c = 0; c < no; c++) op[c] = out[c].data();
    const long         nb = total / block;
    std::vector<float> best(nb, 1e30f);
    for (int p = 0; p < passes; p++) {
        d->instanceClear();
        for (long b = 0; b < nb; b++) {
            for (int c = 0; c < ni; c++) ip[c] = &in[c][b * block];
#ifdef COUNT
            counts.clear();
            d->compute(block, ip.data(), op.data());
            for (auto& k : counts) std::printf("%ld %d %d %d %ld\n", b, std::get<0>(k.first), std::get<1>(k.first), std::get<2>(k.first), k.second);
#else
            const auto t0 = std::chrono::steady_clock::now();
            d->compute(block, ip.data(), op.data());
            const auto t1 = std::chrono::steady_clock::now();
            best[b] = std::min(best[b], float(std::chrono::duration<double, std::nano>(t1 - t0).count()));
#endif
        }
    }
#ifndef COUNT
    std::fwrite(best.data(), sizeof(float), nb, stdout);
#endif
    return 0;
}
"""


def count_hooks(code, places):
    """the calls of faust_count in the emitted code ; places : the weights of the loops, in order"""
    def one(s, pat, rep, need):
        s, n = re.subn(pat, rep, s)
        if need and n == 0:
            raise SystemExit(f"no hook for {pat}")
        return s
    code = one(code, r"(static void unit\(int kind, int Q, int M, [^{]*?\)\s*\{)",
               r"\1 faust_count(kind, M, Q, long(b1 - b0) * (k1 - k0));", True)
    code = one(code, r"(const int m = spart\[s\];)", r"\1 faust_count(m == P - 1 ? 8 : 7, L, 0, k1 - k0);",
               "FaustConvSegment" in code)
    it = iter(places)
    return re.sub(r"(const int lo = t\[t\[0\] \+ 2 \+ 2 \* e\], hi = t\[t\[0\] \+ 3 \+ 2 \* e\];)",
                  lambda m: m.group(1) + f" faust_count(9, {next(it)}, 0, hi - lo);", code)


def table_rows():
    text = (HERE.parents[1] / "compiler/generator/unit_weights_table.hh").read_text()
    return [tuple(map(int, m)) for m in re.findall(r"^    \{(\d+), (\d+), (\d+), (\d+)\},", text, re.M)]


def weight(rows, kind, size, q):
    """UnitWeights::unit"""
    lg = lambda x: max(x, 1).bit_length() - 1
    sizes = [r[1] for r in rows if r[0] == kind and lg(r[1]) % 2 == lg(size) % 2]
    s = min(sizes, key=lambda x: abs(lg(x) - lg(size)))
    return min((r for r in rows if r[0] == kind and r[1] == s), key=lambda r: abs(lg(r[2]) - lg(q)))[3]


def programs(spec):
    sp = load_module("spectral-processes")
    phase = ("par(k, M + 1, \\(re, im).(m(re, im) * cos(a(re, im)), m(re, im) * sin(a(re, im))))"
             " with { m(re, im) = sqrt(re * re + im * im); a(re, im) = atan2(im, re) * 1.01; }")
    for item in spec.split():
        f = item.split(":")
        if f[0] == "convolve":
            yield item, f'process = convolve("a", 1, {f[1]});\n'
            continue
        name, N, R, d = f[0].replace("_", " "), int(f[1]), int(f[2]), f[3]
        body = phase if name == "phase" else sp.PROCESSES[name][0]
        text = 'import("stdfaust.lib");\n' + f"N = {N};\nM = N / 2;\n"
        text += "".join(f"{k} = {v!r};\n" for k, v in sp.constants(N, R).items())
        yield item, text + f"P = {body};\nprocess = spectral(N, {R}, {d}, P);\n"


def run(cmd, env=None, binary=False):
    r = subprocess.run([str(c) for c in cmd], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if r.returncode != 0:
        raise SystemExit(f"failed ({r.returncode}) : {' '.join(map(str, cmd))}\n{r.stderr.decode()[:2000]}")
    return r.stdout if binary else r.stdout.decode()


DEFAULT = " ".join([f"{p}:{N}:{R}:{d}" for p in ("identity", "denoise", "cross_synthesis", "phase")
                    for N, R, d in ((4096, 1, "N/4"), (4096, 1, "N"), (4096, 4, "N/4"), (1024, 1, "N/4"), (1024, 4, "N"))]
                   + ["convolve:2048", "convolve:48000", "convolve:240000"])


def main():
    repo = HERE.parents[1]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust-a", type=Path, required=True)
    ap.add_argument("--faust-b", type=Path, default=repo / "build/bin/faust")
    ap.add_argument("--old-a", action="store_true", help="the compiler a has the weights before the table")
    ap.add_argument("--programs", default=DEFAULT, help="process:N:R:d and convolve:M, separated by spaces")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default=CONTRACT, help="ftz.h is always included")
    ap.add_argument("--samples", type=int, default=1 << 18, help="per pass ; at least 4 M for convolve")
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--passes", type=int, default=3)
    ap.add_argument("--rounds", type=int, default=7)
    ap.add_argument("--cpus", default="", help="taskset -c of the runs (Linux)")
    ap.add_argument("--work", type=Path)
    ap.add_argument("--tsv", type=Path, help="one line per program")
    args = ap.parse_args()
    work = Path(args.work or tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FAUST_LIB_PATH=str(repo / "libraries"))
    env.pop("FAUST_OPT", None)
    pin = ["taskset", "-c", args.cpus] if args.cpus else []
    rows = table_rows()
    head = []
    for n, f in (("a", args.faust_a), ("b", args.faust_b)):
        head.append(f"# {n} : " + next(l for l in run([f, "--version"]).splitlines() if l.startswith("Source commit")))
    head.append(f"# {run([args.cxx, '--version']).splitlines()[0]} ; {args.cxxflags} -include ftz.h ; blocks of {args.block},"
                f" the shortest of {args.passes} x {args.rounds} runs")
    used = [k for k in range(10)]
    head.append("program\tworst a, ns\tworst b, ns\tworst b / a\tmean a, ns\tmean b, ns\tmean b / a\tworst / mean, a\tworst / mean, b"
                "\tcorrelation a\tcorrelation b\tfixed, ns\t" + "\t".join(KINDS))
    print("\n".join(head), flush=True)
    lines = list(head)
    flags = args.cxxflags.split() + ["-std=c++17", "-DFAUSTFLOAT=double", "-w", "-include", str(HERE / "ftz.h"),
                                     f"-I{repo / 'architecture'}", f"-I{work}"]
    for item, text in programs(args.programs):
        tag = re.sub(r"[^A-Za-z0-9]", "_", item)
        (work / f"{tag}.dsp").write_text(text)
        total = max(args.samples, 4 * int(item.split(":")[1])) if item.startswith("convolve") else args.samples
        total -= total % args.block
        exe, load, kinds_b = {}, {}, None
        for n, faust in (("a", args.faust_a), ("b", args.faust_b)):
            cpp = work / f"{tag}_{n}.cpp"
            run([faust, "-lang", "ocpp", "-double", work / f"{tag}.dsp", "-o", cpp], env=env)
            code = cpp.read_text()
            old = args.old_a and n == "a"
            if old:  # the comment gives the counts ; before the comment, the identity only
                places = [4 + 2 * int(x) + 8 * int(y) for x, y in re.findall(r"// a place : (\d+) nodes of its own, and (\d+) div", code)]
            else:
                places = [int(x) for x in re.findall(r"// a place weighs (\d+) :", code)]
            (work / f"{tag}_{n}_count.cpp").write_text(count_hooks(code, places))
            for mode, src, extra in (("time", f"{tag}_{n}.cpp", []), ("count", f"{tag}_{n}_count.cpp", ["-DCOUNT"])):
                h = work / f"h_{tag}_{n}_{mode}.cpp"
                h.write_text(HARNESS.replace("PROGRAM", src))
                exe[n, mode] = h.with_suffix("")
                run([args.cxx, *flags, *extra, h, "-o", exe[n, mode]])
            per = np.zeros((total // args.block, 10))
            for l in run([exe[n, "count"], total, args.block, 1]).splitlines():
                b, k, size, q, units = map(int, l.split())
                w = size if k == 9 else OLD[k] if old else weight(rows, k, size, q)
                per[b, k] += units * w
            load[n] = per
        best = {}
        for _ in range(args.rounds):
            for n in "ab":
                t = np.frombuffer(run([*pin, exe[n, "time"], total, args.block, args.passes], binary=True), dtype=np.float32)
                best[n] = np.minimum(best[n], t) if n in best else t
        half = total // args.block // 2
        t = {n: best[n][half:] for n in "ab"}
        ld = {n: load[n][half:] for n in "ab"}
        corr = {n: np.corrcoef(ld[n].sum(axis=1), t[n])[0, 1] if ld[n].sum(axis=1).std() > 0 else float("nan") for n in "ab"}
        # the fit : the kinds of the forward and of the inverse radix 4 together are the unit
        cols = [k for k in used if ld["b"][:, k].any() and k != 5]
        X = np.column_stack([np.ones(len(t["b"]))] + [ld["b"][:, k] + (ld["b"][:, 5] if k == 0 else 0) for k in cols])
        fit = {}
        if np.linalg.matrix_rank(X) == X.shape[1]:
            c, *_ = np.linalg.lstsq(X, t["b"], rcond=None)
            fit = {k: c[1 + i] / c[1 + cols.index(0)] for i, k in enumerate(cols)}
            fixed = f"{c[0]:.0f}"
        else:
            fixed = "-"
        wa, wb, ma, mb = t["a"].max(), t["b"].max(), t["a"].mean(), t["b"].mean()
        line = "\t".join([item, f"{wa:.0f}", f"{wb:.0f}", f"{wb / wa:.3f}", f"{ma:.0f}", f"{mb:.0f}", f"{mb / ma:.3f}",
                          f"{wa / ma:.2f}", f"{wb / mb:.2f}", f"{corr['a']:.3f}", f"{corr['b']:.3f}", fixed]
                         + [f"{fit[k]:.2f}" if k in fit else "-" for k in used])
        print(line, flush=True)
        lines.append(line)
    if args.tsv:
        args.tsv.write_text("\n".join(lines) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
