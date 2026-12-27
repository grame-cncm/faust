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
#include <unordered_set>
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
 * The clock of a region is the clock of its occurrence, the region applied to its inputs
 * (sigclock.hh) : two regions of the same cadence have two clocks. A path of immediate
 * dependencies cannot leave a clock and come back to it in the same instant, the inputs of
 * the region would depend on its own exit : a clock has one zone. The rank of a signal in a
 * clock c, the largest number of exits Up(c, .) crossed by a path that leads to it, is
 * computed as a check : it is 0 for every signal of c, and a rank is an internal error.
 * The zone of a signal is its clock, nested in the zones of the ancestors of its clock.
 *
 * The exit Up(c, y) of a region is a signal of the parent of c : its readers find it in a
 * variable, and it may have a delay line of its own, on the clock of the parent. The
 * assignment of that variable is a computation of the region, executed in the zone of c
 * that computes y. It has its own node, that is not a signal : the exit key of Up(c, y).
 * The signal Up(c, y) depends on its exit key, which depends on y and is where the exit of
 * c is crossed.
 *
 * An operation without memory (isMemoryless) has no clock of its own : its value at an instant
 * depends on nothing but its operands at that instant, and it may be computed anywhere
 * between the clock of its operands and its readers. The signals that a region reads, and
 * that it alone reads, are computed where that costs the least :
 *  - in the region, when its clock is a selection, an ondemand : they are computed only when
 *    the region runs. An operation goes down to the smallest zone that holds all its
 *    readers ;
 *  - outside the region, when its clock is a subdivision, an upsampling : they are computed
 *    once, not at each of the N instants. An operation never goes down through a
 *    subdivision, and it is kept in a variable (hoisted) rather than written in line in the
 *    loop that reads it ;
 *  - in each of the circuits of a selection that read it, when there are several and not all :
 *    one of them runs at most. Each copy has its own node, the copy key (the operation, the
 *    zone of the copy), and its own variable.
 * An operation whose past is read, a delay line, stays on its clock.
 *
 * The circuits of a selection, oneof, are on n clocks of one parent, and exactly one of them
 * runs at each instant of the parent. Their zones, the cases, are put in one more zone, the
 * choice : a node of the parent's zone that holds the n cases and nothing else, the body of a
 * 'switch' on the selector. A computation of the parent cannot be ordered between two cases :
 * an input of the selection would depend on its output in the same instant. The assignment of
 * an output OneOf(sel, clks, ys) by the circuit number i has its own node, the case key (i, the
 * output), executed in the case ; the output depends on its case keys. The cases read the
 * selector and not their cadence, sel == i.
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
Tree insertViews(Tree L, std::unordered_map<Tree, Tree>* image = nullptr);

/// true when a view is missing in L. A rewriting of a sum may move it to another clock : its terms
/// on the clock of a region cancel out, and those that are left are signals of the outside. The
/// operations that read its past keep their meaning, and need a view.
bool hasMissingView(Tree L);

/**
 * The signals of L, where the operations without memory at the exits of the regions are on the
 * side where they are computed the least often :
 *  - Up(c, U(y)) => U(Up(c, y)) when c is a subdivision, an upsampling, and U is read by the
 *    exits only : U is computed once, on the last of the N instants, and not N times. A cheap
 *    operation of several signals of the region stays, it would need one exit for each ;
 *  - U(Up(c, y)) => Up(c, U(y)) when c is a selection : U is computed when the region runs,
 *    and its result is kept. The other operands of U are constants, a control may change
 *    between two instants of c. Before the first instant of c the exit is 0 : U(0) must be 0,
 *    or c must run at the instant 0, as a downsampling does.
 * L is in symbolic form and typed ; the values do not change.
 */
Tree settleExits(Tree L);

/// An operation whose value at an instant depends on nothing but the values of its operands at
/// that instant, and whose executions cannot be observed
bool isMemoryless(Tree sig);

/// Checks that insertViews has nothing left to do on the signals of L : no operation of a
/// clock reads the past of a signal of another clock. 'when' names the stage, for the message.
void checkViews(Tree L, const std::string& when);

class Zones {
   public:
    /// L : the signals the code is generated from, in symbolic form and typed ; G : their
    /// immediate dependencies. The clock rules are checked on L, whose elements are computed
    /// on their own clock.
    Zones(Tree L, const digraph<Tree>& G);

    /// true when a signal is executed on another clock than the clock of the samples
    bool hasRegions() const { return fHasRegions; }

    /// true for a signal of the circuit of a spectral processing, or of a region inside it : it
    /// runs once per hop, and may have thousands of states
    bool inSpectral(Tree sig) const;

    /// The clock on which a node is executed : the clock of a signal, the clock of the
    /// region for an exit key. The root clock for a signal the zones do not know.
    Tree clockOf(Tree node) const;

    /// The clock of a signal, such as the clock rules give it
    Tree signalClock(Tree sig) const;
    /// true when two signals are on the same clock
    bool sameClock(Tree a, Tree b) const
    {
        Tree ca = signalClock(a);
        Tree cb = signalClock(b);
        return ca == cb;
    }

    /// rg(sig), the rank of a signal in the clock clk
    int rank(Tree sig, Tree clk);

    /// The zone where a signal is executed, nil for the zone of the clock of the samples
    Tree zoneOf(Tree sig);
    /// true for a node that has a zone : an operand made by a code generator has none
    bool hasZone(Tree node) const { return fZones.count(node) > 0; }

