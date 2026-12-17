#!/usr/bin/env python3
"""The kernel of a spectral frame, computed in one block : forward FFT, a gate on each bin,
inverse FFT, for one frame of N real samples every N instants. The question is the cost of the
arithmetic alone, without distribution over the instants : the progressive code costs on average
what its burst version costs, so the gap with FFTW is the gap of the kernel.

Variants (all in double, the same frame, the same gate written without a branch) :

  scalar     the code of progressive-fft.py : a loop over the positions of a stage, the indices
             of each butterfly computed from its position ;
  loops      nested loops, the butterflies of a group in the order of memory, one contiguous
             table of twiddle factors per stage : loops a C++ compiler can vectorize. The same
             operations as scalar on the same values : the output must be the same, bit for bit ;
  radix4     a complex FFT of N points in radix 4 (one radix-2 pass of span 1 when log2 N is
             odd), decimation in frequency forward, in time inverse, a twiddle table per
             quarter span ;
  real4      a real FFT : z[m] = x[2m] + i x[2m+1], a complex radix-4 FFT of N/2 points, the
             separation into the N/2 + 1 bins of x, the gate, the merge, the inverse ; the
             bit-reversed bins are gathered in the separation ;
  real4b     the same real FFT with the permutations at the ends : the input scattered to its
             bit-reversed places, a forward FFT in decimation in time (bins in natural order),
             a contiguous separation and merge, an inverse in decimation in frequency, the
             output gathered from its bit-reversed places. In the progressive code these
             permutations cost nothing : each sample is written and read once anyway ;
  fftw       FFTW 3 (Linux, complex, FFTW_MEASURE, copies in and out of its array), the
             reference of the measures, and FFTW 3 real (r2c, then c2r) ; vDSP on macOS
             (complex).

Each variant is checked against numpy (the relative error over the run, in dB), and loops
against scalar bit for bit. The cost is the mean over the run, in ns per sample, the best of
several runs.
"""

import argparse
import math
import platform
import subprocess
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent

