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
 * The partition and the schedule of convolve("label", N, M) (LA-CONVOLUTION-PARTITIONNEE).
 *
 * The response of M coefficients is cut into a head of H coefficients, computed in direct form at
 * every instant, and segments of P parts of size L : the partition of smallest cost under the
 * measured weights (unit_weights.hh), each segment of size L at offset o keeping a margin o - L + 1 >= alpha L.
 *
 * A segment is an overlap-add convolution : the frame t holds the block of samples [tL, (t + 1) L)
 * followed by L zeros. Its real FFT is the FFT of L complex points (radix 4 by decimation in
 * frequency, one radix-2 pass when log2 L is odd), the bins at the bit-reversed places, and the
 * separation of the L + 1 bins of the real frame. The product of the frame t by the part m goes into
 * the accumulator of the frame t + m (the first one, m = P - 1, writes it). The merge and the
 * inverse FFT (decimation in time) give 2L samples, at the instants tL + q + o.
 *
 * The units of a frame (chunks of a stage) have a release (the last sample they depend on) and a
 * deadline (the end of the grain before the first output that needs them : the outputs of a grain
 * are summed at the end of the grain before it), relative to the start of the frame. All the
 * segments are scheduled together on the hyperperiod L_max : earliest deadline first, the work
 * run at the ends of grains, the smallest capacity found by bisection. The product of part m of
 * a chunk of bins is placed at most L instants after the product of part m - 1 : within an
 * accumulator, the products come in the order of the frames.
 */
struct ConvolveSegment {
    // the kinds of stage, in the order of the emitted code (convolve_code.hh)
    enum Kind { kFwd4 = 0, kFwd4Q1, kR2F, kSplit, kProd, kMerge, kR2I, kInv4, kInv4Q1 };

    int L = 0, P = 0, o = 0;
    int nf = 0;      ///< the frames of input in flight
    int na = 0;      ///< the accumulators in flight
    int spang = 0;   ///< the span of the template of a frame, in grains
    int nfwd = 0;    ///< the number of stages of the forward transform (the preparation)

    std::vector<int> stageKind, stageQ, stagePart;  // per stage ; the part of a product, -1 otherwise
    // the entries of the slot i of a frame (its instant (i + 1) g - 1) : [start[i], start[i + 1])
    std::vector<int> start;
    std::vector<int> entStage, entB0, entB1, entK0, entK1;
};

struct ConvolveSchedule {
    int m     = 0;  ///< the coefficients of a channel
    int head  = 0;  ///< H, the coefficients of the head (a multiple of 8, padded with zeros)
    int grain = 0;  ///< the instants between two ends of grain
    int lmax  = 0;  ///< the hyperperiod : the largest size, the grain of the head (64) without segment
    int nr    = 0;  ///< the size of the ring of the frozen numbers
    double capacity = 0, flat = 0;  ///< the load of the busiest grain, and of the mean grain
    std::vector<ConvolveSegment> segs;
};

/// The partition of M coefficients : (L, P) per segment, with a head of h coefficients, the margin
/// alpha L, the sizes of 64 to 65536.
std::vector<std::pair<int, int>> convolvePartition(int m, double alpha, int h);

/// The partition forced by the environment variable FAUST_CONV_PARTITION ("L:P,L:P,...", for the
/// measure only), or nullptr. It replaces the partition of every convolution of the program.
const char* convolveForcedPartition();

/// The partition and the schedule of a convolution of M coefficients. With oneBlock, every unit of a
/// frame runs at the end of its block : the reference of the schedule (FAUST_CONV_ONE_BLOCK).
ConvolveSchedule convolveSchedule(int m, bool oneBlock);

/// The cost per output sample of a convolution of M coefficients under the measured weights
/// (unit_weights.hh) : the head and the segments of its partition ; and that of a FIR of nnz non-zero
/// coefficients in direct form. Exact integers, in the same unit.
long long convolveModelCost(int m);
long long convolveDirectCost(int nnz);

/// H, the length of the head computed in direct form : a convolution of at most H coefficients has
/// no segment
int convolveHeadLength();
