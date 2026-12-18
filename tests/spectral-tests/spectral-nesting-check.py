#!/usr/bin/env python3
"""Check spectral(N, R, d, P) nested with the other clock regions, against a model of each nesting.

The clock regions compose : a region is a circuit of the clock where it is placed, and the
semantics of a nesting is the composition of the semantics of each region.

- ondemand(C)(h) runs C at the instants where h is 1, on its inputs at these instants, and holds
  its outputs between two of them ;
- upsampling(C)(n) runs C n times per instant of its clock, on its inputs held, and gives the
  value of the last run ;
- downsampling(C)(n) runs C at the instants 0, n, 2n... of its clock and holds its outputs ;
- interleaved(1, 1, C) gives C the frames of its input and unrolls the results ;
- spectral(N, R, d, P) is the definition of spectral-construct-check.py, on the instants of the
  clock where it is placed ; P runs once per frame, on the clock of the frames.

Two families of programs :

- a spectral in a region (ondemand, upsampling, downsampling, both, interleaved, beside the same
  spectral on the base clock), two spectrals in series, a recursion through a spectral : the model runs the spectral model on the sequence of the instants
  of the region, then maps its outputs back to the base clock ;
- a region in P (ondemand, upsampling, downsampling, interleaved, a spectral in P), a table and a
  long delay in P, ma.SR in P : the region
  runs on the clock of the frames, the model is a model of P frame by frame.

ma.SR is the rate of the clock where it is read : the rate of the host bounded to [50, 192000],
then multiplied by N in an upsampling by N and divided by N in a downsampling by N. The cases
"... at <rate> : ma.SR in P" run the program at that host rate and check the rate seen in P.

The controls read in P take their value at the end of the frame, the instant of the clock of the
spectral, mapped to the instant of the base clock where it falls.

Each program is run under several partitions of the samples in blocks (mixed sizes, blocks of one
sample, odd sizes with empty blocks, one block) : the samples must match the model in each one, a
program without control must give the same samples, bit for bit, in every partition, and a second
pass after instanceClear must give the samples of the first one, bit for bit.

--plant sample changes one sample of each run by 1e-9 of the largest one (1e-3 in float) : every
check must then fail.
"""

import argparse
import importlib.util
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("construct", HERE / "spectral-construct-check.py")
construct = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(construct)

SR = 48000

HARNESS = r"""
#ifndef FAUSTFLOAT
#define FAUSTFLOAT double
#endif
#ifndef HOST_SR
#define HOST_SR 48000
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
struct RUI : public UI {
    std::map<std::string, FAUSTFLOAT*> z;
    void openTabBox(const char*) override {}
    void openHorizontalBox(const char*) override {}
    void openVerticalBox(const char*) override {}
    void closeBox() override {}
    void addButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addCheckButton(const char* l, FAUSTFLOAT* p) override { z[l] = p; }
    void addVerticalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalSlider(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addNumEntry(const char* l, FAUSTFLOAT* p, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT, FAUSTFLOAT) override { z[l] = p; }
    void addHorizontalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addVerticalBargraph(const char*, FAUSTFLOAT*, FAUSTFLOAT, FAUSTFLOAT) override {}
    void addSoundfile(const char*, const char*, Soundfile**) override {}
    void declare(FAUSTFLOAT*, const char*, const char*) override {}
};
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
// argv : total, then the sizes of the blocks, repeated until the total is reached
int main(int argc, char** argv) {
    long total = atol(argv[1]);
    std::vector<int> blocks;
    for (int a = 2; a < argc; a++) blocks.push_back(atoi(argv[a]));
    mydsp d; RUI ui; d.init(HOST_SR); d.buildUserInterface(&ui);
    const int ni = d.getNumInputs(), no = d.getNumOutputs();
    std::vector<std::vector<FAUSTFLOAT>> in(ni, std::vector<FAUSTFLOAT>(total + 1)), out(no, std::vector<FAUSTFLOAT>(total + 1));
    std::vector<FAUSTFLOAT*> ip(ni), op(no);
    // two passes : the second one after instanceClear, which must give the same samples
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) { d.instanceClear(); printf("#\n"); }
        long done = 0;
        for (size_t k = 0; done < total; k++) {
            int b = blocks[k % blocks.size()];
            if (done + b > total) b = (int)(total - done);
            for (int c = 0; c < ni; c++) {
                for (int i = 0; i < b; i++) in[c][i] = (FAUSTFLOAT)input_sample(done + i + 1000003L * c);
                ip[c] = in[c].data();
            }
            for (int c = 0; c < no; c++) op[c] = out[c].data();
            // a control that changes at each block, empty blocks included
            if (ui.z.count("v")) { *ui.z["v"] = (FAUSTFLOAT)(0.25 * (1 + k % 3)); }
            d.compute(b, ip.data(), op.data());
            for (int i = 0; i < b; i++) {
                for (int c = 0; c < no; c++) printf("%.17g ", (double)out[c][i]);
                printf("\n");
            }
            done += b;
        }
    }
    return 0;
}
"""

