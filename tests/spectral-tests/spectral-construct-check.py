#!/usr/bin/env python3
"""Check the construction spectral(N, R, d, P) against a numpy model of its definition.

spectral(N, R, d, P) starts a frame every h = N/R instants : at each instant t = h - 1 modulo h,
the frame is made of the N last samples of each input (0 before the instant 0), windowed by a,
transformed by a real FFT ; P receives the N/2 + 1 bins of each input as (real, imaginary)
pairs, and gives the bins of each output ; each output frame is transformed back (the imaginary
parts of the bins 0 and N/2 are ignored, as numpy's irfft does), windowed by s, and its sample
j is added to the output at the instant t + d + j. The windows are 1 for R = 1, and the square
root of the periodic Hann window times sqrt(2/R) for R >= 2. P advances one step per frame : a
`mem` in P gives the bins of the previous frame, and P counts the frames from the first one, the
frame that ends at the instant h - 1.

Each program is compiled by -lang ocpp under a set of options, run on pseudo-random inputs
(integers of 24 bits over 2^23, exact in float and in double), in blocks of several sizes, and
its samples are compared with the model, computed by numpy in double. The error is the largest
difference over the run, in dB relative to the largest sample of the model ; a program passes
when it is below the bound of its precision. The identity is also compared with the input
itself, delayed by N - 1 + d.

--plant adds a fault to every program (one sample of the output changed by 1e-9 of the largest
one, 1e-3 in float ; the output delayed by one instant ; the bins of P read one frame late) :
every check must then fail, which shows that the comparison sees a fault of that size.
"""

import argparse
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

HARNESS = r"""
#ifndef FAUSTFLOAT
#define FAUSTFLOAT double
#endif
#include <cstdio>
#include <cstdlib>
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
// the inputs : integers of 24 bits over 2^23, exact in float and in double (the same generator
// is in the script) ; the input c starts at the sample 1000003 c of the generator
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
int main(int argc, char** argv) {
    long total = atol(argv[1]);
    mydsp d; RUI ui; d.init(48000); d.buildUserInterface(&ui);
    // the controls, when the program has them
    if (ui.z.count("g")) { *ui.z["g"] = (FAUSTFLOAT)0.375; }
    if (ui.z.count("t")) { *ui.z["t"] = (FAUSTFLOAT)atof(argv[2]); }
    const int ni = d.getNumInputs(), no = d.getNumOutputs();
    // blocks of several sizes : a frame crosses the limits of the blocks
    const int blocks[] = {7, 1, 64, 3, 165, 33, 128, 2};
    std::vector<std::vector<FAUSTFLOAT>> in(ni, std::vector<FAUSTFLOAT>(256)), out(no, std::vector<FAUSTFLOAT>(256));
    std::vector<FAUSTFLOAT*> ip(ni), op(no);
    for (int c = 0; c < ni; c++) ip[c] = in[c].data();
    for (int c = 0; c < no; c++) op[c] = out[c].data();
    long done = 0;
    for (int k = 0; done < total; k++) {
        int b = blocks[k % 8];
        if (done + b > total) b = (int)(total - done);
        for (int c = 0; c < ni; c++)
            for (int i = 0; i < b; i++) in[c][i] = (FAUSTFLOAT)input_sample(done + i + 1000003L * c);
        // a control that changes at each block : P reads its value at the end of its frame
        if (ui.z.count("v")) { *ui.z["v"] = (FAUSTFLOAT)(0.25 * (1 + k % 3)); }
        d.compute(b, ip.data(), op.data());
        for (int i = 0; i < b; i++) {
            for (int c = 0; c < no; c++) printf("%.17g ", (double)out[c][i]);
            printf("\n");
        }
        done += b;
    }
    return 0;
}
"""


BLOCKS = [7, 1, 64, 3, 165, 33, 128, 2]


def control_at(t):
    """the value of the control v at the instant t : 0.25 (1 + k mod 3) in the block k"""
    k, start = 0, 0
    while start + BLOCKS[k % 8] <= t:
        start += BLOCKS[k % 8]
        k += 1
    return 0.25 * (1 + k % 3)


