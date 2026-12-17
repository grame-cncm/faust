#!/usr/bin/env python3
"""Measure interleaved(1, 1, C) on spectral processing : the cost of the code that Faust
produces for an FFT of a frame, a processing of the bins and an inverse FFT, compared with the
same processing written in C++ around a reference FFT.

For each size N of the frame and each processing, it reports :
  - the time of faust (killed after --timeout seconds, and counted as a failure), the number
    of arithmetic operations in the code of a frame, and the time of the C++ compiler ;
  - the cost of a run, in nanoseconds per sample (the smallest mean of --repeat runs of
    --samples samples, in blocks of --block samples), and the cost of the worst block and of
    the median block, in microseconds : the whole frame is computed at one instant, so one
    block in N / block carries all the work ;
  - the same costs for two references with the same semantics (a frame of N samples, its
    result unrolled with a latency of N - 1) : a radix-2 FFT written in C++ (iterative,
    twiddle factors in a table), and the FFT of vDSP (Accelerate) on macOS.

The references are first checked against the Faust code, on the first frames : the same
samples, within the rounding errors, so that the three programs do the same work.

The C++ code is compiled under the execution contract of the measures : no -ffast-math,
-ffp-contract=fast, -fno-math-errno, denormals flushed to zero (ftz.h).
"""

import argparse
import math
import os
import platform
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent

# -- the processings, in Faust and in C++ ---------------------------------------------------

PROCESSINGS = {
    "analysis": None,
    "identity": ("si.cbus(N)", "{}"),
    "complex filter": (
        "par(m, N, \\(xr, xi).(xr * a(m) - xi * b(m), xr * b(m) + xi * a(m)))"
        " with { a(m) = (1.0 + float(m)) / (1.0 + float(N)); b(m) = 0.25 * float((m % 3) - 1); }",
        "{ for (int m = 0; m < N; m++) { double a = (1.0 + m) / (1.0 + N), b = 0.25 * ((m % 3) - 1);"
        " double r = re[m] * a - im[m] * b, i = re[m] * b + im[m] * a; re[m] = r; im[m] = i; } }",
    ),
    "gain of a control": (
        "par(m, N, (*(G(m)), *(G(m))))"
        " with { g = hslider(\"g\", 0.5, 0, 1, 0.001); G(m) = (m < N / 4) * g + (m >= N / 4); }",
        "{ for (int m = 0; m < N / 4; m++) { re[m] *= g; im[m] *= g; } }",
    ),
    "gate": (
        "par(m, N, \\(re, im).(select2(re * re + im * im > t, 0, re), select2(re * re + im * im > t, 0, im)))"
        " with { t = hslider(\"t\", 1, 0, 1000, 0.001); }",
        "{ for (int m = 0; m < N; m++) { if (!(re[m] * re[m] + im[m] * im[m] > t)) { re[m] = 0; im[m] = 0; } } }",
    ),
}


def faust_text(N, name, barrier):
    head = f'import("stdfaust.lib");\nN = {N};\nre2c = par(i, N, (_, 0));\nc2re = par(i, N, (_, !));\n'
    if barrier:
        head += f'import("{HERE / "barrier-fft.lib"}");\nFFT = bfft;\nIFFT = bifft;\n'
    else:
        head += "FFT = an.fft;\nIFFT = an.ifft;\n"
    if name == "analysis":
        return head + "process = interleaved(1, 1, re2c : FFT(N) : par(m, N, \\(re, im).(re * re + im * im)));\n"
    return head + f"process = interleaved(1, 1, re2c : FFT(N) : ({PROCESSINGS[name][0]}) : IFFT(N) : c2re);\n"


# -- the C++ programs -----------------------------------------------------------------------

