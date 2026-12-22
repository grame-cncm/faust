#!/usr/bin/env python3
"""The cost of a unit of each kind, measured in the code that faust emits (LES-POIDS-MESURES).

For spectral(N, R, d, P), the program is the identity spectral(N, 1, N/4, si.bus(N + 2)), for each
size M = N/2 of its complex FFT. For convolve("a", 1, M), one program whose partition, forced by
FAUST_CONV_PARTITION, holds a segment of each size L. The harness includes the emitted code and
calls the rectangles of its table (FaustSpectral::unit, FaustConvSegment::unit), one kind of unit
of one size at a time, over all the rectangles of that kind in a frame, in the frame buffers of
the program. The units of a rectangle [b0, b1) x [k0, k1) are (b1 - b0)(k1 - k0) : butterflies,
pairs of places of the separation and the merge, bins of a product. The units of each stage are
checked against those of its template (M/4 per radix-4 stage, M/2 for the radix 2, M/2 + 1 pairs,
L + 1 bins).

A measure runs passes of the rectangles of a kind, by blocks of 64 passes, the data restored
between two blocks (untimed : the butterflies grow the values), until at least --min-ms ; the
cost of a unit is the time over the passes and the units. The kinds are measured in turn, and the
whole series --trials times ; the cost kept is the smallest. The report gives, per construction,
size and kind, the cost of a unit in ns, its weight in units of 1/34 of a butterfly of the stage
fwd4 of span 256 of the spectral kernel at the size 1024 (34 = that butterfly ; the row "ref"),
and the spread (the median over the smallest) ; with --stages, one line per stage.

With --loops, the loops of the bins of P : for each process, the program spectral(2M, 4, M/2, P)
for each size of --loop-sizes ; the harness calls the methods of its loops (fSpec0Loop*) over all
their slots, on the frame 0, the inputs drawn in [-1, 1] ; the unit is a place of the loop. The
processes : synthetic ones that differ by the number of operations of one class (poly, div, sqrt,
max, sin, exp), one call of each function of the libm and of maths.lib (fn-*, against the bases
of their arguments, base-*), and those of spectral-processes.py. The report gives, per process, the weight and
the counts of the compiler (the comment before each loop) and those of the operations in the emitted body, by
class and the calls by function, for the fit of the weight of a place.

The C++ compiler and its options : --cxx and --cxxflags, the execution contract by default.
"""

import argparse
import json
import os
import re
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
# the execution contract ; the harness is also compiled with -include ftz.h (flush-to-zero, next to this script)
CONTRACT = "-O3 -march=native -fno-fast-math -ffp-contract=fast -fno-math-errno -fno-trapping-math"

def _chain(step, k, init="re"):
    g = init
    for i in range(k):
        g = step(g, i)
    return g