def input_signal(total, c=0):
    """the input c of the harness, the same generator in numpy"""
    n = np.arange(total, dtype=np.uint64) + np.uint64(1000003 * c)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    v = (s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000
    return v.astype(np.float64) / 8388608.0


def windows(N, R):
    if R == 1:
        return np.ones(N), np.ones(N)
    w = np.sqrt(0.5 - 0.5 * np.cos(2.0 * np.pi * np.arange(N) / N)) * np.sqrt(2.0 / R)
    return w, w


def model(xs, N, R, d, proc, nout):
    """the outputs of spectral(N, R, d, P) on the inputs xs, P computed by proc(frames of bins,
    state, t) -> (bins of the outputs, state), t the instant that ends the frame, the definition
    frame by frame"""
    h = N // R
    total = len(xs[0]) if xs else 4096
    a, s = windows(N, R)
    ys = [np.zeros(total) for _ in range(nout)]
    state = None
    for t in range(h - 1, total, h):
        X = []
        for x in xs:
            fr = np.zeros(N)
            lo = t - N + 1
            src = x[max(lo, 0):t + 1]
            fr[N - len(src):] = src
            X.append(np.fft.rfft(a * fr))
        Y, state = proc(X, state, t)
        for o in range(nout):
            v = s * np.fft.irfft(Y[o], N)
            t0 = t + d
            n = max(0, min(N, total - t0))
            ys[o][t0:t0 + n] += v[:n]
    return ys


def threshold(N, R):
    """the threshold of the gate, on |X|^2 : about the mean of |X|^2 for the input, so that a fair
    part of the bins is removed ; a multiple of 1/8, exact in float"""
    a, _ = windows(N, R)
    return math.floor(float(np.sum(a * a)) / 3 * 8) / 8


# Each program : its P in Faust (N, M = N/2 known), its numbers of inputs and outputs, its model
def smoothed(x, st):
    m = np.abs(x)
    sm = 0.3 * m + (0.7 * st if st is not None else 0.0)
    return [x * (sm / np.maximum(m, 1e-30))], sm


def hold(x, st):
    c, prev = st if st is not None else (0, np.zeros_like(x))
    c += 1
    y = prev if c % 4 >= 2 else x
    return [y], (c, y)


def int32(x):
    return (np.asarray(x, dtype=np.int64) + 2 ** 31) % 2 ** 32 - 2 ** 31


def random_phases(x, st):
    r = int32(12345 + (st if st is not None else 0) * 1103515245)
    k = np.arange(len(x), dtype=np.int64)
    ph = np.pi * int32(r * (1013 * k * k + 211 * k + 1)) / 2147483648.0
    return [np.abs(x) * np.exp(1j * ph)], int(r)


def frequencies(x, N):
    f = np.arange(N // 2 + 1) * 48000 / N
    return [x * ((f >= 8000 * 0.375 + 0.5) & (f <= 15000.5)) * np.log10(f / 101 + 1)]


def integers(x, st):
    k = np.arange(len(x), dtype=np.int64)
    r = int32((st if st is not None else 0) * (2 * k + 1) + 12345)  # no bin is above 1e9
    q = np.fmod(r, 1000)
    a = np.fmod(r, 7) * 0.1 + (r & (k + 3)) * 0.01 + (r >> (k % 7 + 1)) / 2147483648.0
    y = (q + 0.5) / 11
    p = np.fmod(r, 50) + 0.5
    b = (y - np.floor(y)) + 0.01 * np.trunc(q * 0.37 + 0.01) + np.interp(p, [0, 9, 20], [0, 0.3, 1])
    return [x.real * a + 1j * x.imag * (b + np.minimum(p, k) * 0.01)], r


def smoother(x, st, v):
    m = np.abs(x)
    y = (1 - v) * m + v * (st if st is not None else 0.0)
    return [x * y], y


def delays(x, st):
    past = [x] + (st if st is not None else [np.zeros_like(x)] * 3)
    return [np.choose(np.arange(len(x)) % 3, past[1:4])], past[:3]


# the programs whose bins have several forms, each of less than half of the bins, or delays of several
# lengths, and no loop in ocpp
LEFT = {"complex filter", "delays of the bins"}
PROGRAMS = {
    "identity": ("si.bus(N + 2)", 1, 1, lambda X, st, N, R, t: ([X[0]], st)),
    "complex filter": (
        "par(k, M + 1, \\(xr, xi).(xr * a(k) - xi * b(k), xr * b(k) + xi * a(k)))"
        " with { a(k) = (1.0 + float(k)) / (2.0 + float(N)); b(k) = 0.25 * float((k % 3) - 1); }",
        1, 1,
        lambda X, st, N, R, t: ([X[0] * ((1.0 + np.arange(N // 2 + 1)) / (2.0 + N) + 0.25j * ((np.arange(N // 2 + 1) % 3) - 1))], st),
    ),
    "gain of a control": (
        "par(k, M + 1, (*(G(k)), *(G(k))))"
        " with { g = hslider(\"g\", 0.5, 0, 1, 0.001); G(k) = (k < M / 4) * g + (k >= M / 4); }",
        1, 1,
        lambda X, st, N, R, t: ([X[0] * np.where(np.arange(N // 2 + 1) < (N // 2) // 4, 0.375, 1.0)], st),
    ),
    "gate": (
        "par(k, M + 1, \\(re, im).(select2(re * re + im * im > t, 0, re), select2(re * re + im * im > t, 0, im)))"
        " with { t = hslider(\"t\", 1, 0, 100000, 0.001); }",
        1, 1,
        lambda X, st, N, R, t: ([np.where(X[0].real ** 2 + X[0].imag ** 2 > threshold(N, R), X[0], 0)], st),
    ),
    "previous frame": (
        "par(k, N + 2, mem)",
        1, 1,
        lambda X, st, N, R, t: ([st if st is not None else np.zeros(N // 2 + 1, complex)], X[0]),
    ),
    "frame count": (
        "+(c), si.bus(N + 1) with { c = +(1) ~ _; }",
        1, 1,
        lambda X, st, N, R, t: ([X[0] + np.eye(1, N // 2 + 1, 0)[0] * ((st or 0) + 1)], (st or 0) + 1),
    ),
    "smoothed magnitude": (
        "par(k, M + 1, \\(re, im).(re * g(re, im), im * g(re, im)))"
        " with { m(re, im) = sqrt(re * re + im * im); sm(re, im) = (\\(y).(0.7 * y + 0.3 * m(re, im))) ~ _;"
        " g(re, im) = sm(re, im) / max(m(re, im), 1e-30); }",
        1, 1,
        lambda X, st, N, R, t: smoothed(X[0], st),
    ),
    "hold": (
        "par(k, N + 2, hold) with { c = +(1) ~ _; fz = (c % 4) >= 2; hold(x) = (\\(y).(select2(fz, x, y))) ~ _; }",
        1, 1,
        lambda X, st, N, R, t: hold(X[0], st),
    ),
    "control of the frame end": (
        "par(k, N + 2, *(v)) with { v = hslider(\"v\", 0.5, 0, 1, 0.25); }",
        1, 1,
        lambda X, st, N, R, t: ([X[0] * control_at(t)], st),
    ),
    "product of two inputs": (
        "ro.interleave(N + 2, 2) : par(k, M + 1, \\(ar, br, ai, bi).(ar * br - ai * bi, ar * bi + ai * br))",
        2, 1,
        lambda X, st, N, R, t: ([X[0] * X[1]], st),
    ),
    "numbers of the bins": (
        "par(k, M + 1, \\(re, im).(mag(re, im) * cos(ph(k)), mag(re, im) * sin(ph(k))))"
        " with { r = +(12345) ~ *(1103515245); mag(re, im) = sqrt(re * re + im * im);"
        " ph(k) = ma.PI * (r * (1013 * k * k + 211 * k + 1)) / 2147483648.0; }",
        1, 1,
        lambda X, st, N, R, t: random_phases(X[0], st),
    ),
    "frequencies of the bins": (
        "par(k, M + 1, (*(w(k)), *(w(k))))"
        " with { g = hslider(\"g\", 0.5, 0, 1, 0.001); f(k) = k * ma.SR / N;"
        " w(k) = ((f(k) >= 8000 * g + 0.5) & (f(k) <= 15000.5)) * log10(f(k) / 101 + 1); }",
        1, 1,
        lambda X, st, N, R, t: (frequencies(X[0], N), st),
    ),
    "ranks of the bins": (
        "par(k, M + 1, (*(k * v), *(k * v))) with { v = hslider(\"v\", 0.5, 0, 1, 0.25); }",
        1, 1,
        lambda X, st, N, R, t: ([X[0] * np.arange(N // 2 + 1) * control_at(t)], st),
    ),
    "integers of the bins": (
        "par(k, M + 1, bin(k)) with {"
        " bin(k, re, im) = re * a, im * (b + min(p, k) * 0.01) with {"
        " r = (_ * (2 * k + 1) + 12345 + (re > 1e9)) ~ _; q = r % 1000; p = (r % 50) + 0.5;"
        " a = (r % 7) * 0.1 + (r & (k + 3)) * 0.01 + (r >> (k % 7 + 1)) / 2147483648.0;"
        " b = ma.frac((q + 0.5) / 11) + 0.01 * int(q * 0.37 + 0.01)"
        " + (p : ba.bpf.start(0, 0) : ba.bpf.point(9, 0.3) : ba.bpf.end(20, 1)); }; }",
        1, 1,
        lambda X, st, N, R, t: integers(X[0], st),
    ),
    "delays of the bins": (
        "par(k, M + 1, (@(k % 3 + 1), @(k % 3 + 1)))",
        1, 1,
        lambda X, st, N, R, t: delays(X[0], st),
    ),
    "smoother of the bins": (
        "par(k, M + 1, \\(re, im).(re * y(re, im), im * y(re, im)))"
        " with { v = hslider(\"v\", 0.5, 0, 1, 0.25); y(re, im) = sqrt(re * re + im * im) : si.smooth(v); }",
        1, 1,
        lambda X, st, N, R, t: smoother(X[0], st, control_at(t)),
    ),
    "two outputs": (
        "si.bus(N + 2) <: (si.bus(N + 2), par(k, N + 2, *(0.5)))",
        1, 2,
        lambda X, st, N, R, t: ([X[0], 0.5 * X[0]], st),
    ),
}


def program_text(N, R, d, body, plant):
    text = f'import("stdfaust.lib");\nN = {N};\nM = N / 2;\n'
    if plant == "late":
        body = f"par(k, N + 2, mem) : ({body})"
    text += f"P = {body};\n"
    if plant == "shift":
        return text + f"process = spectral(N, {R}, {d}, P) : par(i, outputs(spectral(N, {R}, {d}, P)), mem);\n"
    return text + f"process = spectral(N, {R}, {d}, P);\n"


def run(faust, cxx, repo, cwd, text, options, total, cxxflags, thr):
    """the samples of a program (one column per output), or an error"""
    cwd.mkdir(parents=True)
    (cwd / "t.dsp").write_text(text)
    (cwd / "main.cpp").write_text(HARNESS)
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    env["FAUST_SPECTRAL_LOOP_TRACE"] = "1"
    r = subprocess.run([str(faust), "-lang", "ocpp", *options, "t.dsp", "-o", "generated.cpp"],
                       cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        return f"not compiled : {r.stderr.strip()[:300]}"
    (cwd / "loops.txt").write_text(r.stderr)
    precision = ["-DFAUSTFLOAT=double"] if "-double" in options else ["-DFAUSTFLOAT=float"]
    b = subprocess.run([cxx, "-std=c++17", *cxxflags, *precision, "-I", str(repo / "architecture"), "main.cpp", "-o", "main"],
                       cwd=cwd, capture_output=True, text=True)
    if b.returncode != 0:
        return f"the code does not build : {b.stderr.strip()[:300]}"
    out = subprocess.run(["./main", str(total), repr(thr)], cwd=cwd, capture_output=True, text=True)
    if out.returncode != 0 or out.stderr.strip():
        return f"the run fails ({out.returncode}) : {out.stderr.strip()[:300]}"
    rows = [list(map(float, line.split())) for line in out.stdout.splitlines()]
    return np.array(rows).T


def db(e, scale):
    return -math.inf if e == 0 else 20.0 * math.log10(e / scale)


def gate_margin(xs, N, R):
    """the smallest distance of |X|^2 to the threshold over the frames : a bin closer than the
    roundings can be kept by one calculation and removed by the other"""
    a, _ = windows(N, R)
    h = N // R
    x = xs[0]
    margin = math.inf
    for t in range(h - 1, len(x), h):
        fr = np.zeros(N)
        src = x[max(t - N + 1, 0):t + 1]
        fr[N - len(src):] = src
        X = np.fft.rfft(a * fr)
        margin = min(margin, float(np.min(np.abs(X.real ** 2 + X.imag ** 2 - threshold(N, R)))))
    return margin


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O1 -ffp-contract=off")
    parser.add_argument("--options", default="-double", help="options of faust for this leg, e.g. '-double' or '' (float)")
    parser.add_argument("--sizes", default="8,32,128,256")
    parser.add_argument("--overlaps", default="1,2,4", help="the values of R")
    parser.add_argument("--delays", default="0,1,7,N/4,45,N", help="the values of d, N/k for a fraction of N, kN for a multiple")
    parser.add_argument("--programs", default=",".join(PROGRAMS))
    parser.add_argument("--plant", choices=["sample", "shift", "late"], help="plant a fault, every check must fail")
    parser.add_argument("--work", type=Path, help="keep the programs in this directory")
    args = parser.parse_args()
    faust = args.faust.resolve()
    options = args.options.split()
    double = "-double" in options
    bound = -250.0 if double else -100.0
    plant_size = 1e-9 if double else 1e-3
    work = args.work or Path(tempfile.mkdtemp(prefix="spectral-construct-"))
    v = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout.splitlines()
    print(f"# {faust}\n# {v[1] if len(v) > 1 else v}\n# options : {args.options or '(float)'} ; {args.cxx} {args.cxxflags}")
    print(f"# bound {bound} dB ; plant {args.plant}")
    failures, count = 0, 0
    for N in map(int, args.sizes.split(",")):
        for R in map(int, args.overlaps.split(",")):
            if N % R or R > N // 2:
                continue  # spectral refuses a hop of 1
            for ds in args.delays.split(","):
                if ds.startswith("N/"):
                    d = N // int(ds[2:])
                elif ds.endswith("N"):
                    d = N * int(ds[:-1] or "1")
                else:
                    d = int(ds)
                for name in args.programs.split(","):
                    body, nin, nout, proc = PROGRAMS[name]
                    total = 6 * N + 3 * N // max(R, 1) + d + 37
                    xs = [input_signal(total, c) for c in range(nin)]
                    thr = threshold(N, R)
                    tag = f"N={N} R={R} d={d} {name}"
                    if name == "gate" and gate_margin(xs, N, R) < (1e-6 if double else 1e-1) * thr:
                        print(f"{tag:48s}  skipped : a bin is too close to the threshold")
                        continue
                    count += 1
                    cwd = work / f"{N}-{R}-{d}-{name.replace(' ', '-')}"
                    ys = run(faust, args.cxx, repo, cwd, program_text(N, R, d, body, args.plant), options, total,
                             args.cxxflags.split(), thr)
                    if isinstance(ys, str):
                        print(f"{tag:48s}  FAIL {ys}")
                        failures += 1
                        continue
                    refused = [l for l in (cwd / "loops.txt").read_text().splitlines() if "refused" in l]
                    if name not in LEFT and N >= 32 and args.plant is None and "cpp" not in options and refused:
                        print(f"{tag:48s}  FAIL no loop : {refused[0]}")
                        failures += 1
                        continue
                    ms = model(xs, N, R, d, lambda X, st, t: proc(X, st, N, R, t), nout)
                    if args.plant == "sample":
                        scale0 = max(float(np.max(np.abs(m))) for m in ms)
                        ys[0][total // 2] += plant_size * scale0
                    scale = max(max(float(np.max(np.abs(m))) for m in ms), 1e-300)
                    err = max(float(np.max(np.abs(y - m))) for y, m in zip(ys, ms))
                    e = db(err, scale)
                    line = f"{tag:48s}  {e:8.1f} dB"
                    ok = e < bound
                    if name == "identity":
                        lat = N - 1 + d
                        ref = np.concatenate([np.zeros(lat), xs[0][:total - lat]])
                        ei = db(float(np.max(np.abs(ys[0] - ref))), float(np.max(np.abs(xs[0]))))
                        line += f"   input delayed by N-1+d : {ei:8.1f} dB"
                        ok = ok and ei < bound
                    print(line + ("" if ok else "   FAIL"))
                    failures += 0 if ok else 1
    print(f"# {count} programs compared, {failures} failures")
    if args.plant:
        print("# planted : every program must fail" + (" -- they do" if failures == count else " -- SOME PASS"))
        return 0 if failures == count else 1
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
