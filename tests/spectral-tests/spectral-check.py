#!/usr/bin/env python3
"""Check interleaved(1, 1, C) on spectral processing : C is an FFT of the frame (an.fft of
analyzers.lib), a processing of the bins, and an inverse FFT (an.ifft).

interleaved(1, 1, C) gives to C, once per frame of N instants, the N samples of the frame in
the order of time, and unrolls its N results over the N instants that follow : the result j of
the frame f (samples fN .. fN+N-1) is the output at the instant fN + N - 1 + j, a latency of
N - 1, and the output is 0 before the first frame is complete.

Each program is compiled by -lang ocpp under a set of options, run on a pseudo-random input
(integers of 24 bits over 2^23, exact in float and in double), in blocks of several sizes, and
its samples are compared with a model : the same calculation, frame by frame, by numpy in
double. The error is the largest difference over the run, in dB relative to the largest sample
of the model ; a program passes when it is below the bound of its precision. The overlap-add
programs are also compared with the input itself, delayed : the windows reconstruct it
exactly, in exact arithmetic, when the processing is the identity.

--plant adds a fault to every program (one sample of the output changed by 1e-9 of the largest one, 1e-3 in float, the output
delayed by one instant, a twiddle factor of the FFT changed) : every check must then fail,
which shows that the comparison sees a fault of that size.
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
// the input : integers of 24 bits over 2^23, exact in float and in double (the same generator
// is in the script)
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
    // blocks of several sizes : a frame crosses the limits of the blocks
    const int blocks[] = {7, 1, 64, 3, 165, 33, 128, 2};
    static FAUSTFLOAT in[256], out[256];
    FAUSTFLOAT* ip[1] = {in};
    FAUSTFLOAT* op[1] = {out};
    long done = 0;
    for (int k = 0; done < total; k++) {
        int b = blocks[k % 8];
        if (done + b > total) b = (int)(total - done);
        for (int i = 0; i < b; i++) { in[i] = (FAUSTFLOAT)input_sample(done + i); }
        d.compute(b, ip, op);
        for (int i = 0; i < b; i++) { printf("%.17g\n", (double)out[i]); }
        done += b;
    }
    return 0;
}
"""