SRC = r"""
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef __APPLE__
#include <Accelerate/Accelerate.h>
#endif
static double now_ns() { return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
#define GATE(R, I, m) { const bool keep_ = R[m] * R[m] + I[m] * I[m] > t; R[m] = keep_ ? R[m] : 0.0; I[m] = keep_ ? I[m] : 0.0; }

#ifdef USE_FFTW
extern "C" {
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
fftw_plan fftw_plan_dft_1d(int n, fftw_complex* in, fftw_complex* out, int sign, unsigned flags);
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
fftw_plan fftw_plan_dft_r2c_1d(int n, double* in, fftw_complex* out, unsigned flags);
fftw_plan fftw_plan_dft_c2r_1d(int n, fftw_complex* in, double* out, unsigned flags);
}
#endif

static const int N = SIZE, L = LOG2N, PAD = 64;

// one frame : in[0 .. N-1] -> out[0 .. N-1]
struct Scalar {
    double R[N + PAD], I[N + PAD], cw[N / 2], sw[N / 2], t;
    Scalar(double t_) : t(t_) { for (int k = 0; k < N / 2; k++) { cw[k] = cos(2 * M_PI * k / N); sw[k] = sin(2 * M_PI * k / N); } }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) { R[i] = in[i]; I[i] = 0; }
        for (int st = 0; st < L; st++) {
            const int S = N >> (st + 1);
            for (int q = 0; q < N / 2; q++) {
                const int k = q >> st, g = q & ((1 << st) - 1), a = g * 2 * S + k, b = a + S, w = k << st;
                double xr = R[a] - R[b], xi = I[a] - I[b];
                R[a] += R[b]; I[a] += I[b];
                R[b] = xr * cw[w] + xi * sw[w]; I[b] = xi * cw[w] - xr * sw[w];
            }
        }
        for (int m = 0; m < N; m++) GATE(R, I, m)
        for (int i = 0; i < L; i++) {
            const int gsh = L - 1 - i, S = 1 << i;
            for (int q = 0; q < N / 2; q++) {
                const int k = q >> gsh, g = q & ((1 << gsh) - 1), a = (g << (i + 1)) + k, b = a + S, w = k << gsh;
                double yr = R[b] * cw[w] - I[b] * sw[w], yi = R[b] * sw[w] + I[b] * cw[w];
                R[b] = R[a] - yr; I[b] = I[a] - yi; R[a] += yr; I[a] += yi;
            }
        }
        for (int j = 0; j < N; j++) out[j] = R[j] * (1.0 / N);
    }
};

// the same operations, in loops over the memory : the twiddle factors of the stage of span S are
// tc[S + k], ts[S + k] for k < S (the values of cw, sw at k N / 2S : the same numbers)
struct Loops {
    alignas(64) double R[N + PAD]; alignas(64) double I[N + PAD];
    alignas(64) double tc[N]; alignas(64) double ts[N]; double t;
    Loops(double t_) : t(t_) {
        for (int S = 1; S < N; S <<= 1)
            for (int k = 0; k < S; k++) { int w = k * (N / (2 * S)); tc[S + k] = cos(2 * M_PI * w / N); ts[S + k] = sin(2 * M_PI * w / N); }
    }
    static inline void fwd(double* __restrict ra, double* __restrict ia, double* __restrict rb, double* __restrict ib,
                           const double* __restrict c, const double* __restrict s, int S) {
        for (int k = 0; k < S; k++) {
            double xr = ra[k] - rb[k], xi = ia[k] - ib[k];
            ra[k] += rb[k]; ia[k] += ib[k];
            rb[k] = xr * c[k] + xi * s[k]; ib[k] = xi * c[k] - xr * s[k];
        }
    }
    static inline void inv(double* __restrict ra, double* __restrict ia, double* __restrict rb, double* __restrict ib,
                           const double* __restrict c, const double* __restrict s, int S) {
        for (int k = 0; k < S; k++) {
            double yr = rb[k] * c[k] - ib[k] * s[k], yi = rb[k] * s[k] + ib[k] * c[k];
            rb[k] = ra[k] - yr; ib[k] = ia[k] - yi; ra[k] += yr; ia[k] += yi;
        }
    }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) { R[i] = in[i]; I[i] = 0; }
        for (int S = N / 2; S >= 1; S >>= 1)
            for (int a = 0; a < N; a += 2 * S) fwd(R + a, I + a, R + a + S, I + a + S, tc + S, ts + S, S);
        for (int m = 0; m < N; m++) GATE(R, I, m)
        for (int S = 1; S < N; S <<= 1)
            for (int a = 0; a < N; a += 2 * S) inv(R + a, I + a, R + a + S, I + a + S, tc + S, ts + S, S);
        for (int j = 0; j < N; j++) out[j] = R[j] * (1.0 / N);
    }
};

// radix 4 : two stages of radix 2 in one pass over the memory (the same bins, in the same
// bit-reversed order ; other roundings). Forward, decimation in frequency, on a block of 4Q :
//   a0 = (x0 + x2) + (x1 + x3)          a1 = ((x0 + x2) - (x1 + x3)) W^2k
//   a2 = ((x0 - x2) - j (x1 - x3)) W^k  a3 = ((x0 - x2) + j (x1 - x3)) W^3k      W = exp(-2 pi i / 4Q)
// inverse, decimation in time, the transpose, with V = exp(+2 pi i / 4Q) :
//   X1 = x1 V^2k, X2 = x2 V^k, X3 = x3 V^3k
//   a0 = (x0 + X1) + (X2 + X3)  a2 = (x0 + X1) - (X2 + X3)  a1 = (x0 - X1) + j (X2 - X3)  a3 = (x0 - X1) - j (X2 - X3)
// an odd number of stages leaves one radix-2 stage of span 1 : last forward, first inverse
template <int N, int L> struct Radix4T {
    alignas(64) double R[N + PAD]; alignas(64) double I[N + PAD];
    // for the pass of quarter span Q : c1, s1, c2, s2, c3, s3 at [6 Q + ...], k < Q
    std::vector<double> tw; double t;
    Radix4T(double t_) : tw(6 * N), t(t_) {
        for (int Q = 1; 4 * Q <= N; Q <<= 1)  // every power of 2 : the quarter spans are 1, 4, 16... or 2, 8, 32...
            for (int k = 0; k < Q; k++)
                for (int m = 1; m <= 3; m++) {
                    double th = 2 * M_PI * (double)(m * k) / (4.0 * Q);
                    tw[6 * Q + (2 * m - 2) * Q + k] = cos(th); tw[6 * Q + (2 * m - 1) * Q + k] = sin(th);
                }
    }
    static inline void fwd4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                            double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                            const double* __restrict w, int Q) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = 0; k < Q; k++) {
            double ar = r0[k] + r2[k], ai = i0[k] + i2[k], br = r0[k] - r2[k], bi = i0[k] - i2[k];
            double cr = r1[k] + r3[k], ci = i1[k] + i3[k], dr = r1[k] - r3[k], di = i1[k] - i3[k];
            double y1r = ar - cr, y1i = ai - ci, y2r = br + di, y2i = bi - dr, y3r = br - di, y3i = bi + dr;
            r0[k] = ar + cr; i0[k] = ai + ci;
            r1[k] = y1r * c2[k] + y1i * s2[k]; i1[k] = y1i * c2[k] - y1r * s2[k];
            r2[k] = y2r * c1[k] + y2i * s1[k]; i2[k] = y2i * c1[k] - y2r * s1[k];
            r3[k] = y3r * c3[k] + y3i * s3[k]; i3[k] = y3i * c3[k] - y3r * s3[k];
        }
    }
    static inline void inv4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                            double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                            const double* __restrict w, int Q) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = 0; k < Q; k++) {
            double x1r = r1[k] * c2[k] - i1[k] * s2[k], x1i = r1[k] * s2[k] + i1[k] * c2[k];
            double x2r = r2[k] * c1[k] - i2[k] * s1[k], x2i = r2[k] * s1[k] + i2[k] * c1[k];
            double x3r = r3[k] * c3[k] - i3[k] * s3[k], x3i = r3[k] * s3[k] + i3[k] * c3[k];
            double ar = r0[k] + x1r, ai = i0[k] + x1i, br = r0[k] - x1r, bi = i0[k] - x1i;
            double cr = x2r + x3r, ci = x2i + x3i, dr = x2r - x3r, di = x2i - x3i;
            r0[k] = ar + cr; i0[k] = ai + ci; r2[k] = ar - cr; i2[k] = ai - ci;
            r1[k] = br - di; i1[k] = bi + dr; r3[k] = br + di; i3[k] = bi - dr;
        }
    }
    // the pass of quarter span 1 : the twiddle factors are 1, a loop over the blocks of 4
    void fwd4q1() {
        for (int a = 0; a < N; a += 4) {
            double ar = R[a] + R[a + 2], ai = I[a] + I[a + 2], br = R[a] - R[a + 2], bi = I[a] - I[a + 2];
            double cr = R[a + 1] + R[a + 3], ci = I[a + 1] + I[a + 3], dr = R[a + 1] - R[a + 3], di = I[a + 1] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 1] = ar - cr; I[a + 1] = ai - ci;
            R[a + 2] = br + di; I[a + 2] = bi - dr; R[a + 3] = br - di; I[a + 3] = bi + dr;
        }
    }
    void inv4q1() {
        for (int a = 0; a < N; a += 4) {
            double ar = R[a] + R[a + 1], ai = I[a] + I[a + 1], br = R[a] - R[a + 1], bi = I[a] - I[a + 1];
            double cr = R[a + 2] + R[a + 3], ci = I[a + 2] + I[a + 3], dr = R[a + 2] - R[a + 3], di = I[a + 2] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 2] = ar - cr; I[a + 2] = ai - ci;
            R[a + 1] = br - di; I[a + 1] = bi + dr; R[a + 3] = br + di; I[a + 3] = bi - dr;
        }
    }
    // forward : R, I in natural order -> bins in bit-reversed order ; inverse : the converse, not normalised
    void forward() {
        int Q = N / 4;
        for (; Q >= 1; Q >>= 2)
            if (Q == 1) fwd4q1(); else
            for (int a = 0; a < N; a += 4 * Q)
                fwd4(R + a, I + a, R + a + Q, I + a + Q, R + a + 2 * Q, I + a + 2 * Q, R + a + 3 * Q, I + a + 3 * Q, &tw[6 * Q], Q);
        if (L & 1)  // the last radix-2 stage, span 1 : twiddle factors 1
            for (int a = 0; a < N; a += 2) { double xr = R[a] - R[a + 1], xi = I[a] - I[a + 1]; R[a] += R[a + 1]; I[a] += I[a + 1]; R[a + 1] = xr; I[a + 1] = xi; }
    }
    void inverse() {
        int Q;
        if (L & 1)
            for (int a = 0; a < N; a += 2) { double yr = R[a + 1], yi = I[a + 1]; R[a + 1] = R[a] - yr; I[a + 1] = I[a] - yi; R[a] += yr; I[a] += yi; }
        for (Q = (L & 1) ? 2 : 1; 4 * Q <= N; Q <<= 2)
            if (Q == 1) inv4q1(); else
            for (int a = 0; a < N; a += 4 * Q)
                inv4(R + a, I + a, R + a + Q, I + a + Q, R + a + 2 * Q, I + a + 2 * Q, R + a + 3 * Q, I + a + 3 * Q, &tw[6 * Q], Q);
    }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) { R[i] = in[i]; I[i] = 0; }
        forward();
        for (int m = 0; m < N; m++) GATE(R, I, m)
        inverse();
        for (int j = 0; j < N; j++) out[j] = R[j] * (1.0 / N);
    }
};
using Radix4 = Radix4T<N, L>;

// the real FFT : the N real samples as N/2 complex z[n] = x[2n] + i x[2n+1], a complex FFT of
// M = N/2 points (radix 4), and a separation into the N/2 + 1 bins of x :
//   X[k] = E[k] + W^k O[k],  2E[k] = Z[k] + conj Z[M-k],  2i O[k] = Z[k] - conj Z[M-k],  W = exp(-2 pi i / N)
// the gate on the N/2 + 1 bins (bin N-k has the modulus of bin k), then the converse :
//   2E[k] = X[k] + conj X[M-k],  2O[k] = (X[k] - conj X[M-k]) W^-k,  Z'[k] = 2E[k] + i 2O[k]
// and an inverse FFT of M points : x[2n] = Re z'[n] / N, x[2n+1] = Im z'[n] / N
struct Real4 {
    static const int M = N / 2;
    Radix4T<M, L - 1> c;
    alignas(64) double XR[M + 1 + PAD]; alignas(64) double XI[M + 1 + PAD];
    double wc[M + 1], ws[M + 1], t; int rev[M];
    Real4(double t_) : c(t_), t(t_) {
        for (int k = 0; k <= M; k++) { wc[k] = cos(2 * M_PI * k / N); ws[k] = sin(2 * M_PI * k / N); }
        for (int i = 0; i < M; i++) { int r = 0; for (int b = 0; b < L - 1; b++) if (i & (1 << b)) r |= 1 << (L - 2 - b); rev[i] = r; }
    }
    void frame(const double* in, double* out) {
        for (int n = 0; n < M; n++) { c.R[n] = in[2 * n]; c.I[n] = in[2 * n + 1]; }
        c.forward();
        for (int k = 0; k <= M; k++) {
            const int p = rev[k & (M - 1)], q = rev[(M - k) & (M - 1)];
            const double zr = c.R[p], zi = c.I[p], yr = c.R[q], yi = -c.I[q];   // Z[k], conj Z[M-k]
            const double er = 0.5 * (zr + yr), ei = 0.5 * (zi + yi);            // E[k]
            const double orr = 0.5 * (zi - yi), oi = -0.5 * (zr - yr);          // O[k] = (Z - conj Z') / 2i
            XR[k] = er + (orr * wc[k] + oi * ws[k]); XI[k] = ei + (oi * wc[k] - orr * ws[k]);
        }
        for (int m = 0; m <= M; m++) GATE(XR, XI, m)
        for (int k = 0; k < M; k++) {
            const double ar = XR[k], ai = XI[k], br = XR[M - k], bi = -XI[M - k];  // X[k], conj X[M-k]
            const double er = ar + br, ei = ai + bi;                              // 2E[k]
            const double dr = ar - br, di = ai - bi;                              // (X[k] - conj X[M-k])
            const double orr = dr * wc[k] - di * ws[k], oi = di * wc[k] + dr * ws[k];  // 2O[k] = d W^-k
            const int p = rev[k];
            c.R[p] = er - oi; c.I[p] = ei + orr;                                  // 2E + i 2O
        }
        c.inverse();
        for (int n = 0; n < M; n++) { out[2 * n] = c.R[n] * (1.0 / N); out[2 * n + 1] = c.I[n] * (1.0 / N); }
    }
};

// radix 4 in both directions and both decimations, the sign SG of the exponent as a parameter
// (SG = -1 forward, +1 inverse) : z w = (r c - SG i s, i c + SG r s) with w = exp(SG i theta).
// DIF : natural order in, bit-reversed out ; DIT : bit-reversed in, natural out.
template <int N, int L> struct Radix4B {
    alignas(64) double R[N + PAD]; alignas(64) double I[N + PAD];
    std::vector<double> tw;
    Radix4B() : tw(6 * N) {
        for (int Q = 1; 4 * Q <= N; Q <<= 1)
            for (int k = 0; k < Q; k++)
                for (int m = 1; m <= 3; m++) {
                    double th = 2 * M_PI * (double)(m * k) / (4.0 * Q);
                    tw[6 * Q + (2 * m - 2) * Q + k] = cos(th); tw[6 * Q + (2 * m - 1) * Q + k] = sin(th);
                }
    }
    template <int SG> static inline void dif4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                                              double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                                              const double* __restrict w, int Q) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = 0; k < Q; k++) {
            double ar = r0[k] + r2[k], ai = i0[k] + i2[k], br = r0[k] - r2[k], bi = i0[k] - i2[k];
            double cr = r1[k] + r3[k], ci = i1[k] + i3[k], dr = r1[k] - r3[k], di = i1[k] - i3[k];
            // (SG j) d = (-SG di, SG dr)
            double y1r = ar - cr, y1i = ai - ci, y2r = br - SG * di, y2i = bi + SG * dr, y3r = br + SG * di, y3i = bi - SG * dr;
            r0[k] = ar + cr; i0[k] = ai + ci;
            r1[k] = y1r * c2[k] - SG * (y1i * s2[k]); i1[k] = y1i * c2[k] + SG * (y1r * s2[k]);
            r2[k] = y2r * c1[k] - SG * (y2i * s1[k]); i2[k] = y2i * c1[k] + SG * (y2r * s1[k]);
            r3[k] = y3r * c3[k] - SG * (y3i * s3[k]); i3[k] = y3i * c3[k] + SG * (y3r * s3[k]);
        }
    }
    template <int SG> static inline void dit4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                                              double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                                              const double* __restrict w, int Q) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = 0; k < Q; k++) {
            double x1r = r1[k] * c2[k] - SG * (i1[k] * s2[k]), x1i = i1[k] * c2[k] + SG * (r1[k] * s2[k]);
            double x2r = r2[k] * c1[k] - SG * (i2[k] * s1[k]), x2i = i2[k] * c1[k] + SG * (r2[k] * s1[k]);
            double x3r = r3[k] * c3[k] - SG * (i3[k] * s3[k]), x3i = i3[k] * c3[k] + SG * (r3[k] * s3[k]);
            double ar = r0[k] + x1r, ai = i0[k] + x1i, br = r0[k] - x1r, bi = i0[k] - x1i;
            double cr = x2r + x3r, ci = x2i + x3i, dr = x2r - x3r, di = x2i - x3i;
            r0[k] = ar + cr; i0[k] = ai + ci; r2[k] = ar - cr; i2[k] = ai - ci;
            r1[k] = br - SG * di; i1[k] = bi + SG * dr; r3[k] = br + SG * di; i3[k] = bi - SG * dr;
        }
    }
    // quarter span 1 : no twiddle factor, a loop over the blocks of 4
    template <int SG> void dif4q1() {
        for (int a = 0; a < N; a += 4) {
            double ar = R[a] + R[a + 2], ai = I[a] + I[a + 2], br = R[a] - R[a + 2], bi = I[a] - I[a + 2];
            double cr = R[a + 1] + R[a + 3], ci = I[a + 1] + I[a + 3], dr = R[a + 1] - R[a + 3], di = I[a + 1] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 1] = ar - cr; I[a + 1] = ai - ci;
            R[a + 2] = br - SG * di; I[a + 2] = bi + SG * dr; R[a + 3] = br + SG * di; I[a + 3] = bi - SG * dr;
        }
    }
    template <int SG> void dit4q1() {
        for (int a = 0; a < N; a += 4) {
            double ar = R[a] + R[a + 1], ai = I[a] + I[a + 1], br = R[a] - R[a + 1], bi = I[a] - I[a + 1];
            double cr = R[a + 2] + R[a + 3], ci = I[a + 2] + I[a + 3], dr = R[a + 2] - R[a + 3], di = I[a + 2] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 2] = ar - cr; I[a + 2] = ai - ci;
            R[a + 1] = br - SG * di; I[a + 1] = bi + SG * dr; R[a + 3] = br + SG * di; I[a + 3] = bi - SG * dr;
        }
    }
    void radix2span1() {
        for (int a = 0; a < N; a += 2) { double xr = R[a] - R[a + 1], xi = I[a] - I[a + 1]; R[a] += R[a + 1]; I[a] += I[a + 1]; R[a + 1] = xr; I[a + 1] = xi; }
    }
    template <int SG> void dif() {
        for (int Q = N / 4; Q >= 1; Q >>= 2) {
            if (Q == 1) { dif4q1<SG>(); continue; }
            for (int a = 0; a < N; a += 4 * Q)
                dif4<SG>(R + a, I + a, R + a + Q, I + a + Q, R + a + 2 * Q, I + a + 2 * Q, R + a + 3 * Q, I + a + 3 * Q, &tw[6 * Q], Q);
        }
        if (L & 1) radix2span1();
    }
    template <int SG> void dit() {
        if (L & 1) radix2span1();
        for (int Q = (L & 1) ? 2 : 1; 4 * Q <= N; Q <<= 2) {
            if (Q == 1) { dit4q1<SG>(); continue; }
            for (int a = 0; a < N; a += 4 * Q)
                dit4<SG>(R + a, I + a, R + a + Q, I + a + Q, R + a + 2 * Q, I + a + 2 * Q, R + a + 3 * Q, I + a + 3 * Q, &tw[6 * Q], Q);
        }
    }
};

// the real FFT with the permutations at the ends : the samples written at their bit-reversed
// places, a forward DIT (bins of z in natural order), the separation and the merge on contiguous
// bins, an inverse DIF, the samples read at their bit-reversed places
struct Real4b {
    static const int M = N / 2;
    Radix4B<M, L - 1> c;
    alignas(64) double XR[M + 1 + PAD]; alignas(64) double XI[M + 1 + PAD];
    alignas(64) double wc[M + 1]; alignas(64) double ws[M + 1]; double t; int rev[M];
    Real4b(double t_) : t(t_) {
        for (int k = 0; k <= M; k++) { wc[k] = cos(2 * M_PI * k / N); ws[k] = sin(2 * M_PI * k / N); }
        for (int i = 0; i < M; i++) { int r = 0; for (int b = 0; b < L - 1; b++) if (i & (1 << b)) r |= 1 << (L - 2 - b); rev[i] = r; }
    }
    void frame(const double* in, double* out) {
        for (int n = 0; n < M; n++) { const int p = rev[n]; c.R[p] = in[2 * n]; c.I[p] = in[2 * n + 1]; }
        c.template dit<-1>();
        const double* __restrict ZR = c.R; const double* __restrict ZI = c.I;
        { // k = 0 and k = M : Z[0] with itself
            const double zr = ZR[0], zi = ZI[0];
            XR[0] = zr + zi; XI[0] = 0.0; XR[M] = zr - zi; XI[M] = 0.0;
        }
        for (int k = 1; k < M; k++) {
            const double zr = ZR[k], zi = ZI[k], yr = ZR[M - k], yi = -ZI[M - k];
            const double er = 0.5 * (zr + yr), ei = 0.5 * (zi + yi);
            const double orr = 0.5 * (zi - yi), oi = -0.5 * (zr - yr);
            XR[k] = er + (orr * wc[k] + oi * ws[k]); XI[k] = ei + (oi * wc[k] - orr * ws[k]);
        }
        for (int m = 0; m <= M; m++) GATE(XR, XI, m)
        double* __restrict WR = c.R; double* __restrict WI = c.I;
        for (int k = 0; k < M; k++) {
            const double ar = XR[k], ai = XI[k], br = XR[M - k], bi = -XI[M - k];
            const double er = ar + br, ei = ai + bi, dr = ar - br, di = ai - bi;
            const double orr = dr * wc[k] - di * ws[k], oi = di * wc[k] + dr * ws[k];
            WR[k] = er - oi; WI[k] = ei + orr;
        }
        c.template dif<+1>();
        for (int n = 0; n < M; n++) { const int p = rev[n]; out[2 * n] = c.R[p] * (1.0 / N); out[2 * n + 1] = c.I[p] * (1.0 / N); }
    }
};

#ifdef USE_FFTW
struct Fftw {
    fftw_complex* z; fftw_plan pf, pb; double t;
    Fftw(double t_) : t(t_) {
        z = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * N);
        pf = fftw_plan_dft_1d(N, z, z, -1, 0U); pb = fftw_plan_dft_1d(N, z, z, +1, 0U);
    }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) { z[i][0] = in[i]; z[i][1] = 0; }
        fftw_execute(pf);
        for (int m = 0; m < N; m++) { const bool keep_ = z[m][0] * z[m][0] + z[m][1] * z[m][1] > t; z[m][0] = keep_ ? z[m][0] : 0.0; z[m][1] = keep_ ? z[m][1] : 0.0; }
        fftw_execute(pb);
        for (int j = 0; j < N; j++) out[j] = z[j][0] * (1.0 / N);
    }
};
struct FftwReal {
    double* x; fftw_complex* z; fftw_plan pf, pb; double t;
    FftwReal(double t_) : t(t_) {
        x = (double*)fftw_malloc(sizeof(double) * N); z = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * (N / 2 + 1));
        pf = fftw_plan_dft_r2c_1d(N, x, z, 0U); pb = fftw_plan_dft_c2r_1d(N, z, x, 0U);
    }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) x[i] = in[i];
        fftw_execute(pf);
        for (int m = 0; m <= N / 2; m++) { const bool keep_ = z[m][0] * z[m][0] + z[m][1] * z[m][1] > t; z[m][0] = keep_ ? z[m][0] : 0.0; z[m][1] = keep_ ? z[m][1] : 0.0; }
        fftw_execute(pb);
        for (int j = 0; j < N; j++) out[j] = x[j] * (1.0 / N);
    }
};
#endif
#ifdef __APPLE__
struct Vdsp {
    FFTSetupD setup; double R[N], I[N], t;
    Vdsp(double t_) : t(t_) { setup = vDSP_create_fftsetupD(L, kFFTRadix2); }
    void frame(const double* in, double* out) {
        for (int i = 0; i < N; i++) { R[i] = in[i]; I[i] = 0; }
        DSPDoubleSplitComplex z = {R, I};
        vDSP_fft_zipD(setup, &z, 1, L, kFFTDirection_Forward);
        for (int m = 0; m < N; m++) GATE(R, I, m)
        vDSP_fft_zipD(setup, &z, 1, L, kFFTDirection_Inverse);
        for (int j = 0; j < N; j++) out[j] = R[j] * (1.0 / N);
    }
};
#endif

template <class K> void run(const char* name, const std::vector<double>& in, std::vector<double>& out, int repeat, double t, int dump) {
    K* k = new K(t);
    long frames = (long)in.size() / N;
    double best = 1e300;
    for (int r = 0; r < (dump ? 1 : repeat); r++) {
        double a = now_ns();
        for (long f = 0; f < frames; f++) k->frame(&in[f * N], &out[f * N]);
        best = std::min(best, (now_ns() - a) / (frames * N));
    }
    if (dump) { for (long n = 0; n < frames * N; n++) printf("%a\n", out[n]); }
    else { double sum = 0; for (double v : out) sum += v; printf("%s %.3f %.6g\n", name, best, sum); }
    delete k;
}

int main(int argc, char** argv) {
    const char* which = argv[1]; long total = atol(argv[2]); int repeat = atoi(argv[3]); int dump = atoi(argv[4]); double t = atof(argv[5]);
    std::vector<double> in(total), out(total);
    for (long n = 0; n < total; n++) in[n] = input_sample(n);
    if (!strcmp(which, "scalar")) run<Scalar>("scalar", in, out, repeat, t, dump);
    if (!strcmp(which, "loops")) run<Loops>("loops", in, out, repeat, t, dump);
    if (!strcmp(which, "radix4")) run<Radix4>("radix4", in, out, repeat, t, dump);
    if (!strcmp(which, "real4")) run<Real4>("real4", in, out, repeat, t, dump);
    if (!strcmp(which, "real4b")) run<Real4b>("real4b", in, out, repeat, t, dump);
#ifdef USE_FFTW
    if (!strcmp(which, "fftw")) run<Fftw>("fftw", in, out, repeat, t, dump);
    if (!strcmp(which, "fftwreal")) run<FftwReal>("fftwreal", in, out, repeat, t, dump);
#endif
#ifdef __APPLE__
    if (!strcmp(which, "vdsp")) run<Vdsp>("vdsp", in, out, repeat, t, dump);
#endif
    return 0;
}
"""


