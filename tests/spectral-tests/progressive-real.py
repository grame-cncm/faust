#!/usr/bin/env python3
"""A progressive real FFT : the kernel of fft-kernel.py (Real4), its operations scheduled over the
instants of the frames as in progressive-fft.py.

A frame of N real samples, a frame every H = N/R instants (square-root Hann windows when R > 1).
The N samples are N/2 complex z[m] = x[2m] + i x[2m+1], written at their places as they arrive ;
a forward FFT of M = N/2 points by decimation in frequency (radix 4, one radix-2 pass of span 1
last when log2 M is odd) gives the bins of z at bit-reversed places ; the separation reads them
there and gives the N/2 + 1 bins of x ; a gate on each bin ; the merge writes the bins of z' at
bit-reversed places ; an inverse FFT by decimation in time (radix 4, one radix-2 pass of span 1
first when log2 M is odd) gives z' in natural order, read as the samples leave.

In this order the butterflies of a stage are released and due by k : the same k in every block
at once. The other order (input at bit-reversed places, decimation in time forward) releases its
first stages block by block in bit-reversed order : one loop per block, a few butterflies long,
and the dispatch then costs more than the arithmetic.

The unit of the schedule is one operation of a stage : a radix-4 butterfly (one block of 4Q, one
k), a radix-2 butterfly, the separation, the gate or the merge of one bin. Its release is the last
sample it depends on, its deadline the first sample out that needs it, d instants after the
latency of interleaved. The operations of a stage are ranked by deadline, then release, then
natural order. The schedule is that of progressive-fft.py : earliest deadline first, the load of
a frame folded on the hop, a stage never placed before its previous operation in this rank, the
smallest capacity found by bisection, the work run once every GRAIN instants. The operations of
a stage at an instant are emitted as rectangles, consecutive blocks times consecutive k : a loop
over the blocks around a loop over k, which the C++ compiler vectorizes. The tables are computed
here : the code does no division.

The samples of a block are cut in segments that end at the instants of work ; for each frame in
flight a segment writes its inputs (one loop), runs the work of its last instant, reads its
outputs (one loop). A place is read only after the last operation that writes it : the work at
the end of a segment changes no output read earlier in the segment.

The judges : the progressive code against the same operations run at the end of the frame (the
burst code), bit for bit ; both against numpy. With -ffp-contract=fast on a machine with FMA, a
range cut in the middle of a run may contract differently in the vector body and in the scalar
remainder : the bit-for-bit judge is then repeated with -ffp-contract=off.
"""

import argparse
import importlib.util
import math
import platform
import subprocess
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("pf", HERE / "progressive-fft.py")
pf = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pf)

# the kinds of stage, and their weights in the schedule (arithmetic operations)
FWD4, FWD4Q1, R2, SPLIT, GATE, MERGE, INV4, INV4Q1 = range(8)
WEIGHT = {FWD4: 34, FWD4Q1: 16, R2: 4, SPLIT: 14, GATE: 4, MERGE: 14, INV4: 34, INV4Q1: 16}


def rev_table(bits):
    return [int(format(i, f"0{bits}b")[::-1], 2) if bits else 0 for i in range(1 << bits)]


