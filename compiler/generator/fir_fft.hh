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

#include "fir_builder.hh"

/**
 * The stages of the FFT of a real frame, in FIR : the code of fft_code.hh, that -lang ocpp prints as a
 * template of C++, for the backends of the FIR. A frame of 2M samples is the M complex numbers
 * z[m] = x[2m] + i x[2m + 1], in place in two arrays R, I : radix 4, decimation in frequency forward
 * and in time backward, one radix-2 pass when log2 M is odd, the bin k at the place rev k (the place M
 * for the bin M) ; the separation gives the M + 1 bins of the real frame, the merge the reverse.
 *
 * The span Q of a stage is known here, so that the distance of the places of a butterfly is a
 * constant of the code : the C++ and LLVM compilers vectorize the loops without a test at run time.
 */
struct FirFFT {
    enum Stage { kFwd4 = 0, kFwd4Q1, kR2, kSplit, kMerge, kInv4, kInv4Q1 };  // the order of FaustFFT

    const int fM;       ///< the complex places
    int       fLog;     ///< log2 M
    FirArray  fTables;  ///< the twiddles, tableSize(M) numbers

    FirFFT(int m, const FirArray& tables);

    /// the twiddles of the spans Q at 6Q, then the cosine and the sine of the places of the
    /// separation, then a mark written after them
    static int tableSize(int m) { return 8 * m + 11; }

    /// fills the tables
    void fill(FirBlock& c) const;
    /// fills the tables, when they are not
    void fillOnce(FirBlock& c) const;

    /// one rectangle of a stage of span Q : the blocks [b0, b1), k in [k0, k1) in each ; the pairs
    /// [k0, k1) of the separation and of the merge
    void unit(FirBlock& c, int stage, int Q, const FirArray& R, const FirArray& I, FirExp b0, FirExp b1, FirExp k0,
              FirExp k1) const;

   private:
    FirExp wc(FirExp p) const { return fTables[p + (6 * fM + 8)]; }
    FirExp ws(FirExp p) const { return fTables[p + (7 * fM + 9)]; }

    void fwd4(FirBlock& c, int Q, const FirArray& R, const FirArray& I, FirExp a, FirExp k) const;
    void inv4(FirBlock& c, int Q, const FirArray& R, const FirArray& I, FirExp a, FirExp k) const;
    void split(FirBlock& c, FirExp zr, FirExp zi, FirExp yr, FirExp yi, FirExp p, const FirArray& R,
               const FirArray& I) const;
    void merge(FirBlock& c, FirExp ar, FirExp ai, FirExp br, FirExp bi, FirExp p, const FirArray& R,
               const FirArray& I) const;
    void pairs(FirBlock& c, bool inverse, const FirArray& R, const FirArray& I, FirExp u0, FirExp u1) const;
};

/// The cosine and the sine of 2 pi n / d, 0 <= n < d, d a multiple of 4 : the angle is brought to the
/// first eighth of a turn in integers, so that a program in float keeps the precision of its numbers
void firCosSin(FirBlock& c, FirExp n, int d, FirExp& cosine, FirExp& sine);
/// The same for a divisor that the code computes
void firCosSin(FirBlock& c, FirExp n, FirExp quarter, FirExp& cosine, FirExp& sine);

/// The functions of the library that the tables use, declared once
void firDeclareCosSin(std::function<void(StatementInst*)> declare);