def input_signal(total):
    n = np.arange(total, dtype=np.uint64)
    mask = np.uint64(0xFFFFFFFFFFFFFFFF)
    s = (n * np.uint64(2654435761) + np.uint64(12345)) & mask
    s ^= s >> np.uint64(13)
    s = (s * np.uint64(0x5BD1E995)) & mask
    s ^= s >> np.uint64(15)
    return ((s & np.uint64(0xFFFFFF)).astype(np.int64) - 0x800000).astype(np.float64) / 8388608.0


def model(x, N, thr):
    y = np.zeros(len(x))
    for f in range(len(x) // N):
        X = np.fft.fft(x[f * N:(f + 1) * N])
        X = np.where(X.real ** 2 + X.imag ** 2 > thr, X, 0)
        y[f * N:(f + 1) * N] = np.fft.ifft(X).real
    return y


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sizes", default="256,1024,4096")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    ap.add_argument("--samples", type=int, default=1 << 20)
    ap.add_argument("--repeat", type=int, default=7)
    ap.add_argument("--variants", default="scalar,loops,radix4,real4,real4b")
    ap.add_argument("--work", type=Path, required=True)
    args = ap.parse_args()
    apple = platform.system() == "Darwin"
    fftw = Path("/usr/lib/x86_64-linux-gnu/libfftw3.so.3")
    lib = "vdsp" if apple else ("fftw" if fftw.exists() else None)
    variants = args.variants.split(",") + ([lib] if lib else []) + (["fftwreal"] if lib == "fftw" else [])
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h")]
    extra = ["-framework", "Accelerate"] if apple else ([str(fftw)] if lib else [])
    defs = [] if apple or not lib else ["-DUSE_FFTW=1"]
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"# C++ : {cxxv} ; {args.cxx} {' '.join(args.cxxflags.split())} ; machine : {platform.machine()} {platform.platform()}")
    print(f"# runs : {args.samples} samples, one frame every N instants, {args.repeat} runs ; forward FFT, gate, inverse FFT")
    print("N\t" + "\t".join(f"{v} ns/sample" for v in variants) + "\tcheck")
    args.work.mkdir(parents=True, exist_ok=True)
    for N in [int(s) for s in args.sizes.split(",")]:
        thr = math.floor(N / 3 * 8) / 8
        src = SRC.replace("SIZE", str(N)).replace("LOG2N", str(N.bit_length() - 1))
        cpp = args.work / f"kernel{N}.cpp"
        cpp.write_text(src)
        exe = args.work / f"kernel{N}"
        b = subprocess.run([args.cxx, *flags, *defs, str(cpp), "-o", str(exe), *extra], capture_output=True, text=True)
        if b.returncode != 0:
            raise SystemExit(f"kernel{N} does not build : {b.stderr[:800]}")
        small = 8 * N
        x = input_signal(small)
        ref = model(x, N, thr)
        dumps, checks = {}, []
        for v in variants:
            r = subprocess.run([str(exe), v, str(small), "1", "1", str(thr)], capture_output=True, text=True)
            vals = r.stdout.split()
            if r.returncode != 0 or len(vals) != small:
                raise SystemExit(f"{v} at N = {N} : no dump ({r.returncode}) {r.stderr[:300]}")
            dumps[v] = vals
            y = np.array([float.fromhex(s) for s in vals])
            err = float(np.max(np.abs(y - ref))) / float(np.max(np.abs(ref)))
            checks.append(f"{v} {20 * math.log10(err) if err else -math.inf:.0f} dB")
        if "loops" in dumps and "scalar" in dumps:
            same = "loops = scalar bit for bit ; " if dumps["loops"] == dumps["scalar"] else "loops DIFFERENT from scalar ; "
        else:
            same = ""
        times = []
        for v in variants:
            r = subprocess.run([str(exe), v, str(args.samples), str(args.repeat), "0", str(thr)], capture_output=True, text=True)
            times.append(r.stdout.split()[1])
        print(f"{N}\t" + "\t".join(times) + f"\t{same}numpy : {', '.join(checks)}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
