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
    // the kinds of the stages (sKind) are those of FaustFFT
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
    // one rectangle of a stage : the blocks [b0, b1), k in [k0, k1) in each (the pairs [k0, k1) of
    // the separation and the merge)
    void unit(int s, int b0, int b1, int k0, int k1, T* __restrict R, T* __restrict I) const
    {
        FaustFFT<T>::unit(sKind[s], sQ[s], M, tw, wc, ws, b0, b1, k0, k1, R, I);
    }
    void run(int e0, int e1, T* __restrict R, T* __restrict I) const
    {
        for (int e = e0; e < e1; e++) unit(eStage[e], eB0[e], eB1[e], eK0[e], eK1[e], R, I);
    }
    // the buffer of the input frame that P reads, the buffer of the output frame that P writes, at
    // the instant of P
    int inFrame(int time) const { return ((((time - DP - N) & (L - 1)) / H) & (RIN - 1)) * S; }
    int outFrame(int time) const { return ((((time - DP) & (L - 1)) / H) & (FOUT - 1)) * S; }
    // a sample of an input, at the instant time - 1 : the store of the sample is inlined in the
    // loop of compute, the work at the end of a grain is a call
    FAUST_SPEC_INLINE void push(T* __restrict ring, T* __restrict R, T* __restrict I, T x, int time) const
    {
        ring[(time - 1) & (G - 1)] = x;
        if ((time & (G - 1)) == 0) pushGrain(ring, R, I, time);
    }
    FAUST_SPEC_NOINLINE void pushGrain(T* __restrict ring, T* __restrict R, T* __restrict I, int time) const
    {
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
    // the start of a grain of the outputs, at the instant time - 1
    FAUST_SPEC_NOINLINE void pullGrain(T* __restrict R, T* __restrict I, T* __restrict acc, int time) const
    {
        {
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
                // the first sample of the frame comes after this grain
                if (i >= i1) continue;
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
    }
    // a sample of an output, at the instant time - 1 : the load of the sample is inlined in the
    // loop of compute, the work at the start of a grain is a call
    FAUST_SPEC_INLINE T pull(T* __restrict R, T* __restrict I, T* __restrict acc, int time) const
    {
        if ((time & (G - 1)) == 0) pullGrain(R, I, acc, time);
        // the instant t + i, i in [0, G), has time = i modulo G
        const int k = time & (G - 1);
        const T   y = acc[k];
        acc[k]      = 0;
        return y;
    }
};
)FAUSTSPECTRAL";