PARTITIONS = {
    "mixed": [7, 1, 64, 3, 165, 33, 128, 2],
    "ones": [1],
    "odd": [5, 0, 13, 1, 0, 31, 2],
    "whole": [1 << 30],
}


def control_at(t, blocks):
    """the value of the control v at the base instant t : 0.25 (1 + k mod 3) in the block k"""
    k, start = 0, 0
    while start + blocks[k % len(blocks)] <= t:
        start += blocks[k % len(blocks)]
        k += 1
    return 0.25 * (1 + k % 3)


def every(n, t):
    return (t + 1) % n == 0


# -- P, its model frame by frame : proc(X, state, ctl(t)) -> (bins, state) ----------------------
# ctl(t) is the control v at the end of the frame that ends at the instant t of the spectral clock

def p_identity():
    return "si.bus(N + 2)", lambda X, st, c: ([X[0]], st)


def p_previous():
    return "par(k, N + 2, mem)", lambda X, st, c: ([st if st is not None else np.zeros_like(X[0])], X[0])


def p_count():
    return ("+(fc), si.bus(N + 1)",
            lambda X, st, c: ([X[0] + np.eye(1, len(X[0]), 0)[0] * ((st or 0) + 1)], (st or 0) + 1))


def p_control():
    return "par(k, N + 2, *(v))", lambda X, st, c: ([X[0] * c], st)


def p_sr():
    return "+(ma.SR), si.bus(N + 1)", None  # its model depends on the rate seen, given by the case


OUTER_P = {"identity": p_identity, "previous frame": p_previous, "frame count": p_count,
           "control of the frame end": p_control}


# -- the outer regions : the instants of the region, as instants of the base clock -------------

def outer_ondemand(T):
    """ondemand(S)(every(3)) : the instants of the region, and for each base instant the last
    instant of the region at or before it"""
    idx = [t for t in range(T) if every(3, t)]
    return idx


def run_spectral(xs, N, R, d, proc, nout, base_of):
    """the spectral model on the sequences xs of its clock ; base_of(i) is the base instant of its
    instant i, where the controls are read"""
    return construct.model(xs, N, R, d, lambda X, st, t: proc(X, st, base_of(t)), nout)


