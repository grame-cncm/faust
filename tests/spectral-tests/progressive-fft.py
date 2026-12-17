#!/usr/bin/env python3
"""A prototype of a progressive FFT : a spectral frame (FFT -> a gate on each bin -> inverse FFT)
computed in C++ over the instants of the frame, as the compiler would emit it, and checked
against numpy and against the same operations run at the end of the frame.

The frame of N real samples x_0 .. x_{N-1} arrives one sample per instant ; the result j leaves
at the instant N - 1 + d + j (d = 0 : the latency of interleaved(1, 1, C) ; d > 0 : the program
interleaved(1, 1, C) : @(d), the same samples delayed). The forward FFT is a radix-2 decimation
in frequency (natural input, bins in bit-reversed order), the gate reads each bin, and the inverse
FFT is a radix-2 decimation in time (bit-reversed input, natural output) : no permutation. Each
butterfly, each gate of a bin, is an operation ; its release is the last sample it depends on,
its deadline the first result that needs it. A list schedule by earliest deadline gives each
operation an instant (relative to the start of its frame, 0 .. 2N - 2 + d), with the smallest
capacity per instant that meets every deadline. The C++ code holds the operations as tables,
sorted by instant, and runs at each instant the operations of that instant for each frame in
flight (three frames, three buffers).

The burst version runs the same tables with every operation at the instant N - 1 + d : all at
the end of the frame (d instants later), as interleaved(1, 1, C) : @(d) does today. The two give the same samples bit for bit,
the burst one d instants earlier ; both are compared with numpy.

The script measures, for each N and d : the mean cost per sample and the worst block (blocks of
64 samples ; the largest over the blocks of the smallest time over the runs), for the progressive
code, the burst code, a radix-2 FFT written in C++ around the same frame, and vDSP on macOS or
FFTW 3 (complex, FFTW_MEASURE plans, the copies in and out of its array included) on Linux.
"""

import argparse
import math
import os
import platform
import subprocess
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
BUTTERFLY, GATE = 10, 6


