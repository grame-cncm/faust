/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2003-2018 GRAME, Centre National de Creation Musicale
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

#ifndef _PROPAGATE_
#define _PROPAGATE_

#include <vector>
#include "boxes.hh"
#include "signals.hh"

/**
 * makeSigInputList : create a list of input signals
 */
siglist makeSigInputList(int n);

/**
 * boxPropagateSig : path box listOfSignal-> listOfSignal'
 *
 * Propagate a list of signals into a block-diagram. For example to
 * compute the list of outputs of a block-diagram with n inputs, do:
 * Tree lsig = boxPropagateSig(path, box, makeSigInputList(n));
 */
Tree boxPropagateSig(Tree path, Tree box, const siglist& lsig);

/// empty the propagation memo : at the start and at the end of a compilation
void clearPropagateMemo();

/**
 * Propagate a list of signals into a block diagram. Do memoization.
 *
 * @param slotenv environment associating slots and signals
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */
siglist propagate(Tree slotenv, Tree path, Tree box, const siglist& lsig);

/**
 * The same, under a current clock : the clock that the propagation gives to every circuit
 * that counts time (a delay, a recursion, a waveform, a table that is written). The form
 * above propagates under the clock of the samples.
 */
siglist propagate(Tree clk, Tree slotenv, Tree path, Tree box, const siglist& lsig);

/**
 * The scope of a circuit : its clock, the sampling rate seen there, a factor of the sampling
 * rate of the host, and the spectral processings that hold the controls it reads. By default,
 * the scope of the program.
 */
struct PropagateScope {
    struct Hold {
        Tree fClock;
        Tree fTime;
        int  fN, fR, fD;
    };
    Tree              fClock;
    int               fRateUp   = 1;
    int               fRateDown = 1;
    std::vector<Hold> fHolds;

    PropagateScope();
    /// the same scope, under one more recursive group
    PropagateScope lifted() const;
};

/// propagate, in the scope of a circuit
siglist propagate(const PropagateScope& scope, Tree slotenv, Tree path, Tree box,
                  const siglist& lsig);

/**
 * The circuit inside a clock region : its scope and its inputs, those that the propagation of
 * the region gives to it. oneof has a body for each of its circuits, or one when its selector
 * is a constant.
 */
struct RegionBody {
    int            fCircuit;  // the number of the circuit of oneof, 0 for the other regions
    PropagateScope fScope;
    siglist        fIns;
};

/// The bodies of a region propagated in a scope. They are recorded when the diagrams show the
/// values of the signals (-sst) ; the list is empty otherwise.
std::vector<RegionBody> regionBodies(const PropagateScope& scope, Tree slotenv, Tree path,
                                     Tree box, const siglist& lsig);

#endif
