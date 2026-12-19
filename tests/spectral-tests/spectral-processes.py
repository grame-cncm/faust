#!/usr/bin/env python3
"""Well-known spectral processes written with spectral(N, R, d, P), against the same P around FFTW or vDSP.

Each process is a P on the bins, written in Faust, and the same P written in C++. The Faust
program spectral(N, R, d, P) is compiled by -lang ocpp -double ; the reference computes, at the
end of each frame (every h = N/R instants, the past before the instant 0 being 0, as in the
definition of spectral), the real FFT of the windowed frame of each input by FFTW (Linux) or vDSP
(macOS), applies P, transforms back, windows and adds : the whole work of a frame in one
instant. Both use the same windows (1 for R = 1, the square root of the periodic Hann window
times sqrt(2/R) otherwise).

The check : the two programs are run on the same inputs (integers of 24 bits over 2^23), the
output of spectral is the output of the reference d - 1 instants later, and the largest
difference is given in dB relative to the largest sample. The measure : 2^20 samples in blocks
of 64, the time of each block, the best of several runs, the two programs run in alternation ;
the mean time per sample, the worst block, the worst block once every buffer has been touched
(after the first 1/32 of the run), and this worst block over the mean block.

With --channels C, the program is par(c, C, spectral(N, R, d, P)), against C references, each
with its own inputs.

The references compute P without a branch where the Faust program has a select2 : the gate
multiplies by its condition, the compressor bounds the magnitude by the threshold under the
square root. gate-branch is the gate with a branch in its reference.
"""

import argparse
import math
import os
import platform
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent

# Each process : its P in Faust (N, M = N/2 and the constants T2, MAG, LO, HI, A known), its
# number of inputs, its P in C++ on the bins zr[c][k * s], zi[c][k * s], 0 <= k <= M, of the
# input c (the result in those of the input 0), its state in C++.
PROCESSES = {
    "identity": ("si.bus(N + 2)", 1, "", ""),
    "gate": (
        "par(k, M + 1, \\(re, im).(select2(re * re + im * im > T2, 0, re), select2(re * re + im * im > T2, 0, im)))",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " const double keep = (double)(re * re + im * im > T2); re = re * keep; im = im * keep; }",
        "",
    ),
    "gate-branch": (
        "par(k, M + 1, \\(re, im).(select2(re * re + im * im > T2, 0, re), select2(re * re + im * im > T2, 0, im)))",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " if (!(re * re + im * im > T2)) { re = 0.0; im = 0.0; } }",
        "",
    ),
    "brickwall": (
        "par(k, M + 1, par(i, 2, *((k >= LO) & (k <= HI))))",
        1,
        "for (int k = 0; k <= M; k++) { if (!(k >= LO && k <= HI)) { zr[0][k * s] = 0.0; zi[0][k * s] = 0.0; } }",
        "",
    ),
    "denoise": (
        "par(k, M + 1, \\(re, im).(re * g(re, im), im * g(re, im)))"
        " with { g(re, im) = max(sqrt(re * re + im * im) - MAG, 0) / max(sqrt(re * re + im * im), 1e-30); }",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " const double m = std::sqrt(re * re + im * im); const double g = std::max(m - MAG, 0.0) / std::max(m, 1e-30);"
        " re = re * g; im = im * g; }",
        "",
    ),
    "robot": (
        "par(k, M + 1, \\(re, im).(sqrt(re * re + im * im), 0))",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " re = std::sqrt(re * re + im * im); im = 0.0; }",
        "",
    ),
    "compressor": (
        "par(k, M + 1, \\(re, im).(re * g(re, im), im * g(re, im)))"
        " with { m(re, im) = sqrt(re * re + im * im);"
        " g(re, im) = select2(m(re, im) > MAG, 1, sqrt(MAG / max(m(re, im), 1e-30))); }",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " const double m = std::sqrt(re * re + im * im); const double g = std::sqrt(MAG / std::max(m, MAG));"
        " re = re * g; im = im * g; }",
        "",
    ),
    "freeze": (
        "par(k, N + 2, hold)"
        " with { c = +(1) ~ _; fz = (c % 16) >= 8; hold(x) = (\\(y).(select2(fz, x, y))) ~ _; }",
        1,
        "count++; const bool fz = (count % 16) >= 8;"
        " for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " if (fz) { re = pr[k]; im = pi[k]; } pr[k] = re; pi[k] = im; }",
        "long count = 0; double pr[M + 1] = {}, pi[M + 1] = {};",
    ),
    "blur": (
        "par(k, M + 1, \\(re, im).(re * g(re, im), im * g(re, im)))"
        " with { m(re, im) = sqrt(re * re + im * im);"
        " sm(re, im) = (\\(y).(A * y + (1 - A) * m(re, im))) ~ _;"
        " g(re, im) = sm(re, im) / max(m(re, im), 1e-30); }",
        1,
        "for (int k = 0; k <= M; k++) { double& re = zr[0][k * s]; double& im = zi[0][k * s];"
        " const double m = std::sqrt(re * re + im * im); sm[k] = A * sm[k] + (1 - A) * m;"
        " const double g = sm[k] / std::max(m, 1e-30); re = re * g; im = im * g; }",
        "double sm[M + 1] = {};",
    ),
    "cross synthesis": (
        "ro.interleave(N + 2, 2) : par(k, M + 1, \\(ar, br, ai, bi).(ar * g(ar, ai, br, bi), ai * g(ar, ai, br, bi)))"
        " with { g(ar, ai, br, bi) = sqrt(br * br + bi * bi) / max(sqrt(ar * ar + ai * ai), 1e-30); }",
        2,
        "for (int k = 0; k <= M; k++) { double& ar = zr[0][k * s]; double& ai = zi[0][k * s];"
        " const double br = zr[1][k * s], bi = zi[1][k * s];"
        " const double g = std::sqrt(br * br + bi * bi) / std::max(std::sqrt(ar * ar + ai * ai), 1e-30);"
        " ar = ar * g; ai = ai * g; }",
        "",
    ),
}

