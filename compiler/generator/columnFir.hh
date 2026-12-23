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
#include <unordered_map>
#include <vector>

#include "families.hh"
#include "firSearch.hh"

/**
 * The FIR filter that the scalar loop of ocpp may compute by columns, several outputs at
 * once (by default, -nofircol, LE-FIR-PAR-COLONNES) : the loop is cut around it, its input being known
 * for the whole slice before its first output is computed.
 */

/// The smallest number of coefficients that are not 0 of a filter computed by columns : the
/// shortest length measured without any loss, wherever the filter is in the program
const int kColumnFirCoefs = 80;

struct ColumnFir {
    FirFound     fir;        ///< the filter chosen, fir.fir null when none is admitted
    FirPartition partition;  ///< the loop around it
    std::string  report;     ///< the filter chosen, or what refuses the longest one, in a few words ;
                             ///< empty for a program that has no filter of kColumnFirCoefs coefficients
};

/// The filter set aside through the lowerings : an operation of x that no rewrite knows, typed
/// like the filter, in its place. x is lowered as the rest of the program, and the coefficients
/// are neither factored nor shared
Tree setAsideFir(Tree L, const FirFound& f, std::unordered_map<Tree, Tree>& image);

/// The filter back in the program lowered ; fir : its node
Tree putBackFir(Tree L, const FirFound& f, Tree& fir, std::unordered_map<Tree, Tree>& image);

/// The filter of L (a list of roots, typed, before the sums are shared) to compute by
/// columns : the longest one in floating point, of constant coefficients, at least
/// kColumnFirCoefs of them not 0, whose input has a dense line (-mdd, -mdy) and does not
/// depend on the filter, and whose value reaches no decision (decisionCone.hh). families :
/// the sum families of L, each computed in one piece, a filter that belongs to one is left
/// to it
ColumnFir chooseColumnFir(Tree L, const std::vector<FamilyPlan>& families);
