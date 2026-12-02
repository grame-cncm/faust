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

#include <algorithm>
#include <iostream>
#include <memory>
#include <sstream>
#include <unordered_set>
#include <vector>

#include "ppsig.hh"
#include "sighorizon.hh"
#include "sigintervals.hh"
#include "sigs-state.hh"
#include "sigtype.hh"
#include "sigtyperules.hh"
#include "sigtreealgebra.hh"
#include "sigtypesolver.hh"
#include "tlib-error.hh"
#include "tlib.hh"

using namespace std;

/*
 TYPE ANNOTATION -- the facade.

 Since 2026-07-25 the types are PRODUCED by the fixpoint domains behind TypeSolver
 (sigtypesolver.hh) : the five exact attribute algebras and the affine interval domain,
 each solved per recursive component over the shared RecPlan. This file only walks the
 signal DAG to attach the assembled types to the trees -- the slot consumers read through
 getCertifiedSigType -- and carries the USER-FACING DIAGNOSTICS the old inference engine
 used to raise along the way : delay causality, soundfile part ranges, table argument
 disciplines, assertBounds constants.

 The old engine (T / inferSigType and its TupletType machinery : environments, TREC
 seeds, narrowing/widening loops, derefRecCert, inferProjType) lived here until then ;
 it was retired after the facade matched it on the corpus -- 1 359 535 signals, table
 nodes included, zero divergence on the five exact attributes -- with the interval
 domain strictly more precise (see JOURNAL 2026-07-22..25).
 */

//----------------------------------------------------------------------------------------
// The diagnostics (ported verbatim from the old engine).
//----------------------------------------------------------------------------------------

/**
 * Convert a constant signal into a double using its type's bounds.
 * Errors if the signal is not a compile-time numeric constant.
 */
static double constSig2double(Tree sig, Type ty, const interval& bds)
{
    if (ty->variability() != kKonst) {
        tlib::error("ERROR : constSig2double, must a constant numerical expression\n");
    }
    if (bds.lo() != bds.hi()) {
        tlib::error(
            "ERROR : constSig2double, constant value with non-singleton interval, don't know what"
            " to do, please report");
    }
    return bds.lo();
}

/**
 * The soundfile part number must provably lie in [0, MAX_SOUNDFILE_PARTS).
 */
static void waive(const std::string& message)
{
    auto& w = sigs::g.gCertificationWaivers;
    if (std::find(w.begin(), w.end(), message) == w.end()) w.push_back(message);
}

static void checkPartInterval(Tree s, const interval& i)
{
    if (i.isValid() && ((i.lo() < 0) || (i.hi() >= MAX_SOUNDFILE_PARTS)) && sigs::g.gNoCertification) {
        // one warning per interval : the length, rate and buffer of a part, and the successive
        // typings, check the same number
        stringstream warning;
        warning << "WARNING : a soundfile part number in " << i << " is held within interval(0,"
                << MAX_SOUNDFILE_PARTS - 1 << ") (-nocert)" << endl;
        waive(warning.str());
        return;
    }
    if (!i.isValid() || (i.lo() < 0) || (i.hi() >= MAX_SOUNDFILE_PARTS)) {
        stringstream error;
        error << "ERROR : out of range soundfile part number (" << i << " instead of interval(0,"
              << MAX_SOUNDFILE_PARTS - 1 << ")) in expression : " << ppsig(s, MAX_ERROR_SIZE)
              << endl
              << kIntervalRefusalHint;
        tlib::error(error.str());
    }
}

/**
 * Causality of a delay : the delay amount must have provable bounds, and they must
 * be non-negative.
 */
