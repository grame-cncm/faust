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
 * The code that -lang ocpp emits in the class of a program that uses convolve("label", N, M) : the
 * template of a segment (its transforms, its products, its frames and accumulators), instantiated
 * once per segment of a partition, and the twiddles of each size. The channel of a convolution,
 * its head and its segments, is a struct written per partition by the compiler
 * (ScalarCompiler::generateConvolveKind), with the schedule of the segments (convolve_schedule.hh).
 */
static const char* const kFaustConvolveCode = R"FAUSTCONVOLVE(
// The segments of convolve("label", N, M) (LA-CONVOLUTION-PARTITIONNEE). A segment of P parts of
// size L is an overlap-add convolution : the frame t holds the block [tL, (t + 1) L) of the input
// followed by L zeros, as L complex places (the sample q at the place q / 2, real part when q is
// even). Its FFT (radix 4, decimation in frequency, one radix-2 pass when log2 L is odd) leaves the
// bins at the bit-reversed places ; the separation gives the L + 1 bins of the real frame at those
// places. The product of the frame t by the part m of the response goes into the accumulator of the
// frame t + m, the first one (m = P - 1) writes it. The merge and the inverse FFT (decimation in
// time) give 2L samples, at the instants tL + q + O : the output at an instant is the second half
// of the accumulator of t - 1 plus the first half of that of t. The spectra of the response, divided
// by 2L, are read from a block prepared by prepare ; they are those of the number of the period of
// the frame (the ring of frozen numbers). The work of a frame, rectangles of units, is done at the
// ends of the grains of GR instants, by the table of the schedule.
#ifndef FAUST_CONV_INLINE
#if defined(__GNUC__) || defined(__clang__)
#define FAUST_CONV_INLINE inline __attribute__((always_inline))
#elif defined(_MSC_VER)
#define FAUST_CONV_INLINE __forceinline
#else
#define FAUST_CONV_INLINE inline
#endif
#endif
template <typename T, int L>
struct FaustConvTwiddles {
    T tw[6 * L + 8];
    T wc[L + 1];
    T ws[L + 1];
    FaustConvTwiddles()
    {
        const double pi = 3.14159265358979323846;
        int          LM = 0;
        while ((1 << LM) < L) LM++;
        for (int i = 0; i < 6 * L + 8; i++) tw[i] = 0;
        for (int Q = 1; 4 * Q <= L; Q <<= 1) {
            for (int k = 0; k < Q; k++) {
                for (int m = 1; m <= 3; m++) {
                    const double th = 2 * pi * double(m * k) / (4.0 * Q);
                    tw[6 * Q + (2 * m - 2) * Q + k] = T(std::cos(th));
                    tw[6 * Q + (2 * m - 1) * Q + k] = T(std::sin(th));
                }
            }
        }
        for (int p = 0; p <= L; p++) {
            int r = 0;
            for (int b = 0; b < LM; b++) if (p & (1 << b)) r |= 1 << (LM - 1 - b);
            const int k = p == L ? L : r;
            wc[p]       = T(std::cos(2 * pi * k / (2.0 * L)));
            ws[p]       = T(std::sin(2 * pi * k / (2.0 * L)));
        }
    }
    // one table per size, built once, by the first caller (a thread-safe static)
    static const FaustConvTwiddles& get()
    {
        static const FaustConvTwiddles t;
        return t;
    }
};
template <typename T, int L, int P, int O, int NF, int NA, int GR, int SPANG, int LMAX, int NR>
struct FaustConvSegment {
    enum { FWD4 = 0, FWD4Q1, R2F, SPLIT, PROD, MERGE, R2I, INV4, INV4Q1 };
    static const int M = L, W = L + 1 + 64;
    // the bytes of the spectra of the P parts in a prepared block : re then im of each part
    static const int BYTES = int((sizeof(T) * 2 * P * W + 63) / 64 * 64);
    // no alignas on the members of the DSP : 'new' ignores it before C++17, as the hosts that
    // allocate the DSP themselves, and the C++ compiler would still use aligned accesses
    T fre[NF][W];
    T fim[NF][W];
    T are[NA][W];
    T aim[NA][W];
    const T* tw;
    const T* wc;
    const T* ws;
    const int *es, *estg, *eb0, *eb1, *ek0, *ek1, *skind, *sq, *spart;
    int        nfwd;
    // tab : the number of stages, then the kinds, the Q and the parts of the stages, the number of
    // forward stages, the starts of the SPANG slots and the end, the entries (stage, b0, b1, k0, k1)
    void init(const int* tab)
    {
        const FaustConvTwiddles<T, L>& t = FaustConvTwiddles<T, L>::get();
        tw = t.tw; wc = t.wc; ws = t.ws;
        const int ns = tab[0];
        skind = tab + 1; sq = skind + ns; spart = sq + ns; nfwd = spart[ns];
        es    = spart + ns + 1;
        const int ne = es[SPANG];
        estg = es + SPANG + 1; eb0 = estg + ne; eb1 = eb0 + ne; ek0 = eb1 + ne; ek1 = ek0 + ne;
    }
    void clear()
    {
        for (int f = 0; f < NF; f++) for (int i = 0; i < W; i++) { fre[f][i] = 0; fim[f][i] = 0; }
        for (int f = 0; f < NA; f++) for (int i = 0; i < W; i++) { are[f][i] = 0; aim[f][i] = 0; }
    }
    // one rectangle of a stage of a transform, on the places R, I : a stage of FaustFFT
    static FAUST_CONV_INLINE void transform(int kind, int Q, const T* tw, const T* wc, const T* ws, T* __restrict R, T* __restrict I,
                                            int b0, int b1, int k0, int k1)
    {
        typedef FaustFFT<T> F;
        int fk = F::FWD4;
        switch (kind) {
            case FWD4: fk = F::FWD4; break;
            case FWD4Q1: fk = F::FWD4Q1; break;
            case R2F:
            case R2I: fk = F::R2; break;
            case SPLIT: fk = F::SPLIT; break;
            case MERGE: fk = F::MERGE; break;
            case INV4: fk = F::INV4; break;
            case INV4Q1: fk = F::INV4Q1; break;
        }
        F::unit(fk, Q, M, tw, wc, ws, b0, b1, k0, k1, R, I);
    }
    // the spectra of the P parts of the response h (the coefficients O .. O + P L - 1 of a channel
    // of htotal), divided by 2L, written at block : the forward stages of the table tab on a frame
    // of scratch (2 W). It reads nothing of an instance : it may run before init.
    static void prepare(const int* tab, const double* h, long htotal, char* block, T* scratch)
    {
        const FaustConvTwiddles<T, L>& t = FaustConvTwiddles<T, L>::get();
        const int  ns    = tab[0];
        const int* kind  = tab + 1;
        const int* q     = kind + ns;
        const int  nfwd_ = q[2 * ns];
        T*         R     = scratch;
        T*         I     = scratch + W;
        T*         out   = (T*)block;
        for (int m = 0; m < P; m++) {
            for (int i = 0; i < W; i++) { R[i] = 0; I[i] = 0; }
            for (int j = 0; j < L; j++) {
                const long c = long(O) + long(m) * L + j;
                const T    v = c < htotal ? T(h[c]) : T(0);
                if (j & 1) I[j >> 1] = v; else R[j >> 1] = v;
            }
            for (int s = 0; s < nfwd_; s++) {
                const int Q = q[s];
                switch (kind[s]) {
                    case FWD4: transform(FWD4, Q, t.tw, t.wc, t.ws, R, I, 0, M / (4 * Q), 0, Q); break;
                    case FWD4Q1: transform(FWD4Q1, Q, t.tw, t.wc, t.ws, R, I, 0, M / 4, 0, 1); break;
                    case R2F: transform(R2F, Q, t.tw, t.wc, t.ws, R, I, 0, M / 2, 0, 1); break;
                    case SPLIT: transform(SPLIT, Q, t.tw, t.wc, t.ws, R, I, 0, 1, 0, M / 2 + 1); break;
                }
            }
            T* hr = out + 2 * m * W;
            T* hi = hr + W;
            for (int p = 0; p < W; p++) {
                hr[p] = p <= M ? R[p] / T(2 * L) : T(0);
                hi[p] = p <= M ? I[p] / T(2 * L) : T(0);
            }
        }
    }
    // one rectangle of the stage s of the frame g ; data : the prepared blocks of nb responses, the
    // spectra of the response r at data + r dbytes
    FAUST_CONV_INLINE void unit(int s, int b0, int b1, int k0, int k1, long g, const char* data, long dbytes, int nb,
                                const int* nums)
    {
        const int kind = skind[s];
        T* __restrict R = kind <= PROD ? fre[g % NF] : are[g % NA];
        T* __restrict I = kind <= PROD ? fim[g % NF] : aim[g % NA];
        if (kind != PROD) {
            transform(kind, sq[s], tw, wc, ws, R, I, b0, b1, k0, k1);
            return;
        }
        const int m = spart[s];
        T* __restrict Ar = are[(g + m) % NA];
        T* __restrict Ai = aim[(g + m) % NA];
        // the number of the period of the frame g ; no response, or a number beyond the responses
        // given now : a null product
        const int rn = nums[(g * L / LMAX) % NR];
        if (rn < 0 || rn >= nb) {
            if (m == P - 1) for (int p = k0; p < k1; p++) { Ar[p] = 0; Ai[p] = 0; }
            return;
        }
        const T* __restrict hr = (const T*)(data + long(rn) * dbytes) + 2 * m * W;
        const T* __restrict hi = hr + W;
        if (m == P - 1) {
            for (int p = k0; p < k1; p++) { Ar[p] = R[p] * hr[p] - I[p] * hi[p]; Ai[p] = R[p] * hi[p] + I[p] * hr[p]; }
        } else {
            for (int p = k0; p < k1; p++) { Ar[p] += R[p] * hr[p] - I[p] * hi[p]; Ai[p] += R[p] * hi[p] + I[p] * hr[p]; }
        }
    }
    // the grain [t0, t0 + GR) of the input : the first half of the frame t0 / L, its second half set
    // to zeros at the same pace (the place M/2 + p with the sample 2p)
    FAUST_CONV_INLINE void input(long t0, const T* __restrict x)
    {
        const long b = t0 / L;
        const int  r = int(t0 - b * L);
        T* __restrict R = fre[b % NF];
        T* __restrict I = fim[b % NF];
        const int p0 = r >> 1;
        for (int k = 0; k < GR / 2; k++) {
            R[p0 + k] = x[2 * k]; I[p0 + k] = x[2 * k + 1];
            R[M / 2 + p0 + k] = 0; I[M / 2 + p0 + k] = 0;
        }
    }
    // the work at the end of the grain that ends at r : the frames in flight, the oldest first
    void work(long r, const char* data, long dbytes, int nb, const int* nums)
    {
        const long span = long(SPANG) * GR;
        const long lo   = r - span + 1;
        const long gmin = lo <= 0 ? 0 : (lo + L - 1) / L;
        const long gmax = r / L;
        for (long g = gmin; g <= gmax; g++) {
            const long rg = r - g * L;
            if (rg < 0 || rg >= span) continue;
            const int idx = int(rg / GR);
            for (int e = es[idx]; e < es[idx + 1]; e++) unit(estg[e], eb0[e], eb1[e], ek0[e], ek1[e], g, data, dbytes, nb, nums);
        }
    }
    // the output of the segment at the grain [t0, t0 + GR), added to y : the second half of the
    // accumulator of the frame t - 1 plus the first half of that of the frame t, in that order
    FAUST_CONV_INLINE void output(long t0, T* __restrict y) const
    {
        const long u0 = t0 - O;
        if (u0 < 0) return;
        const long t  = u0 / L;
        const int  p0 = int(u0 - t * L) >> 1;
        const T* __restrict R = are[t % NA];
        const T* __restrict I = aim[t % NA];
        if (t == 0) {
            for (int k = 0; k < GR / 2; k++) { y[2 * k] += R[p0 + k]; y[2 * k + 1] += I[p0 + k]; }
            return;
        }
        const T* __restrict Rp = are[(t - 1) % NA];
        const T* __restrict Ip = aim[(t - 1) % NA];
        const int pp0 = p0 + L / 2;
        for (int k = 0; k < GR / 2; k++) {
            y[2 * k] += Rp[pp0 + k] + R[p0 + k];
            y[2 * k + 1] += Ip[pp0 + k] + I[p0 + k];
        }
    }
};
)FAUSTCONVOLVE";
