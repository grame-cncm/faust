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

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "tree.hh"
#include "unit_weights.hh"
#include "zones.hh"

/**
 * The bins of an output of a spectral processing that are computed the same way.
 *
 * The place c of the frame of an output, 1 <= c < N/2, holds the bin rev c. When the expression of
 * every bin of the output is the one of the bin of the place 1, the template, up to the bin that is
 * read, the code of the bins 1 .. N/2 - 1 is one loop over the places : the code of the template, that
 * reads the place c of the frames, and whose states are arrays of N/2 + 1 cells. The other places, the
 * bins 0 and N/2, are computed apart.
 *
 * A number of the template that has another value in another bin is a parameter : the loop reads its
 * values, one per place, in a table. Less than half of the bins may have another form, k * x being x when k is 1 : they
 * are computed apart, like the bins 0 and N/2, and their places keep the numbers of the template.
 */
struct SpectralLoop {
    Tree              out = nullptr;               ///< the output, a SpecOut
    int               n   = 0;                     ///< N
    Tree              re = nullptr, im = nullptr;  ///< the template, the two parts of its bin
    TreeSet           commons;                     ///< the nodes that every bin reads as they are
    TreeSet           priv;                        ///< the nodes of the template, that each bin has for itself
    TreeSet           bins;                        ///< the bins that the template reads, at the place c
    std::vector<Tree> members;                     ///< the nodes of all the bins that the loop computes
    std::vector<std::pair<int, int>> apart;        ///< the bins of another form : their places and their numbers
    /// a parameter of the template -> its number at each place 1 .. N/2 - 1 (the cell 0 is not used)
    std::map<Tree, std::vector<Tree>, treeorder> params;
    /// a node of the template -> the nodes aligned with it in the other bins, when there are parameters :
    /// what holds for the node of the template alone (its interval) does not hold for the loop
    std::map<Tree, std::vector<Tree>, treeorder> images;
};

/// The loops of the signals L, in the order of their outputs. The nodes of a bin are read by this bin
/// and by the output only, and are executed in the block of the processing. inZone is called with the
/// zones that are looked at, in their order : a code generator may name them then. With plainNumbers, no
/// parameter of a template is 0, 1 or -1, that a code generator reads as the absence of an operation.
std::vector<SpectralLoop> findSpectralLoops(Tree L, Zones& zones, const std::function<void(Tree)>& inZone,
                                            bool plainNumbers = false);

/// The operations of a place of a loop, for its weight in the schedule : accesses is the number of
/// reads and writes of the bins of P, of the states and of the tables, the two parts of the output not
/// counted ; inlined tells the calls that are written without a call. names : the functions called.
UnitWeights::PlaceOps spectralPlaceOps(const SpectralLoop& loop, int accesses, const std::function<bool(Tree)>& inlined,
                                       std::string& names);

/// With FAUST_SPECTRAL_LOOP_TRACE in the environment : what was decided for the bins of an output
void traceSpectralLoop(int n, const std::string& what);