def build(N):
    """the stages of a frame : a list of (kind, Q, units) with units a list of (natural index,
    preds) ; a pred is (stage, natural index) or ("in", m) for z[m] ; and the deadlines of the
    outputs : for each (stage, unit) that last writes a place of the complex buffer, the instant
    (within the frame, before d) its first sample leaves. The natural index of a butterfly of the
    block b, k in [0, Q), is b Q + k ; of the separation, the gate or the merge of the bin k, k"""
    M = N // 2
    LM = M.bit_length() - 1
    rev = rev_table(LM)
    stages = []
    holder = [("in", m) for m in range(M)]      # place -> (stage, unit) that last wrote it

    def add(kind, Q, units):
        stages.append((kind, Q, units))
        return len(stages) - 1

    def radix4(kind, Q):
        units = []
        for b in range(M // (4 * Q)):
            for k in range(Q):
                units.append((b * Q + k, [holder[b * 4 * Q + k + j * Q] for j in range(4)]))
        s = add(kind, Q, units)
        for b in range(M // (4 * Q)):
            for k in range(Q):
                for j in range(4):
                    holder[b * 4 * Q + k + j * Q] = (s, b * Q + k)

    def radix2():
        s = add(R2, 1, [(u, [holder[2 * u], holder[2 * u + 1]]) for u in range(M // 2)])
        for u in range(M // 2):
            holder[2 * u] = holder[2 * u + 1] = (s, u)

    qs = []
    Q = M // 4
    while Q >= 1:
        qs.append(Q)
        Q //= 4
    # forward DIF, z in natural order : radix 4 down to Q = 1 or 2, then a radix-2 pass of span 1
    # if LM is odd ; Z[k] at the place rev k
    for Q in qs:
        radix4(FWD4Q1 if Q == 1 else FWD4, Q)
    if LM & 1:
        radix2()
    # separation, gate, merge : the bins of x in natural order, Z'[k] written at the place rev k
    s_split = add(SPLIT, M + 1, [(k, [holder[rev[k % M]], holder[rev[(M - k) % M]]]) for k in range(M + 1)])
    s_gate = add(GATE, M + 1, [(k, [(s_split, k)]) for k in range(M + 1)])
    s_merge = add(MERGE, M, [(k, [(s_gate, k), (s_gate, M - k)]) for k in range(M)])
    for k in range(M):
        holder[rev[k]] = (s_merge, k)
    # inverse DIT : a radix-2 pass of span 1 first if LM is odd, then radix 4 up to Q = M / 4 ;
    # z'[m] at the place m
    if LM & 1:
        radix2()
    for Q in reversed(qs):
        radix4(INV4Q1 if Q == 1 else INV4, Q)
    # place p holds z'[p] : samples 2p and 2p + 1, the first leaves at N - 1 + 2p
    out_dl = {}
    for p in range(M):
        out_dl[holder[p]] = min(out_dl.get(holder[p], 1 << 40), N - 1 + 2 * p)
    return stages, out_dl, rev


def analyse(N, stages, out_dl, d):
    """release and deadline of each unit, then the rank of each unit in its stage"""
    rel = [dict() for _ in stages]
    for s, (kind, Q, units) in enumerate(stages):
        for u, preds in units:
            rel[s][u] = max((2 * p[1] + 1) if p[0] == "in" else rel[p[0]][p[1]] for p in preds)
    INF = 1 << 40
    dl = [{u: INF for u, _ in st[2]} for st in stages]
    for (s, u), t in out_dl.items():
        dl[s][u] = min(dl[s][u], t + d)
    for s in range(len(stages) - 1, -1, -1):
        for u, preds in stages[s][2]:
            for p in preds:
                if p[0] != "in":
                    dl[p[0]][p[1]] = min(dl[p[0]][p[1]], dl[s][u])
    rank = []
    for s, (kind, Q, units) in enumerate(stages):
        order = sorted((u for u, _ in units), key=lambda u: (dl[s][u], rel[s][u], u))
        r = {u: i for i, u in enumerate(order)}
        rank.append(r)
    return rel, dl, rank


def schedule(N, stages, rel, dl, rank, d, grain, hop):
    units = [(s, u) for s, st in enumerate(stages) for u, _ in st[2]]
    preds = {(s, u): [p for p in pr if p[0] != "in"] for s, st in enumerate(stages) for u, pr in st[2]}
    cost = {(s, u): WEIGHT[stages[s][0]] for s, u in units}
    order = sorted(units, key=lambda su: (dl[su[0]][su[1]], su[0], rank[su[0]][su[1]]))
    Q, H = grain, hop
    up = lambda t: (t // Q) * Q + Q - 1
    down = lambda t: ((t + 1) // Q) * Q - 1

    def place(cap):
        load, at, last = {}, {}, {}
        for su in order:
            s, u = su
            t = up(max([rel[s][u], last.get(s, 0)] + [at[p] for p in preds[su]]))
            while load.get(t % H, 0) + cost[su] > cap:
                t += Q
                if t > down(dl[s][u]):
                    return None
            if t > down(dl[s][u]):
                return None
            at[su] = last[s] = t
            load[t % H] = load.get(t % H, 0) + cost[su]
        return at

    lo, hi = max(cost.values()), sum(cost.values())
    while lo < hi:
        mid = (lo + hi) // 2
        if place(mid):
            hi = mid
        else:
            lo = mid + 1
    return place(lo), lo, sum(cost.values())


def rectangles(units, Q):
    """the units of a stage run at one instant, as rectangles (blocks [b0, b1), k in [k0, k1)) :
    the same k in consecutive blocks, consecutive k in the same blocks"""
    ks = {}
    for u in units:
        ks.setdefault(u % Q, []).append(u // Q)
    runs = {}
    for k, bs in ks.items():
        bs.sort()
        i = 0
        while i < len(bs):
            j = i
            while j + 1 < len(bs) and bs[j + 1] == bs[j] + 1:
                j += 1
            runs.setdefault((bs[i], bs[j] + 1), []).append(k)
            i = j + 1
    out = []
    for (b0, b1), kk in runs.items():
        kk.sort()
        i = 0
        while i < len(kk):
            j = i
            while j + 1 < len(kk) and kk[j + 1] == kk[j] + 1:
                j += 1
            out.append((b0, b1, kk[i], kk[j] + 1))
            i = j + 1
    return sorted(out)


def emit_tables(N, stages, at, span):
    """for each instant, the rectangles (stage, b0, b1, k0, k1) of the units it runs, stage by
    stage"""
    per = {}
    for (s, u), t in at.items():
        per.setdefault((t, s), []).append(u)
    starts, ents = [0] * (span + 1), []
    for t in range(span):
        starts[t] = len(ents)
        for s in range(len(stages)):
            if (t, s) in per:
                ents.extend((s, *r) for r in rectangles(per[(t, s)], stages[s][1]))
    starts[span] = len(ents)
    n = max(1, len(ents))
    col = lambda i: ",".join(str(e[i]) for e in ents) or "0"
    out = [
        f"static const int kEntStart[{span + 1}] = {{{','.join(map(str, starts))}}};",
        f"static const short kEntStage[{n}] = {{{col(0)}}};",
        f"static const int kEntB0[{n}] = {{{col(1)}}};",
        f"static const int kEntB1[{n}] = {{{col(2)}}};",
        f"static const int kEntK0[{n}] = {{{col(3)}}};",
        f"static const int kEntK1[{n}] = {{{col(4)}}};",
        f"static const int kStageKind[{len(stages)}] = {{{','.join(str(st[0]) for st in stages)}}};",
        f"static const int kStageQ[{len(stages)}] = {{{','.join(str(st[1]) for st in stages)}}};",
    ]
    return "\n".join(out), len(ents)


BODY = r"""
// the kinds of stage
enum { FWD4, FWD4Q1, R2, SPLIT, GATEK, MERGE, INV4, INV4Q1 };
struct Progressive {
    static const int N = SIZE, M = N / 2, LM = LOGM, D = DELAY, SPAN = SPANV, H = HOP, B = NBUF, PAD = PADW;
    // per frame : the complex buffer (z, then Z, then Z', then z') and the bins of x
    alignas(64) double re[B][M + PAD]; alignas(64) double im[B][M + PAD];
    alignas(64) double xr[B][M + 1 + PAD]; alignas(64) double xi[B][M + 1 + PAD];
    std::vector<double> tw; alignas(64) double wc[M + 1]; alignas(64) double ws[M + 1];
    double wa[N], wsy[N], t; int rev[M];
    long now = 0;
    Progressive(double t_) : tw(6 * M), t(t_) {
        for (int Q = 1; 4 * Q <= M; Q <<= 1)
            for (int k = 0; k < Q; k++)
                for (int m = 1; m <= 3; m++) {
                    double th = 2 * M_PI * (double)(m * k) / (4.0 * Q);
                    tw[6 * Q + (2 * m - 2) * Q + k] = cos(th); tw[6 * Q + (2 * m - 1) * Q + k] = sin(th);
                }
        for (int k = 0; k <= M; k++) { wc[k] = cos(2 * M_PI * k / N); ws[k] = sin(2 * M_PI * k / N); }
        for (int i = 0; i < M; i++) { int r = 0; for (int b = 0; b < LM; b++) if (i & (1 << b)) r |= 1 << (LM - 1 - b); rev[i] = r; }
        for (int f = 0; f < B; f++) { for (int i = 0; i < M + PAD; i++) { re[f][i] = 0; im[f][i] = 0; } for (int i = 0; i < M + 1 + PAD; i++) { xr[f][i] = 0; xi[f][i] = 0; } }
        for (int n = 0; n < N; n++) { wa[n] = wsy[n] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * n / N)) * sqrt(2.0 * H / N); }
    }
    // the butterflies of a block, for k in [k0, k1) : the sign SG of the exponent (-1 forward)
    template <int SG> static inline void dit4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                                              double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                                              const double* __restrict w, int Q, int k0, int k1) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = k0; k < k1; k++) {
            double x1r = r1[k] * c2[k] - SG * (i1[k] * s2[k]), x1i = i1[k] * c2[k] + SG * (r1[k] * s2[k]);
            double x2r = r2[k] * c1[k] - SG * (i2[k] * s1[k]), x2i = i2[k] * c1[k] + SG * (r2[k] * s1[k]);
            double x3r = r3[k] * c3[k] - SG * (i3[k] * s3[k]), x3i = i3[k] * c3[k] + SG * (r3[k] * s3[k]);
            double ar = r0[k] + x1r, ai = i0[k] + x1i, br = r0[k] - x1r, bi = i0[k] - x1i;
            double cr = x2r + x3r, ci = x2i + x3i, dr = x2r - x3r, di = x2i - x3i;
            r0[k] = ar + cr; i0[k] = ai + ci; r2[k] = ar - cr; i2[k] = ai - ci;
            r1[k] = br - SG * di; i1[k] = bi + SG * dr; r3[k] = br + SG * di; i3[k] = bi - SG * dr;
        }
    }
    template <int SG> static inline void dif4(double* __restrict r0, double* __restrict i0, double* __restrict r1, double* __restrict i1,
                                              double* __restrict r2, double* __restrict i2, double* __restrict r3, double* __restrict i3,
                                              const double* __restrict w, int Q, int k0, int k1) {
        const double *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = k0; k < k1; k++) {
            double ar = r0[k] + r2[k], ai = i0[k] + i2[k], br = r0[k] - r2[k], bi = i0[k] - i2[k];
            double cr = r1[k] + r3[k], ci = i1[k] + i3[k], dr = r1[k] - r3[k], di = i1[k] - i3[k];
            double y1r = ar - cr, y1i = ai - ci, y2r = br - SG * di, y2i = bi + SG * dr, y3r = br + SG * di, y3i = bi - SG * dr;
            r0[k] = ar + cr; i0[k] = ai + ci;
            r1[k] = y1r * c2[k] - SG * (y1i * s2[k]); i1[k] = y1i * c2[k] + SG * (y1r * s2[k]);
            r2[k] = y2r * c1[k] - SG * (y2i * s1[k]); i2[k] = y2i * c1[k] + SG * (y2r * s1[k]);
            r3[k] = y3r * c3[k] - SG * (y3i * s3[k]); i3[k] = y3i * c3[k] + SG * (y3r * s3[k]);
        }
    }
    // the butterflies of blocks of 4 (Q = 1) : no twiddle
    template <int SG> static inline void dif4q1(double* __restrict R, double* __restrict I, int b0, int b1) {
        for (int a = 4 * b0; a < 4 * b1; a += 4) {
            const double ar = R[a] + R[a + 2], ai = I[a] + I[a + 2], br = R[a] - R[a + 2], bi = I[a] - I[a + 2];
            const double cr = R[a + 1] + R[a + 3], ci = I[a + 1] + I[a + 3], dr = R[a + 1] - R[a + 3], di = I[a + 1] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 1] = ar - cr; I[a + 1] = ai - ci;
            R[a + 2] = br - SG * di; I[a + 2] = bi + SG * dr; R[a + 3] = br + SG * di; I[a + 3] = bi - SG * dr;
        }
    }
    template <int SG> static inline void dit4q1(double* __restrict R, double* __restrict I, int b0, int b1) {
        for (int a = 4 * b0; a < 4 * b1; a += 4) {
            const double ar = R[a] + R[a + 1], ai = I[a] + I[a + 1], br = R[a] - R[a + 1], bi = I[a] - I[a + 1];
            const double cr = R[a + 2] + R[a + 3], ci = I[a + 2] + I[a + 3], dr = R[a + 2] - R[a + 3], di = I[a + 2] - I[a + 3];
            R[a] = ar + cr; I[a] = ai + ci; R[a + 2] = ar - cr; I[a + 2] = ai - ci;
            R[a + 1] = br - SG * di; I[a + 1] = bi + SG * dr; R[a + 3] = br + SG * di; I[a + 3] = bi - SG * dr;
        }
    }
    // one rectangle of a stage : the blocks [b0, b1), k in [k0, k1) in each
    inline void unit(int s, int b0, int b1, int k0, int k1, double* __restrict R, double* __restrict I, double* __restrict XR, double* __restrict XI) {
        const int Q = kStageQ[s];
        switch (kStageKind[s]) {
        case FWD4:
            for (int b = b0; b < b1; b++) {
                double *r = R + b * 4 * Q, *i = I + b * 4 * Q;
                dif4<-1>(r, i, r + Q, i + Q, r + 2 * Q, i + 2 * Q, r + 3 * Q, i + 3 * Q, &tw[6 * Q], Q, k0, k1);
            }
            break;
        case INV4:
            for (int b = b0; b < b1; b++) {
                double *r = R + b * 4 * Q, *i = I + b * 4 * Q;
                dit4<+1>(r, i, r + Q, i + Q, r + 2 * Q, i + 2 * Q, r + 3 * Q, i + 3 * Q, &tw[6 * Q], Q, k0, k1);
            }
            break;
        case FWD4Q1: dif4q1<-1>(R, I, b0, b1); break;
        case INV4Q1: dit4q1<+1>(R, I, b0, b1); break;
        case R2:
            for (int a = 2 * b0; a < 2 * b1; a += 2) { double yr = R[a + 1], yi = I[a + 1]; R[a + 1] = R[a] - yr; I[a + 1] = I[a] - yi; R[a] += yr; I[a] += yi; }
            break;
        case SPLIT:
            // Z[k] at the place rev k
            for (int k = k0; k < k1; k++) {
                const int p = rev[k & (M - 1)], q = rev[(M - k) & (M - 1)];
                const double zr = R[p], zi = I[p], yr = R[q], yi = -I[q];
                const double er = 0.5 * (zr + yr), ei = 0.5 * (zi + yi);
                const double orr = 0.5 * (zi - yi), oi = -0.5 * (zr - yr);
                XR[k] = er + (orr * wc[k] + oi * ws[k]); XI[k] = ei + (oi * wc[k] - orr * ws[k]);
            }
            break;
        case GATEK:
            for (int m = k0; m < k1; m++) GATE(XR, XI, m)
            break;
        case MERGE:
            // Z'[k] written at the place rev k
            for (int k = k0; k < k1; k++) {
                const double ar = XR[k], ai = XI[k], br = XR[M - k], bi = -XI[M - k];
                const double er = ar + br, ei = ai + bi, dr = ar - br, di = ai - bi;
                const double orr = dr * wc[k] - di * ws[k], oi = di * wc[k] + dr * ws[k];
                const int p = rev[k];
                R[p] = er - oi; I[p] = ei + orr;
            }
            break;
        }
    }
    inline void run(int r, double* R, double* I, double* XR, double* XI) {
        for (int e = kEntStart[r]; e < kEntStart[r + 1]; e++) unit(kEntStage[e], kEntB0[e], kEntB1[e], kEntK0[e], kEntK1[e], R, I, XR, XI);
    }
    // the samples are cut in segments that end at the instants of work (GRAIN - 1 modulo GRAIN) ;
    // for each frame in flight, its inputs of the segment, its work at the end of the segment,
    // its outputs of the segment. A place is read only after the last operation that writes it,
    // so the work at the end of a segment changes no output read earlier in the segment.
    void compute(int n, const double* in, double* out) {
        for (int i = 0; i < n;) {
            const long t0 = now;
            const int len = (int)std::min<long>(n - i, GRAINV - t0 % GRAINV);
            double* __restrict y = out + i;
            const double* __restrict x = in + i;
            for (int k = 0; k < len; k++) y[k] = 0;
            for (long g = (t0 + len - 1) / H; g >= 0 && g * H + SPAN > t0; g--) {
                const int f = (int)(g % B);
                double* __restrict R = re[f]; double* __restrict I = im[f];
                const long r0 = t0 - g * H;
                // the inputs of the segment, r in [r0, r0 + len) and r < N
                {
                    long a = r0, e = std::min<long>(r0 + len, N);
                    if (a < e && (a & 1)) { I[a >> 1] = x[a - r0] * wa[a]; a++; }
                    for (; a + 1 < e; a += 2) { R[a >> 1] = x[a - r0] * wa[a]; I[a >> 1] = x[a + 1 - r0] * wa[a + 1]; }
                    if (a < e) R[a >> 1] = x[a - r0] * wa[a];
                }
                const long r1 = r0 + len - 1;
                if (r1 < SPAN) run((int)r1, R, I, xr[f], xi[f]);
                // the outputs of the segment, j = r - (N - 1 + D) in [0, N)
                {
                    long a = std::max<long>(r0, N - 1 + D), e = std::min<long>(r0 + len, 2 * N - 1 + D);
                    for (; a < e; a++) { const long j = a - (N - 1 + D); y[a - r0] += ((j & 1) ? I[j >> 1] : R[j >> 1]) * wsy[j] * (1.0 / N); }
                }
            }
            now += len; i += len;
        }
    }
};
"""

REF = r"""
extern "C" {
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
fftw_plan fftw_plan_dft_r2c_1d(int n, double* in, fftw_complex* out, unsigned flags);
fftw_plan fftw_plan_dft_c2r_1d(int n, fftw_complex* in, double* out, unsigned flags);
}
// FFTW, real : a whole frame every H instants (r2c, gate, c2r), windowed, added
struct Reference {
    static const int N = SIZE, H = HOP;
    double* x; fftw_complex* z; fftw_plan pf, pb; double t, wa[N], ws[N], hist[N], acc[N]; long now = 0;
    Reference(double t_) : t(t_) {
        x = (double*)fftw_malloc(sizeof(double) * N); z = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * (N / 2 + 1));
        pf = fftw_plan_dft_r2c_1d(N, x, z, 0U); pb = fftw_plan_dft_c2r_1d(N, z, x, 0U);
        for (int k = 0; k < N; k++) { wa[k] = ws[k] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * k / N)) * sqrt(2.0 * H / N); hist[k] = acc[k] = 0; }
    }
    void compute(int n, const double* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            hist[now % N] = in[i];
            out[i] = acc[now % N]; acc[now % N] = 0;
            if ((now + 1) % H == 0 && now >= N - 1) {
                for (int k = 0; k < N; k++) x[k] = hist[(now + 1 + k) % N] * wa[k];
                fftw_execute(pf);
                for (int m = 0; m <= N / 2; m++) { const bool keep_ = z[m][0] * z[m][0] + z[m][1] * z[m][1] > t; z[m][0] = keep_ ? z[m][0] : 0.0; z[m][1] = keep_ ? z[m][1] : 0.0; }
                fftw_execute(pb);
                for (int j = 0; j < N; j++) acc[(now + 1 + j) % N] += x[j] * ws[j] / N;
            }
        }
    }
};
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sizes", default="1024,4096")
    ap.add_argument("--delays", default="0,4,1", help="d as fractions of N (the denominators), 0 for 0")
    ap.add_argument("--overlap", type=int, default=1)
    ap.add_argument("--grain", type=int, default=16)
    ap.add_argument("--pad", type=int, default=64)
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    ap.add_argument("--samples", type=int, default=1 << 20)
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--repeat", type=int, default=7)
    ap.add_argument("--work", type=Path, required=True)
    args = ap.parse_args()
    pf.compile_run.gate = "select"
    apple = platform.system() == "Darwin"
    fftw = Path("/usr/lib/x86_64-linux-gnu/libfftw3.so.3")
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h")]
    flags_off = ["-std=c++17", *[f for f in args.cxxflags.split() if not f.startswith("-ffp-contract")], "-ffp-contract=off", "-include", str(HERE / "ftz.h")]
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"# C++ : {cxxv} ; {args.cxx} {' '.join(args.cxxflags.split())} ; machine : {platform.machine()} {platform.platform()}")
    print(f"# runs : {args.samples} samples in blocks of {args.block}, {args.repeat} runs ; real FFT radix 4, a gate, inverse ; overlap {args.overlap} ; the work once every {args.grain} instants")
    print("\t".join(["N", "d", "peak/flat (schedule)", "progressive ns/sample", "progressive worst us", "burst ns/sample", "burst worst us",
                     "FFTW real ns/sample", "FFTW real worst us", "check", "progressive steady worst us", "rectangles per frame"]), flush=True)
    for N in [int(s) for s in args.sizes.split(",")]:
        thr = math.floor(N / 3 * 8) / 8
        hop = N // args.overlap
        stages, out_dl, rev = build(N)
        cwd = args.work / f"N{N}"
        cwd.mkdir(parents=True, exist_ok=True)
        lib = None
        if not apple and fftw.exists():
            ref_src = pf.MAIN.replace("TABLES", "").replace("BODY", REF.replace("SIZE", str(N)).replace("HOP", str(hop))).replace("PROC", "Reference")
            lib = pf.compile_run(cwd, "fftw", ref_src, args.cxx, flags, [str(fftw)], [args.samples, args.block, args.repeat, 0, thr]).split()
        for den in [int(s) for s in args.delays.split(",")]:
            d = 0 if den == 0 else N // den
            if hop % args.grain or d % args.grain:
                raise SystemExit(f"N = {N}, d = {d} : the hop and d must be multiples of the grain {args.grain}")
            span = 2 * N - 1 + d
            nbuf = -(-span // hop)
            rel, dl, rank = analyse(N, stages, out_dl, d)
            at, cap, work = schedule(N, stages, rel, dl, rank, d, args.grain, hop)
            burst_at = {su: N - 1 + d for su in at}
            srcs, nent = {}, {}
            for tag, sched in (("progressive", at), ("burst", burst_at)):
                body = (BODY.replace("SIZE", str(N)).replace("LOGM", str((N // 2).bit_length() - 1)).replace("DELAY", str(d))
                        .replace("SPANV", str(span)).replace("GRAINV", str(args.grain)).replace("HOP", str(hop)).replace("NBUF", str(nbuf)).replace("PADW", str(args.pad)))
                tables, nent[tag] = emit_tables(N, stages, sched, span)
                srcs[tag] = pf.MAIN.replace("TABLES", tables).replace("BODY", body).replace("PROC", "Progressive")
            res, dumps = {}, {}
            small = 8 * N + 13
            for tag in ("progressive", "burst"):
                dumps[tag] = pf.compile_run(cwd, f"{tag}{d}", srcs[tag], args.cxx, flags, [], [small, 7, 1, 1, thr]).split()
                res[tag] = pf.compile_run(cwd, f"{tag}{d}", srcs[tag], args.cxx, flags, [], [args.samples, args.block, args.repeat, 0, thr]).split()
            same = dumps["progressive"] == dumps["burst"]
            how = "bit for bit"
            if not same:
                off = {tag: pf.compile_run(cwd, f"{tag}{d}off", srcs[tag], args.cxx, flags_off, [], [small, 7, 1, 1, thr]).split() for tag in srcs}
                how = "bit for bit with -ffp-contract=off only" if off["progressive"] == off["burst"] else "DIFFERENT"
            y = np.array([float.fromhex(v) for v in dumps["progressive"]])
            x = pf.input_signal(len(y))
            ref = pf.model(x, N, d, thr, hop)
            err = float(np.max(np.abs(y - ref))) / float(np.max(np.abs(ref)))
            check = f"{how} ; numpy {20 * math.log10(err) if err else -math.inf:.0f} dB"
            row = [str(N), str(d), f"{cap * N / (args.overlap * work * args.grain):.2f}", res["progressive"][0], res["progressive"][1],
                   res["burst"][0], res["burst"][1]]
            row += lib[:2] if lib else ["-", "-"]
            row += [check, res["progressive"][3], str(nent["progressive"])]
            print("\t".join(row), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
