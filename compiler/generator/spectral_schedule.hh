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

#include <vector>

/**
 * The schedule of the transforms of spectral(N, R, d, P) over the instants of a frame.
 *
 * The real FFT of a frame is the FFT of the M = N/2 complex numbers z[m] = x[2m] + i x[2m + 1],
 * in radix 4, in place, in natural order (decimation in frequency), followed by the separation of
 * the bins : the pre stages, on the buffer of the frame of an input. P reads the bins dp instants
 * after the end of the frame, and writes the bins of each output in the buffer of a frame of that
 * output. The merge of the bins and the inverse FFT (decimation in time) are
 * the post stages, on that buffer. A unit is one butterfly (one pair of bins for the separation
 * and the merge) ; its release is the last sample it depends on, its deadline the first output
 * sample that needs it, d instants after the end of the frame for the sample 0.
 *
 * The units are placed at the ends of grains (instants g - 1 modulo g of the frame, g a power of
 * 2 that divides the hop h = N/R), in atoms of consecutive units of a stage, by earliest deadline
 * first, the load of the frames in flight folded on the hop, under the smallest capacity that
 * meets every deadline. The units of a stage that run at one instant are cut into rectangles
 * (blocks [b0, b1), k in [k0, k1)), the loops of the code.
 *
 * The tables : for the pre stages, the slot i of the frame (its instant (i + 1) g - 1) runs the
 * entries [preStart[i], preStart[i + 1]) ; for the post stages, the slot j after P (the instant
 * N - 1 + dp + j g) runs the entries [postStart[j], postStart[j + 1]).
 */
struct SpectralSchedule {
    // the kinds of stage, in the order of the code (spectral_code.hh)
    enum Kind { kFwd4 = 0, kFwd4Q1, kR2, kSplit, kMerge, kInv4, kInv4Q1, kP };

    int grain    = 0;  ///< g
    int chunk    = 0;  ///< the number of units of an atom
    int capacity = 0;  ///< the largest load of an instant of work, in weighted operations
    int total    = 0;  ///< the load of a frame

    std::vector<int> stageKind, stageQ;
    std::vector<int> preStart, postStart;
    std::vector<int> entStage, entB0, entB1, entK0, entK1;
    // the loop of the bins of P, when it has a stage : for the slot j after P, the places
    // [pLo[e], pHi[e]) for e in [pStart[j], pStart[j + 1]) ; no entry of the transforms reads it
    std::vector<int> pStart, pLo, pHi;
};

/// The schedule of spectral(n, r, d, P) for k inputs and l outputs, its grain and the instant of P
/// given by spectralLayout (signals.hh). With oneBlock, every pre unit runs just before P and
/// every post unit just after : the transforms in one piece, the reference of the schedule.
///
/// pWeight > 0 : the bins 1 .. N/2 - 1 of P are computed by a loop over their places, of that
/// weight per place (every output with a loop counted). The loop is then a stage between the
/// separation and the merge, one unit per place, released at P ; the merge of a pair waits for
/// its places. Its units run at most pSpan instants after P : a frame runs its loop before the
/// next frame reaches P, and while its input frame is kept (pSpan = 0 : the whole loop at P).
SpectralSchedule spectralSchedule(int n, int r, int d, int k, int l, bool oneBlock, int pWeight = 0, int pSpan = 0);

/// The largest pSpan of spectralSchedule : h - g, and the instants an input frame is kept after P
/// before its buffer is written by a later frame (spectralLayout).
int spectralLoopSpan(int n, int r, int d);