COMMON = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <mach/mach_time.h>
static double now_ns() {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) mach_timebase_info(&tb);
    return (double)mach_absolute_time() * tb.numer / tb.denom;
}
#else
static double now_ns() {
    return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
#endif
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
"""

FAUST_MAIN = r"""
#define FAUSTFLOAT double
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
COMMON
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
struct Proc {
    mydsp d; RUI ui;
    Proc(double g, double t) { d.init(48000); d.buildUserInterface(&ui);
        if (ui.z.count("g")) *ui.z["g"] = g;
        if (ui.z.count("t")) *ui.z["t"] = t; }
    void compute(int n, double* in, double* out) { double* ip[1] = {in}; double* op[1] = {out}; d.compute(n, ip, op); }
};
MAIN
"""

REF_MAIN = r"""
COMMON
#ifdef USE_VDSP
#include <Accelerate/Accelerate.h>
#endif
static const int N = SIZE;
static const int ANALYSIS = IS_ANALYSIS;
struct Proc {
    double g, t;
    std::vector<double> inframe, outframe, re, im, cw, sw;
    std::vector<int> rev;
    int phase = 0;
#ifdef USE_VDSP
    FFTSetupD setup; int log2n;
#endif
    Proc(double g_, double t_) : g(g_), t(t_), inframe(N), outframe(N), re(N), im(N), cw(N / 2), sw(N / 2), rev(N) {
        int bits = 0; while ((1 << bits) < N) bits++;
        for (int i = 0; i < N; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b); rev[i] = r; }
        for (int k = 0; k < N / 2; k++) { cw[k] = cos(2 * M_PI * k / N); sw[k] = sin(2 * M_PI * k / N); }
#ifdef USE_VDSP
        log2n = bits; setup = vDSP_create_fftsetupD(log2n, kFFTRadix2);
#endif
    }
    // the in-place radix-2 FFT, sign -1 (forward) or +1 (inverse, without the 1/N)
    void fft(int sign) {
#ifdef USE_VDSP
        DSPDoubleSplitComplex z = {re.data(), im.data()};
        vDSP_fft_zipD(setup, &z, 1, log2n, sign < 0 ? kFFTDirection_Forward : kFFTDirection_Inverse);
#else
        for (int i = 0; i < N; i++) if (i < rev[i]) { std::swap(re[i], re[rev[i]]); std::swap(im[i], im[rev[i]]); }
        for (int len = 2; len <= N; len <<= 1) {
            int step = N / len, half = len / 2;
            for (int s = 0; s < N; s += len) {
                for (int k = 0; k < half; k++) {
                    double wr = cw[k * step], wi = sign * sw[k * step];
                    int a = s + k, b = a + half;
                    double xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
                }
            }
        }
#endif
    }
    void frame() {
        for (int i = 0; i < N; i++) { re[i] = inframe[i]; im[i] = 0; }
        fft(-1);
        if (ANALYSIS) { for (int m = 0; m < N; m++) outframe[m] = re[m] * re[m] + im[m] * im[m]; return; }
        PROCESSING
        fft(+1);
        for (int i = 0; i < N; i++) outframe[i] = re[i] / N;
    }
    // the semantics of interleaved(1, 1, C) : the frame is computed at its last sample, and
    // its result j is the output j instants later
    void compute(int n, double* in, double* out) {
        for (int i = 0; i < n; i++) {
            inframe[phase] = in[i];
            if (phase == N - 1) frame();
            out[i] = outframe[(phase + 1) % N];
            phase = (phase + 1) % N;
        }
    }
};
MAIN
"""

MAIN = r"""
int main(int argc, char** argv) {
    long total = atol(argv[1]); int block = atoi(argv[2]); int repeat = atoi(argv[3]); int dump = atoi(argv[4]);
    double g = 0.375, t = atof(argv[5]);
    std::vector<double> in(total), out(total);
    for (long n = 0; n < total; n++) in[n] = input_sample(n);
    if (dump) {
        Proc p(g, t);
        for (long d = 0; d < total; d += block) p.compute((int)std::min<long>(block, total - d), &in[d], &out[d]);
        for (long n = 0; n < total; n++) printf("%.17g\n", out[n]);
        return 0;
    }
    double best = 1e300, worst = 0, median = 0;
    long nb = total / block;
    std::vector<double> times(nb);
    for (int r = 0; r < repeat; r++) {
        Proc p(g, t);
        double t0 = now_ns();
        for (long b = 0; b < nb; b++) {
            double a = now_ns();
            p.compute(block, &in[b * block], &out[b * block]);
            times[b] = now_ns() - a;
        }
        double all = now_ns() - t0;
        if (all < best) {
            best = all;
            std::vector<double> s(times); std::sort(s.begin(), s.end());
            worst = s[nb - 1]; median = s[nb / 2];
        }
    }
    // the checksum keeps the code alive
    double sum = 0; for (long n = 0; n < total; n++) sum += out[n];
    printf("%.3f %.3f %.3f %.6g\n", best / (nb * block), worst / 1000.0, median / 1000.0, sum);
    return 0;
}
"""


def count_ops(code):
    """the arithmetic operations in the code of a frame : the body of the if of the frame"""
    m = re.search(r"if \(iGuard\d+\) \{(.*?)\n\t\t\t\}", code, re.S)
    body = m.group(1) if m else ""
    return len(re.findall(r" [-+*/] ", body))


def sh(cmd, cwd, timeout=None, env=None):
    t0 = time.monotonic()
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return None, time.monotonic() - t0
    return r, time.monotonic() - t0


def main():
    repo = HERE.parents[1]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    parser.add_argument("--options", default="", help="options of faust, added to -lang ocpp -double")
    parser.add_argument("--sizes", default="16,32,64,128,256")
    parser.add_argument("--processings", default=",".join(PROCESSINGS))
    parser.add_argument("--samples", type=int, default=1 << 20)
    parser.add_argument("--block", type=int, default=64)
    parser.add_argument("--repeat", type=int, default=5)
    parser.add_argument("--timeout", type=float, default=900)
    parser.add_argument("--no-norm", action="store_true", help="FAUST_OPT=FAUST_SIG_NO_NORM : without the normal form (a diagnosis)")
    parser.add_argument("--barrier", action="store_true", help="the FFT of barrier-fft.lib : a barrier of the normal form after each stage")
    parser.add_argument("--faust-timeout", default="120", help="the -t of faust, 0 for none")
    parser.add_argument("--keep", type=Path, help="keep the programs in this directory")
    args = parser.parse_args()
    faust = args.faust.resolve()
    version = subprocess.run([str(faust), "--version"], capture_output=True, text=True).stdout
    commit = [l for l in version.splitlines() if l.startswith("Source commit")]
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"# faust : {faust} ({commit[0] if commit else '?'}) ; options : -lang ocpp -double {args.options}"
          f"{' ; FAUST_SIG_NO_NORM' if args.no_norm else ''}{' ; FFT of barrier-fft.lib' if args.barrier else ''} ; -t {args.faust_timeout}")
    print(f"# C++ : {cxxv} ; {args.cxx} {args.cxxflags} -include ftz.h ; machine : {platform.machine()} {platform.platform()}")
    print(f"# runs : {args.samples} samples in blocks of {args.block}, the best of {args.repeat}")
    cols = ["N", "processing", "faust s", "ops/frame", "c++ s", "ns/sample", "worst block us", "median block us",
            "ref ns/sample", "ref worst us", "vdsp ns/sample", "vdsp worst us", "check"]
    print("\t".join(cols), flush=True)
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    if args.no_norm:
        env["FAUST_OPT"] = "FAUST_SIG_NO_NORM"
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h")]
    apple = platform.system() == "Darwin"
    tmp = tempfile.TemporaryDirectory(prefix="faust-spectral-bench-")
    root = args.keep or Path(tmp.name)
    for N in [int(s) for s in args.sizes.split(",")]:
        for name in args.processings.split(","):
            cwd = root / f"N{N}-{name.replace(' ', '-')}"
            cwd.mkdir(parents=True, exist_ok=True)
            (cwd / "t.dsp").write_text(faust_text(N, name, args.barrier))
            thr = math.floor(N / 3 * 8) / 8
            row = [str(N), name]
            r, dt = sh([str(faust), "-t", args.faust_timeout, "-lang", "ocpp", "-double", *args.options.split(), "t.dsp", "-o", "generated.cpp"], cwd, args.timeout, env)
            if r is None or r.returncode != 0:
                row += [f"{dt:.1f}", "TIMEOUT" if r is None else "ERROR"]
                print("\t".join(row), flush=True)
                continue
            row += [f"{dt:.2f}", str(count_ops((cwd / "generated.cpp").read_text()))]
            mains = {
                "faust": FAUST_MAIN.replace("COMMON", COMMON).replace("MAIN", MAIN),
                "ref": REF_MAIN.replace("COMMON", COMMON).replace("MAIN", MAIN),
            }
            proc_cpp = "" if name == "analysis" else PROCESSINGS[name][1]
            programs = [("faust", mains["faust"], [])]
            ref = mains["ref"].replace("SIZE", str(N)).replace("IS_ANALYSIS", "1" if name == "analysis" else "0").replace("PROCESSING", proc_cpp)
            programs.append(("ref", ref, []))
            if apple:
                programs.append(("vdsp", "#define USE_VDSP 1\n" + ref, ["-framework", "Accelerate"]))
            results, dumps, cxx_time = {}, {}, None
            for tag, src, extra in programs:
                (cwd / f"{tag}.cpp").write_text(src)
                b, bt = sh([args.cxx, *flags, "-I", str(repo / "architecture"), f"{tag}.cpp", "-o", tag, *extra], cwd, args.timeout)
                if tag == "faust":
                    cxx_time = bt
                if b is None or b.returncode != 0:
                    results[tag] = None
                    continue
                d, _ = sh([f"./{tag}", str(8 * N + 13), "7", "1", "1", repr(thr)], cwd, 600)
                dumps[tag] = [float(v) for v in d.stdout.split()] if d and d.returncode == 0 else None
                m, _ = sh([f"./{tag}", str(args.samples), str(args.block), str(args.repeat), "0", repr(thr)], cwd, 3600)
                results[tag] = m.stdout.split() if m and m.returncode == 0 else None
            row.append(f"{cxx_time:.2f}" if cxx_time is not None else "?")
            f = results.get("faust")
            row += [f[0], f[1], f[2]] if f else ["?", "?", "?"]
            for tag in ("ref", "vdsp"):
                v = results.get(tag)
                row += [v[0], v[1]] if v else ["-", "-"]
            # the references give the samples of the Faust code
            check = []
            for tag in ("ref", "vdsp"):
                if dumps.get(tag) and dumps.get("faust"):
                    a, c = dumps["faust"], dumps[tag]
                    scale = max(abs(v) for v in c) or 1.0
                    err = max(abs(p - q) for p, q in zip(a, c)) / scale
                    check.append(f"{tag} {20 * math.log10(err) if err > 0 else -math.inf:.0f}dB")
            row.append(" ".join(check))
            print("\t".join(row), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
