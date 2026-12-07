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

#include <unordered_map>

#include "tlib.hh"

/**
 * Two FIRs of the same source whose coefficients are exactly opposite compute one value
 * and its opposite : FIR(x; -c0, -c1, ...) is -FIR(x; c0, c1, ...), the negation of each
 * product being exact and the sums of the opposite products the opposite of the sums. The
 * normal form keeps both writings (the analysis gains nothing from one sign : the interval
 * of -F is the opposite of the interval of F) ; the computation shares them. Of a pair, the
 * FIR whose first coefficient that is not 0 is a negative number or a negation is written
 * as the negation of the other : one FIR computed, and its delay line when it is delayed,
 * instead of two. A sum absorbs the negation as a subtraction ; elsewhere it is an
 * operation of its own, and gives -0 where the program computed +0, as any sharing of an
 * opposite does.
 *
 * The opposites are recognized as the normal form writes them, without building a tree :
 * two numbers of one nature and opposite values, a 0 facing a 0, y facing neg(y).
 *
 * The pass runs on the computation form, after the certified typing : the negation keeps
 * the type of the FIR it replaces (the same interval) ; image, when given, receives every
 * node of L with its rewriting. Without a pair, L is returned as it is.
 */
Tree shareOppositeFirs(Tree L, std::unordered_map<Tree, Tree>* image = nullptr);