MAIN = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#ifdef __APPLE__
#include <mach/mach_time.h>
static double now_ns() { static mach_timebase_info_data_t tb = {0, 0}; if (tb.denom == 0) mach_timebase_info(&tb); return (double)mach_absolute_time() * tb.numer / tb.denom; }
#else
static double now_ns() { return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#endif
// the input c starts at the sample 1000003 c of the generator
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
BODY
int main(int argc, char** argv) {
    long total = atol(argv[1]); int block = atoi(argv[2]); int repeat = atoi(argv[3]); int dump = atoi(argv[4]);
    std::vector<std::vector<double>> in(NIN, std::vector<double>(total)), out(NOUT, std::vector<double>(total));
    for (int c = 0; c < NIN; c++) for (long n = 0; n < total; n++) in[c][n] = input_sample(n + 1000003L * c);
    // argv[5] : a file that receives the time of every block of every run (float, ns) ;
    // argv[6] : bytes written before each block, out of the timed span, to evict the caches
    const char* raw = argc > 5 ? argv[5] : "";
    long evict = argc > 6 ? atol(argv[6]) : 0;
    long nb = total / block;
    std::vector<double> best(nb, 1e300); double mean = 1e300;
    std::vector<float> times;
    std::vector<unsigned char> junk(evict > 0 ? evict : 1);
    for (int r = 0; r < (dump ? 1 : repeat); r++) {
        PROC* p = new PROC();
        double t0 = now_ns(), spent = 0;
        for (long b = 0; b < nb; b++) {
            const double* ins[NIN]; double* outs[NOUT];
            for (int c = 0; c < NIN; c++) ins[c] = &in[c][b * block];
            for (int c = 0; c < NOUT; c++) outs[c] = &out[c][b * block];
            for (long i = 0; i < evict; i += 64) junk[i] += 1;
            asm volatile("" : : "r"(junk.data()) : "memory");
            double a = now_ns(); p->compute(block, ins, outs); double e = now_ns() - a;
            best[b] = std::min(best[b], e); spent += e;
            if (*raw) times.push_back((float)e);
        }
        // with the eviction, the time of the run would count it : the mean is the sum of the blocks
        mean = std::min(mean, (evict > 0 ? spent : now_ns() - t0) / (nb * block));
        delete p;
    }
    if (*raw) { FILE* f = fopen(raw, "wb"); if (!f || fwrite(times.data(), sizeof(float), times.size(), f) != times.size()) return 3; fclose(f); }
    if (dump) { for (long n = 0; n < nb * block; n++) for (int c = 0; c < NOUT; c++) printf("%a\n", out[c][n]); return 0; }
    double worst = *std::max_element(best.begin(), best.end());
    double steady = *std::max_element(best.begin() + nb / 32, best.end());
    double sum = 0; for (int c = 0; c < NOUT; c++) for (long n = 0; n < total; n++) sum += out[c][n];
    printf("%.3f %.3f %.3f %.6g\n", mean, worst / 1000.0, steady / 1000.0, sum);
    return 0;
}
"""

FAUST_BODY = r"""
#define FAUSTFLOAT double
#include "faust/dsp/dsp.h"
#include "faust/gui/UI.h"
#include "faust/gui/meta.h"
#include "generated.cpp"
struct Faust {
    mydsp d;
    Faust() { d.init(48000); }
    void compute(int n, const double* const* in, double* const* out) {
        double* ins[NIN]; for (int c = 0; c < NIN; c++) ins[c] = (double*)in[c];
        d.compute(n, ins, (double**)out);
    }
};
"""

# FFTW, real : a whole frame every H instants (r2c of each input, P, c2r), windowed, added
REF_FFTW = r"""
extern "C" {
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
fftw_plan fftw_plan_dft_r2c_1d(int n, double* in, fftw_complex* out, unsigned flags);
fftw_plan fftw_plan_dft_c2r_1d(int n, fftw_complex* in, double* out, unsigned flags);
}
CONSTANTS
struct Reference {
    static const int N = SIZE, H = HOP, M = N / 2;
    double* x[NIN1]; fftw_complex* z[NIN1]; fftw_plan pf[NIN1], pb; double wa[N], ws[N], hist[NIN1][N], acc[N]; long now = 0;
    STATE
    Reference() {
        for (int c = 0; c < NIN1; c++) {
            x[c] = (double*)fftw_malloc(sizeof(double) * N); z[c] = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * (M + 1));
            pf[c] = fftw_plan_dft_r2c_1d(N, x[c], z[c], 0U);
            for (int k = 0; k < N; k++) hist[c][k] = 0;
        }
        pb = fftw_plan_dft_c2r_1d(N, z[0], x[0], 0U);
        for (int k = 0; k < N; k++) { wa[k] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * k / N)) * sqrt(2.0 * H / N); ws[k] = wa[k] / N; acc[k] = 0; }
    }
    void P(double* const* zr, double* const* zi, int s) { PBODY }
    void compute(int n, const double* const* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            for (int c = 0; c < NIN1; c++) hist[c][now % N] = in[c][i];
            out[i] = acc[now % N]; acc[now % N] = 0;
            if ((now + 1) % H == 0) {
                double* zr[NIN1]; double* zi[NIN1];
                for (int c = 0; c < NIN1; c++) {
                    for (int k = 0; k < N; k++) x[c][k] = hist[c][(now + 1 + k) % N] * wa[k];
                    fftw_execute(pf[c]);
                    zr[c] = &z[c][0][0]; zi[c] = &z[c][0][1];
                }
                P(zr, zi, 2);
                fftw_execute(pb);
                for (int j = 0; j < N; j++) acc[(now + 1 + j) % N] += x[0][j] * ws[j];
            }
        }
    }
};
struct Channels {
    Reference r[NOUT];
    void compute(int n, const double* const* in, double* const* out) { for (int c = 0; c < NOUT; c++) r[c].compute(n, in + c * NIN1, out[c]); }
};
"""

# vDSP, real : the same. The forward zrip gives 2X, DC in realp[0] and Nyquist in imagp[0] : the
# bins are unpacked and halved for P, then packed ; the inverse of X gives N x
REF_VDSP = r"""
#include <Accelerate/Accelerate.h>
CONSTANTS
struct Reference {
    static const int N = SIZE, H = HOP, M = N / 2, LOGN = LOGNV;
    FFTSetupD setup; DSPDoubleSplitComplex z[NIN1]; double* x; double wa[N], ws[N], hist[NIN1][N], acc[N]; long now = 0;
    STATE
    Reference() {
        setup = vDSP_create_fftsetupD(LOGN, kFFTRadix2);
        x = new double[N];
        for (int c = 0; c < NIN1; c++) { z[c].realp = new double[M + 1]; z[c].imagp = new double[M + 1]; for (int k = 0; k < N; k++) hist[c][k] = 0; }
        for (int k = 0; k < N; k++) { wa[k] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * k / N)) * sqrt(2.0 * H / N); ws[k] = wa[k] / N; acc[k] = 0; }
    }
    void P(double* const* zr, double* const* zi, int s) { PBODY }
    void compute(int n, const double* const* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            for (int c = 0; c < NIN1; c++) hist[c][now % N] = in[c][i];
            out[i] = acc[now % N]; acc[now % N] = 0;
            if ((now + 1) % H == 0) {
                double* zr[NIN1]; double* zi[NIN1];
                for (int c = 0; c < NIN1; c++) {
                    for (int k = 0; k < N; k++) x[k] = hist[c][(now + 1 + k) % N] * wa[k];
                    vDSP_ctozD((const DSPDoubleComplex*)x, 2, &z[c], 1, M);
                    vDSP_fft_zripD(setup, &z[c], 1, LOGN, kFFTDirection_Forward);
                    double* re = z[c].realp; double* im = z[c].imagp;
                    re[M] = im[0]; im[M] = 0.0; im[0] = 0.0;
                    for (int k = 0; k <= M; k++) { re[k] *= 0.5; im[k] *= 0.5; }
                    zr[c] = re; zi[c] = im;
                }
                P(zr, zi, 1);
                z[0].imagp[0] = z[0].realp[M];
                vDSP_fft_zripD(setup, &z[0], 1, LOGN, kFFTDirection_Inverse);
                vDSP_ztocD(&z[0], 1, (DSPDoubleComplex*)x, 2, M);
                for (int j = 0; j < N; j++) acc[(now + 1 + j) % N] += x[j] * ws[j];
            }
        }
    }
};
struct Channels {
    Reference r[NOUT];
    void compute(int n, const double* const* in, double* const* out) { for (int c = 0; c < NOUT; c++) r[c].compute(n, in + c * NIN1, out[c]); }
};
"""


def constants(N, R):
    """the constants of the processes : the threshold of |X|^2 (the mean of |X|^2 for the inputs,
    rounded to 1/8), its square root, the band of the brickwall, the smoothing of the blur"""
    k = np.arange(N)
    a = np.ones(N) if R == 1 else np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * k / N)) * math.sqrt(2.0 / R)
    t2 = math.floor(float(np.sum(a * a)) / 3 * 8) / 8
    mag = math.sqrt(t2)
    return {"T2": t2, "MAG": mag, "LO": N // 16, "HI": N // 8, "A": 0.8}


def faust_text(N, R, d, body, cs, C=1):
    text = 'import("stdfaust.lib");\n'
    text += f"N = {N};\nM = N / 2;\n"
    for k, v in cs.items():
        text += f"{k} = {v!r};\n"
    one = f"spectral(N, {R}, {d}, P)"
    text += f"P = {body};\nprocess = {one if C == 1 else f'par(c, {C}, {one})'};\n"
    return text


def cpp_constants(cs):
    out = []
    for k, v in cs.items():
        out.append(f"static const {'int' if isinstance(v, int) else 'double'} {k} = {v!r};")
    return "\n".join(out)


def build(cwd, name, src, cxx, flags, extra):
    (cwd / f"{name}.cpp").write_text(src)
    b = subprocess.run([cxx, *flags, f"{name}.cpp", "-o", name, *extra], cwd=cwd, capture_output=True, text=True)
    if b.returncode != 0:
        raise SystemExit(f"{cwd / name} does not build : {b.stderr[:800]}")


def execute(cwd, name, args, cpus):
    cmd = [f"./{name}", *map(str, args)]
    if cpus:
        cmd = ["taskset", "-c", cpus, *cmd]
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f"{cwd / name} fails : {r.stderr[:500]}")
    return r.stdout


def delay_of(ds, N, R):
    h = N // R
    if ds == "H/2":
        return h // 2
    if ds.startswith("N/"):
        return N // int(ds[2:])
    if ds.endswith("N"):
        return N * int(ds[:-1] or "1")
    return int(ds)


def main():
    repo = HERE.parents[1]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    ap.add_argument("--faust-options", default="", help="options of faust besides -lang ocpp -double")
    ap.add_argument("--processes", default=",".join(PROCESSES))
    ap.add_argument("--sizes", default="1024,4096")
    ap.add_argument("--overlaps", default="1,2,4")
    ap.add_argument("--delays", default="0,H/2", help="d : an integer, N/k, kN, or H/2 (half the hop)")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    ap.add_argument("--samples", type=int, default=1 << 20)
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--repeat", type=int, default=7)
    ap.add_argument("--rounds", type=int, default=3, help="runs of the two programs in alternation, the best kept")
    ap.add_argument("--cpus", default="", help="taskset -c of the runs (Linux)")
    ap.add_argument("--channels", type=int, default=1, help="C : par(c, C, spectral(N, R, d, P)), against C references")
    ap.add_argument("--alt-opt", default="", help="a FAUST_OPT : the same program compiled under it, checked bit for bit "
                    "against the default and measured in alternation with it")
    ap.add_argument("--dist", action="store_true", help="keep the time of every block of every run and round "
                    "(faust.times, reference.times in the work directory of the configuration) and give, over all of "
                    "them past the first 1/32 of each run, the median, the 99th and 99.9th percentiles and the maximum")
    ap.add_argument("--evict", type=int, default=0, help="bytes written before each block, out of the timed span, "
                    "to evict the caches (0 : warm caches)")
    ap.add_argument("--work", type=Path, required=True)
    args = ap.parse_args()
    C = args.channels
    apple = platform.system() == "Darwin"
    fftw = Path("/usr/lib/x86_64-linux-gnu/libfftw3.so.3")
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h"), "-I", str(repo / "architecture")]
    if apple:
        refname, refbody, extra = "vDSP", REF_VDSP, ["-framework", "Accelerate"]
    elif fftw.exists():
        refname, refbody, extra = "FFTW", REF_FFTW, [str(fftw)]
    else:
        raise SystemExit("neither vDSP nor FFTW")
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    fv = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout
    commit = next((line for line in fv.splitlines() if line.startswith("Source commit")), "?")
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"# faust {args.faust} : {commit} ; options -lang ocpp -double {args.faust_options}")
    print(f"# C++ : {cxxv} ; {' '.join(flags)} ; machine : {platform.machine()} {platform.platform()} ; cpus {args.cpus or 'any'}")
    print(f"# reference : {refname} ; {args.samples} samples in blocks of {args.block}, best of {args.repeat} runs x {args.rounds} rounds in alternation ; {C} channel(s)"
          + (f" ; {args.evict} bytes written before each block" if args.evict else " ; warm caches"))
    if args.dist:
        print(f"# --dist : the time of every block of the {args.repeat} x {args.rounds} runs of each program past the first 1/32 of each run ;"
              f" p50, p99, p99.9 and max in us, and max over the mean block")
    dist_cols = []
    if args.dist:
        for who in ["spectral", refname] + ([args.alt_opt] if args.alt_opt else []):
            dist_cols += [f"{who} p50 us", f"{who} p99 us", f"{who} p99.9 us", f"{who} max us", f"{who} max / mean block"]
    print("\t".join(["process", "N", "R", "d", "spectral ns/sample", "spectral worst us", "spectral steady worst us",
                     f"{refname} ns/sample", f"{refname} worst us", f"{refname} steady worst us", "mean ratio", "steady worst ratio", "spectral steady worst / mean block", f"{refname} steady worst / mean block",
                     "check dB", "faust s", "C++ s"]
                     + ([f"{args.alt_opt} ns/sample", f"{args.alt_opt} steady worst us",
                         f"{args.alt_opt} steady worst / mean block", f"{args.alt_opt} bit for bit"] if args.alt_opt else [])
                     + dist_cols), flush=True)
    failures = 0
    for name in args.processes.split(","):
        body, nin, pbody, state = PROCESSES[name]
        for N in map(int, args.sizes.split(",")):
            for R in map(int, args.overlaps.split(",")):
                cs = constants(N, R)
                for ds in args.delays.split(","):
                    d = delay_of(ds, N, R)
                    cwd = args.work / f"{name.replace(' ', '-')}-N{N}-R{R}-d{d}-C{C}"
                    cwd.mkdir(parents=True, exist_ok=True)
                    (cwd / "p.dsp").write_text(faust_text(N, R, d, body, cs, C))
                    t0 = time.time()
                    r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", *args.faust_options.split(), "p.dsp", "-o", "generated.cpp"],
                                       cwd=cwd, capture_output=True, text=True, env=env)
                    tf = time.time() - t0
                    if r.returncode != 0:
                        print(f"{name}\t{N}\t{R}\t{d}\tnot compiled : {r.stderr.strip()[:300]}", flush=True)
                        failures += 1
                        continue
                    src = MAIN.replace("BODY", FAUST_BODY).replace("PROC", "Faust").replace("NIN", str(nin * C)).replace("NOUT", str(C))
                    t0 = time.time()
                    build(cwd, "faust", src, args.cxx, flags, [])
                    tc = time.time() - t0
                    rsrc = (MAIN.replace("BODY", refbody).replace("PROC", "Channels").replace("NIN1", str(nin)).replace("NIN", str(nin * C)).replace("NOUT", str(C))
                            .replace("CONSTANTS", cpp_constants(cs)).replace("STATE", state).replace("PBODY", pbody)
                            .replace("SIZE", str(N)).replace("HOP", str(N // R)).replace("LOGNV", str(N.bit_length() - 1)))
                    build(cwd, "reference", rsrc, args.cxx, flags, extra)
                    if args.alt_opt:
                        aenv = dict(env)
                        aenv["FAUST_OPT"] = args.alt_opt
                        r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", *args.faust_options.split(), "p.dsp", "-o", "generated-alt.cpp"],
                                           cwd=cwd, capture_output=True, text=True, env=aenv)
                        if r.returncode != 0:
                            raise SystemExit(f"{cwd} : not compiled under {args.alt_opt} : {r.stderr[:300]}")
                        build(cwd, "alt", src.replace('#include "generated.cpp"', '#include "generated-alt.cpp"'), args.cxx, flags, [])
                    # the check : spectral at t is the reference at t - d + 1
                    small = 8 * N + 3 * (N // R) + d + 13
                    yf = np.array([float.fromhex(v) for v in execute(cwd, "faust", [small, 7, 1, 1], "").split()]).reshape(-1, C)
                    yr = np.array([float.fromhex(v) for v in execute(cwd, "reference", [small, 7, 1, 1], "").split()]).reshape(-1, C)
                    shift = d - 1
                    if shift >= 0:
                        a, b = yf[shift:], yr[:len(yr) - shift]
                    else:
                        a, b = yf[:len(yf) + shift], yr[-shift:]
                    err = float(np.max(np.abs(a - b))) / float(np.max(np.abs(b)))
                    edb = 20 * math.log10(err) if err > 0 else -math.inf
                    if not edb < -250:
                        failures += 1
                    same = "-"
                    if args.alt_opt:
                        same = "yes" if execute(cwd, "alt", [small, 7, 1, 1], "") == execute(cwd, "faust", [small, 7, 1, 1], "") else "NO"
                        if same != "yes":
                            failures += 1
                    fr, rr, ar = None, None, None
                    raws = {"faust": [], "reference": [], "alt": []}

                    def run(who, k):
                        tail = []
                        if args.dist or args.evict:
                            tail = [f"{who}.r{k}.times" if args.dist else "", args.evict]
                            if args.dist:
                                raws[who].append(cwd / f"{who}.r{k}.times")
                        return list(map(float, execute(cwd, who, [args.samples, args.block, args.repeat, 0, *tail], args.cpus).split()))
                    for k in range(args.rounds):
                        f = run("faust", k)
                        g = run("reference", k)
                        fr = f if fr is None else [min(u, v) for u, v in zip(fr, f)]
                        rr = g if rr is None else [min(u, v) for u, v in zip(rr, g)]
                        if args.alt_opt:
                            a = run("alt", k)
                            ar = a if ar is None else [min(u, v) for u, v in zip(ar, a)]
                    row = [name, str(N), str(R), str(d), f"{fr[0]:.2f}", f"{fr[1]:.2f}", f"{fr[2]:.2f}", f"{rr[0]:.2f}", f"{rr[1]:.2f}",
                           f"{rr[2]:.2f}", f"{fr[0] / rr[0]:.2f}", f"{fr[2] / rr[2]:.2f}",
                           f"{fr[2] * 1000 / (fr[0] * args.block):.2f}", f"{rr[2] * 1000 / (rr[0] * args.block):.2f}", f"{edb:.0f}", f"{tf:.1f}", f"{tc:.1f}"]
                    if args.alt_opt:
                        row += [f"{ar[0]:.2f}", f"{ar[2]:.2f}", f"{ar[2] * 1000 / (ar[0] * args.block):.2f}", same]
                    if args.dist:
                        nb = args.samples // args.block
                        for who, m in [("faust", fr[0]), ("reference", rr[0])] + ([("alt", ar[0])] if args.alt_opt else []):
                            t = np.concatenate([np.fromfile(x, dtype=np.float32).reshape(args.repeat, nb)[:, nb // 32:].ravel()
                                                for x in raws[who]]) / 1000.0
                            if t.size != args.rounds * args.repeat * (nb - nb // 32):
                                raise SystemExit(f"{cwd} : {t.size} block times for {who}")
                            q = np.percentile(t, [50, 99, 99.9])
                            row += [f"{q[0]:.2f}", f"{q[1]:.2f}", f"{q[2]:.2f}", f"{t.max():.2f}", f"{t.max() * 1000 / (m * args.block):.2f}"]
                    print("\t".join(row), flush=True)
    print(f"# {failures} failures (a check above -250 dB, a program not compiled, or different under --alt-opt)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
