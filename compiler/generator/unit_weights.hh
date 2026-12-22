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

#include <string>

/**
 * The weights of the units of work of spectral and convolve, measured (LES-POIDS-MESURES) : the
 * butterflies, the pairs of places of the separation and the merge, the bins of the products, of
 * the kernel FaustFFT (fft_code.hh), and the places of the loops of the bins of P. The unit of a
 * weight is 1/34 of a butterfly fwd4 of span 256 at the size 1024 (that butterfly weighs 34).
 *
 * The weights are integers, compiled in faust (unit_weights_table.hh) : the emitted code depends
 * only on the program and the options, not on the machine that compiles it.
 */
namespace UnitWeights {

/// the kinds of units : the kinds of the stages of FaustFFT, then the products of convolve
enum Kind { kFwd4 = 0, kFwd4Q1, kR2, kSplit, kMerge, kInv4, kInv4Q1, kCmac, kCmul };

/// The weight of a unit of the kind, for the complex FFT of that size (N/2 for spectral, L for a
/// segment of convolve) and, for kFwd4 and kInv4, the span Q of the stage. A size or a span that
/// the table does not hold takes the nearest one of the same form (a power of 4, or twice a power
/// of 4), on a logarithmic scale.
int unit(Kind kind, int size, int Q = 0);

/// The operations of a place of a loop of the bins of P, by class.
struct PlaceOps {
    int access = 0;  ///< the reads and writes of the bins and of the states
    int arith  = 0;  ///< +, -, *, comparisons, selections, min, max, abs, small integer powers
    int div    = 0;  ///< divisions, and remainders of integers
    int sqrt   = 0;  ///< square roots
    int calls  = 0;  ///< the sum of function(name) over the calls
};

/// The weight of a call of a function of the libm, or of a foreign function, in tenths ; a function
/// that the table does not hold takes the median of the calls.
int function(const std::string& name);

/// The weight of a place : the largest of its accesses, its arithmetic and its divider (divisions and
/// square roots), which the processor overlaps, and the calls, which it does not. At least 1.
int place(const PlaceOps& ops);

/// The costs per output sample of a channel of convolve and of a FIR in direct form, in tenths.
struct SampleCosts {
    int head;       ///< a coefficient of the head
    int headFixed;  ///< the channel, whatever its length
    int direct;     ///< a non-zero coefficient of a FIR in direct form
    int segment;    ///< a segment : its input and its output
    int part;       ///< a part of a segment, beyond the units of its product
};
SampleCosts samples();

}  // namespace UnitWeights