def input_signal(total):
    """the input of the harness, the same generator in numpy"""
    n = np.arange(total, dtype=np.uint64)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    v = (s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000
    return v.astype(np.float64) / 8388608.0


# -- the model of interleaved(1, 1, C) ------------------------------------------------------


def interleaved(x, N, body):
    """the output of interleaved(1, 1, C) on x, when C computes body(frame) : the result j of
    the frame f is the output at the instant fN + N - 1 + j, and the output is 0 before"""
    y = np.zeros(len(x))
    for f in range(len(x) // N):
        r = body(x[f * N:(f + 1) * N])
        for j in range(N):
            t = f * N + N - 1 + j
            if t < len(y):
                y[t] = r[j]
    return y


def delay(x, d):
    return np.concatenate([np.zeros(d), x[:len(x) - d]])


# -- the programs ---------------------------------------------------------------------------
#
# Each program is the Faust text of a processing of the bins (a circuit of 2N inputs and
# 2N outputs, the bins as (re, im) pairs), and the same processing in numpy.

def threshold(N):
    """the threshold of the gate, on |X|^2 : N/3 is the mean of |X|^2 for the input, so that
    about one bin in three is removed ; a multiple of 1/8, exact in float"""
    return math.floor(N / 3 * 8) / 8


def filter_coefficients(N):
    """a complex gain per bin, without symmetry : an inversion of the bins, or a conjugation,
    changes the result"""
    m = np.arange(N)
    return (1.0 + m) / (1.0 + N) + 1j * 0.25 * ((m % 3) - 1)


PROCESSINGS = {
    "identity": ("si.cbus(N)", lambda X, N: X),
    "complex filter": (
        "par(m, N, \\(xr, xi).(xr * a(m) - xi * b(m), xr * b(m) + xi * a(m)))"
        " with { a(m) = (1.0 + float(m)) / (1.0 + float(N)); b(m) = 0.25 * float((m % 3) - 1); }",
        lambda X, N: X * filter_coefficients(N),
    ),
    "gain of a control": (
        "par(m, N, (*(G(m)), *(G(m))))"
        " with { g = hslider(\"g\", 0.5, 0, 1, 0.001); G(m) = (m < N / 4) * g + (m >= N / 4); }",
        lambda X, N: X * np.where(np.arange(N) < N // 4, 0.375, 1.0),
    ),
    "gate": (
        "par(m, N, \\(re, im).(select2(re * re + im * im > t, 0, re), select2(re * re + im * im > t, 0, im)))"
        " with { t = hslider(\"t\", 1, 0, 1000, 0.001); }",
        lambda X, N: np.where(X.real * X.real + X.imag * X.imag > threshold(N), X, 0),
    ),
}


def program_text(kind, N, processing, fft):
    """the Faust text of a program"""
    head = f'import("stdfaust.lib");\nN = {N};\n'
    head += "re2c = par(i, N, (_, 0));\nc2re = par(i, N, (_, !));\n"
    head += fft
    if kind == "analysis":
        # the power spectrum of each frame, unrolled
        return head + "process = interleaved(1, 1, re2c : FFT(N) : par(m, N, \\(re, im).(re * re + im * im)));\n"
    body = f"re2c : FFT(N) : ({processing}) : an.ifft(N) : c2re"
    if kind == "frames":
        return head + f"process = interleaved(1, 1, {body});\n"
    # overlap-add : two regions, the second on the input delayed by N/2, a window of the
    # square root of Hann (periodic) before the FFT and after the inverse FFT
    head += "w(n) = sqrt(0.5 - 0.5 * cos(2.0 * ma.PI * float(n) / float(N)));\nwin = par(n, N, *(w(n)));\n"
    head += f"body = win : {body} : win;\n"
    return head + "process = _ <: (interleaved(1, 1, body) : @(N / 2)), (@(N / 2) : interleaved(1, 1, body)) :> _;\n"


def model(kind, N, x, proc):
    """the output of the program, computed by numpy in double"""
    if kind == "analysis":
        return interleaved(x, N, lambda fr: np.abs(np.fft.fft(fr)) ** 2)
    body = lambda fr: np.fft.ifft(proc(np.fft.fft(fr), N)).real
    if kind == "frames":
        return interleaved(x, N, body)
    w = np.sqrt(0.5 - 0.5 * np.cos(2.0 * np.pi * np.arange(N) / N))
    wbody = lambda fr: w * body(w * fr)
    return delay(interleaved(x, N, wbody), N // 2) + interleaved(delay(x, N // 2), N, wbody)


def gate_margin(N, x):
    """the smallest distance of |X|^2 to the threshold, over the frames : a bin closer than the
    rounding errors can be kept by one calculation and removed by the other"""
    margin = math.inf
    for f in range(len(x) // N):
        X = np.fft.fft(x[f * N:(f + 1) * N])
        margin = min(margin, float(np.min(np.abs(X.real ** 2 + X.imag ** 2 - threshold(N)))))
    return margin


GOOD_FFT = "FFT(N) = an.fft(N);\n"
# a fault : the twiddle factor of the bin 1 at the last stage, multiplied by (1 + PLANT), 1e-9 in
# double and 1e-3 in float : its effect on the output, through the bin 1 only, is some 50 dB
# above the rounding errors of the precision
BAD_FFT = """FFT(N) = si.cbus(N) : an.c_bit_reverse_shuffle(N) : fftb(N)
with {
  fftb(1) = _, _;
  fftb(n) = si.cbus(n) : (fftb(n / 2) <: (si.cbus(n / 2), si.cbus(n / 2))),
            (fftb(n / 2) <: (si.cbus(n) : par(k, n, si.cmul(c(k) * e(n, k), 0 - s(k) * e(n, k))))) :> si.cbus(n)
  with {
    w(k) = 2.0 * ma.PI * float(k) / float(n);
    c(k) = cos(w(k));
    s(k) = sin(w(k));
    e(n, k) = select2((n == N) & (k == 1), 1.0, 1.0 + PLANT);
  };
};
"""


def run(faust, cxx, repo, cwd, text, options, total, cxxflags, N):
    """the samples of a program, or an error"""
    cwd.mkdir(parents=True)
    (cwd / "t.dsp").write_text(text)
    (cwd / "main.cpp").write_text(HARNESS)
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    r = subprocess.run([str(faust), "-lang", "ocpp", *options, "t.dsp", "-o", "generated.cpp"],
                       cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        return f"not compiled : {r.stderr.strip()[:300]}"
    # the buffers of the harness are of the precision of the code : float under -single
    precision = ["-DFAUSTFLOAT=float"] if "-single" in options else []
    b = subprocess.run([cxx, "-std=c++17", *cxxflags, *precision, "-I", str(repo / "architecture"), "main.cpp", "-o", "main"],
                       cwd=cwd, capture_output=True, text=True)
    if b.returncode != 0:
        return f"the code does not build : {b.stderr.strip()[:300]}"
    out = subprocess.run(["./main", str(total), repr(threshold(N))], cwd=cwd, capture_output=True, text=True)
    if out.returncode != 0 or out.stderr.strip():
        return f"the run fails ({out.returncode}) : {out.stderr.strip()[:300]}"
    return np.array([float(v) for v in out.stdout.split()])


def db(e, scale):
    return -math.inf if e == 0 else 20.0 * math.log10(e / scale)


def main():
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O1 -ffp-contract=off")
    parser.add_argument("--options", default="", help="options of faust for this leg, e.g. '-vec' or '-single'")
    parser.add_argument("--sizes", default="8,32,128", help="the sizes N of the frames")
    parser.add_argument("--plant", choices=["sample", "shift", "twiddle"], help="plant a fault, every check must fail")
    args = parser.parse_args()
    faust = args.faust.resolve()
    options = args.options.split()
    single = "-single" in options
    # the bound of the error : the double precision, or the float one, with the margin of a
    # few rounding errors per stage of the FFT
    bound = -115.0 if single else -260.0
    options = options if single else ["-double", *options]
    sizes = [int(s) for s in args.sizes.split(",")]

    version = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout
    commit = [l for l in version.splitlines() if l.startswith("Source commit")]
    print(f"faust : {faust} ({commit[0] if commit else 'no Source commit line'})")
    print(f"options : {' '.join(options)} ; C++ : {args.cxx} {args.cxxflags} ; bound {bound} dB"
          f"{' ; planted fault : ' + args.plant if args.plant else ''}")

    cases = []
    for N in sizes:
        cases.append(("analysis", N, None))
        for name in PROCESSINGS:
            cases.append(("frames", N, name))
        cases.append(("overlap-add", N, "identity"))
        cases.append(("overlap-add", N, "complex filter"))

    failures = 0
    with tempfile.TemporaryDirectory(prefix="faust-spectral-") as temp:
        for k, (kind, N, name) in enumerate(cases):
            label = f"{kind}{', ' + name if name else ''}, N = {N}"
            total = 6 * N + 37
            x = input_signal(total)
            processing, proc = PROCESSINGS[name] if name else (None, None)
            plant = 1e-3 if single else 1e-9
            fft = BAD_FFT.replace("PLANT", repr(plant)) if args.plant == "twiddle" else GOOD_FFT
            text = program_text(kind, N, processing, fft)
            y = run(faust, args.cxx, repo, Path(temp) / f"p{k}", text, options, total, args.cxxflags.split(), N)
            if isinstance(y, str):
                failures += 1
                print(f"FAIL [{label}] : {y}")
                continue
            ref = model(kind, N, x, proc)
            if args.plant == "sample":
                y[total // 2] += plant * float(np.max(np.abs(ref)))
            if args.plant == "shift":
                y = delay(y, 1)
            notes = []
            if len(y) != total:
                failures += 1
                print(f"FAIL [{label}] : {len(y)} samples, {total} expected")
                continue
            scale = float(np.max(np.abs(ref)))
            err = db(float(np.max(np.abs(y - ref))), scale)
            ok = err < bound
            # the overlap-add of the identity reconstructs the input, delayed by 3N/2 - 1
            if kind == "overlap-add" and name == "identity":
                start = 3 * N // 2 - 1
                rec = db(float(np.max(np.abs(y[start:] - x[:total - start]))), 1.0)
                notes.append(f"reconstruction {rec:.1f} dB")
                ok = ok and rec < bound
            if name == "gate":
                margin = gate_margin(N, x)
                notes.append(f"margin of the threshold {margin:.3g}")
            # the output is 0 before the first frame is complete
            first = N - 1 if kind != "overlap-add" else N - 1
            if np.any(y[:first] != 0):
                ok = False
                notes.append("an output before the first frame")
            status = "PASS" if ok else "FAIL"
            failures += 0 if ok else 1
            print(f"{status} [{label}] : error {err:.1f} dB over {total} samples{' ; ' + ' ; '.join(notes) if notes else ''}")

    print(f"{len(cases) - failures} of {len(cases)} programs pass")
    if args.plant:
        print("planted fault :", "every program fails, as expected" if failures == len(cases) else f"ONLY {failures} of {len(cases)} programs fail")
        return 0 if failures == len(cases) else 1
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
