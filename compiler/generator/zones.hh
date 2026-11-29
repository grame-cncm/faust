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

#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "DirectedGraph.hh"
#include "tree.hh"

/**
 * The zones of a program : where each computation is executed.
 *
 * The clock rules say on which clock a signal is computed. The computations are then put
 * in zones : a zone is a set of computations of one clock that the code executes in one
 * piece, at each instant of that clock, the body of an 'if' for the region of an ondemand.
 * The zones are nested as the clocks are : a zone of the clock p.h is in a zone of p. The
 * zone of the clock of the samples is the body of the loop over the samples.
 *
 * A clock has one zone, unless a computation must, in one instant, leave the zone, go
 * through a computation of the parent and come back : a detour. The rank of a signal in a
 * clock c is the number of detours needed to compute it, the largest number of exits
 * Up(c, .) crossed by a path of immediate dependencies that leads to it. It is defined for
 * every signal, of the clock c or not : the detour is carried by the signals of the parent.
 * The zone of a signal is given by its clock and by its ranks, in that clock and in each
 * of its ancestors.
 *
 * The exit Up(c, y) of a region is a signal of the parent of c : its readers find it in a
 * variable, and it may have a delay line of its own, on the clock of the parent. The
 * assignment of that variable is a computation of the region, executed in the zone of c
 * that computes y. It has its own node, that is not a signal : the exit key of Up(c, y).
 * The signal Up(c, y) depends on its exit key, which depends on y and is where the exit of
 * c is crossed.
 *
 * Seen from the zone that contains it, a zone counts for one node. Each zone is ordered
 * alone, and the order of a zone takes the place of its node in the order of the zone that
 * contains it : the signals of a zone come out in one piece.
 */
/**
 * The signals of L, where the view of a signal from a clock is written where a delay line
 * needs it.
 *
 * A delay line belongs to the clock of the operation that reads the past, not to the clock
 * of the signal that is delayed : Delay(c, x, 2), x being a signal of the clock of the
 * samples, reads x two instants of c ago. The code generator keeps one line per signal,
 * written when the signal is computed. Where an operation of the clock c reads the past of
 * a signal x of another clock, x is replaced by its view from c, Delay(c, x, 0) : a signal
 * of the clock c, whose line is filled at the instants of c. L is in symbolic form ; the
 * clock rules are checked on it.
 */
Tree insertViews(Tree L);

/// Checks that insertViews has nothing left to do on the signals of L : no operation of a
/// clock reads the past of a signal of another clock. 'when' names the stage, for the message.
void checkViews(Tree L, const std::string& when);

class Zones {
   public:
    /// L : the signals the code is generated from, in symbolic form ; G : their immediate
    /// dependencies. The clock rules are checked on L.
    Zones(Tree L, const digraph<Tree>& G);

    /// true when a signal is executed on another clock than the clock of the samples
    bool hasRegions() const { return fHasRegions; }

    /// The clock on which a node is executed : the clock of a signal, the clock of the
    /// region for an exit key. The root clock for a signal the zones do not know.
    Tree clockOf(Tree node) const;

    /// The clock of a signal, such as the clock rules give it
    Tree signalClock(Tree sig) const;

    /// rg(sig), the rank of a signal in the clock clk
    int rank(Tree sig, Tree clk);

    /// The zone where a signal is executed, nil for the zone of the clock of the samples
    Tree zoneOf(Tree sig);

    /// The signals and the exit keys in the order of their execution : each zone in one
    /// piece, at the place of its node in the zone that contains it
    std::vector<Tree> order();

    /// The entry key of the entry of a framed circuit, Unbraid(c, phase, x, j, k) : the
    /// writing of a sample of x in the buffer of the frame, at each instant of the parent
    /// of c. The k entries of one input have one entry key.
    static Tree entryKey(Tree unbraid);
    /// true for an entry key, whose clock of the frames, phase and input are then given
    static bool isEntryKey(Tree node, Tree& clk, Tree& phase, Tree& x);
    /// the number of samples of the frames of an entry key
    static int entrySize(Tree key);

    /// The exit key of the exit of a region, Up(c, y) : the assignment of its variable
    static Tree exitKey(Tree up);
    /// true for an exit key, whose exit is then given
    static bool isExitKey(Tree node, Tree& up);

    /// The clocks of a region, from the child of the clock of the samples down to clk ;
    /// empty for the clock of the samples and for the root clock
    static std::vector<Tree> chain(Tree clk);

    static bool isZone(Tree t);
    static Tree zoneClock(Tree zone);
    static Tree zoneParent(Tree zone);
    static int  zoneRank(Tree zone);

    /// true for a signal of the loop of a subdivision that another loop of the same clock
    /// reads, at the same sub-instant : its value at each sub-instant is kept (known once
    /// order() is computed)
    bool carried(Tree sig) const { return fCarried.count(sig) > 0; }

   private:
    const digraph<Tree>&                    fGraph;
    std::unordered_map<Tree, Tree>          fClocks;        ///< the clock of each signal
    std::map<std::pair<Tree, Tree>, int>    fRanks;         ///< (node, clock) -> rank, -1 while it is computed
    std::map<std::pair<Tree, Tree>, int>    fExitRanks;     ///< (exit key, its clock) -> the rank where it is assigned
    std::unordered_map<Tree, Tree>          fZones;         ///< the zone of each signal
    std::set<Tree>                          fCarried;       ///< the signals read by a later loop of their clock
    bool                                    fHasRegions = false;

    /// What a node needs in the instant where it is executed : its immediate dependencies,
    /// and the cadences of the clock on which it is executed
    std::vector<Tree> needs(Tree node) const;
};
