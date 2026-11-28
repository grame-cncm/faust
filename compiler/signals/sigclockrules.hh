/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    SPDX-License-Identifier: LGPL-2.1-or-later
 ************************************************************************
 ************************************************************************/

#pragma once

#include <string>
#include <unordered_map>

#include "sigs-export.hh"
#include "tree.hh"

/**
 * The clock rules : on which clock the result of an operation is, and under which
 * conditions its arguments are visible there.
 *
 *  - a constant, a control, a table : the root clock ; an input : the clock of the samples ;
 *  - an operation without memory : the deepest of the clocks of its arguments, which must
 *    be compatible ;
 *  - an operation that counts time : the clock it carries, from which its arguments must
 *    be visible, and which is not the root clock ;
 *  - the exit of a region : the parent of the clock it carries, from which its signal
 *    must be visible ;
 *  - a clock : its cadence must be visible from its parent ;
 *  - the projections of a recursive group : one clock, the deepest of the clocks of its
 *    definitions, which are checked under the hypothesis that the group has it.
 *
 * The rules do not find the clocks, the propagation builds them : they verify what it
 * built, and what each transformation must preserve. Once the propagation has succeeded
 * a violation is a defect of the compiler.
 *
 * The signals are in symbolic form (deBruijn2Sym). In this prototype the content of a
 * table is on the clock of the samples, not on a clock of its own : a table is a signal
 * of the root clock whose content must be visible from the clock of the samples.
 */

/// The clock of a signal ; raises a tlib error naming the rule that fails
SIGS_API Tree sigClockOf(Tree sig);

/// Checks every signal of the list L against the clock rules, and that each output is
/// visible from the clock of the samples ; 'when' names the stage, for the message
SIGS_API void checkClockRules(Tree L, const std::string& when);

/// The clock of every signal that the signals of the list L depend on, themselves and
/// the cadences of their clocks included, once the clock rules are checked. The signals of
/// L may be on any clock.
SIGS_API std::unordered_map<Tree, Tree> sigClocks(Tree L, const std::string& when);

/// The text of a clock : S, ROOT, or parent.(cadence)
SIGS_API std::string clockName(Tree clk);
