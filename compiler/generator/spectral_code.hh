/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published by
    the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#pragma once

/**
 * The code that -lang ocpp emits in the class of a program that uses spectral(N, R, d, P) : the
 * transforms, their tables and the windows, a member template of the class, instantiated once
 * per processing (ScalarCompiler::generateSpecHelper), and the schedule of the transforms over the
 * instants of a frame (spectral_schedule.hh), a table of the class.
 */
static const char* const kFaustSpectralCode = R"FAUSTSPECTRAL(
// The transforms of spectral(N, R, d, P), N/R = H the hop, spread over the instants of the frames.
// The real FFT of N points is the FFT of the N/2 complex numbers z[m] = x[2m] + i x[2m + 1], in
// radix 4, in place ; the bin k is then at the place rev k (the place M = N/2 for the bin M), and
// the inverse. A frame of an input is kept in RIN buffers (re and im, of stride S), from its first
// sample to the end of the loop of P, H - G instants after P, itself DP instants after its end ; a frame of an output in FOUT buffers, from P to its last
// sample, D - DP instants after P. The work is done at the ends of the grains of G instants :
// a grain of an input, kept in a ring of G samples, is copied windowed into its frames, and each
// frame runs the units of its slot (the table of the schedule) ; each output frame runs the units
// of its slot, and adds its samples of the next G instants, windowed, to a ring of G samples, read
// and cleared at each instant. time is (t + 1) modulo L at the instant t.
template <int N, int H, int G, int DP, int D, int RIN, int FOUT, int L, typename T>
struct FaustSpectral {
    static const int M = N / 2, RR = N / H, S = N / 2 + 1 + 64;
    enum { FWD4 = 0, FWD4Q1, R2, SPLIT, MERGE, INV4, INV4Q1 };
    int        LM;
    T          tw[6 * M];
    T          wc[M + 1];
    T          ws[M + 1];
    T          wae[M];
    T          wao[M];
    T          wse[M];
    T          wso[M];
    int        nPre, nPost;
    const int *sKind, *sQ, *preStart, *postStart, *eStage, *eB0, *eB1, *eK0, *eK1;
    // tab : the number of stages s, of pre slots and of post slots, the number of entries e, the
    // kinds and the Q of the stages, the starts of the pre and post slots, the entries
    void init(const int* tab)
    {
        const double pi = 3.14159265358979323846;
        const int    ns = tab[0], ne = tab[3];
        nPre            = tab[1];
        nPost           = tab[2];
        sKind           = tab + 4;
        sQ              = sKind + ns;
        preStart        = sQ + ns;
        postStart       = preStart + nPre + 1;
        eStage          = postStart + nPost + 1;
        eB0             = eStage + ne;
        eB1             = eB0 + ne;
        eK0             = eB1 + ne;
        eK1             = eK0 + ne;
        LM              = 0;
        while ((1 << LM) < M) LM++;
        for (int Q = 1; 4 * Q <= M; Q <<= 1) {
            for (int k = 0; k < Q; k++) {
                for (int m = 1; m <= 3; m++) {
                    const double th = 2 * pi * double(m * k) / (4.0 * Q);
                    tw[6 * Q + (2 * m - 2) * Q + k] = T(std::cos(th));
                    tw[6 * Q + (2 * m - 1) * Q + k] = T(std::sin(th));
                }
            }
        }
        for (int p = 0; p <= M; p++) {
            int k = M;
            if (p < M) {
                k = 0;
                for (int b = 0; b < LM; b++) {
                    if (p & (1 << b)) k |= 1 << (LM - 1 - b);
                }
            }
            wc[p] = T(std::cos(2 * pi * k / N));
            ws[p] = T(std::sin(2 * pi * k / N));
        }
        for (int n = 0; n < N; n++) {
            const double w = RR == 1 ? 1.0 : std::sqrt(0.5 - 0.5 * std::cos(2 * pi * n / N)) * std::sqrt(2.0 / RR);
            if (n & 1) {
                wao[n >> 1] = T(w);
                wso[n >> 1] = T(w / N);
            } else {
                wae[n >> 1] = T(w);
                wse[n >> 1] = T(w / N);
            }
        }
    }
    // the butterflies of a block of 4Q places, k in [k0, k1) : SG is the sign of the exponent
    template <int SG>
    static void dif4(T* __restrict r0, T* __restrict i0, T* __restrict r1, T* __restrict i1, T* __restrict r2,
                     T* __restrict i2, T* __restrict r3, T* __restrict i3, const T* __restrict w, int Q, int k0, int k1)
    {
        const T *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = k0; k < k1; k++) {
            const T ar = r0[k] + r2[k], ai = i0[k] + i2[k], br = r0[k] - r2[k], bi = i0[k] - i2[k];
            const T cr = r1[k] + r3[k], ci = i1[k] + i3[k], dr = r1[k] - r3[k], di = i1[k] - i3[k];
            const T y1r = ar - cr, y1i = ai - ci, y2r = br - SG * di, y2i = bi + SG * dr, y3r = br + SG * di,
                    y3i = bi - SG * dr;
            r0[k] = ar + cr;
            i0[k] = ai + ci;
            r1[k] = y1r * c2[k] - SG * (y1i * s2[k]);
            i1[k] = y1i * c2[k] + SG * (y1r * s2[k]);
            r2[k] = y2r * c1[k] - SG * (y2i * s1[k]);
            i2[k] = y2i * c1[k] + SG * (y2r * s1[k]);
            r3[k] = y3r * c3[k] - SG * (y3i * s3[k]);
            i3[k] = y3i * c3[k] + SG * (y3r * s3[k]);
        }
    }
    template <int SG>
    static void dit4(T* __restrict r0, T* __restrict i0, T* __restrict r1, T* __restrict i1, T* __restrict r2,
                     T* __restrict i2, T* __restrict r3, T* __restrict i3, const T* __restrict w, int Q, int k0, int k1)
    {
        const T *c1 = w, *s1 = w + Q, *c2 = w + 2 * Q, *s2 = w + 3 * Q, *c3 = w + 4 * Q, *s3 = w + 5 * Q;
        for (int k = k0; k < k1; k++) {
            const T x1r = r1[k] * c2[k] - SG * (i1[k] * s2[k]), x1i = i1[k] * c2[k] + SG * (r1[k] * s2[k]);
            const T x2r = r2[k] * c1[k] - SG * (i2[k] * s1[k]), x2i = i2[k] * c1[k] + SG * (r2[k] * s1[k]);
            const T x3r = r3[k] * c3[k] - SG * (i3[k] * s3[k]), x3i = i3[k] * c3[k] + SG * (r3[k] * s3[k]);
            const T ar = r0[k] + x1r, ai = i0[k] + x1i, br = r0[k] - x1r, bi = i0[k] - x1i;
            const T cr = x2r + x3r, ci = x2i + x3i, dr = x2r - x3r, di = x2i - x3i;
            r0[k] = ar + cr;
            i0[k] = ai + ci;
            r2[k] = ar - cr;
            i2[k] = ai - ci;
            r1[k] = br - SG * di;
            i1[k] = bi + SG * dr;
            r3[k] = br + SG * di;
            i3[k] = bi - SG * dr;
        }
    }
    // the blocks [b0, b1) of 4 places (Q = 1) : no twiddle
    template <int SG>
    static void dif4q1(T* __restrict R, T* __restrict I, int b0, int b1)
    {
        for (int a = 4 * b0; a < 4 * b1; a += 4) {
            const T ar = R[a] + R[a + 2], ai = I[a] + I[a + 2], br = R[a] - R[a + 2], bi = I[a] - I[a + 2];
            const T cr = R[a + 1] + R[a + 3], ci = I[a + 1] + I[a + 3], dr = R[a + 1] - R[a + 3], di = I[a + 1] - I[a + 3];
            R[a]     = ar + cr;
            I[a]     = ai + ci;
            R[a + 1] = ar - cr;
            I[a + 1] = ai - ci;
            R[a + 2] = br - SG * di;
            I[a + 2] = bi + SG * dr;
            R[a + 3] = br + SG * di;
            I[a + 3] = bi - SG * dr;
        }
    }
    template <int SG>
    static void dit4q1(T* __restrict R, T* __restrict I, int b0, int b1)
    {
        for (int a = 4 * b0; a < 4 * b1; a += 4) {
            const T ar = R[a] + R[a + 1], ai = I[a] + I[a + 1], br = R[a] - R[a + 1], bi = I[a] - I[a + 1];
            const T cr = R[a + 2] + R[a + 3], ci = I[a + 2] + I[a + 3], dr = R[a + 2] - R[a + 3], di = I[a + 2] - I[a + 3];
            R[a]     = ar + cr;
            I[a]     = ai + ci;
            R[a + 2] = ar - cr;
            I[a + 2] = ai - ci;
            R[a + 1] = br - SG * di;
            I[a + 1] = bi + SG * dr;
            R[a + 3] = br + SG * di;
            I[a + 3] = bi - SG * dr;
        }
    }
    // the pairs of places [u0, u1) of 2 : the radix-2 pass of span 1, when log2(M) is odd
    static void r2(T* __restrict R, T* __restrict I, int u0, int u1)
    {
        for (int a = 2 * u0; a < 2 * u1; a += 2) {
            const T yr = R[a + 1], yi = I[a + 1];
            R[a + 1] = R[a] - yr;
            I[a + 1] = I[a] - yi;
            R[a] += yr;
            I[a] += yi;
        }
    }
    // the separation : X[k] from Z[k] = (zr, zi) and Z[M - k] = (yr, yi), the twiddle of the place p
    void split1(T zr, T zi, T yr, T yi, int p, T* __restrict R, T* __restrict I) const
    {
        yi         = -yi;
        const T er = T(0.5) * (zr + yr), ei = T(0.5) * (zi + yi);
        const T orr = T(0.5) * (zi - yi), oi = T(-0.5) * (zr - yr);
        R[p]        = er + (orr * wc[p] + oi * ws[p]);
        I[p]        = ei + (oi * wc[p] - orr * ws[p]);
    }
    // the merge : Z'[k] from X[k] = (ar, ai) and X[M - k] = (br, bi), the twiddle of the place p
    void merge1(T ar, T ai, T br, T bi, int p, T* __restrict R, T* __restrict I) const
    {
        bi         = -bi;
        const T er = ar + br, ei = ai + bi, dr = ar - br, di = ai - bi;
        const T orr = dr * wc[p] - di * ws[p], oi = di * wc[p] + dr * ws[p];
        R[p]        = er - oi;
        I[p]        = ei + orr;
    }
    // the pairs u in [u0, u1) of the separation (of the merge) : u = 0, the places 0 and M ; u = 1,
    // the place 1 ; then the mirror places p and q of each octave [2^j, 2^(j+1)), p in its first half
    static void octave(int u, int& e, int& o, int& c, int u1)
    {
        int j = 0;
        while ((1 << j) <= u - 1) j++;
        e = (1 << j) + 1 < u1 ? (1 << j) + 1 : u1;
        o = (1 << j) - 1 - (1 << (j - 1));
        c = 3 * (1 << j) - 1;
    }
    void split(T* __restrict R, T* __restrict I, int u0, int u1) const
    {
        for (int u = u0; u < u1;) {
            if (u == 0) {
                const T zr = R[0], zi = I[0];
                split1(zr, zi, zr, zi, 0, R, I);
                split1(zr, zi, zr, zi, M, R, I);
                u++;
                continue;
            }
            if (u == 1) {
                const T zr = R[1], zi = I[1];
                split1(zr, zi, zr, zi, 1, R, I);
                u++;
                continue;
            }
            int e, o, c;
            octave(u, e, o, c, u1);
            for (; u < e; u++) {
                const int p = u + o, q = c - p;
                const T   zr = R[p], zi = I[p], yr = R[q], yi = I[q];
                split1(zr, zi, yr, yi, p, R, I);
                split1(yr, yi, zr, zi, q, R, I);
            }
        }
    }
    void merge(T* __restrict R, T* __restrict I, int u0, int u1) const
    {
        for (int u = u0; u < u1;) {
            if (u == 0) {
                merge1(R[0], I[0], R[M], I[M], 0, R, I);
                u++;
                continue;
            }
            if (u == 1) {
                const T ar = R[1], ai = I[1];
                merge1(ar, ai, ar, ai, 1, R, I);
                u++;
                continue;
            }
            int e, o, c;
            octave(u, e, o, c, u1);
            for (; u < e; u++) {
                const int p = u + o, q = c - p;
                const T   ar = R[p], ai = I[p], br = R[q], bi = I[q];
                merge1(ar, ai, br, bi, p, R, I);
                merge1(br, bi, ar, ai, q, R, I);
            }
        }
    }
    // one rectangle of a stage : the blocks [b0, b1), k in [k0, k1) in each (the pairs [k0, k1) of
    // the separation and the merge)
    void unit(int s, int b0, int b1, int k0, int k1, T* __restrict R, T* __restrict I) const
    {
        const int Q = sQ[s];
        switch (sKind[s]) {
            case FWD4:
                for (int b = b0; b < b1; b++) {
                    T *r = R + b * 4 * Q, *i = I + b * 4 * Q;
                    dif4<-1>(r, i, r + Q, i + Q, r + 2 * Q, i + 2 * Q, r + 3 * Q, i + 3 * Q, &tw[6 * Q], Q, k0, k1);
                }
                break;
            case INV4:
                for (int b = b0; b < b1; b++) {
                    T *r = R + b * 4 * Q, *i = I + b * 4 * Q;
                    dit4<+1>(r, i, r + Q, i + Q, r + 2 * Q, i + 2 * Q, r + 3 * Q, i + 3 * Q, &tw[6 * Q], Q, k0, k1);
                }
                break;
            case FWD4Q1: dif4q1<-1>(R, I, b0, b1); break;
            case INV4Q1: dit4q1<+1>(R, I, b0, b1); break;
            case R2: r2(R, I, b0, b1); break;
            case SPLIT: split(R, I, k0, k1); break;
            case MERGE: merge(R, I, k0, k1); break;
        }
    }
    void run(int e0, int e1, T* __restrict R, T* __restrict I) const
    {
        for (int e = e0; e < e1; e++) unit(eStage[e], eB0[e], eB1[e], eK0[e], eK1[e], R, I);
    }
    // the buffer of the input frame that P reads, the buffer of the output frame that P writes, at
    // the instant of P
    int inFrame(int time) const { return ((((time - DP - N) & (L - 1)) / H) & (RIN - 1)) * S; }
    int outFrame(int time) const { return ((((time - DP) & (L - 1)) / H) & (FOUT - 1)) * S; }
    // a sample of an input, at the instant time - 1
    void push(T* __restrict ring, T* __restrict R, T* __restrict I, T x, int time) const
    {
        ring[(time - 1) & (G - 1)] = x;
        if ((time & (G - 1)) != 0) return;
        // the frames that started before this grain : the instant r of the end of the grain in each
        const int base = (time - G) & (L - 1) & ~(H - 1);
        for (int q = 0; q < RIN; q++) {
            const int s = (base - q * H) & (L - 1);
            const int r = (time - 1 - s) & (L - 1);
            if (r > N - 1 + DP) continue;
            T* fr = R + ((s / H) & (RIN - 1)) * S;
            T* fi = I + ((s / H) & (RIN - 1)) * S;
            if (r < N) {
                const int q0 = (r - G + 1) >> 1;
                for (int i = 0; i < G / 2; i++) {
                    fr[q0 + i] = ring[2 * i] * wae[q0 + i];
                    fi[q0 + i] = ring[2 * i + 1] * wao[q0 + i];
                }
            }
            const int slot = r / G;
            if (slot < nPre) run(preStart[slot], preStart[slot + 1], fr, fi);
        }
    }
    // a sample of an output, at the instant time - 1
    T pull(T* __restrict R, T* __restrict I, T* __restrict acc, int time) const
    {
        if ((time & (G - 1)) == 0) {
            // the frames whose P took place : the instant r since P in each
            const int base = (time - DP) & (L - 1) & ~(H - 1);
            for (int q = 0; q < FOUT; q++) {
                const int u = (base - q * H) & (L - 1);
                const int r = (time - DP - u) & (L - 1);
                if (r > D - DP + N - 1) continue;
                T*        fr   = R + ((u / H) & (FOUT - 1)) * S;
                T*        fi   = I + ((u / H) & (FOUT - 1)) * S;
                const int slot = r / G;
                if (slot < nPost) run(postStart[slot], postStart[slot + 1], fr, fi);
                // the sample j = i - o of the frame is the output of the instant t + i, kept at
                // acc[i] : the even samples from the real parts, the odd ones from the imaginary parts
                const int o  = D - DP - r;
                int       i  = o > 0 ? o : 0;
                const int i1 = o + N < G ? o + N : G;
                if (i < i1 && ((i - o) & 1)) {
                    acc[i] += fi[(i - o) >> 1] * wso[(i - o) >> 1];
                    i++;
                }
                // the pairs (i, i + 1) from the place q0 on, q counted by the loop so that the
                // C++ compiler knows the bounds of the arrays and vectorizes it
                {
                    const int          q0 = (i - o) >> 1, nq = (i1 - i) >> 1;
                    T* __restrict       a  = acc + i;
                    const T* __restrict xr = fr + q0;
                    const T* __restrict xi = fi + q0;
                    const T* __restrict we = wse + q0;
                    const T* __restrict wo = wso + q0;
                    for (int q = 0; q < nq; q++) {
                        a[2 * q] += xr[q] * we[q];
                        a[2 * q + 1] += xi[q] * wo[q];
                    }
                    i += 2 * nq;
                }
                if (i < i1) {
                    acc[i] += fr[(i - o) >> 1] * wse[(i - o) >> 1];
                }
            }
        }
        // the instant t + i, i in [0, G), has time = i modulo G
        const int k = time & (G - 1);
        const T   y = acc[k];
        acc[k]      = 0;
        return y;
    }
};
)FAUSTSPECTRAL";