void checkDelayCausality(Tree s1, Tree s2, const interval& i1)
{
    if (!(i1.isValid()) || !(i1.isBounded())) {
        stringstream error, st1, st2;
        // Prepare two separated streams for MAX_ERROR_SIZE model to work properly
        st1 << ppsig(s1, MAX_ERROR_SIZE);
        st2 << ppsig(s2, MAX_ERROR_SIZE);
        error << "ERROR : can't compute the min and max values of : " << st2.str() << endl
              << "        used in delay expression : " << st1.str() << endl
              << "        (probably a recursive signal)" << endl
              << kIntervalRefusalHint;
        tlib::error(error.str());
    } else if (i1.lo() < 0 && sigs::g.gNoCertification && i1.hi() <= double(INT_MAX)) {
        // -nocert : the lower bound may be an approximation of the analysis ; the amount is
        // held at 0 at run time
        stringstream warning, st1, st2;
        st1 << ppsig(s1, MAX_ERROR_SIZE);
        st2 << ppsig(s2, MAX_ERROR_SIZE);
        warning << "WARNING : possible negative values of : " << st2.str() << endl
                << "        used in delay expression : " << st1.str() << endl
                << "        " << i1 << ", held at 0 (-nocert)" << endl;
        waive(warning.str());
    } else if (i1.lo() < 0) {
        stringstream error, st1, st2;
        // Prepare two separated streams for MAX_ERROR_SIZE model to work properly
        st1 << ppsig(s1, MAX_ERROR_SIZE);
        st2 << ppsig(s2, MAX_ERROR_SIZE);
        error << "ERROR : possible negative values of : " << st2.str() << endl
              << "        used in delay expression : " << st1.str() << endl
              << "        " << i1 << endl
              << kIntervalRefusalHint;
        tlib::error(error.str());
    } else if (i1.hi() > double(INT_MAX)) {
        stringstream error, st1, st2;
        // Prepare two separated streams for MAX_ERROR_SIZE model to work properly
        st1 << ppsig(s1, MAX_ERROR_SIZE);
        st2 << ppsig(s2, MAX_ERROR_SIZE);
        error << "ERROR : possible values beyond the int range of : " << st2.str() << endl
              << "        used in delay expression : " << st1.str() << endl
              << "        " << i1 << endl
              << kIntervalRefusalHint;
        tlib::error(error.str());
    }
}

/**
 * The checks the old engine raised during inference, applied per signal node. A typing that
 * defers the intervals runs on an intermediate form (-lcc), before the passes that bound the
 * conversions to integers : a delay amount that it cannot bound is left to the final typing,
 * whose intervals decide ; a bounded amount that may be negative is refused there already.
 */
static void checkSignal(Tree t, TypeSolver& solver, bool intervals)
{
    Tree s1, s2, s3, s4, sf, part, x, y, z, u, min, max, cur;

    if (isSigDelay(t, s1, s2)) {
        if (sigs::g.gCausality) {
            const interval i = solver.interval(s2);
            if (intervals || (i.isValid() && i.isBounded())) {
                checkDelayCausality(s1, s2, i);
            }
        }
    } else if (isSigPrefix(t, s1, s2)) {
        checkInit(solver.type(s1));  // the initial value must be known at init time
    } else if (isSigSoundfileLength(t, sf, part) || isSigSoundfileRate(t, sf, part)) {
        checkPartInterval(t, solver.interval(part));
    } else if (isSigSoundfileBuffer(t, sf, x, part, z)) {
        checkPartInterval(t, solver.interval(part));
    } else if (isSigWRTbl(t, s1, s2, s3, s4)) {
        checkInt(checkInit(solver.type(s1)));  // size : an integer known at init time
        checkInit(solver.type(s2));            // generator : computable at init time
    } else if (isSigDocConstantTbl(t, x, y) || isSigDocWriteTbl(t, x, y, z, u)) {
        checkKonst(checkInt(checkInit(solver.type(x))));  // size : an integer constant
    } else if (isSigAssertBounds(t, min, max, cur)) {
        constSig2double(min, solver.type(min), solver.interval(min));  // both bounds must be
        constSig2double(max, solver.type(max), solver.interval(max));  // numeric constants
    }
}

//----------------------------------------------------------------------------------------
// The annotation walk.
//----------------------------------------------------------------------------------------

/**
 * Fully annotate every subtree of term with type information.
 * @param sig the signal term tree to annotate
 * @param causality when true check causality issues
 * @param intervals when false, the types carry a deferred interval, read by sigInterval
 */