# the synthetic processes of the loops : the body of \(re, im).(...), a family over the M + 1 bins
LOOPS = {"scale": "(re * 0.5, im * 0.25)"}
for _k in [1, 2, 4, 8, 16]:
    LOOPS[f"poly{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"({g} * im + {0.5 + i * 0.125})", _k)
for _k in [1, 2, 4]:
    LOOPS[f"div{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"(1 / ({g} * {g} + {1.5 + i * 0.25}))", _k)
    LOOPS[f"sqrt{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"sqrt({g} * {g} + {1.5 + i * 0.25})", _k)
    LOOPS[f"max{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"max({g} * im, {0.25 + i * 0.125})", _k)
    LOOPS[f"sin{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"sin({g} + {0.5 + i * 0.25})", _k)
for _k in [1, 2]:
    LOOPS[f"exp{_k}"] = "(re * g, im * g) with { g = %s; }" % _chain(lambda g, i: f"exp(0 - {g} * {g})", _k)
LOOPS["atan2"] = "(atan2(im, re), sqrt(re * re + im * im))"
# one call of each function of the libm, on an argument in its domain : u in (-1, 1), v >= 1.5, w
# in [-0.75, 1.25] ; the bases u, v and w alone, for the difference
_U, _V, _W = "(re / (abs(re) + 1.5))", "(re * re + 1.5)", "(re * 0.5 + 0.25)"
LOOPS["base-u"] = "(re * g, im * g) with { g = %s; }" % _U
LOOPS["base-v"] = "(re * g, im * g) with { g = %s; }" % _V
LOOPS["base-w"] = "(re * g, im * g) with { g = %s; }" % _W
# (the hyperbolic functions, cbrt and erf are foreign functions of maths.lib ; hypot, of two
# arguments, does not make a loop of the bins)
for _f, _a in [("sin", _W), ("cos", _W), ("tan", _W), ("atan", _W), ("exp", _W), ("ma.sinh", _W), ("ma.cosh", _W),
               ("ma.tanh", _W), ("ma.asinh", _W), ("ma.erf", _W), ("ma.cbrt", _V), ("floor", _W), ("ceil", _W),
               ("rint", _W), ("round", _W), ("asin", _U), ("acos", _U), ("ma.atanh", _U), ("log", _V), ("log10", _V),
               ("ma.acosh", _V), ("pow", f"{_V}, {_U}"), ("fmod", f"{_W}, 0.375"), ("remainder", f"{_W}, 0.375"),
               ("atan2", f"{_W}, {_V}")]:
    LOOPS[f"fn-{_f.replace('ma.', '')}"] = "(re * g, im * g) with { g = %s(%s); }" % (_f, _a)

# the functions of a body : their calls, by name
FUNCTIONS = ["sin", "cos", "tan", "atan2", "atan", "asin", "acos", "exp", "log10", "log", "pow", "sinh", "cosh",
             "tanh", "asinh", "acosh", "atanh", "erf", "cbrt", "floor", "ceil", "rint", "round", "fmod",
             "remainder"]
FUNCTION_RX = r"(?<![A-Za-z_0-9])(?:faust)?(" + "|".join(FUNCTIONS) + r")\("

# the classes of the operations of a body : the regular expressions that count them
OP_CLASSES = [
    ("arith", r" [-+*] |\(-|faustpower<|[<>]=? |== |!= | \? "),
    ("minmax", r"faustmaxk?\(|faustmink?\(|fabs\("),
    ("div", r" / "),
    ("sqrt", r"sqrt\("),
]

SPEC_KINDS = ["fwd4", "fwd4q1", "r2", "split", "merge", "inv4", "inv4q1"]
CONV_KINDS = ["fwd4", "fwd4q1", "r2", "split", "prod", "merge", "r2", "inv4", "inv4q1"]

HARNESS_HEAD = r"""
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "faust/dsp/dsp.h"
#define private public
#define protected public
#include "PROGRAM"
#undef private
#undef protected

static double now_ns()
{
    return double(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch()).count());
}

// a task : the rectangles of one kind of one size, run by pass(), the data put back by restore()
struct Task {
    std::string cons, kind;
    int         size, stage, q;
    long        units;  // per pass
    std::vector<double> best;
    void (*pass)(void*);
    void (*restore)(void*);
    void* ctx;
};
static std::vector<Task> tasks;

static double measure(Task& t, double min_ns)
{
    double total = 0;
    long   n     = 0;
    while (total < min_ns) {
        t.restore(t.ctx);
        const double t0 = now_ns();
        for (int i = 0; i < 64; i++) t.pass(t.ctx);
        total += now_ns() - t0;
        n += 64;
    }
    return total / (double(n) * double(t.units));
}

static unsigned rng = 12345u;
static double rnd() { rng = rng * 1664525u + 1013904223u; return (double(rng >> 8) / 16777216.0 - 0.5) * 1e-100; }

// ---- spectral
template <class Sp>
struct SpecCtx {
    const Sp*           sp;
    std::vector<int>    ents;
    std::vector<double> R, I, R0, I0;
};
template <class Sp>
static void specPass(void* c)
{
    SpecCtx<Sp>* x = (SpecCtx<Sp>*)c;
    for (int e : x->ents) x->sp->unit(x->sp->eStage[e], x->sp->eB0[e], x->sp->eB1[e], x->sp->eK0[e], x->sp->eK1[e], x->R.data(), x->I.data());
}
template <class Sp>
static void specRestore(void* c)
{
    SpecCtx<Sp>* x = (SpecCtx<Sp>*)c;
    std::memcpy(x->R.data(), x->R0.data(), x->R.size() * sizeof(double));
    std::memcpy(x->I.data(), x->I0.data(), x->I.size() * sizeof(double));
}
static const char* kSpecKinds[] = {"fwd4", "fwd4q1", "r2", "split", "merge", "inv4", "inv4q1"};
template <class Sp>
static void addSpectral(const Sp& sp, const int* tab, int M, bool perStage)
{
    const int ns = tab[0], ne = tab[3];
    std::vector<long> stageUnits(ns, 0);
    for (int e = 0; e < ne; e++) stageUnits[sp.eStage[e]] += long(sp.eB1[e] - sp.eB0[e]) * long(sp.eK1[e] - sp.eK0[e]);
    for (int s = 0; s < ns; s++) {
        const int k = sp.sKind[s];
        if (k > 6) continue;  // the loop of P (kP) : its places run by the method of the loop, not by unit
        const long exp = (k == 2) ? M / 2 : (k == 3 || k == 4) ? M / 2 + 1 : M / 4;
        if (stageUnits[s] != exp) { std::fprintf(stderr, "spectral M %d : stage %d of kind %d has %ld units, %ld expected\n", M, s, k, stageUnits[s], exp); std::exit(2); }
    }
    for (int k = 0; k < 7; k++) {
        std::vector<int> groups;  // the stages of the kind : one task, or one per stage
        for (int s = 0; s < ns; s++) if (sp.sKind[s] == k) groups.push_back(s);
        if (groups.empty()) continue;
        std::vector<std::vector<int>> sets;
        if (perStage) for (int s : groups) sets.push_back({s}); else sets.push_back(groups);
        for (auto& set : sets) {
            SpecCtx<Sp>* x = new SpecCtx<Sp>();
            x->sp = &sp;
            long units = 0;
            for (int e = 0; e < ne; e++)
                if (std::find(set.begin(), set.end(), sp.eStage[e]) != set.end()) { x->ents.push_back(e); units += long(sp.eB1[e] - sp.eB0[e]) * long(sp.eK1[e] - sp.eK0[e]); }
            x->R.resize(Sp::S); x->I.resize(Sp::S);
            for (auto& v : x->R) v = rnd();
            for (auto& v : x->I) v = rnd();
            x->R0 = x->R; x->I0 = x->I;
            tasks.push_back(Task{"spectral", kSpecKinds[k], M, perStage ? set[0] : -1, perStage ? sp.sQ[set[0]] : 0, units, {}, specPass<Sp>, specRestore<Sp>, x});
        }
    }
    // the reference unit : the stage fwd4 of span 256 at the size 1024, measured apart (with --stages,
    // it is one of the stages)
    if (M == 1024 && !perStage) {
        for (int s = 0; s < ns; s++) {
            if (sp.sKind[s] != 0 || sp.sQ[s] != 256) continue;
            SpecCtx<Sp>* x = new SpecCtx<Sp>();
            x->sp = &sp;
            long units = 0;
            for (int e = 0; e < ne; e++)
                if (sp.eStage[e] == s) { x->ents.push_back(e); units += long(sp.eB1[e] - sp.eB0[e]) * long(sp.eK1[e] - sp.eK0[e]); }
            x->R.resize(Sp::S); x->I.resize(Sp::S);
            for (auto& v : x->R) v = rnd();
            for (auto& v : x->I) v = rnd();
            x->R0 = x->R; x->I0 = x->I;
            tasks.push_back(Task{"spectral", "ref", M, s, 256, units, {}, specPass<Sp>, specRestore<Sp>, x});
        }
    }
}

// ---- convolve
template <class Seg>
struct ConvCtx {
    Seg*                seg;
    Seg*                saved;
    std::vector<int>    ents;
    std::vector<double> data;
    int                 nums[256];
};
template <class Seg>
static void convPass(void* c)
{
    ConvCtx<Seg>* x = (ConvCtx<Seg>*)c;
    for (int e : x->ents) x->seg->unit(x->seg->estg[e], x->seg->eb0[e], x->seg->eb1[e], x->seg->ek0[e], x->seg->ek1[e], 0, (const char*)x->data.data(), Seg::BYTES, 1, x->nums);
}
template <class Seg>
static void convRestore(void* c)
{
    ConvCtx<Seg>* x = (ConvCtx<Seg>*)c;
    std::memcpy((void*)x->seg, (const void*)x->saved, sizeof(Seg));
}
// ---- the loops of the bins of P
static void fillLoop(double* a, int n)
{
    unsigned r = 987654321u;
    for (int i = 0; i < n; i++) { r = r * 1664525u + 1013904223u; a[i] = double(r >> 8) / 8388608.0 - 1.0; }
}
static long placesOf(const int* t)
{
    long n = 0;
    for (int e = 0; e < t[1 + t[0]]; e++) n += t[t[0] + 3 + 2 * e] - t[t[0] + 2 + 2 * e];
    return n;
}

static const char* kConvKinds[] = {"fwd4", "fwd4q1", "r2", "split", "prod", "merge", "r2", "inv4", "inv4q1"};
template <class Seg>
static void addConvolve(const int* tab, int L, int P, bool perStage)
{
    Seg* seg = new Seg();
    seg->init(tab);
    seg->clear();
    const int ns = tab[0];
    // es holds the SPANG + 1 starts of the slots, then come the stages of the entries (convolve_code.hh)
    const int slots = int(seg->estg - seg->es) - 1;
    const int nent = seg->es[slots];
    for (int f = 0; f < Seg::M + 1 + 64; f++) {
        for (int g = 0; g < int(sizeof(seg->fre) / sizeof(seg->fre[0])); g++) { seg->fre[g][f] = rnd(); seg->fim[g][f] = rnd(); }
        for (int g = 0; g < int(sizeof(seg->are) / sizeof(seg->are[0])); g++) { seg->are[g][f] = rnd(); seg->aim[g][f] = rnd(); }
    }
    std::vector<long> stageUnits(ns, 0);
    for (int e = 0; e < nent; e++) stageUnits[seg->estg[e]] += long(seg->eb1[e] - seg->eb0[e]) * long(seg->ek1[e] - seg->ek0[e]);
    for (int s = 0; s < ns; s++) {
        const int  k   = seg->skind[s];
        const long exp = (k == 2 || k == 6) ? L / 2 : (k == 3 || k == 5) ? L / 2 + 1 : (k == 4) ? L + 1 : L / 4;
        if (stageUnits[s] != exp) { std::fprintf(stderr, "convolve L %d : stage %d of kind %d has %ld units, %ld expected\n", L, s, k, stageUnits[s], exp); std::exit(2); }
    }
    Seg* saved = new Seg(*seg);
    // the kinds : the products split into the first one (cmul, the part P - 1) and the others (cmac)
    struct Key { std::string name; std::vector<int> stages; };
    std::vector<Key> keys;
    auto push = [&](const std::string& name, int s) {
        for (auto& k : keys) if (k.name == name) { k.stages.push_back(s); return; }
        keys.push_back(Key{name, {s}});
    };
    for (int s = 0; s < ns; s++) {
        const int k = seg->skind[s];
        std::string name = kConvKinds[k];
        if (k == 4) name = (seg->spart[s] == P - 1) ? "cmul" : "cmac";
        if (perStage) name += "@" + std::to_string(s);
        push(name, s);
    }
    for (auto& key : keys) {
        ConvCtx<Seg>* x = new ConvCtx<Seg>();
        x->seg = seg; x->saved = saved;
        std::memset(x->nums, 0, sizeof(x->nums));
        x->data.resize(2 * P * (L + 1 + 64) + 64);
        for (auto& v : x->data) v = rnd() * 1e100;
        long units = 0;
        for (int e = 0; e < nent; e++)
            if (std::find(key.stages.begin(), key.stages.end(), seg->estg[e]) != key.stages.end()) { x->ents.push_back(e); units += long(seg->eb1[e] - seg->eb0[e]) * long(seg->ek1[e] - seg->ek0[e]); }
        std::string kind = key.name.substr(0, key.name.find('@'));
        tasks.push_back(Task{"convolve", kind, L, perStage ? key.stages[0] : -1, perStage ? seg->sq[key.stages[0]] : 0, units, {}, convPass<Seg>, convRestore<Seg>, x});
    }
}
"""

HARNESS_MAIN = r"""
int main(int argc, char** argv)
{
    const double min_ns   = std::atof(argv[1]) * 1e6;
    const bool   perStage = argc > 2 && std::string(argv[2]) == "stages";
    REGISTER
    for (auto& task : tasks) {
        const double ns = measure(task, min_ns);
        std::printf("%s\t%d\t%s\t%d\t%d\t%ld\t%.6f\n", task.cons.c_str(), task.size, task.kind.c_str(), task.stage, task.q,
                    task.units, ns);
    }
    return 0;
}
"""


def run(cmd, env=None, cwd=None):
    r = subprocess.run(cmd, env=env, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stderr)
        raise SystemExit(f"failed ({r.returncode}) : {' '.join(cmd)}")
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def conv_partition(sizes, alpha=0.5, head=128):
    """A partition holding one segment of each size, in increasing order : each segment has the
    parts that give the next one its margin, and two at least : the first product of an accumulator
    (cmul) and one of the others (cmac)."""
    parts, o = [], head
    for i, L in enumerate(sizes):
        if i + 1 < len(sizes):
            nxt = sizes[i + 1]
            need = int(alpha * nxt + nxt - 1)  # o + L P - nxt + 1 >= alpha nxt
            P = max(2, -(-(need - o) // L))
        else:
            P = 2
        parts.append((L, P))
        o += L * P
    return parts, o


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", required=True)
    ap.add_argument("--lib", help="FAUST_LIB_PATH (default : the libraries of the faust tree)")
    ap.add_argument("--arch", help="the architecture directory (default : the one of the faust tree)")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default=CONTRACT)
    ap.add_argument("--spectral-sizes", default="32,64,128,256,512,1024,2048,4096", help="M = N/2")
    ap.add_argument("--convolve-sizes", default="64,128,256,512,1024,2048,4096,8192,16384", help="L")
    ap.add_argument("--min-ms", type=float, default=10.0)
    ap.add_argument("--trials", type=int, default=7)
    ap.add_argument("--stages", action="store_true", help="one line per stage instead of per kind")
    ap.add_argument("--loops", help="the processes of the loops of P, a comma list or all (default : none)")
    ap.add_argument("--loop-sizes", default="1024", help="M = N/2 of the programs of the loops")
    ap.add_argument("--work", required=True, help="a directory for the programs and the harness")
    ap.add_argument("--json", help="write the measures there")
    args = ap.parse_args()

    faust = Path(args.faust).resolve()
    tree = faust.parent.parent.parent
    lib = args.lib or str(tree / "libraries")
    arch = args.arch or str(tree / "architecture")
    work = Path(args.work)
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FAUST_LIB_PATH=lib)
    env.pop("FAUST_CONV_PARTITION", None)
    version = run([str(faust), "--version"], env=env)
    commit = next((l for l in version.splitlines() if l.startswith("Source commit")), "Source commit: ?")
    cxxv = run([args.cxx, "--version"]).splitlines()[0]

    includes, registers = [], []
    for M in [int(x) for x in args.spectral_sizes.split(",") if x]:
        N = 2 * M
        dsp = work / f"spec{M}.dsp"
        dsp.write_text(f'import("stdfaust.lib");\nprocess = spectral({N}, 1, {N // 4}, si.bus({N + 2}));\n')
        cpp = work / f"spec{M}.cpp"
        run([str(faust), "-lang", "ocpp", "-double", str(dsp), "-o", str(cpp), "-cn", f"spec{M}"], env=env)
        includes.append(cpp.name)
        registers.append(f"{{ static spec{M} d; d.fSpec0.init(spec{M}::fSpec0Table()); "
                         f"addSpectral(d.fSpec0, spec{M}::fSpec0Table(), {M}, perStage); }}")
    csizes = [int(x) for x in args.convolve_sizes.split(",") if x]
    if csizes:
        # the chain of all the sizes up to the largest one asked : the margins of the large segments
        # need the small ones before them ; only the sizes asked are measured
        chain = [1 << e for e in range(6, 17) if (1 << e) <= max(csizes)]
        parts, m = conv_partition(chain)
        dsp = work / "conv.dsp"
        dsp.write_text(f'process = convolve("a", 1, {m});\n')
        cpp = work / "conv.cpp"
        penv = dict(env, FAUST_CONV_PARTITION=",".join(f"{L}:{P}" for L, P in parts))
        run([str(faust), "-lang", "ocpp", "-double", str(dsp), "-o", str(cpp), "-cn", "convdsp"], env=penv)
        text = cpp.read_text()
        segs = re.findall(r"typedef FaustConvSegment<T, (\d+), (\d+), (\d+), \d+, \d+, GR, \d+, LMAX, NR> S(\d+);", text)
        if [(int(a), int(b)) for a, b, _, _ in segs] != parts:
            raise SystemExit(f"the emitted partition {segs} is not the forced one {parts}")
        name = re.search(r"struct (FaustConvolveM\d+) \{", text).group(1)
        includes.append(cpp.name)
        registers.append(" ".join(f"addConvolve<convdsp::{name}::S{i}>(convdsp::{name}::table{i}(), {L}, {P}, perStage);"
                                  for L, P, _, i in segs if int(L) in csizes))

    loopInfo = {}
    if args.loops:
        procs = dict(LOOPS)
        import importlib.util
        spec = importlib.util.spec_from_file_location("spectral_processes", HERE / "spectral-processes.py")
        sp = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(sp)
        names = list(procs) + [n for n in sp.PROCESSES if n != "identity"] if args.loops == "all" else args.loops.split(",")
        for M in [int(x) for x in args.loop_sizes.split(",") if x]:
            N = 2 * M
            for name in names:
                if name in procs:
                    body, nin, cs = f"par(k, M + 1, \\(re, im).({procs[name]}))", 1, {}
                else:
                    body, nin = sp.PROCESSES[name][0], sp.PROCESSES[name][1]
                    cs = sp.constants(N, 4)
                ident = re.sub(r"[^a-z0-9]", "_", name) + f"_{M}"
                text = 'import("stdfaust.lib");\n' + f"N = {N};\nM = N / 2;\n"
                text += "".join(f"{k} = {v!r};\n" for k, v in cs.items())
                text += f"P = {body};\nprocess = spectral(N, 4, N / 4, P);\n"
                dsp = work / f"loop_{ident}.dsp"
                dsp.write_text(text)
                cpp = work / f"loop_{ident}.cpp"
                run([str(faust), "-lang", "ocpp", "-double", str(dsp), "-o", str(cpp), "-cn", f"loop_{ident}"], env=env)
                code = cpp.read_text()
                loops = re.findall(r"void (fSpec0Loop\d+)\(int slot, int iSpecI, int iSpecO\)", code)
                if not loops:
                    # a process whose bins are not one family (brickwall), or whose function the
                    # loops do not take (erf)
                    sys.stderr.write(f"{name} : no loop of the bins at M = {M}, left out\n")
                    continue
                comp = re.findall(r"// a place weighs (\d+) : (.*)", code)  # the weight and the counts of the compiler
                bodies = re.findall(r"for \(int c = lo; c < hi; c\+\+\) \{(.*)\}", code)
                ops = {c: sum(len(re.findall(rx, b)) for b in bodies) for c, rx in OP_CLASSES}
                fns = {}
                for b in bodies:
                    for f in re.findall(FUNCTION_RX, b):
                        fns[f] = fns.get(f, 0) + 1
                ops["functions"] = ",".join(f"{f}:{n}" for f, n in sorted(fns.items())) or "-"
                ins = sorted(set(re.findall(r"double \t(fSpecIn\d+[RI])\[\d+\];", code)))
                cls = f"loop_{ident}"
                calls = " ".join(f"d->{l}(s, 0, 0);" for l in loops)
                fills = " ".join(f"fillLoop(d.{a}, int(sizeof(d.{a}) / sizeof(double)));" for a in ins)
                includes.append(cpp.name)
                registers.append(f"{{ static {cls} d; d.init(48000); {fills} "
                                 f"tasks.push_back(Task{{\"loop\", \"{name}\", {M}, -1, 0, placesOf({cls}::fSpec0Places()), {{}}, "
                                 f"[](void* c) {{ {cls}* d = ({cls}*)c; const int* t = {cls}::fSpec0Places(); for (int s = 0; s < t[0]; s++) {{ {calls} }} }}, "
                                 f"[](void*) {{}}, &d}}); }}")
                loopInfo[(name, M)] = dict(place_weight=sum(int(w) for w, _ in comp), compiler=" + ".join(c for _, c in comp), loops=len(loops), **ops)

    # one harness per program (two emitted programs do not compile in one translation unit) ; the
    # trials run the harnesses in turn, so that every kind is measured once per trial
    flags = args.cxxflags.split() + ["-std=c++17", "-DFAUSTFLOAT=double", "-include", str(HERE / "ftz.h"), "-I" + arch, "-I" + str(work)]
    exes = []
    for inc, reg in zip(includes, registers):
        stem = Path(inc).stem
        h = work / f"harness-{stem}.cpp"
        h.write_text(HARNESS_HEAD.replace("PROGRAM", inc) + HARNESS_MAIN.replace("REGISTER", reg))
        exe = work / f"harness-{stem}"
        run([args.cxx] + flags + [str(h), "-o", str(exe)])
        exes.append(exe)
    samples = {}
    for t in range(args.trials):
        for exe in exes:
            out = run([str(exe), str(args.min_ms)] + (["stages"] if args.stages else []))
            for line in out.strip().splitlines():
                cons, size, kind, stage, q, units, ns = line.split("\t")
                key = (cons, int(size), kind, int(stage), int(q), int(units))
                samples.setdefault(key, []).append(float(ns))
    rows = []
    for (cons, size, kind, stage, q, units), v in samples.items():
        rows.append(dict(cons=cons, size=size, kind=kind, stage=stage, q=q, units=units,
                         ns=min(v), spread=statistics.median(v) / min(v)))
        if cons == "loop":
            rows[-1].update(loopInfo[(kind, size)])
    ref = [r for r in rows if r["cons"] == "spectral" and r["size"] == 1024 and r["q"] == 256 and r["stage"] != -1
           and r["kind"] in ("ref", "fwd4")]
    unit = ref[0]["ns"] / 34 if len(ref) == 1 else None
    print(f"# {faust}\n# {commit}\n# {cxxv} ; {args.cxxflags} -include ftz.h\n# min {args.min_ms} ms per measure, {args.trials} trials")
    if unit:
        print(f"# the unit : 1/34 of a butterfly of the stage fwd4 of span 256 of spectral at 1024 = {unit * 1000:.2f} ps")
    print("construction\tsize\tkind\tstage\tQ\tunits per frame\tns per unit\tweight\tspread")
    for r in rows:
        if r["cons"] == "loop":
            continue
        w = f"{r['ns'] / unit:.1f}" if unit else "-"
        print(f"{r['cons']}\t{r['size']}\t{r['kind']}\t{r['stage']}\t{r['q']}\t{r['units']}\t{r['ns']:.4f}\t{w}\t{r['spread']:.3f}")
    lrows = [r for r in rows if r["cons"] == "loop"]
    if lrows:
        cl = [c for c, _ in OP_CLASSES] + ["functions"]
        print("\nprocess\tM\tplaces\tloops\t" + "\t".join(cl) + "\tns per place\tweight\tspread\tweight in the compiler\tcounts of the compiler")
        for r in lrows:
            w = f"{r['ns'] / unit:.1f}" if unit else "-"
            print(f"{r['kind']}\t{r['size']}\t{r['units']}\t{r['loops']}\t" + "\t".join(str(r[c]) for c in cl)
                  + f"\t{r['ns']:.4f}\t{w}\t{r['spread']:.3f}\t{r['place_weight']}\t{r['compiler']}")
    if args.json:
        Path(args.json).write_text(json.dumps(dict(faust=str(faust), commit=commit, cxx=cxxv, cxxflags=args.cxxflags + " -include ftz.h",
                                                   min_ms=args.min_ms, trials=args.trials, unit_ns=unit, rows=rows), indent=1))


if __name__ == "__main__":
    main()