def build(N):
    """the operations of a frame : (kind, a, b, w, preds) ; kind 0 = forward butterfly on the
    slots a, b with the twiddle w (index into W_N^w), 1 = gate of the slot a, 2 = inverse
    butterfly ; and the node that holds each result j (slot j at the end)"""
    ops, where = [], []
    L = N.bit_length() - 1
    holder = [-(1 + n) for n in range(N)]  # slot -> the node that last wrote it ; -1-n : the sample n
    span, s = N // 2, 0
    while span >= 1:
        for start in range(0, N, 2 * span):
            for k in range(span):
                a, b = start + k, start + k + span
                preds = [holder[a], holder[b]]
                ops.append((0, a, b, k * (N // (2 * span)), preds))
                where.append((s, k * (N // (2 * span)) + start // (2 * span)))  # the order of its release : k, then the group
                holder[a] = holder[b] = len(ops) - 1
        span //= 2
        s += 1
    for m in range(N):
        ops.append((1, m, 0, 0, [holder[m]]))
        where.append((L, m))
        holder[m] = len(ops) - 1
    span, i = 1, 0
    while span < N:
        G = N // (2 * span)
        for start in range(0, N, 2 * span):
            for k in range(span):
                a, b = start + k, start + k + span
                preds = [holder[a], holder[b]]
                ops.append((2, a, b, k * G, preds))
                where.append((L + 1 + i, k * G + start // (2 * span)))  # the order of its deadline
                holder[a] = holder[b] = len(ops) - 1
        span *= 2
        i += 1
    build.where = where
    return ops, holder


def schedule(N, ops, holder, d, grain=1, weights=None, hop=None):
    rel = []
    for kind, a, b, w, preds in ops:
        rel.append(max((-(1 + p)) if p < 0 else rel[p] for p in preds))
    INF = 1 << 40
    dl = [INF] * len(ops)
    for j, k in enumerate(holder):
        dl[k] = min(dl[k], N - 1 + j + d)
    for k in range(len(ops) - 1, -1, -1):
        for p in ops[k][4]:
            if p >= 0:
                dl[p] = min(dl[p], dl[k])
    # the cost of an operation : by its kind, or the weight of its stage (measured by calibrate)
    if weights:
        cost = [weights[st] for st, _ in build.where]
    else:
        cost = [BUTTERFLY if o[0] != 1 else GATE for o in ops]
    # by earliest deadline, then by stage and by position in the stage : an order of the
    # dependencies (an operand is due no later, and is in an earlier stage), in which the
    # releases of a stage do not decrease, so that a stage runs as ranges
    order = sorted(range(len(ops)), key=lambda k: (dl[k], build.where[k]))

    # with a grain Q, the work runs at the last instant of each group of Q instants : an
    # operation released at r runs at the first such instant from r, and is due at the last such
    # instant up to its deadline
    Q = grain
    # a frame starts every H instants : the load of an instant of the steady state is the sum of
    # the loads of the frames in flight, the load of one frame folded on H
    H = hop or N
    up = lambda t: (t // Q) * Q + Q - 1
    down = lambda t: ((t + 1) // Q) * Q - 1

    def place(cap):
        # an operation never runs before the one before it in its stage : with unequal costs, a
        # cheaper operation could otherwise fit where a dearer one did not, and the stage would
        # no longer run as ranges
        load, at, last = {}, [0] * len(ops), {}
        for k in order:
            st = build.where[k][0]
            t = up(max([rel[k], last.get(st, 0)] + [at[p] for p in ops[k][4] if p >= 0]))
            # every phase of the hop can be full : the deadline is checked at each step
            while load.get(t % H, 0) + cost[k] > cap:
                t += Q
                if t > down(dl[k]):
                    return None
            if t > down(dl[k]):
                return None
            at[k] = last[st] = t
            load[t % H] = load.get(t % H, 0) + cost[k]
        return at

    lo, hi = max(cost), sum(cost)
    while lo < hi:
        mid = (lo + hi) // 2
        if place(mid):
            hi = mid
        else:
            lo = mid + 1
    return place(lo), lo, sum(cost)


def cpp_tables(N, ops, at, span):
    """the operations sorted by instant, then by kind (forward, gate, inverse), then in their
    order : an order of their dependencies within an instant"""
    idx = sorted(range(len(ops)), key=lambda k: (at[k], ops[k][0], k))
    starts = [[0] * (span + 1) for _ in range(3)]
    lists = [[], [], []]
    pos = 0
    for t in range(span):
        for kind in range(3):
            starts[kind][t] = len(lists[kind])
        while pos < len(idx) and at[idx[pos]] == t:
            k = idx[pos]
            lists[ops[k][0]].append(k)
            pos += 1
    for kind in range(3):
        starts[kind][span] = len(lists[kind])
    out = []
    for kind, name in enumerate(("Fwd", "Gate", "Inv")):
        out.append(f"static const int k{name}Start[{span + 1}] = {{{','.join(map(str, starts[kind]))}}};")
        if kind == 1:
            out.append(f"static const int k{name}Slot[{max(1, len(lists[kind]))}] = {{{','.join(str(ops[k][1]) for k in lists[kind]) or '0'}}};")
        else:
            out.append(f"static const int k{name}A[{max(1, len(lists[kind]))}] = {{{','.join(str(ops[k][1]) for k in lists[kind]) or '0'}}};")
            out.append(f"static const int k{name}B[{max(1, len(lists[kind]))}] = {{{','.join(str(ops[k][2]) for k in lists[kind]) or '0'}}};")
            out.append(f"static const int k{name}W[{max(1, len(lists[kind]))}] = {{{','.join(str(ops[k][3]) for k in lists[kind]) or '0'}}};")
    return "\n".join(out)


def cpp_ranges(N, ops, at, span):
    """the operations as ranges : at each instant, for each stage that has work, the range of
    positions [lo, hi) in the order of the stage. The schedule by earliest deadline runs each
    stage in that order, so that the operations of a stage at an instant are contiguous ; the
    script checks it."""
    where = build.where
    L = N.bit_length() - 1
    per = {}
    for k, (st, pos) in enumerate(where):
        per.setdefault((at[k], st), []).append(pos)
    for (t, st), v in per.items():
        v.sort()
        if v[-1] - v[0] + 1 != len(v):
            raise SystemExit(f"stage {st} at the instant {t} : not a contiguous range")
    # the start of the entries of each instant
    starts = [0] * (span + 1)
    bounds = []
    for t in range(span):
        starts[t] = len(bounds)
        for st in range(2 * L + 1):
            if (t, st) in per:
                v = per[(t, st)]
                bounds.append((st, v[0], v[-1] + 1))
    starts[span] = len(bounds)
    return "\n".join([
        f"static const int kEntStart[{span + 1}] = {{{','.join(map(str, starts))}}};",
        f"static const int kEntStage[{max(1, len(bounds))}] = {{{','.join(str(b[0]) for b in bounds)}}};",
        f"static const int kEntLo[{max(1, len(bounds))}] = {{{','.join(str(b[1]) for b in bounds)}}};",
        f"static const int kEntHi[{max(1, len(bounds))}] = {{{','.join(str(b[2]) for b in bounds)}}};",
    ])


PROC_RANGES = r"""
// the frames : one frame of N real samples every H instants, N results out of each, d instants
// after the latency of interleaved, added to the results of the other frames ; at each instant,
// for each frame in flight, the ranges of the stages that have work
struct Progressive {
    static const int N = SIZE, L = LOG2N, D = DELAY, SPAN = SPANV, H = HOP, B = NBUF;
    // PAD doubles after each frame buffer : buffers N doubles apart (a multiple of 4 KiB) make the
    // loads of one alias the stores of another, the stages with large spans then cost several times more
    double re[B][N + PADW], im[B][N + PADW], cw[N / 2], sw[N / 2], wa[N], ws[N], t;
    long now = 0;
    Progressive(double t_) : t(t_) {
        for (int k = 0; k < N / 2; k++) { cw[k] = cos(2 * M_PI * k / N); sw[k] = sin(2 * M_PI * k / N); }
        for (int f = 0; f < B; f++) for (int i = 0; i < N; i++) { re[f][i] = 0; im[f][i] = 0; }
        // the windows : none for one frame every N instants ; else the square root of the periodic
        // Hann window, times sqrt(2H/N), in analysis and in synthesis (the products add up to 1)
        for (int n = 0; n < N; n++) { wa[n] = ws[n] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * n / N)) * sqrt(2.0 * H / N); }
    }
    inline void run(int r, double* __restrict R, double* __restrict I) {
        for (int e = kEntStart[r]; e < kEntStart[r + 1]; e++) {
            const int st = kEntStage[e], lo = kEntLo[e], hi = kEntHi[e];
            if (st < L) {
                // forward stage st : span S = N >> (st + 1), G = 2^st groups, position = k * G + group
                const int S = N >> (st + 1);
                for (int q = lo; q < hi; q++) {
                    const int k = q >> st, g = q & ((1 << st) - 1), a = g * 2 * S + k, b = a + S, w = k << st;
                    double xr = R[a] - R[b], xi = I[a] - I[b];
                    R[a] += R[b]; I[a] += I[b];
                    R[b] = xr * cw[w] + xi * sw[w]; I[b] = xi * cw[w] - xr * sw[w];
                }
            } else if (st == L) {
                for (int m = lo; m < hi; m++) GATE(R, I, m)
            } else {
                // inverse stage i : span S = 1 << i, G = N / 2S groups, position = k * G + group
                const int i = st - L - 1, gsh = L - 1 - i, S = 1 << i;
                for (int q = lo; q < hi; q++) {
                    const int k = q >> gsh, g = q & ((1 << gsh) - 1), a = (g << (i + 1)) + k, b = a + S, w = k << gsh;
                    double yr = R[b] * cw[w] - I[b] * sw[w], yi = R[b] * sw[w] + I[b] * cw[w];
                    R[b] = R[a] - yr; I[b] = I[a] - yi; R[a] += yr; I[a] += yi;
                }
            }
        }
    }
    void compute(int n, const double* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            double y = 0;
            for (long g = now / H; g >= 0; g--) {
                long r = now - g * H;
                if (r >= SPAN) break;
                double* R = re[g % B]; double* I = im[g % B];
                if (r < N) { R[r] = in[i] * wa[r]; I[r] = 0; }
                run((int)r, R, I);
                long j = r - (N - 1 + D);
                if (j >= 0 && j < N) y += R[j] * ws[j] * (1.0 / N);
            }
            out[i] = y;
        }
    }
};
"""

PROC = r"""
// the frame : N real samples in, N results out, d instants after the latency of interleaved
struct Progressive {
    static const int N = SIZE, D = DELAY, SPAN = SPANV;
    double re[3][N], im[3][N], cw[N / 2], sw[N / 2], t;
    long now = 0;
    Progressive(double t_) : t(t_) {
        for (int k = 0; k < N / 2; k++) { cw[k] = cos(2 * M_PI * k / N); sw[k] = sin(2 * M_PI * k / N); }
        for (int f = 0; f < 3; f++) for (int i = 0; i < N; i++) { re[f][i] = 0; im[f][i] = 0; }
    }
    // the operations of the relative instant r on the buffer of a frame
    inline void run(int r, double* R, double* I) {
        for (int q = kFwdStart[r]; q < kFwdStart[r + 1]; q++) {
            int a = kFwdA[q], b = kFwdB[q], w = kFwdW[q];
            double xr = R[a] - R[b], xi = I[a] - I[b];
            R[a] += R[b]; I[a] += I[b];
            R[b] = xr * cw[w] + xi * sw[w]; I[b] = xi * cw[w] - xr * sw[w];
        }
        for (int q = kGateStart[r]; q < kGateStart[r + 1]; q++) {
            int m = kGateSlot[q];
            GATE(R, I, m)
        }
        for (int q = kInvStart[r]; q < kInvStart[r + 1]; q++) {
            int a = kInvA[q], b = kInvB[q], w = kInvW[q];
            double yr = R[b] * cw[w] - I[b] * sw[w], yi = R[b] * sw[w] + I[b] * cw[w];
            R[b] = R[a] - yr; I[b] = I[a] - yi; R[a] += yr; I[a] += yi;
        }
    }
    void compute(int n, const double* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            long f = now / N; int p = (int)(now % N);
            double* R = re[f % 3]; double* I = im[f % 3];
            R[p] = in[i]; I[p] = 0;
            // the frames in flight : the current one and the two before
            for (int back = 0; back < 3; back++) {
                long g = f - back; if (g < 0) break;
                int r = (int)(now - g * N);
                if (r < SPAN) run(r, re[g % 3], im[g % 3]);
            }
            // the result j of the frame g leaves at the relative instant N - 1 + D + j
            long u = now - (N - 1 + D);
            if (u < 0) { out[i] = 0; } else { long g = u / N; int j = (int)(u % N); out[i] = re[g % 3][j] / N; }
        }
    }
};
"""

REF = r"""
#ifdef USE_VDSP
#include <Accelerate/Accelerate.h>
#endif
#ifdef USE_FFTW
// the four functions of FFTW 3 the reference needs (fftw3.h, declared here when the headers are
// not installed ; the library is linked by its path)
extern "C" {
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
fftw_plan fftw_plan_dft_1d(int n, fftw_complex* in, fftw_complex* out, int sign, unsigned flags);
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
}
#define FFTW_FORWARD (-1)
#define FFTW_BACKWARD (+1)
#define FFTW_MEASURE (0U)
#endif
// the same frame around a whole FFT at the end of the frame : a radix-2 FFT in C++, or vDSP
struct Reference {
    static const int N = SIZE;
    std::vector<double> inframe, outframe, re, im, cw, sw; std::vector<int> rev; double t; int phase = 0;
#ifdef USE_VDSP
    FFTSetupD setup; int log2n;
#endif
#ifdef USE_FFTW
    fftw_complex* z; fftw_plan pf, pb;
#endif
    Reference(double t_) : inframe(N), outframe(N), re(N), im(N), cw(N / 2), sw(N / 2), rev(N), t(t_) {
        int bits = 0; while ((1 << bits) < N) bits++;
        for (int i = 0; i < N; i++) { int r = 0; for (int b = 0; b < bits; b++) if (i & (1 << b)) r |= 1 << (bits - 1 - b); rev[i] = r; }
        for (int k = 0; k < N / 2; k++) { cw[k] = cos(2 * M_PI * k / N); sw[k] = sin(2 * M_PI * k / N); }
#ifdef USE_VDSP
        log2n = bits; setup = vDSP_create_fftsetupD(log2n, kFFTRadix2);
#endif
#ifdef USE_FFTW
        z = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * N);
        pf = fftw_plan_dft_1d(N, z, z, FFTW_FORWARD, FFTW_MEASURE);
        pb = fftw_plan_dft_1d(N, z, z, FFTW_BACKWARD, FFTW_MEASURE);
#endif
    }
    void fft(int sign) {
#ifdef USE_FFTW
        for (int k = 0; k < N; k++) { z[k][0] = re[k]; z[k][1] = im[k]; }
        fftw_execute(sign < 0 ? pf : pb);
        for (int k = 0; k < N; k++) { re[k] = z[k][0]; im[k] = z[k][1]; }
        return;
#endif
#ifdef USE_VDSP
        DSPDoubleSplitComplex z = {re.data(), im.data()};
        vDSP_fft_zipD(setup, &z, 1, log2n, sign < 0 ? kFFTDirection_Forward : kFFTDirection_Inverse);
#else
        for (int i = 0; i < N; i++) if (i < rev[i]) { std::swap(re[i], re[rev[i]]); std::swap(im[i], im[rev[i]]); }
        for (int len = 2; len <= N; len <<= 1) {
            int step = N / len, half = len / 2;
            for (int s = 0; s < N; s += len) for (int k = 0; k < half; k++) {
                double wr = cw[k * step], wi = sign * sw[k * step];
                int a = s + k, b = a + half;
                double xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
            }
        }
#endif
    }
    // a whole frame every H instants : the last N samples, windowed, through the FFT, the gate and
    // the inverse FFT, added to the results of the previous frames
    static const int H = HOP;
    double wa[N], ws[N], acc[N] = {0}; long now = 0;
    void compute(int n, const double* in, double* out) {
        if (now == 0) for (int k = 0; k < N; k++) { wa[k] = ws[k] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * k / N)) * sqrt(2.0 * H / N); }
        for (int i = 0; i < n; i++, now++) {
            inframe[now % N] = in[i];
            out[i] = acc[now % N]; acc[now % N] = 0;
            if ((now + 1) % H == 0 && now >= N - 1) {
                for (int k = 0; k < N; k++) { re[k] = inframe[(now + 1 + k) % N] * wa[k]; im[k] = 0; }
                fft(-1);
                for (int m = 0; m < N; m++) GATE(re, im, m)
                fft(+1);
                for (int j = 0; j < N; j++) acc[(now + 1 + j) % N] += re[j] * ws[j] / N;
            }
        }
    }
};
"""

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
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
GATEDEF
TABLES
BODY
int main(int argc, char** argv) {
    long total = atol(argv[1]); int block = atoi(argv[2]); int repeat = atoi(argv[3]); int dump = atoi(argv[4]); double t = atof(argv[5]);
    std::vector<double> in(total), out(total);
    for (long n = 0; n < total; n++) in[n] = input_sample(n);
    long nb = total / block;
    std::vector<double> best(nb, 1e300); double mean = 1e300;
    for (int r = 0; r < (dump ? 1 : repeat); r++) {
        PROC* p = new PROC(t);
        double t0 = now_ns();
        for (long b = 0; b < nb; b++) { double a = now_ns(); p->compute(block, &in[b * block], &out[b * block]); best[b] = std::min(best[b], now_ns() - a); }
        mean = std::min(mean, (now_ns() - t0) / (nb * block));
        delete p;
    }
    if (dump) { for (long n = 0; n < nb * block; n++) printf("%a\n", out[n]); return 0; }
    long iw = std::max_element(best.begin(), best.end()) - best.begin();
    double worst = best[iw];
    // the steady worst : the blocks after the first 1/32 of the run, once every buffer has been touched
    double steady = *std::max_element(best.begin() + nb / 32, best.end());
    double sum = 0; for (long n = 0; n < total; n++) sum += out[n];
    printf("%.3f %.3f %.6g %.3f %ld\n", mean, worst / 1000.0, sum, steady / 1000.0, iw * block);
    return 0;
}
"""


CALIBRATE_MAIN = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
static double now_ns() { return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
GATEDEF
TABLES
BODY
static const int kFirst[NSTAGES + 1] = {FIRSTS};
int main(int argc, char** argv) {
    double t = atof(argv[1]); int repeat = atoi(argv[2]);
    Progressive* p = new Progressive(t);
    for (int st = 0; st < NSTAGES; st++) {
        double best = 1e300; long n = 0;
        for (int e = kEntStart[kFirst[st]]; e < kEntStart[kFirst[st + 1]]; e++) n += kEntHi[e] - kEntLo[e];
        for (int rep = 0; rep < repeat; rep++) {
            for (int f = 0; f < 3; f++) for (int i = 0; i < Progressive::N; i++) {
                unsigned long s = (unsigned long)(i + 977 * f + 31 * rep) * 2654435761UL + 12345UL; s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
                p->re[f][i] = (double)((long)(s & 0xFFFFFFUL) - 0x800000L) / 8388608.0 * 40.0; p->im[f][i] = p->re[f][(i * 7) % Progressive::N];
            }
            double a = now_ns();
            for (int f = 0; f < 3; f++) for (int r = kFirst[st]; r < kFirst[st + 1]; r++) p->run(r, p->re[f], p->im[f]);
            best = std::min(best, (now_ns() - a) / (3.0 * n));
        }
        printf("%.4f\n", best);
    }
    return 0;
}
"""


def calibrate(N, cwd, args, flags, chunk=150):
    """the cost of an operation of each stage, in ns : the emitted code (the ranges of
    PROC_RANGES), each stage run alone over all its positions in ranges of CHUNK, on the three
    frame buffers in turn"""
    L = N.bit_length() - 1
    bounds, starts, firsts = [], [], []
    for st in range(2 * L + 1):
        firsts.append(len(starts))
        n = N if st == L else N // 2
        for lo in range(0, n, chunk):
            starts.append(len(bounds))
            bounds.append((st, lo, min(n, lo + chunk)))
    firsts.append(len(starts))
    span = len(starts)
    starts.append(len(bounds))
    tables = "\n".join([
        f"static const int kEntStart[{span + 1}] = {{{','.join(map(str, starts))}}};",
        f"static const int kEntStage[{len(bounds)}] = {{{','.join(str(b[0]) for b in bounds)}}};",
        f"static const int kEntLo[{len(bounds)}] = {{{','.join(str(b[1]) for b in bounds)}}};",
        f"static const int kEntHi[{len(bounds)}] = {{{','.join(str(b[2]) for b in bounds)}}};",
    ])
    body = PROC_RANGES.replace("SIZE", str(N)).replace("LOG2N", str(L)).replace("DELAY", "0").replace("SPANV", str(span)).replace("PADW", str(args.pad)).replace("HOP", str(N)).replace("NBUF", "3")
    src = CALIBRATE_MAIN.replace("TABLES", tables).replace("BODY", body).replace("PROC", "Progressive")
    src = src.replace("NSTAGES", str(2 * L + 1)).replace("FIRSTS", ",".join(map(str, firsts)))
    out = compile_run(cwd, "calibrate", src, args.cxx, flags, [], [math.floor(N / 3 * 8) / 8, 50])
    return [float(v) for v in out.split()]


def windows(N, H):
    if H == N:
        return np.ones(N), np.ones(N)
    w = np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)) * np.sqrt(2.0 * H / N)
    return w, w


def model(x, N, d, thr, H=None):
    """frame m = x[mH .. mH+N-1], windowed ; its result j added at mH + N - 1 + d + j"""
    H = H or N
    wa, ws = windows(N, H)
    y = np.zeros(len(x))
    m = 0
    while m * H + N <= len(x):
        X = np.fft.fft(wa * x[m * H:m * H + N])
        X = np.where(X.real ** 2 + X.imag ** 2 > thr, X, 0)
        r = np.fft.ifft(X).real * ws
        t0 = m * H + N - 1 + d
        n = max(0, min(N, len(y) - t0))
        y[t0:t0 + n] += r[:n]
        m += 1
    return y


def input_signal(total):
    n = np.arange(total, dtype=np.uint64)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    return ((s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000).astype(np.float64) / 8388608.0


GATES = {
    "branch": "#define GATE(R, I, m) if (!(R[m] * R[m] + I[m] * I[m] > t)) { R[m] = 0; I[m] = 0; }",
    "select": "#define GATE(R, I, m) { const bool keep_ = R[m] * R[m] + I[m] * I[m] > t; R[m] = keep_ ? R[m] : 0.0; I[m] = keep_ ? I[m] : 0.0; }",
}


def compile_run(cwd, name, src, cxx, flags, extra, args):
    src = src.replace("GATEDEF", GATES[compile_run.gate])
    (cwd / f"{name}.cpp").write_text(src)
    b = subprocess.run([cxx, *flags, f"{name}.cpp", "-o", name, *extra], cwd=cwd, capture_output=True, text=True)
    if b.returncode != 0:
        raise SystemExit(f"{name} does not build : {b.stderr[:500]}")
    r = subprocess.run([f"./{name}", *map(str, args)], cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f"{name} fails : {r.stderr[:500]}")
    return r.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sizes", default="256,1024,4096")
    parser.add_argument("--delays", default="0,16,4,1", help="d as fractions of N : 0, then N/16, N/4, N (the denominators)")
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    parser.add_argument("--samples", type=int, default=1 << 20)
    parser.add_argument("--block", type=int, default=64)
    parser.add_argument("--repeat", type=int, default=7)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--grain", type=int, default=16, help="the work runs once every GRAIN instants")
    parser.add_argument("--gate", choices=["select", "branch"], default="select",
                        help="the gate between the FFTs : a select without branch (the code of select2), or a branch")
    parser.add_argument("--weights", choices=["kind", "calibrate"], default="kind",
                        help="the cost of an operation in the schedule : by its kind, or measured for each stage on this machine")
    parser.add_argument("--overlap", type=int, default=1, help="R : a frame every N/R instants, square-root Hann windows when R > 1")
    parser.add_argument("--pad", type=int, default=64, help="doubles after each frame buffer (0 : buffers a power of 2 apart)")
    parser.add_argument("--emit", choices=["ranges", "tables"], default="ranges",
                        help="ranges : a loop per stage over a range of positions ; tables : the list of the operations")
    args = parser.parse_args()
    compile_run.gate = args.gate
    if args.emit == "tables" and args.overlap != 1:
        parser.error("--emit tables runs one frame every N instants : --overlap 1")
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h")]
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    apple = platform.system() == "Darwin"
    print(f"# C++ : {cxxv} ; {args.cxx} {args.cxxflags} -include ftz.h ; machine : {platform.machine()} {platform.platform()}")
    print(f"# runs : {args.samples} samples in blocks of {args.block}, {args.repeat} runs ; a gate on |X|^2 between the FFTs ;"
          f" emission by {args.emit}, the work once every {args.grain} instants ; gate : {args.gate} ; pad : {args.pad} ; weights : {args.weights} ; overlap : {args.overlap}")
    print("\t".join(["N", "d", "peak/flat (schedule)", "progressive ns/sample", "progressive worst us", "burst ns/sample", "burst worst us",
                     "C++ FFT ns/sample", "C++ FFT worst us", "vDSP or FFTW ns/sample", "vDSP or FFTW worst us", "check",
                     "progressive steady worst us", "progressive worst at sample", "vDSP or FFTW steady worst us"]), flush=True)
    for N in [int(s) for s in args.sizes.split(",")]:
        thr = math.floor(N / 3 * 8) / 8
        ops, holder = build(N)
        refs = {}
        cwd = args.work / f"N{N}"
        cwd.mkdir(parents=True, exist_ok=True)
        weights = None
        if args.weights == "calibrate":
            ns = calibrate(N, cwd, args, flags)
            weights = [max(1, round(100 * v)) for v in ns]
            print(f"# N = {N} : ns per operation of each stage, " + " ".join(f"{v:.2f}" for v in ns), flush=True)
        ref_src = MAIN.replace("TABLES", "").replace("BODY", REF.replace("SIZE", str(N)).replace("HOP", str(N // args.overlap))).replace("PROC", "Reference")
        refs["C++ FFT"] = compile_run(cwd, "ref", ref_src, args.cxx, flags, [], [args.samples, args.block, args.repeat, 0, thr]).split()
        fftw = Path("/usr/lib/x86_64-linux-gnu/libfftw3.so.3")
        if not apple and fftw.exists():
            refs["FFTW"] = compile_run(cwd, "fftw", "#define USE_FFTW 1\n" + ref_src, args.cxx, flags, [str(fftw)],
                                       [args.samples, args.block, args.repeat, 0, thr]).split()
        if apple:
            refs["vDSP"] = compile_run(cwd, "vdsp", "#define USE_VDSP 1\n" + ref_src, args.cxx, flags, ["-framework", "Accelerate"],
                                       [args.samples, args.block, args.repeat, 0, thr]).split()
        for den in [int(s) for s in args.delays.split(",")]:
            d = 0 if den == 0 else N // den
            span = 2 * N - 1 + d
            hop = N // args.overlap
            nbuf = -(-span // hop)  # a buffer from the first sample of its frame to the last result read
            at, cap, work = schedule(N, ops, holder, d, args.grain, weights, hop)
            burst_at = [N - 1 + d] * len(ops)  # every operation at the end of the frame, its results d later
            srcs = {}
            for tag, sched in (("progressive", at), ("burst", burst_at)):
                if args.emit == "ranges":
                    body = PROC_RANGES.replace("SIZE", str(N)).replace("LOG2N", str(N.bit_length() - 1)).replace("DELAY", str(d)).replace("SPANV", str(span)).replace("PADW", str(args.pad)).replace("HOP", str(hop)).replace("NBUF", str(nbuf))
                    tables = cpp_ranges(N, ops, sched, span)
                else:
                    body = PROC.replace("SIZE", str(N)).replace("DELAY", str(d)).replace("SPANV", str(span)).replace("PADW", str(args.pad))
                    tables = cpp_tables(N, ops, sched, span)
                srcs[tag] = MAIN.replace("TABLES", tables).replace("BODY", body).replace("PROC", "Progressive")
            res, dumps = {}, {}
            for tag in ("progressive", "burst"):
                dumps[tag] = compile_run(cwd, f"{tag}{d}", srcs[tag], args.cxx, flags, [], [8 * N + 13, 7, 1, 1, thr]).split()
                res[tag] = compile_run(cwd, f"{tag}{d}", srcs[tag], args.cxx, flags, [], [args.samples, args.block, args.repeat, 0, thr]).split()
            # the judges : bit for bit against the burst code, and against numpy
            same = dumps["progressive"] == dumps["burst"]
            y = np.array([float.fromhex(v) for v in dumps["progressive"]])
            x = input_signal(len(y))
            ref = model(x, N, d, thr, hop)
            err = float(np.max(np.abs(y - ref))) / float(np.max(np.abs(ref)))
            check = f"{'bit for bit' if same else 'DIFFERENT'} ; numpy {20 * math.log10(err) if err else -math.inf:.0f} dB"
            row = [str(N), str(d), f"{cap * N / (args.overlap * work * args.grain):.2f}", res["progressive"][0], res["progressive"][1], res["burst"][0], res["burst"][1]]
            row += refs["C++ FFT"][:2]
            lib = refs.get("vDSP") or refs.get("FFTW")
            row += lib[:2] if lib else ["-", "-"]
            row.append(check)
            row += [res["progressive"][3], res["progressive"][4], lib[3] if lib else "-"]
            print("\t".join(row), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