// Every signal node reachable from sig, crossing rec bodies, in the order of the
// annotation walk ; structure (list spines, labels, rec nodes) is traversed only.
template <typename F>
static void walkSignals(Tree sig, const TypeSolver& solver, F visit)
{
    std::unordered_set<Tree> visited;
    std::vector<Tree>        work{sig};
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!visited.insert(t).second) continue;

        Tree var, body;
        if (isRec(t, var, body)) {
            // the definitions hang off a property, not a branch : cross explicitly
            if (body) work.push_back(body);
            continue;
        }
        for (int i = 0; i < t->arity(); i++) {
            work.push_back(t->branch(i));
        }

        if (!solver.isSignal(t)) continue;
        visit(t);
    }
}

// The session of the last typing without intervals : sigInterval computes from it, on
// demand. It is not one of the memoized sessions, which a typing of a subterm clears in
// the middle of a pass.
static std::unique_ptr<TypeSolver> gDeferredSolver;

void typeAnnotation(Tree sig, bool causality, bool intervals)
{
    typeSolverReset();  // rec bodies are mutable properties : solving sessions are
                        // phase-local (see sigtypesolver.cpp)
    sigs::g.gCausality = causality;

    if (!intervals) {
        gDeferredSolver = std::make_unique<TypeSolver>(sig, /*deferIntervals*/ true);
    }
    TypeSolver& solver = intervals ? getTypeSolver(sig) : *gDeferredSolver;

    // Every signal node reachable from sig (crossing rec bodies) receives its
    // assembled type ; structure (list spines, labels, rec nodes) is traversed but
    // never typed -- the facade would refuse anyway. The diagnostics run per node,
    // reading operand types from the solver (children may not be annotated yet :
    // the walk is top-down while the solver is demand-driven).
    walkSignals(sig, solver, [&](Tree t) {
        setSigType(t, solver.type(t));
        checkSignal(t, solver, intervals);
    });
}

void typeCheckDelayCausality(Tree sig)
{
    // the walk of typeAnnotation, in the same order : the same delay is reported first
    TypeSolver solver(sig, /*deferIntervals*/ true);
    walkSignals(sig, solver, [&](Tree t) {
        Tree s1, s2;
        if (isSigDelay(t, s1, s2)) checkDelayCausality(s1, s2, sigInterval(s2));
    });
}

//----------------------------------------------------------------------------------------
// The type slot consumers read.
//----------------------------------------------------------------------------------------

interval sigInterval(Tree sig)
{
    Type ty = getCertifiedSigType(sig);
    if (!ty->hasDeferredInterval()) return ty->getInterval();
    TLIB_ASSERT(gDeferredSolver);
    return gDeferredSolver->interval(sig);
}

void releaseDeferredIntervals()
{
    gDeferredSolver.reset();
}

/**
 * Retrieve the type of sig and check it exists. Produces an
 * error if the signal has no type associated
 * @param sig the signal we want to know the type
 * @return the type of the signal
 */
::Type getCertifiedSigType(Tree sig)
{
    Type ty = getSigType(sig);
    TLIB_ASSERT(ty);
    return ty;
}

/**
 * Set the type annotation of sig
 * @param sig the signal we want to type
 * @param t the type of the signal
 */
void setSigType(Tree sig, Type t)
{
    sig->setType(t);
}

/**
 * Retrieve the type annotation of sig
 * @param sig the signal we want to know the type
 */
Type getSigType(Tree sig)
{
    return (AudioType*)sig->getType();
}

/**
 * Sanity check used by the transformation entry points : every signal of L -- a
 * signal or a LIST of signals -- carries a type annotation.
 */
void certifySignalsTyped(Tree L)
{
    while (isList(L)) {
        getCertifiedSigType(hd(L));
        L = tl(L);
    }
    if (!isNil(L)) {
        getCertifiedSigType(L);
    }
}

/**
 * Variability of a node as the sharing analyses need it. Recursive GROUPS and LISTS
 * have no type (they are structure) : their variability is the join of their
 * elements' -- exactly what the old TupletType aggregated (mergevariability).
 */
int sigVariability(Tree sig)
{
    Tree var, body;
    if (isRec(sig, var, body)) {
        sig = body;  // a group : the join of its definitions
    }
    if (isList(sig) || isNil(sig)) {
        int v = kKonst;
        while (isList(sig)) {
            v |= sigVariability(hd(sig));
            sig = tl(sig);
        }
        return v;
    }
    return getCertifiedSigType(sig)->variability();
}
