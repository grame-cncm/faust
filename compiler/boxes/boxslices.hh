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

#include "tree.hh"

/**
 * The slices of a box C that is the parallel composition of n circuits of p inputs and q
 * outputs, the body of oneof(p, q, C). C is evaluated, in 'propagation normal form', and has
 * n*p inputs and n*q outputs.
 */

/// The n circuits of C, when C is written as a parallel composition whose leaves fall on the
/// slices ; false otherwise, C is then propagated whole for each slice
bool boxSlices(Tree c, int p, int q, std::vector<Tree>& slices);

/// true when the outputs of each slice depend on the inputs of that slice only. Otherwise
/// 'out' and 'in' are an output of C and an input of another slice it depends on. The
/// dependence is read on the structure of the diagram, past or present, whatever the values.
bool areBoxSlicesIndependent(Tree c, int p, int q, int& out, int& in);
