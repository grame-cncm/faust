/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    SPDX-License-Identifier: LGPL-2.1-or-later
 ************************************************************************
 ************************************************************************/

#pragma once

#include <vector>

#include "Clock.hh"
#include "sigs-export.hh"
#include "tree.hh"

/**
 * The clocks, as trees.
 *
 * A clock has a parent and a cadence : the number of its instants that take place
 * during each instant of its parent, a signal of the parent. In a signal tree a clock
 * is a term of its own signature, "Faust.Clock" :
 *
 *     Clock ::= Root | Derive(Clock, Sig)
 *
 * It is not a signal : a signal algebra never mistakes it for one of its operations,
 * and a traversal of the signals does not enter it unless it asks to.
 *
 * The cadence 1 is neutral : Derive(p, 1) is p, for every clock p. The constructor
 * applies this law, so that the root clock is the only clock whose cadence is 1, and
 * the only one that is its own parent.
 *
 * Two clocks are equal when they are the same tree : same parent, same cadence.
 */

namespace sigs {

/// The signature of the clocks
SIGS_API Signature clockSignature();

/// Registers the constructors of the clocks (initSignalSymbols calls it)
void initClockSymbols();

}  // namespace sigs

/// The root clock, whose instants are the steps of the program
SIGS_API Tree clkRoot();
SIGS_API bool isClkRoot(Tree c);

/// The clock of parent p, of cadence r and of occurrence o ; p itself when r is the constant
/// 1. The occurrence names the place that the clock is the clock of, the application of a
/// region to its inputs : two regions of the same parent and of the same cadence have the
/// same instants, and two clocks. 0 for a clock that names no place (the clock of the
/// samples, a clock built for a law).
SIGS_API Tree clkDerive(Tree p, Tree r, int occurrence = 0);
SIGS_API bool isClkDerive(Tree c, Tree& p, Tree& r);
/// The occurrence of a clock, 0 for the root clock and for a clock without occurrence
SIGS_API int clkOccurrence(Tree c);

/// A clock : the root clock or a derived one
SIGS_API bool isClock(Tree c);

/// The parent of a clock ; the root clock is its own parent
SIGS_API Tree clkParent(Tree c);

/// The cadence of a clock ; the constant 1 for the root clock
SIGS_API Tree clkCadence(Tree c);

/// The ancestors of a clock : itself, its parent, and so on up to the root clock
SIGS_API std::vector<Tree> clkAncestors(Tree c);

/// c <= a : a is an ancestor of c
SIGS_API bool clkLeq(Tree c, Tree a);

/// Two clocks are compatible when one is an ancestor of the other
SIGS_API bool clkCompatible(Tree c1, Tree c2);

/// The length of the blocks, a signal of the root clock : the cadence of the clock of the
/// samples. It is the variable 'count' that the host gives to compute.
SIGS_API Tree sigCount();
SIGS_API bool isSigCount(Tree s);

/// The clock of the samples : Derive(Root, Count)
SIGS_API Tree clkSamples();

/// The clock, as the tree algebra receives it : the trees of its cadences
SIGS_API Clock<Tree> clkOf(Tree c);

/// The tree of a clock given by the trees of its cadences
SIGS_API Tree clkTree(const Clock<Tree>& clk);

/// The clock of a kernel (FIR, IIR, IRM) that does not carry its clock yet : the clock of
/// the samples. Every use is a place where the clock of the kernel will be read instead.
SIGS_API Tree clkPending();

/// true when a signal of the list L is the exit of a clock region
SIGS_API bool hasClockRegion(Tree L);
