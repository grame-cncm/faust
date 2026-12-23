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

#include <unordered_set>
#include <vector>

#include "signals.hh"

/**
 * The FIR filters of a program and the partition of its loop around one of them
 * (LE-FIR-PAR-COLONNES). Nothing here depends on the way the filter will be computed : an
 * emission chooses its filter, its form and its own conditions among what is found.
 */

/// A FIR filter of the program : y(t) = sum of coefs[i] * x(t - i)
struct FirFound {
    Tree fir = nullptr;     ///< the node of the program
    Tree x   = nullptr;     ///< the signal filtered, no constant delay left on it
    tvec coefs;             ///< the coefficients from delay 0, the leading zeros included
    int  nonZero  = 0;      ///< the number of coefficients that are not 0
    bool real     = false;  ///< computed in floating point
    bool constant = false;  ///< every coefficient is a number
};

/// The FIR filters of L (a list of roots, typed) computed at the sample rate, outside the
/// generators of the tables : the largest number of coefficients first, then in the order in
/// which they are met from the roots
std::vector<FirFound> findFirs(Tree L);

/// The delays at which the line of a signal is read
struct DelaysRead {
    int longest = 0;  ///< the longest delay
    int count   = 0;  ///< the number of distinct delays, 0 not counted
};

/// The delays at which L reads x, by a delay, a prefix, a filter, or by x itself when it is
/// a recursive filter
DelaysRead delaysRead(Tree L, Tree x);

/// The loop of a program in three parts : a first loop that computes the input of the filter,
/// the filter, a last loop that reads its output
struct FirPartition {
    bool possible = true;            ///< false : one piece of the loop is on both sides of the filter
    std::unordered_set<Tree> after;  ///< the nodes of the last loop
    std::vector<Tree>        buffers;  ///< the values computed in the first loop and read in the last one
    int                      nBefore = 0;  ///< the nodes at the sample rate of the first loop
    int                      nAfter  = 0;  ///< the nodes at the sample rate of the last loop
};

/// The partition of the loop of L around f. What the input x of the filter depends on is in the
/// first loop, what depends on the filter in the last one ; the other nodes are free, and go where
/// the fewest values need a buffer, in the first loop between equals. Some nodes are computed in
/// one piece : a recursive group, a signal and its delayed reads (one loop writes its line), a
/// table and its reads, each set of together (a family). Read in both loops without a buffer : a
/// number, a value slower than the sample, an input, and x, delayed or not, whose line holds the
/// whole slice
FirPartition partitionAround(Tree L, const FirFound& f, const std::vector<std::vector<Tree>>& together);