def model_outer(kind, xs, N, R, d, proc, ctl):
    T = len(xs[0])
    if kind == "base":
        ys = run_spectral(xs, N, R, d, lambda X, st, b: proc(X, st, ctl(b)), 1, lambda t: t)
        return ys
    if kind == "ondemand":
        idx = outer_ondemand(T)
        sub = [x[idx] for x in xs]
        ys = run_spectral(sub, N, R, d, lambda X, st, b: proc(X, st, ctl(b)), 1, lambda t: idx[t])
        out = np.zeros(T)
        j = -1
        for t in range(T):
            while j + 1 < len(idx) and idx[j + 1] <= t:
                j += 1
            out[t] = ys[0][j] if j >= 0 else 0.0
        return [out]
    if kind == "upsampling":
        n = 4
        up = [np.repeat(x, n) for x in xs]
        ys = run_spectral(up, N, R, d, lambda X, st, b: proc(X, st, ctl(b)), 1, lambda t: t // n)
        return [ys[0][n - 1::n]]
    if kind == "downsampling":
        n = 4
        sub = [x[0::n] for x in xs]
        ys = run_spectral(sub, N, R, d, lambda X, st, b: proc(X, st, ctl(b)), 1, lambda t: n * t)
        return [ys[0][np.arange(T) // n]]
    if kind == "updown":
        return model_outer("base", xs, N, R, d, proc, ctl)
    if kind == "interleaved":
        return model_outer("base", xs, N, R, d, proc, ctl)
    if kind == "beside":
        a = model_outer("ondemand2", xs, N, R, d, proc, ctl)[0]
        b = model_outer("base", xs, N, R, d, proc, ctl)[0]
        return [a + b]
    if kind == "series":
        a = model_outer("base", xs, N, R, d, proc, ctl)
        return model_outer("base", a, N, R, d, proc, ctl)
    if kind == "recursion":
        return model_recursion(xs[0], N, R, d, lambda X, st, b: proc(X, st, ctl(b)))
    if kind == "ondemand2":
        idx = [t for t in range(T) if every(2, t)]
        sub = [x[idx] for x in xs]
        ys = run_spectral(sub, N, R, d, lambda X, st, b: proc(X, st, ctl(b)), 1, lambda t: idx[t])
        out = np.zeros(T)
        j = -1
        for t in range(T):
            while j + 1 < len(idx) and idx[j + 1] <= t:
                j += 1
            out[t] = ys[0][j] if j >= 0 else 0.0
        return [out]
    raise ValueError(kind)


def model_recursion(x, N, R, d, proc):
    """(+ : S) ~ *(0.5) : the input of S at t is x(t) + 0.5 y(t - 1), and a frame that ends at t
    adds its sample j to the output at t + d + j, so that y(t) is known once the frame of t is
    added. The model runs instant by instant."""
    h = N // R
    T = len(x)
    a, s = construct.windows(N, R)
    u = np.zeros(T)
    acc = np.zeros(T + N + d)
    y = np.zeros(T)
    state = None
    for t in range(T):
        u[t] = x[t] + (0.5 * y[t - 1] if t > 0 else 0.0)
        if t >= h - 1 and (t - (h - 1)) % h == 0:
            fr = np.zeros(N)
            src = u[max(t - N + 1, 0):t + 1]
            fr[N - len(src):] = src
            Y, state = proc([np.fft.rfft(a * fr)], state, t)
            acc[t + d:t + d + N] += s * np.fft.irfft(Y[0], N)
        y[t] = acc[t]
    return [y]


OUTER = {
    "base": "process = S;",
    "series": "process = S : S;",
    "recursion": "process = (+ : S) ~ *(0.5);",
    "ondemand": "process = ondemand(S)(every(3));",
    "upsampling": "process = upsampling(S)(4);",
    "downsampling": "process = downsampling(S)(4);",
    "updown": "process = upsampling(downsampling(S)(2))(2);",
    "interleaved": "process = interleaved(1, 1, S);",
    "beside": "process = _ <: ondemand(S)(every(2)), S :> _;",
}


# -- the regions in P : P and its model frame by frame -------------------------------------------

def inner_cases(N):
    M = N // 2
    zero = np.zeros(M + 1, complex)

    def od(X, st, c):  # ondemand(si.bus(N + 2))(fc % 2 == 0) : the frames 2, 4... (fc from 1)
        n, held = st if st is not None else (0, zero)
        n += 1
        held = X[0] if n % 2 == 0 else held
        return [held], (n, held)

    def od_ctl(X, st, c):  # ondemand(par(k, N + 2, *(v)))(fc % 2 == 0)
        n, held = st if st is not None else (0, zero)
        n += 1
        held = X[0] * c if n % 2 == 0 else held
        return [held], (n, held)

    def up(X, st, c):  # upsampling(par(k, N + 2, + ~ *(0.5)))(3)
        s = st if st is not None else zero
        for _ in range(3):
            s = X[0] + 0.5 * s
        return [s], s

    def down(X, st, c):  # downsampling(si.bus(N + 2))(2) : the frames 0, 2, 4... of P
        n, held = st if st is not None else (0, zero)
        held = X[0] if n % 2 == 0 else held
        return [held], (n + 1, held)

    def delayed_bin0(k):  # the real part of the bin 0 delayed by k frames
        def proc(X, st, c):
            hist = st if st is not None else []
            hist = hist + [X[0][0].real]
            Y = X[0].copy()
            Y[0] = hist[-1 - k] if len(hist) > k else 0.0
            return [Y], hist
        return proc

    def sr(X, st, c):
        Y = X[0].copy()
        Y[0] += SR
        return [Y], st

    def table(X, st, c):  # a gain read in a table at the frame count fc % 4, fc from 1
        n = (st or 0) + 1
        return [X[0] * [0.5, 1.0, 0.25, 0.75][n % 4]], n

    def long_delay(X, st, c):  # par(k, N + 2, @(20)) : the bins of 20 frames ago
        hist = (st or []) + [X[0]]
        return [hist[-21] if len(hist) > 20 else zero], hist[-21:]

    return {
        "a table in P": ("par(k, N + 2, *(rdtable(waveform{0.5, 1, 0.25, 0.75}, fc % 4)))", table, False),
        "a long delay in P": ("par(k, N + 2, @(20))", long_delay, False),
        "ondemand in P": ("ondemand(si.bus(N + 2))(fc % 2 == 0)", od, False),
        "ondemand in P, a control": ("ondemand(par(k, N + 2, *(v)))(fc % 2 == 0)", od_ctl, True),
        "upsampling in P": ("upsampling(par(k, N + 2, + ~ *(0.5)))(3)", up, False),
        "downsampling in P": ("downsampling(si.bus(N + 2))(2)", down, False),
        "interleaved in P": ("interleaved(1, 1, par(i, 2, _)), si.bus(N + 1)", delayed_bin0(1), False),
        "spectral in P": ("spectral(8, 1, 0, si.bus(10)), si.bus(N + 1)", delayed_bin0(7), False),
        "ma.SR in P": ("+(ma.SR), si.bus(N + 1)", sr, False),
    }


PRELUDE = ('import("stdfaust.lib");\nN = {N};\nM = N / 2;\nramp = +(1) ~ _;\nevery(n) = (ramp % n) == 0;\n'
           'fc = +(1) ~ _;\nv = hslider("v", 0.5, 0, 1, 0.25);\n')


def compile_run(faust, cxx, cxxflags, repo, cwd, text, options, total, partitions, host=SR):
    cwd.mkdir(parents=True, exist_ok=True)
    (cwd / "t.dsp").write_text(text)
    (cwd / "main.cpp").write_text(HARNESS)
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    r = subprocess.run([str(faust), "-lang", "ocpp", *options, "t.dsp", "-o", "generated.cpp"],
                       cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        return f"not compiled : {r.stderr.strip()[:300]}"
    precision = ["-DFAUSTFLOAT=double"] if "-double" in options else ["-DFAUSTFLOAT=float"]
    b = subprocess.run([cxx, "-std=c++17", *cxxflags, *precision, f"-DHOST_SR={host}", "-I", str(repo / "architecture"), "main.cpp", "-o", "main"],
                       cwd=cwd, capture_output=True, text=True)
    if b.returncode != 0:
        return f"the code does not build : {b.stderr.strip()[:300]}"
    runs = {}
    for name in partitions:
        out = subprocess.run(["./main", str(total), *map(str, PARTITIONS[name])], cwd=cwd, capture_output=True,
                             text=True, timeout=600)
        if out.returncode != 0 or out.stderr.strip():
            return f"the run fails under '{name}' ({out.returncode}) : {out.stderr.strip()[:300]}"
        lines = out.stdout.splitlines()
        cut = lines.index("#")
        first = np.array([list(map(float, line.split())) for line in lines[:cut]]).T
        second = np.array([list(map(float, line.split())) for line in lines[cut + 1:]]).T
        if not np.array_equal(first, second):
            return f"instanceClear does not restore the initial state under '{name}'"
        runs[name] = first
    return runs


def db(e, scale):
    return -math.inf if e == 0 else 20.0 * math.log10(e / scale)


def main():
    repo = HERE.parents[1]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O1 -ffp-contract=off")
    parser.add_argument("--options", default="-double")
    parser.add_argument("--shapes", default="32/2/0,16/4/4,128/1/128",
                        help="N/R/d of the spectral ; d >= 2g makes P read its controls later than the frame end")
    parser.add_argument("--partitions", default=",".join(PARTITIONS))
    parser.add_argument("--only", help="a substring of the names of the cases to run")
    parser.add_argument("--plant", choices=["sample"])
    parser.add_argument("--work", type=Path)
    args = parser.parse_args()
    faust = args.faust.resolve()
    options = args.options.split()
    double = "-double" in options
    bound = -250.0 if double else -100.0
    plant_size = 1e-9 if double else 1e-3
    partitions = args.partitions.split(",")
    work = args.work or Path(tempfile.mkdtemp(prefix="spectral-nesting-"))
    v = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    print(f"# {faust}\n# {v[1] if len(v) > 1 else v}\n# options : {args.options or '(float)'} ; {args.cxx} {args.cxxflags}")
    print(f"# bound {bound} dB ; partitions {','.join(partitions)} ; plant {args.plant}")
    count = failures = 0
    for shape in args.shapes.split(","):
        N, R, d = map(int, shape.split("/"))
        cases = []
        for okind, otext in OUTER.items():
            for pname, pf in OUTER_P.items():
                body, proc = pf()
                cases.append((f"{okind} : {pname}", body, otext, ("outer", okind, proc), pname.startswith("control")))
        for iname, (body, proc, uses_ctl) in inner_cases(N).items():
            cases.append((iname, body, "process = S;", ("inner", proc), uses_ctl))
        # ma.SR in P : (the outer region, the rate of the host, the rate seen in P)
        for okind, host, seen in (("upsampling", SR, 4 * SR), ("upsampling", 96000, 384000),
                                  ("downsampling", 96000, 24000), ("downsampling", 50, 12.5),
                                  ("base", 384000, 192000)):
            at = "" if host == SR else f" at {host} Hz"
            cases.append((f"{okind}{at} : ma.SR in P", "+(ma.SR), si.bus(N + 1)", OUTER[okind], ("sr", okind, host, seen),
                          False))
        for name, body, ptext, how, uses_ctl in cases:
            if args.only and args.only not in name:
                continue
            tag = f"N={N} R={R} d={d} {name}"
            total = 8 * N + 24 * (N // R) + d + 41  # 24 frames at least : the long delay in P
            xs = [construct.input_signal(total)]
            text = PRELUDE.format(N=N) + f"P = {body};\nS = spectral(N, {R}, {d}, P);\n" + ptext + "\n"
            cwd = work / f"{N}-{R}-{d}" / name.replace(" ", "-").replace(":", "").replace(".", "")
            count += 1
            host = how[2] if how[0] == "sr" else SR
            runs = compile_run(faust, args.cxx, args.cxxflags.split(), repo, cwd, text, options, total, partitions,
                               host)
            if isinstance(runs, str):
                print(f"{tag:64s}  FAIL {runs}")
                failures += 1
                continue
            worst, line_ok = -math.inf, True
            for pn in partitions:
                ctl = (lambda b, pn=pn: control_at(b, PARTITIONS[pn]))
                if how[0] == "outer":
                    ms = model_outer(how[1], xs, N, R, d, how[2], ctl)
                elif how[0] == "inner":
                    proc = how[1]
                    ms = construct.model(xs, N, R, d, lambda X, st, t: proc(X, st, ctl(t)), 1)
                else:  # ma.SR in P, in a region : P sees the rate of the clock of the spectral
                    def seen_sr(X, st, c, seen=how[3]):
                        Y = X[0].copy()
                        Y[0] += seen
                        return [Y], st
                    ms = model_outer(how[1], xs, N, R, d, seen_sr, ctl)
                ys = runs[pn]
                if args.plant == "sample":
                    ys = ys.copy()
                    ys[0][total // 2] += plant_size * max(float(np.max(np.abs(m))) for m in ms)
                scale = max(max(float(np.max(np.abs(m))) for m in ms), 1e-300)
                err = max(float(np.max(np.abs(y - m))) for y, m in zip(ys, ms))
                e = db(err, scale)
                worst = max(worst, e)
                line_ok = line_ok and e < bound
            note = ""
            if not uses_ctl and len(partitions) > 1:
                ref = runs[partitions[0]]
                same = all(np.array_equal(runs[pn], ref) for pn in partitions[1:])
                note = "   partitions bit for bit" if same else "   PARTITIONS DIFFER"
                line_ok = line_ok and same
            print(f"{tag:64s}  {worst:8.1f} dB{note}" + ("" if line_ok else "   FAIL"))
            failures += 0 if line_ok else 1
    print(f"# {count} programs compared, {failures} failures")
    if args.plant:
        print("# planted : every program must fail" + (" -- they do" if failures == count else " -- SOME PASS"))
        return 0 if failures == count else 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