    /// true for an operation without memory read in the loop of a subdivision and computed
    /// outside of it : it needs a variable
    bool hoisted(Tree sig) const { return fHoisted.count(sig) > 0; }

    /// true for a copy key, whose operation is then given
    static bool isCopyKey(Tree node, Tree& sig);
    /// The emission enters the zone of a copy : until the next one, it is the zone of the operation
    void enterCopy(Tree key);

    /// The signals and the exit keys in the order of their execution : each zone in one
    /// piece, at the place of its node in the zone that contains it. The values computed before
    /// the loop, the constants and the controls, are left out : they are compiled where they are
    /// first read. Compiled first, they would leave the states of the regions side by side in the
    /// object, and the C++ compilers pack neighbouring states in vectors, at the expense of the
    /// recurrences that compute them (four filters of order 4 : x1.4).
    std::vector<Tree> order();

    /// The entry key of the entry of an interleaved circuit, Unbraid(c, phase, x, j, k) : the
    /// writing of a sample of x in the buffer of the frame, at each instant of the parent
    /// of c. The k entries of one input have one entry key.
    static Tree entryKey(Tree unbraid);
    /// true for an entry key, whose clock of the frames, phase and input are then given
    static bool isEntryKey(Tree node, Tree& clk, Tree& phase, Tree& x);
    /// the number of samples of the frames of an entry key
    static int entrySize(Tree key);

    /// The input key of the entries of a spectral processing, SpecBin(c, time, x, n, r, d, b) :
    /// the writing of a sample of x in its frames, at each instant of the parent of c, and the
    /// transforms of the frames, at the ends of grains. The bins of one input have one input key.
    static Tree specInKey(Tree specbin);
    static Tree specInKey(Tree clk, Tree time, Tree x, int n, int r, int d);
    /// true for an input key, whose clock of the frames, time, input and sizes are then given
    static bool isSpecInKey(Tree node, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d);

    /// The hold key of a control read by a spectral processing, SpecHold(c, time, x, n, r, d) :
    /// the writing of the value of x at each end of a frame, at the instants of the parent of c
    static Tree specHoldKey(Tree spechold);
    /// true for a hold key, whose node SpecHold is then given
    static bool isSpecHoldKey(Tree node, Tree& spechold);

    /// The exit key of the exit of a region, Up(c, y) : the assignment of its variable
    static Tree exitKey(Tree up);
    /// true for an exit key, whose exit is then given
    static bool isExitKey(Tree node, Tree& up);

    /// The case key of the circuit number i of an output of a selection : the assignment of the
    /// output by that circuit
    static Tree caseKey(Tree oneof, int i);
    /// true for a case key, whose output and circuit are then given
    static bool isCaseKey(Tree node, Tree& oneof, int& i);

    /// The clocks of a region, from the child of the clock of the samples down to clk ;
    /// empty for the clock of the samples and for the root clock
    static std::vector<Tree> chain(Tree clk);

    static bool isZone(Tree t);
    /// The clock of a zone, or the choice of the zone that holds the cases of a selection
    static Tree zoneClock(Tree zone);
    /// A choice : its selector and its clocks, CHOICE(sel, c0, c1, ...)
    static bool isChoice(Tree t);
    static Tree choiceSelector(Tree choice) { return choice->branch(0); }
    /// The clocks of the circuits that may be chosen : the cadence of the others is 0
    static std::vector<Tree> choiceClocks(Tree choice);
    /// The number of the circuit of a choice that is on the clock clk
    static int  choiceCase(Tree choice, Tree clk);
    static Tree zoneParent(Tree zone);

   private:
    const digraph<Tree>&                    fGraph;
    std::unordered_map<Tree, Tree>          fClocks;        ///< the clock of each signal
    std::map<std::pair<Tree, Tree>, int>    fRanks;         ///< (node, clock) -> rank, -1 while it is computed
    std::map<std::pair<Tree, Tree>, int>    fExitRanks;     ///< (exit key, its clock) -> the rank where it is assigned
    std::unordered_map<Tree, Tree>          fZones;         ///< the zone of each signal
    std::unordered_set<Tree>                fHoisted;       ///< see hoisted
    std::unordered_map<Tree, Tree>          fChoices;       ///< the clock of a circuit of a selection -> its choice
    std::unordered_map<Tree, std::vector<Tree>> fCopies;    ///< the zones of an operation that is copied
    std::vector<Tree>                       fNodes;         ///< the signals and the keys
    std::unordered_set<Tree>                fSpectral;      ///< the clocks of the spectral processings
    bool                                    fHasRegions = false;

    /// The signal that decides whether a clock runs : its cadence, or the selector of its choice
    Tree guardOf(Tree clk) const;
    /// The zone of the clock clk in the zone of its parent, inside the zone of its choice when
    /// it has one
    Tree innerZone(Tree clk, Tree parent) const;
    /// The zone of the clock of a node
    Tree clockZone(Tree node);
    /// Puts each operation without memory in the zone where it is computed
    void settle(Tree L);

    /// What a node needs in the instant where it is executed : its immediate dependencies,
    /// and the cadences of the clock on which it is executed
    std::vector<Tree> operands(Tree node) const;
    /// The same, once the zones are settled : for an operand that is copied, its copy in the
    /// zone of the node
    std::vector<Tree> needs(Tree node);
};
