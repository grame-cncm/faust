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

/*****************************************************************************
    HISTORY
    22/01/05 : corrected bug on bool signals cached in float variables
*****************************************************************************/

#include <algorithm>
#include <cctype>
#include <regex>
#include <math.h>
#include <stdio.h>
#include <climits>
#include <fstream>
#include <functional>
#include <memory>
#include <iostream>
#include <sstream>
#include <set>
#include <vector>

#include "mixForm.hh"
#include "aterm.hh"
#include "cutFlow.hh"
#include "Schedule.hh"
#include "compatibility.hh"
#include "compile.hh"
#include "compile_scal.hh"
#include "exactWeights.hh"
#include "sumLanes.hh"
#include "decisionCone.hh"
#include "shareSums.hh"
#include "irmErrorForm.hh"
#include "irm_weight.hh"
#include "bpf_table.hh"
#include "dlcodegen.hh"
#include "floats.hh"
#include "normalform.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "recursivness.hh"
#include "sharing.hh"
#include "sigDependenciesGraph.hh"
#include "sigNewConstantPropagation.hh"
#include "sigPromotion.hh"
#include "sigRecursiveDependencies.hh"
#include "sigRetiming.hh"
#include "sigToGraph.hh"
#include "sigtypesolver.hh"
#include "computeForm.hh"
#include "computeSignals.hh"
#include "sigprint.hh"
#include "rewrite.hh"
#include "superNodes.hh"
#include "revealIIR.hh"
#include "placeTemps.hh"
#include "reassociate.hh"
#include "nestSums.hh"
#include "revealSum.hh"
#include "descend.hh"
#include "kernelWorkVec.hh"
#include "xtended.hh"
#include "groupPlan.hh"
#include "revealMatrix.hh"
#include "lowerSums.hh"
#include "sigtype.hh"
#include "timing.hh"
#include "xtendedCodegen.hh"
#include "fft_code.hh"
#include "spectral_code.hh"
#include "spectral_schedule.hh"
#include "global.hh"

#undef TRACE

// Old delays are supposed to work while new delays are in progress
#define OLDDELAY 0

using namespace std;

/**
 * A real constant as C++ source. T() spells the finite values ; the
 * non-finite ones have no literal (T() would print "inf.0") and take the
 * <cmath> macros, sign kept.
 */
/**
 * Int32 add, sub and mul must wrap in two's complement (the integer noise
 * LCG relies on it) but signed overflow is undefined in C++, and clang -O2
 * exploits it ; where the exact result may leave Int32 (binOpWraps,
 * sumLayout.hh) they render as the faust_wrap_* helpers the class header
 * defines, the same three the cpp backend emits. Other operations, and
 * every real operation, keep the infix rendering.
 */
static const char* wrapHelper(int opcode)
{
    switch (opcode) {
        case kAdd:
            return "faust_wrap_add";
        case kSub:
            return "faust_wrap_sub";
        case kMul:
            return "faust_wrap_mul";
        case kLsh:
            return "faust_wrap_shl";
        case kARsh:
            return "faust_wrap_shr";
        case kLRsh:
            return "faust_wrap_ushr";
        default:
            return nullptr;
    }
}

// A real constant as a literal. The test is on the value in the precision of the program: a
// double beyond the float range (1e38 * 10, folded in double) is an infinity in single
// precision, which T() would print as "inf.0f"
static string realLiteral(double r)
{
    double v = (gGlobal->gFloatSize == 1) ? double(float(r)) : r;
    if (std::isnan(v)) {
        return "NAN";
    }
    if (std::isinf(v)) {
        return (v < 0) ? "-INFINITY" : "INFINITY";
    }
    return T(r);
}


static void callWithLargeStack(std::function<void()>& function)
{
    auto trampoline = [](void* opaque) -> void* {
        (*static_cast<std::function<void()>*>(opaque))();
        return nullptr;
    };
    callFunWithStackSize(trampoline, &function, size_t(2048) << 20);
}


/**
 * The compilation-order strategy (-ss <n>, --scheduling-strategy; formerly the
 * FAUST_OCPP_SCHEDULE environment variable): 0 = df (the default, deep-first),
 * 1 = bf (breadth-first levels), 2 = sp (special), 3 = rb (reverse
 * breadth-first, and the fallback for any other value, as in the FIR branch),
 * 4 = dfcycles / 5 = bfcycles (DAG of cycles, then deep-first inside),
 * 6 = mc (the model-constrained list scheduler of the -ls engine, ported to
 * the DirectedGraph library: width and register budget from -ls-U / -ls-R).
 * All are dependencies-first, so the generated code is a reordering of the
 * same statements -- semantics unchanged, performance to be measured.
 * Numbering 0-3 matches master-dev-ocpp-od-fir-2-FIR20 for cross-branch
 * comparability.
 */
static long ocppTreeShape(const Tree& t)
{
    Sym s;
    if (isSym(t->node(), &s)) {
        return (long)(size_t)s;
    }
    return 1;  // numeric leaves share one shape
}

// ---- the SHAPE of an expression: the computation with the data forgotten.
// shape(op(a, b)) = op(shape(a), shape(b)) ; data leaves (numbers, inputs)
// become typed holes ; children that are themselves SCHEDULED nodes (the
// truncation boundary: they will be emitted as their own statements) become
// reference holes. Two statements are isomorphic -- SLP-packable -- iff
// their shapes are the SAME TREE, and shapes being hash-consed trees, that
// comparison is pointer identity. Constant delay amounts become holes too:
// offsets are forgotten by the same generic rule. Cycles (rec bodies not on
// the boundary) are cut by an on-stack guard.
static Tree ocppShape(Tree t, const std::set<Tree, treeorder>& inG,
                      std::map<Tree, Tree, treeorder>& memo, std::set<Tree, treeorder>& onstack)
{
    auto it = memo.find(t);
    if (it != memo.end()) {
        return it->second;
    }
    Tree r;
    if (!isSym(t->node())) {
        // a number: a typed hole
        r = tree(symbol(t->node().type() == kIntNode ? "SHAPE_HOLE_I" : "SHAPE_HOLE_F"));
    } else if (onstack.count(t)) {
        r = tree(symbol("SHAPE_HOLE_CYCLE"));
    } else {
        int i;
        if (isSigInput(t, &i)) {
            r = tree(symbol("SHAPE_HOLE_IN"));  // which input: forgotten
        } else {
            onstack.insert(t);
            // operation SELECTORS are part of the computation, not data:
            // the binop opcode (branch 0) stays literal in the shape --
            // mul and add must not share a shape (SLP packs same opcodes)
            int  selKeep = -1;
            {
                int  op;
                Tree x, y;
                if (isSigBinOp(t, &op, x, y)) {
                    selKeep = 0;
                }
            }
            std::vector<Tree> br;
            for (int k = 0; k < t->arity(); k++) {
                Tree c = t->branch(k);
                if (k == selKeep) {
                    br.push_back(c);  // literal selector
                } else if (inG.count(c) && !(c == t)) {
                    br.push_back(tree(symbol("SHAPE_HOLE_REF")));
                } else {
                    br.push_back(ocppShape(c, inG, memo, onstack));
                }
            }
            r = tree(t->node(), br);
            onstack.erase(t);
        }
    }
    memo[t] = r;
    return r;
}



// the shape functor for a given graph: boundary = the graph's node set
static std::function<long(const Tree&)> ocppShapeFunctor(const digraph<Tree>& G)
{
    auto inG  = std::make_shared<std::set<Tree, treeorder>>(G.nodes().begin(), G.nodes().end());
    auto memo = std::make_shared<std::map<Tree, Tree, treeorder>>();
    return [inG, memo](const Tree& t) -> long {
        std::set<Tree, treeorder> onstack;
        // the colour is the shape tree's SERIAL, never its address : the
        // schedulers key their shape classes by this value and break
        // frequency ties in key order -- an address made -ss 8 differ from
        // one run of the same binary to the next (ASLR)
        return long(ocppShape(t, *inG, *memo, onstack)->serial());
    };
}

static schedule<Tree> ocppScheduleRaw(const digraph<Tree>& G)
{
    switch (gGlobal->gSchedulingStrategy) {
        case 0:
            return dfschedule(G);
        case 1:
            return bfschedule(G);
        case 2:
            return spschedule(G);
        case 4:
            return dfcyclesschedule(G);
        case 5:
            return bfcyclesschedule(G);
        case 6:
            return mcschedule(G, gGlobal->gLSRegisters, gGlobal->gLSWidth);
        case 8:
            // shape-ALIGNED order (Yann's alignment step) : shapes as
            // colors, grouped in monochromatic ranks -- the banks
            return alignschedule(G, ocppShapeFunctor(G));
        case 7:
            // compositional v5: csschedule DIRECTLY at Tree grain -- its
            // dominator association, batched round-robin of independent
            // siblings (the tiling that reaches the certified optimum on
            // large(16,6,R4)) and shape-armed DP merges all operate at the
            // statement level the SLP vectorizer sees. Cycle back-edges are
            // ignored by its structures exactly as dfschedule ignores them.
            return csschedule(G, gGlobal->gLSRegisters, gGlobal->gLSWidth,
                              ocppShapeFunctor(G));
        case 9:
            // bank-compositional hybrid : composition under constraint on
            // a previously shape-ALIGNED dag -- banks (capped monochromatic
            // antichains) become the atoms csschedule places. Singleton
            // shapes degenerate into plain cs (deep recurrences keep their
            // locality) ; repeated shapes can no longer be dispersed.
            {
                unsigned int bc = 0;
                int sc = 0;
                return bankschedule(G, gGlobal->gLSRegisters, gGlobal->gLSWidth,
                                    ocppShapeFunctor(G), bc, sc,
                                    false);
            }
        case 11:
        case 12:
            // CSSCHEDULE v3 (spec faust-migration/CSSCHEDULE.md) :
            // dominator blocks, K-wide frontiers, Pareto-beam grid
            // combination under (R,U), ASAP closure as the only R
            // certificate. The best trace is emitted even when no
            // candidate closes under R -- hard R is a certificate, not a
            // validity condition. K = 4 (the frontier width).
            // 11 = depth-first spine, 12 = breadth-first spine (wide,
            // parallel -- fdnRev and paradigma clientele).
            {
                unsigned int k2 = 4;
                long b2 = 1000000;  // global cell budget
                bool bfsp = (gGlobal->gSchedulingStrategy == 12);
                bool           feas = true;
                cs2stats       st;
                schedule<Tree> S2   = csschedule2(G, gGlobal->gLSRegisters, gGlobal->gLSWidth,
                                                  k2, &feas, b2, &st, bfsp);
                return S2;
            }
        default:
            return rbschedule(G);
    }
}

// memory classification at Tree grain : a delayed read (dmin >= 1) is a
// buffer load, an input is a stream load ; writes folded into their
// producer (v1). Shared by the quality print and the emitted comment.
static bool ocppIsMemNode(const Tree& t)
{
    Tree x, y;
    int  i;
    if (isSigInput(t, &i)) {
        return true;
    }
    if (isSigDelay(t, x, y)) {
        interval I = getCertifiedSigType(y)->getInterval();
        return int(I.lo()) >= 1;
    }
    return false;
}

// the scheduled order of the immediate graph, under the chosen strategy
static schedule<Tree> ocppSchedule(const digraph<Tree>& G)
{
    schedule<Tree> S = ocppScheduleRaw(G);
    return S;
}

static Klass* signal2klass(Klass* parent, const string& name, Tree sig)
{
    Type t = getCertifiedSigType(sig);  //, NULLENV);
    if (t->nature() == kInt) {
        ScalarCompiler C(new SigIntGenKlass(parent, name));
        C.compileSingleSignal(sig);
        return C.getClass();

    } else {
        ScalarCompiler C(new SigFloatGenKlass(parent, name));
        C.compileSingleSignal(sig);
        return C.getClass();
    }
}

/*****************************************************************************
 getFreshID
 *****************************************************************************/

map<string, int> ScalarCompiler::fIDCounters;

string ScalarCompiler::getFreshID(const string& prefix)
{
    if (fIDCounters.find(prefix) == fIDCounters.end()) {
        fIDCounters[prefix] = 0;
    }
    int n               = fIDCounters[prefix];
    fIDCounters[prefix] = n + 1;
    return subst("$0$1", prefix, T(n));
}

/*****************************************************************************
 delay floor (-mindelay, experimental)
 *****************************************************************************/

/**
 * Semantic delay floor: rewrite sigDelay(x, y) into sigDelay(x, max(y, K))
 * for LARGE VARIABLE delays -- certified dmin < K and dmax >= 32*K (the
 * excursion threshold: a multi-second echo is floored, a flanger or a
 * variable-pitch string is not). The max is REAL, emitted code included:
 * the interval system then certifies dmin >= K by itself, and when
 * K >= gVecSize the d < N freedom cuts the feedback cycles that go through
 * these delays -- no special case anywhere downstream, the proof travels
 * through the types. Opt-in: settings below K no longer reach them.
 * Trees are rebuilt, so every annotation must be redone by the caller.
 */
static Tree applyDelayFloor(Tree L, int K)
{
    const int excursion = 32 * K;
    return treeRewrite(L, [K, excursion](Tree t) -> Tree {
        Tree clk, x, y;
        int  d;
        if (isSigDelay(t, clk, x, y) && !isSigInt(y, &d)) {
            ::Type ty = getSigType(y);  // null-safe: renamed-rec subtrees are untyped
            if (ty) {
                interval I = ty->getInterval();
                if ((int)I.lo() < K && (int)I.hi() >= excursion) {
                    return sigDelay(clk, x, sigMax(y, sigInt(K)));
                }
            }
        }
        return t;
    });
}

/*****************************************************************************
 prepare
 *****************************************************************************/

static bool isConditionBoundary(Tree t);  // defined with the lazy-select machinery below

/**
 * -gatequiv (spec LA-PAIRE-CANONIQUE) : c*y (c boolean) and
 * select2(c,0,y) are two SPELLINGS of the gated signal -- worth y when
 * c, 0 otherwise. What is compiled is the meaning, not the spelling :
 * the weight of the EXCLUSIVE STATELESS CROWN of y picks the form. Fat
 * crown (> tau) : the select2 spelling, whose sides the lazy emission
 * may guard. Thin crown : the multiplicative spelling -- branch-free,
 * it melts into the arithmetic stream and vectorizes. One shared tau :
 * confluence, no ping-pong, one pass.
 */
static bool gatequivBool(Tree c)
{
    int  op, i;
    Tree x, y;
    if (isSigBinOp(c, &op, x, y)) {
        if (isBoolOpcode(op)) {
            return true;  // comparisons are 0/1 by construction
        }
        if (op == kAND || op == kOR) {
            return gatequivBool(x) && gatequivBool(y);
        }
        return false;
    }
    if (isSigIntCast(c, x) || isSigFloatCast(c, x)) {
        // casts preserve 0/1 -- the multiplicative spelling wraps its
        // boolean in a float cast (float(check == 0))
        return gatequivBool(x);
    }
    if (isSigInt(c, &i)) {
        return i == 0 || i == 1;
    }
    return false;
}

static Tree gatequivNormalize(Tree L)
{
    // ---- shared helpers ------------------------------------------------
    // consumer lists over a tree (rec bodies descended explicitly --
    // letrec does not expose its definitions through arity)
    auto buildConsumers = [](Tree root) {
        std::map<Tree, std::vector<Tree>> consumers;
        std::set<Tree>                    seen;
        std::function<void(Tree)>         walk = [&](Tree t) {
            if (!seen.insert(t).second) {
                return;
            }
            Tree var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    consumers[body].push_back(t);
                    walk(body);
                }
                return;
            }
            for (int k = 0; k < t->arity(); k++) {
                consumers[t->branch(k)].push_back(t);
                walk(t->branch(k));
            }
        };
        walk(root);
        return consumers;
    };

    // the INTERNAL gate node -- introduced in phase 1, eliminated in
    // phase 3, never escapes the pass (asserted). Its symbol is made again in each tlib
    // session : a symbol dies with cleanup(), and libfaust compiles several times per process.
    static Sym         GQGATE    = nullptr;
    static std::size_t gqSession = 0;
    if (GQGATE == nullptr || gqSession != CTree::session()) {
        GQGATE    = symbol("GateQuivInternal");
        gqSession = CTree::session();
    }
    auto gate   = [](Tree c, Tree y) { return tree(GQGATE, c, y); };
    auto isGate = [](Tree t, Tree& c, Tree& y) { return isTree(t, GQGATE, c, y); };

    auto stripCasts = [](Tree c) {
        Tree x;
        while (isSigIntCast(c, x) || isSigFloatCast(c, x)) {
            c = x;
        }
        return c;
    };
    auto isZeroNum = [](Tree t) {
        int    i;
        double r;
        return (isSigInt(t, &i) && i == 0) || (isSigReal(t, &r) && r == 0.0);
    };
    auto isOneNum = [](Tree t) {
        int    i;
        double r;
        return (isSigInt(t, &i) && i == 1) || (isSigReal(t, &r) && r == 1.0);
    };

    // exclusive stateless crown weight of y under the gating site (the
    // consumers map must match the tree being weighed)
    auto crownWeight = [&](Tree y, Tree site,
                           std::map<Tree, std::vector<Tree>>& consumers) -> int {
        std::set<Tree>            cone;
        std::function<void(Tree)> collect = [&](Tree t) {
            if (cone.count(t)) {
                return;
            }
            Tree tb, ix;
            if (isSigRDTbl(t, tb, ix)) {
                cone.insert(t);
                collect(ix);
                return;
            }
            if (isConditionBoundary(t)) {
                return;
            }
            cone.insert(t);
            for (int k = 0; k < t->arity(); k++) {
                collect(t->branch(k));
            }
        };
        collect(y);
        bool moved = true;
        while (moved) {
            moved = false;
            std::vector<Tree> out;
            for (Tree t : cone) {
                if (t == y) {
                    continue;
                }
                for (Tree pc : consumers[t]) {
                    if (pc != site && cone.count(pc) == 0) {
                        out.push_back(t);
                        break;
                    }
                }
            }
            for (Tree t : out) {
                cone.erase(t);
                moved = true;
            }
        }
        int w = 0;
        for (Tree t : cone) {
            int  op2;
            Tree a2, b2, s2, tb2, ix2;
            if (isSigBinOp(t, &op2, a2, b2) || isSigIntCast(t, a2) || isSigFloatCast(t, a2) ||
                isSigBitCast(t, a2) || isSigSelect2(t, s2, a2, b2) || isSigRDTbl(t, tb2, ix2) ||
                (sigXtendedData(t) != nullptr)) {
                w++;
            }
        }
        return w;
    };

    // ---- phase 1 : TRANSLATION into the object -------------------------
    // both spellings (and the mirror) become gate(c, y) ; c stripped of
    // its wrapping casts (the multiplicative spelling wraps its boolean
    // in float())
    {
        std::unordered_map<Tree, Tree>  memo;
        std::function<Tree(Tree, Tree)> t1 = [&](Tree orig, Tree rebuilt) -> Tree {
            int  op;
            Tree a, b, sel, x, y;
            if (isSigBinOp(orig, &op, a, b) && op == kMul) {
                int  op2;
                Tree ra, rb;
                isSigBinOp(rebuilt, &op2, ra, rb);
                if (gatequivBool(a)) {
                    return gate(stripCasts(ra), rb);
                }
                if (gatequivBool(b)) {
                    return gate(stripCasts(rb), ra);
                }
            }
            if (isSigSelect2(orig, sel, x, y) && gatequivBool(sel)) {
                Tree rs, rx, ry;
                isSigSelect2(rebuilt, rs, rx, ry);
                if (isZeroNum(x)) {
                    return gate(stripCasts(rs), ry);  // select2(c, 0, y) : y when c
                }
                if (isZeroNum(y)) {
                    // mirror : select2(c, x, 0) = x when NOT c
                    return gate(sigBinOp(kEQ, stripCasts(rs), sigInt(0)), rx);
                }
            }
            return rebuilt;
        };
        L = treeRewritePaired(L, t1, memo);
    }

    // ---- phase 2 : NORMALIZATION, growth-oriented ----------------------
    // the algebra never shrinks a gate : conjunction of nested gates,
    // fusion of same-condition sisters under sums, absorption of
    // NUMERIC factors (general pure-exclusive absorption : v2)
    {
        std::unordered_map<Tree, Tree>  memo;
        std::function<Tree(Tree, Tree)> t2 = [&](Tree orig, Tree rebuilt) -> Tree {
            Tree c, y, d, z, a, b;
            if (isGate(rebuilt, c, y)) {
                if (isOneNum(c)) {
                    return y;
                }
                if (isZeroNum(c)) {
                    return sigInt(0);
                }
                if (isGate(y, d, z)) {
                    return gate(sigBinOp(kAND, c, d), z);
                }
            }
            int op;
            if (isSigBinOp(rebuilt, &op, a, b)) {
                Tree c1, y1, c2, y2;
                if (op == kAdd && isGate(a, c1, y1) && isGate(b, c2, y2) && c1 == c2) {
                    return gate(c1, sigBinOp(kAdd, y1, y2));  // sister fusion
                }
                if (op == kMul) {
                    if (isNum(a) && isGate(b, c1, y1)) {
                        return gate(c1, sigBinOp(kMul, a, y1));  // absorption
                    }
                    if (isNum(b) && isGate(a, c1, y1)) {
                        return gate(c1, sigBinOp(kMul, y1, b));
                    }
                }
            }
            return rebuilt;
        };
        L = treeRewritePaired(L, t2, memo);
    }

    // ---- phase 3 : SPELLING by crown weight, AFTER fusion --------------
    const int tau = 12;
    {
        auto consumers = buildConsumers(L);
        std::unordered_map<Tree, Tree>  memo;
        std::function<Tree(Tree, Tree)> t3 = [&](Tree orig, Tree rebuilt) -> Tree {
            Tree c, y;
            if (isGate(rebuilt, c, y)) {
                Tree co, yo;
                // weigh on the ORIGINAL tree (the consumers map's world) ;
                // fall back to the rebuilt one for gates born in phase 2
                Tree wy = isGate(orig, co, yo) ? yo : y;
                Tree ws = isGate(orig, co, yo) ? orig : rebuilt;
                if (crownWeight(wy, ws, consumers) > tau) {
                    return sigSelect2(c, sigInt(0), y);
                }
                return sigBinOp(kMul, c, y);
            }
            return rebuilt;
        };
        L = treeRewritePaired(L, t3, memo);
    }

    // ---- the object never escapes --------------------------------------
    {
        std::set<Tree>            seen;
        std::function<void(Tree)> check = [&](Tree t) {
            if (!seen.insert(t).second) {
                return;
            }
            Tree c, y, var, body;
            if (isTree(t, GQGATE, c, y)) {
                faustexception("gatequiv : internal gate node escaped the pass\n");
            }
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    check(body);
                }
                return;
            }
            for (int k = 0; k < t->arity(); k++) {
                check(t->branch(k));
            }
        };
        check(L);
    }
    return L;
}

Tree ScalarCompiler::prepare(Tree LS)
{
    startTiming("prepare");
    Tree L1 = simplifyToNormalForm(LS);

    // -norm prints the certified program, typed below ; a program refused before is
    // printed in its normal form
    if (gGlobal->gDumpNorm == 0) {
        try {
            typeAnnotation(L1, true);
        } catch (faustexception&) {
            dumpEquations(L1);
        }
    }
    // a program with clock regions : the views that the delay lines need (zones.hh)
    const bool regions = hasClockRegion(L1);
    // Under FAUST_OPT=FAUST_CLOCK_STAGES the clock rules are checked after each pass of the
    // preparation, as they are after each pass of the normal form : the first pass that does
    // not keep an operation on the clock of its region is named.
    const bool stages = regions && global::isOpt("FAUST_CLOCK_STAGES");
    auto       stage  = [stages](Tree L, const char* pass) {
        if (stages) {
            checkViews(L, string("after the pass ") + pass + " of the code generator");
        }
    };
    // No more table privatisation
    Tree L2 = newConstantPropagation(L1);
    if (regions) {
        // (after the propagation of the constants, that takes the view of a constant for the
        // constant itself : 1' in a region is the constant delayed on the clock of the region)
        typeAnnotation(L2, true);
        L2 = settleExits(L2);
        L2 = insertViews(L2);
        typeAnnotation(L2, true);
        stage(L2, "insertViews");
    }


    // enable/control escape hatch for the standalone -lsum path : the sum
    // restructuring interacts with the enable cut (osc_enable : a disabled
    // branch leaked its last value instead of 0). enable/control are slated
    // for removal -- no investment ; the option simply steps aside.
    auto hasEnableControl = [](Tree sigs) -> bool {
        std::set<Tree>            seen;
        bool                      found = false;
        std::function<void(Tree)> walk = [&](Tree t) {
            if (found || !seen.insert(t).second) {
                return;
            }
            Tree x, y, var, body;
            if (isSigEnable(t, x, y) || isSigControl(t, x, y)) {
                found = true;
                return;
            }
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    walk(body);
                }
                return;
            }
            for (int k = 0; k < t->arity(); k++) {
                walk(t->branch(k));
            }
        };
        walk(sigs);
        return found;
    };
    if (gGlobal->optionApplies(global::ScopedOption::kLowerSums) && !hasEnableControl(L2)) {
        // -lsum : the n-ary sums of revealSum become binary adds whose
        // shared pairs and canonical prefixes rebuild the structural
        // sharing the flattening destroyed (fdnRev : 823 -> 3056 additions
        // without it). The recursions are as deep as the signal graph :
        // dedicated big-stack thread, joined immediately.
        std::function<void()> lsOnly = [&]() {
            startTiming("Sum revealer (lsum standalone)");
            L2 = revealSum(L2);
            endTiming("Sum revealer (lsum standalone)");
            startTiming("Sum lowering");
            std::set<Tree> keepRows;
            if (gGlobal->optionApplies(global::ScopedOption::kMatrixRows)) {
                // matrix rows stay n-ary through the lowering : the -ls
                // row-op regime consumes them whole (spec LA-FORME-MATRICE)
                for (auto& [row, id] : revealMatrix(L2).rowOf) {
                    keepRows.insert(row);
                }
            }
            L2 = lowerSums(L2, keepRows.empty() ? nullptr : &keepRows);
            endTiming("Sum lowering");
        };
        callWithLargeStack(lsOnly);
        stage(L2, "lowerSums");
    }
    if (gGlobal->optionApplies(global::ScopedOption::kGateEquiv)) {
        // spec LA-PAIRE-CANONIQUE : the canonical form of the gated
        // signal, by exclusive stateless crown weight. Own big-stack
        // thread : the crown and consumer walks are as deep as the
        // signal graph.
        std::function<void()> gq = [&]() {
            startTiming("gatequiv");
            L2 = gatequivNormalize(L2);
            endTiming("gatequiv");
        };
        callWithLargeStack(gq);
        stage(L2, "gatequivNormalize");
    }

    startTiming("conditionAnnotation");
    conditionAnnotation(L2);
    endTiming("conditionAnnotation");

    startTiming("recursivnessAnnotation");
    recursivnessAnnotation(L2);  // Annotate L2 with recursivness information
    endTiming("recursivnessAnnotation");

    // Both emitters carry the harvested tail : the classic one captures
    // at the end of its loop body, the split one reads the last element
    // of each capture's vector once per chunk (a split emission that
    // dropped the tail was the FFT "miracle" of the August campaigns : a
    // display-only FFT that was no longer computed).
    {
        // spec SIGNAUX-ATTACHES (default since 2026-08-17) : harvest D,
        // dissolve attach and bargraph decorations from the audio path,
        // BEFORE typing (the rebuild creates new trees).
        startTiming("display harvest");
        L2 = harvestDisplay(L2);
        stage(L2, "harvestDisplay");
        endTiming("display harvest");
        // the harvest rebuilds the trees : every annotation the emitters
        // read must be recomputed on the new world -- INCLUDING the
        // condition property, CLEARED first : conditionAnnotation MERGES
        // (_OR_), so a plain re-run keeps the stale atoms alive. Stale
        // atoms reference the pre-harvest trees : their cones are not in
        // the schedule, and their delayed reads name writers nobody ever
        // compiles (the gate_compressor phantom -- a second, undeclared
        // copy of the whole gate machinery).
        fConditionProperty.clear();
        conditionAnnotation(programRoots(L2));
        recursivnessAnnotation(L2);
    }
    if (gGlobal->gDumpNorm == 0) {
        dumpEquations(L2);  // -norm : the program the certified typing bounds
    }
    startTiming("L2 typeAnnotation");
    typeAnnotation(L2, true);  // Annotate L2 with type information and check causality
    endTiming("L2 typeAnnotation");
    checkCertificates();  // a program bounded for less than 10 seconds is refused
    checkLightTypes(L2);  // FAUST_CHECK_LIGHT_TYPES : the light typing against the certified one
    // the display cones need every annotation the emitters and the rewrites read
    const bool display        = fDisplayList != nullptr && isList(fDisplayList);
    auto       annotateDisplay = [&]() {
        if (display) {
            recursivnessAnnotation(fDisplayList);
            typeAnnotation(fDisplayList, false);
        }
    };
    annotateDisplay();
    // an integer remainder that may stop, a signal never valid : the bargraphs computed
    // once per block included
    checkValidity(programRoots(L2));

    if (gGlobal->optionApplies(global::ScopedOption::kMinDelay)) {
        // semantic delay floor: needs the intervals just computed, rebuilds
        // trees, so the annotations are redone in the same order as above
        L2 = rewriteProgram(L2, [](Tree L) { return applyDelayFloor(L, gGlobal->gMinDelay); });
        stage(L2, "applyDelayFloor");
        conditionAnnotation(programRoots(L2));
        recursivnessAnnotation(L2);
        typeAnnotation(L2, true);
        annotateDisplay();
    }

    if (gGlobal->optionApplies(global::ScopedOption::kReassoc)) {
        // -reassoc : late state-join (see reassociate.cpp) -- BEFORE the
        // staging pass, so barriers see the final tree shapes
        startTiming("reassociate");
        L2 = rewriteProgram(L2, [](Tree L) { return reassociate(L); });
        stage(L2, "reassociate");
        endTiming("reassociate");
        conditionAnnotation(programRoots(L2));
        recursivnessAnnotation(L2);
        typeAnnotation(L2, true);
        annotateDisplay();
    }

    if (gGlobal->optionApplies(global::ScopedOption::kTemps)) {
        // -temp <K> : the staging transformation -- deep single-use
        // expressions gain a sigTemp barrier (K=1 : every operation, the
        // SSA form). Placed AFTER the normal form (temp is opaque to the
        // rewrite rules) and BEFORE sharing/occurrences, which count the
        // barriers like any node. Annotations are redone : the placement
        // rebuilds trees.
        startTiming("placeTemps");
        L2 = rewriteProgram(L2, [](Tree L) { return placeTemps(L, gGlobal->gTempOps); });
        stage(L2, "placeTemps");
        endTiming("placeTemps");
        conditionAnnotation(programRoots(L2));
        recursivnessAnnotation(L2);
        typeAnnotation(L2, true);
        annotateDisplay();
    }

    if (display) {
        // the contexts of the final program : after every rewrite
        computeDisplayFrontier(L2);
    }

    // -lazyselect : the synthesized condition atoms (sel==0, sel!=0) are
    // compiled like any signal by the guarded statements -- they need
    // sharing counts and occurrence marks. Both analyses run ONCE on an
    // extended root list (mark() regenerates its property key, a second
    // call would lose the first).
    Tree Lx = L2;
    for (Tree sd : fDisplayStateful) {
        // spec SIGNAUX-ATTACHES : S compiles at audio rate -- same
        // extended-root pattern as the lazy-select condition atoms
        Lx = cons(sd, Lx);
    }
    if (fDisplayList != nullptr) {
        // the display list itself joins the sharing/occurrence roots :
        // the marks compile nothing (the schedule does), but the tail
        // emitter's CS() on slow and constant nodes reads them
        // (generateNumber consults getMaxDelay -- null without a mark)
        for (Tree l = fDisplayList; isList(l); l = tl(l)) {
            Tree path, mn, mx, x;
            if (isSigVBargraph(hd(l), path, mn, mx, x) ||
                isSigHBargraph(hd(l), path, mn, mx, x)) {
                Lx = cons(hd(l), Lx);  // widget items : declaration-only, no marks needed
            }
        }
    }
    if (!fDisplayStateful.empty() || fDisplayList != nullptr) {
        recursivnessAnnotation(Lx);
        typeAnnotation(Lx, false);
    }
    if (gGlobal->optionApplies(global::ScopedOption::kSelectN)) {
        // spec LE-SELECTN : the multiplex atoms must be compilable even
        // when the 4-atom cliff collapsed a branch's condition to nil
        // (the property then no longer carries them, but the emission
        // still guards its assignments with them). They join the
        // sharing/occurrence roots directly from the side table ; the
        // gLazySelect block below runs the annotations on the final Lx.
        for (const auto& e : fSelectNInfo) {
            Lx = cons(e.second.selEff, Lx);
            for (const auto& lf : e.second.leaves) {
                for (Tree a : lf.atoms) {
                    Lx = cons(a, Lx);
                }
            }
        }
    }
    if (gGlobal->optionApplies(global::ScopedOption::kLazySelect)) {
        std::set<Tree, treeorder> atoms;
        for (const auto& pc : fConditionProperty) {
            for (Tree cc = pc.second; cc && isList(cc); cc = tl(cc)) {
                for (Tree at = hd(cc); at && isList(at); at = tl(at)) {
                    atoms.insert(hd(at));
                }
            }
        }
        for (Tree a : atoms) {
            Lx = cons(a, Lx);
        }
        // the atoms are compiled : they need every annotation the emitter
        // reads -- types, recursivness (memoized for the L2 part)
        recursivnessAnnotation(Lx);
        typeAnnotation(Lx, gGlobal->gLocalCausalityCheck);
    }

    // the computation form : the decisions of the code, taken once on the certified
    // program and on every root the emitter compiles (computeForm.hh), after every
    // typing, then the lowerings that change the rounding, outside the cone of the memory
    // decisions, the long sums in partial sums of contiguous terms (the scheduler emits
    // each term where it is first read, in order) ; the tables keyed by the program's
    // signals follow their translations. The normal form stays for the drawings.
    const Tree N2 = L2;
    {
        startTiming("computationForm");
        // the lowerings run on every root the emitter compiles, L2 and the roots added in
        // front of it (the harvested bargraphs, the stateful displays, the condition atoms) :
        // a computation read only by a display (the spectrum of FFT.dsp) is lowered as the
        // program is. L2 is the tail of Lx, and its image the tail of Lx's image.
        int extra = 0;
        for (Tree t = Lx; t != L2; t = tl(t)) {
            faustassert(isList(t));
            extra++;
        }
        ComputeForm cf(Lx, /*lower*/ true, LaneOrder::kContiguous,
                       /*families*/ gGlobal->optionApplies(global::ScopedOption::kFamilies) && !regions,
                       /*columns*/ gGlobal->optionApplies(global::ScopedOption::kColumnFir));
        if (gGlobal->optionApplies(global::ScopedOption::kColumnFir)) {
            if (!cf.columnFir().report.empty()) {
                fClass->addZone3(subst("// fircol: $0", cf.columnFir().report));
            }
            fColumnFir = cf.columnFirNode();
            if (tvec V; fColumnFir != nullptr && kernelWorkVec(fColumnFir, V)) {
                fColumnX = V[0];
                fColumnCoefs.assign(V.begin() + 1, V.end());
            }
        }
        Lx = cf.program();
        stage(Lx, "ComputeForm");
        L2 = Lx;
        for (int k = 0; k < extra; k++) {
            L2 = tl(L2);
        }
        {
            std::map<Tree, SelectNInfo> sn;
            for (const auto& [k, v] : fSelectNInfo) {
                SelectNInfo w = v;
                w.selEff      = cf.remap(w.selEff);
                for (auto& lf : w.leaves) {
                    lf.branch = cf.remap(lf.branch);
                    for (Tree& a : lf.atoms) {
                        a = cf.remap(a);
                    }
                }
                sn[cf.remap(k)] = w;
            }
            fSelectNInfo = sn;
        }
        fDisplayList = cf.remap(fDisplayList);
        {
            // the conditions are recomputed on the lowered program, never remapped : the
            // lowerings rebuild the sums, and shareSums makes a row a term of another (the
            // sum o3 + o2 + o1 of one select branch becomes a term of the sum
            // o4 + o3 + o2 + o1 of another branch). A remapped condition keeps only the
            // reads of the program before the lowering : the shared sub-sum, guarded by its
            // own branch, was left stale in the branch that now reads it (-lazyselect on
            // ba.selectn of nested sums). Cleared first, conditionAnnotation MERGES ; the
            // SelectN table, remapped above, is kept (no new computeSelectNInfo on the
            // computation form).
            std::set<Tree> rooted;
            for (Tree l = Lx; isList(l); l = tl(l)) {
                rooted.insert(hd(l));
            }
            fConditionProperty.clear();
            for (Tree l = programRoots(L2); isList(l); l = tl(l)) {
                conditionAnnotation(hd(l), gGlobal->nil);
            }
            if (gGlobal->optionApplies(global::ScopedOption::kLazySelect)) {
                // the atoms of the new conditions are compiled : the roots already hold
                // the images of the atoms of the conditions before the lowering
                std::set<Tree, treeorder> atoms;
                for (const auto& pc : fConditionProperty) {
                    for (Tree cc = pc.second; cc && isList(cc); cc = tl(cc)) {
                        for (Tree at = hd(cc); at && isList(at); at = tl(at)) {
                            atoms.insert(hd(at));
                        }
                    }
                }
                Tree added = gGlobal->nil;
                for (Tree a : atoms) {
                    if (rooted.count(a) == 0) {
                        Lx    = cons(a, Lx);
                        added = cons(a, added);
                    }
                }
                if (isList(added)) {
                    recursivnessAnnotation(added);
                    typeAnnotation(added, false);
                }
            }
        }
        {
            std::set<Tree> dp;
            for (Tree t : fDisplayPreserved) {
                dp.insert(cf.remap(t));
            }
            fDisplayPreserved = dp;
        }
        for (Tree& t : fDisplayStateful) {
            t = cf.remap(t);
        }
        for (Tree& t : fDisplayCapturePoints) {
            t = cf.remap(t);
        }
        {
            std::map<Tree, std::string, treeorder> dc;
            for (const auto& [k, v] : fDisplayCaptures) {
                dc[cf.remap(k)] = v;
            }
            fDisplayCaptures = dc;
        }
        {
            std::map<Tree, int, treeorder> du;
            for (const auto& [k, v] : fDisplayUses) {
                du[cf.remap(k)] = v;
            }
            fDisplayUses = du;
        }
        if (display) {
            // the frontier of the final program : the lowerings build nodes of their own in
            // the computations of the displays (a shared sub-sum of FFT.dsp's spectrum),
            // which the remapped frontier does not know ; a stateful root it adds joins
            // the roots of the analyses
            fDisplayUses.clear();
            fDisplayStateful.clear();
            fDisplayCapturePoints.clear();
            computeDisplayFrontier(L2);
            for (Tree sd : fDisplayStateful) {
                bool found = false;
                for (Tree l = Lx; isList(l) && !found; l = tl(l)) {
                    found = hd(l) == sd;
                }
                if (!found) {
                    Lx = cons(sd, Lx);
                }
            }
        }
        recursivnessAnnotation(Lx);
        endTiming("computationForm");
    }

    startTiming("sharingAnalysis");
    sharingAnalysis(Lx, fSharingKey);  // Annotate L2 (+ condition atoms) with sharing count
    endTiming("sharingAnalysis");

    startTiming("occurrences analysis");
    delete fOccMarkup;
    if (gGlobal->optionApplies(global::ScopedOption::kLazySelect)) {
        // REFINED design : conditions must never influence caching. The
        // condition-aware markup (built for enable, whose semantics
        // REQUIRES materialization) forces any node used under two
        // different conditions into a cached statement -- on select
        // cascades this shattered the inline world (vocal : 87 -> 1422
        // statements). Under -lazyselect the markup runs condition-BLIND
        // (df-identical inline/statement partition) ; the conditions,
        // computed separately, only GUARD the statements that exist
        // anyway (getConditionCode at the Statement sites).
        fOccMarkup = new OccMarkup();
    } else {
        fOccMarkup = new OccMarkup(fConditionProperty);
    }
    if (gGlobal->optionApplies(global::ScopedOption::kIIRTransposed)) {
        // Under -ls the election stands down : the split emitter only knows
        // the DIRECT form, whose buffers are sized by the occurrence
        // self-marks the election would have skipped.
        // TOPOLOGY election (one judge for occurrences AND emission) : an
        // order>=2 IIR kernel whose history nobody reads from outside --
        // no sigDelay on it, never the source of a multi-tap FIR -- takes
        // the TRANSPOSED all-pole form (scalar state chain, no delay
        // line). The others keep the direct form ; the campaign of
        // 2026-08-10 showed the transposed form LOSES when the delay
        // line must survive for external readers (modal banks +25..58%)
        // and wins ~20% when it disappears (tester/tester2).
        std::set<Tree>    readers;  // IIRs with an external delayed read
        std::set<Tree>    seen;
        std::vector<Tree> work{Lx};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) {
                continue;
            }
            Tree x, d;
            tvec cs, dd;
            if (isSigDelay(t, x, d) && isSigIIR(x, dd)) {
                readers.insert(x);
            } else if (kernelWorkVec(t, cs) && cs.size() >= 3 && isSigIIR(cs[0], dd)) {
                // kernels read their source at delays 0..n-1
                readers.insert(cs[0]);
            }
            for (int k = 0; k < t->arity(); k++) {
                work.push_back(t->branch(k));
            }
        }
        for (Tree t : seen) {
            if (tvec cs; isSigIIR(t, cs)) {
                int order = 0;
                for (size_t k = 1; k < cs.size(); k++) {
                    if (!isZero(cs[k])) {
                        order = int(k);
                    }
                }
                if (order >= 2 && readers.count(t) == 0) {
                    Tree key = tree(symbol("SIGIIRTRANSPOSED"));
                    Tree one = tree(1);
                    t->setProperty(key, one);
                }
            }
        }
    }
    fOccMarkup->mark(Lx);  // Annotate L2 (+ condition atoms) with occurrences analysis
    fDefinitions.build(Lx);  // the subterms of compound definitions the program holds
    fDefinitions.countReads(fSharingKey);
    endTiming("occurrences analysis");

    // -lazyselect guards the branches themselves (kScopedOptions, global.cpp)
    fSelectGuards.clear();
    if (gGlobal->optionApplies(global::ScopedOption::kGuardedTemps)) {
        startTiming("selectGuards");
        fSelectGuards = selectGuards(Lx);
        endTiming("selectGuards");
    }
    fFamRoot = Lx;  // -fam : the families are planned on every root the emitter compiles


    endTiming("prepare");

    if (gGlobal->gDrawSignals) {
        if (gGlobal->gDrawRetiming) {
            startTiming("retiming");
            Tree L3 = sigRetiming(N2);
            endTiming("retiming");
            startTiming("retimed type annotation");
            typeAnnotation(L3, true);
            endTiming("retimed type annotation");
            ofstream dotfile(subst("$0-rtsig.dot", gGlobal->makeDrawPath()).c_str());
            sigToGraph(L3, dotfile);
        }
        ofstream dotfile(subst("$0-sig.dot", gGlobal->makeDrawPath()).c_str());
        sigToGraph(N2, dotfile);
    }

    return L2;
}

Tree ScalarCompiler::prepare2(Tree L0)
{
    startTiming("ScalarCompiler::prepare2");

    recursivnessAnnotation(L0);        // Annotate L0 with recursivness information
    typeAnnotation(L0, true);          // Annotate L0 with type information
    L0 = ComputeForm(L0).program();    // the decisions of the code (computeForm.hh)
    recursivnessAnnotation(L0);
    sharingAnalysis(L0, fSharingKey);  // annotate L0 with sharing count

    delete fOccMarkup;
    fOccMarkup = new OccMarkup();
    fOccMarkup->mark(L0);  // annotate L0 with occurrences analysis

    endTiming("ScalarCompiler::prepare2");
    return L0;
}

/*****************************************************************************
 Condition annotation due to enabled expressions
 *****************************************************************************/

#if _DNF_
#define CND2CODE dnf2code
#define _OR_ dnfOr
#define _AND_ dnfAnd
#define _CND_ dnfCond
#else
#define CND2CODE cnf2code
#define _OR_ cnfOr
#define _AND_ cnfAnd
#define _CND_ cnfCond
#endif

string ScalarCompiler::dnf2code(Tree cc)
{
    if (cc == gGlobal->nil) {
        return "";
    }
    Tree c1 = hd(cc);
    cc      = tl(cc);
    if (cc == gGlobal->nil) {
        return and2code(c1);
    } else {
        std::string s1 = and2code(c1);
        std::string s2 = dnf2code(cc);
        return subst("($0 || $1)", s1, s2);
    }
}

string ScalarCompiler::and2code(Tree cs)
{
    if (cs == gGlobal->nil) {
        return "";
    }
    Tree c1 = hd(cs);
    cs      = tl(cs);
    if (cs == gGlobal->nil) {
        return CS(c1);
    } else {
        std::string s1 = CS(c1);
        std::string s2 = and2code(cs);
        return subst("($0 && $1)", s1, s2);
    }
}

string ScalarCompiler::cnf2code(Tree cs)
{
    if (cs == gGlobal->nil) {
        return "";
    }
    Tree c1 = hd(cs);
    cs      = tl(cs);
    if (cs == gGlobal->nil) {
        return or2code(c1);
    } else {
        std::string s1 = or2code(c1);
        std::string s2 = cnf2code(cs);
        return subst("(($0) && $1)", s1, s2);
    }
}

string ScalarCompiler::or2code(Tree cs)
{
    if (cs == gGlobal->nil) {
        return "";
    }
    Tree c1 = hd(cs);
    cs      = tl(cs);
    if (cs == gGlobal->nil) {
        return CS(c1);
    } else {
        std::string s1 = CS(c1);
        std::string s2 = or2code(cs);
        return subst("($0 || $1)", s1, s2);
    }
}

// Temporary implementation for test purposes
string ScalarCompiler::getConditionCode(Tree sig)
{
    if (fZones) {
        // in a program with clock regions, a computation is in the block of its zone
        return zonePath(fZones->zoneOf(sig));
    }
    Tree cc = fConditionProperty[sig];
    if ((cc != nullptr) && (cc != gGlobal->nil)) {
        return CND2CODE(cc);
    } else {
        return "";
    }
}

/*****************************************************************************
 The zones of the clock regions (zones.hh)
 *****************************************************************************/

/**
 * The zones of the signals of L, when one of them is executed on another clock than the
 * clock of the samples.
 */
void ScalarCompiler::buildZones(Tree L)
{
    fGuardNames.clear();
    fGuardsDeclared.clear();
    fGuardsEmitted.clear();
    fLoopHeaders.clear();
    fChoiceNames.clear();
    fHeldSelectors.clear();
    fOpenBlocks.clear();
    fBlockStart.clear();
    fBlockPost.clear();
    fIotasAdvanced.clear();
    fRegionIotas.clear();
    fExitNames.clear();
    fGuardEmission = false;
    fZones.reset();
    fZoneGraph.reset();
    if (!hasClockRegion(L)) {
        return;
    }
    // the signals that a display reads at the end of a block are computed on their clock
    for (Tree p : fDisplayCapturePoints) {
        L = cons(p, L);
    }
    checkViews(L, "in the code generation");  // a view lost by a pass is a defect of the compiler
    auto graph = std::make_unique<digraph<Tree>>(immediateGraph(L));
    auto zones = std::make_unique<Zones>(L, *graph);
    if (zones->hasRegions()) {
        fZoneGraph = std::move(graph);
        fZones     = std::move(zones);
    }
}

/// A path of blocks without its last elements : up to the last block that ends the instants of
/// its clocks, the loop of a subdivision or the case of a selection of circuits, "" when it
/// has none
static string closingPrefix(const string& path)
{
    size_t from = 0, end = string::npos;
    while (from <= path.size()) {
        size_t sep = path.find(kBlockSeparator, from);
        if (sep == string::npos) {
            sep = path.size();
        }
        if (path.compare(from, 4, "for ") == 0 || path.compare(from, 5, "case ") == 0) {
            end = sep;
        }
        from = sep + 1;
    }
    return (end == string::npos) ? "" : path.substr(0, end);
}

/// true for a path that goes through the loop of a subdivision
static bool inLoop(const string& path)
{
    return path.compare(0, 4, "for ") == 0 || path.find(string(1, kBlockSeparator) + "for ") != string::npos;
}

/// true when the path is in the block, the block itself or one of its inner blocks
static bool inBlock(const string& path, const string& block)
{
    return (path == block) || (path.compare(0, block.size() + 1, block + kBlockSeparator) == 0);
}

/**
 * The block of a zone, in the block 'parent' of the zone that contains it.
 *
 * The zone of a selection is the body of a test on the guard of its clock, a variable that
 * is true at the instants of the clock. The guard is computed where it is first asked while
 * the code is emitted, in the block of the parent : the cadence is read once per instant of
 * the parent, so that every computation of the clock, and the advance of its delay lines,
 * see the same instant.
 *
 * The zone of a subdivision, the clock of an upsampling, is the body of a loop over the N
 * instants of the clock in one instant of the parent. Each zone has its own loop.
 *
 * The zone of the choice of a selection of circuits is the body of a 'switch' on its selector,
 * and the zone of a circuit is a case. The selector is a variable, computed as a guard is : at
 * each instant of the parent, or once per block when it is a control.
 */
string ScalarCompiler::zoneBlock(Tree zone, const string& parent)
{
    Tree clk = Zones::zoneClock(zone);
    if (Zones::isChoice(clk)) {
        auto c = fChoiceNames.find(clk);
        if (c == fChoiceNames.end()) {
            c = fChoiceNames.insert({clk, getFreshID("iChoice")}).first;
        }
        const string name = c->second;
        Tree         sel  = Zones::choiceSelector(clk);
        const bool   slow = getCertifiedSigType(sel)->variability() < kSamp;
        if (fGuardEmission) {
            const string place = slow ? "" : parent;
            if (fGuardsEmitted.insert(place + kBlockSeparator + name).second) {
                const string value = CS(sel);
                if (slow) {
                    fClass->addZone2(subst("int \t$0 = $1;", name, value));
                } else {
                    if (fGuardsDeclared.insert(name).second) {
                        fClass->addZone2(subst("int \t$0 = 0;", name));
                    }
                    fClass->addExecCode(Statement(parent, subst("$0 = $1;", name, value)));
                }
            }
        }
        string header = subst("switch $0 ($1)", T(int(Zones::choiceClocks(clk).size())), name);
        if (slow) {
            // the selector does not change in the loop : the selections that it decides are marked
            // with its number
            const auto h = fHeldSelectors.insert({sel, int(fHeldSelectors.size())}).first;
            header += subst(" held $0", T(h->second));
        }
        return header;
    }
    if (Tree out = Zones::zoneParent(zone); !isNil(out) && Zones::isChoice(Zones::zoneClock(out))) {
        return subst("case $0", T(Zones::choiceCase(Zones::zoneClock(out), clk)));
    }
    Tree cadence = clkCadence(clk);
    if (int n; isSigInt(cadence, &n) && n >= 2) {
        auto h = fLoopHeaders.find(zone);
        if (h == fLoopHeaders.end()) {
            const string j = getFreshID("j");
            h = fLoopHeaders.insert({zone, subst("for (int $0 = 0; $0 < $1; $0++)", j, T(n))}).first;
        }
        return h->second;
    }
    auto g = fGuardNames.find(clk);
    if (g == fGuardNames.end()) {
        g = fGuardNames.insert({clk, getFreshID("iGuard")}).first;
    }
    const string guard = g->second;
    if (fGuardEmission && fGuardsEmitted.insert(parent + kBlockSeparator + guard).second) {
        const string value = CS(cadence);
        if (fGuardsDeclared.insert(guard).second) {
            fClass->addZone2(subst("int \t$0 = 0;", guard));
        }
        fClass->addExecCode(Statement(parent, subst("$0 = ($1) != 0;", guard, value)));
    }
    return guard;
}

/**
 * The blocks in which the computations of a zone are emitted, from the outermost to the
 * innermost : "" for the zone of the clock of the samples.
 */
string ScalarCompiler::zonePath(Tree zone)
{
    if (isNil(zone)) {
        return "";
    }
    const string parent = zonePath(Zones::zoneParent(zone));
    const string block  = zoneBlock(zone, parent);
    return parent.empty() ? block : parent + kBlockSeparator + block;
}

/**
 * A statement that advances a state at the end of an instant : the rotation of a delay
 * line, a count of instants. It ends the sample, in the block of its clock. In the loop of
 * a subdivision it ends each iteration, and in the case of a selection of circuits nothing
 * reads the line after the case : it is kept, and emitted when the block is closed.
 */
void ScalarCompiler::addStatePost(const string& ccs, const string& code)
{
    const string block = closingPrefix(ccs);
    if (block.empty()) {
        fClass->addPostCode(Statement(ccs, code));
    } else {
        fBlockPost[block].push_back(Statement(ccs, code));
    }
}

/// true for the path of a loop, false for the path of a case
static bool isLoopPath(const string& path)
{
    const size_t cut = path.rfind(kBlockSeparator);
    return path.compare((cut == string::npos) ? 0 : cut + 1, 4, "for ") == 0;
}

/**
 * The statements of a loop or of a case are complete : what ends an instant in it is emitted.
 *
 * A loop must be one block. The statements that were emitted meanwhile without its block are
 * put in it, at their place : most of them belong to it (a statement that helps a
 * computation of the zone, written without the block of its signal), and a computation of
 * the outside compiled there, where it was first read, gives the same value at each
 * iteration. A case may be several blocks, its statements are executed under the same
 * selector : the statements that are not its own stay where they are, before those that read
 * them.
 */
void ScalarCompiler::closeBlock(const string& block)
{
    // (in the reverse of their order, as the statements that end a sample are printed : the
    // rotation of a line is written from its first cell and done from its last one)
    const std::vector<Statement>& post = fBlockPost[block];
    for (auto st = post.rbegin(); st != post.rend(); ++st) {
        fClass->addExecCode(*st);
    }
    fBlockPost.erase(block);
    for (const auto& [guard, name] : fRegionIotas) {
        if (closingPrefix(guard) == block && fIotasAdvanced.insert(name).second) {
            fClass->addExecCode(Statement(guard, subst("$0 = faust_wrap_add($0, 1);", name)));
        }
    }
    if (isLoopPath(block)) {
        fClass->encloseExecCode(fBlockStart[block], block);
    }
    fBlockStart.erase(block);
}

/// The loops and the cases that do not hold the blocks of 'path' are closed
void ScalarCompiler::leaveBlocks(const string& path)
{
    while (!fOpenBlocks.empty() && !inBlock(path, fOpenBlocks.back())) {
        const string block = fOpenBlocks.back();
        fOpenBlocks.pop_back();
        closeBlock(block);
    }
}

/**
 * The emission goes on in a zone. The loops and the cases that it leaves are closed first, then
 * the zones that hold it are entered from the outermost : the guard or the selector of each one
 * is computed in the block of its parent, before the loop or the case is opened.
 */
void ScalarCompiler::enterZone(Tree zone)
{
    const bool emission = fGuardEmission;
    fGuardEmission      = false;
    leaveBlocks(zonePath(zone));
    fGuardEmission = emission;
    std::vector<Tree> zones;
    for (Tree z = zone; !isNil(z); z = Zones::zoneParent(z)) {
        zones.insert(zones.begin(), z);
    }
    for (Tree z : zones) {
        const string path = zonePath(z);
        if (closingPrefix(path) == path && !path.empty() &&
            std::find(fOpenBlocks.begin(), fOpenBlocks.end(), path) == fOpenBlocks.end()) {
            fOpenBlocks.push_back(path);
            fBlockStart[path] = fClass->execSize();
        }
    }
}

/**
 * The code of a node of the schedule : a signal or, in a program with clock regions, a key of the
 * zones, emitted in the blocks of its zone.
 */
void ScalarCompiler::compileNode(Tree s)
{
    if (fZones) {
        enterZone(fZones->zoneOf(s));  // the loops and the cases that s leaves, and enters
    }
    Tree up;
    if (Zones::isExitKey(s, up)) {
        generateExit(up);  // the variable of an exit is assigned in its region
        return;
    }
    if (Tree op; Zones::isCopyKey(s, op)) {
        // an operation computed in several circuits of a selection : its code in this one,
        // the code of another one is out of reach
        fZones->enterCopy(s);
        fCompileProperty.clear(op);
        CS(op);
        return;
    }
    if (int circuit; Zones::isCaseKey(s, up, circuit)) {
        generateCase(up, circuit);  // an output of a selection is assigned in each case
        return;
    }
    if (Tree eclk, ephase, ex; Zones::isEntryKey(s, eclk, ephase, ex)) {
        generateEntry(s);  // a sample of a frame is written at each instant of the parent
        return;
    }
    {
        Tree sclk, stime, sx;
        int  sn, sr, sd;
        if (Zones::isSpecInKey(s, sclk, stime, sx, sn, sr, sd)) {
            generateSpecIn(s);  // a sample of an input of a spectral processing is pushed
            return;
        }
        if (Tree hold; Zones::isSpecHoldKey(s, hold)) {
            generateSpecHoldKey(s);  // a control is held at each end of a frame
            return;
        }
    }
    CS(s);
}

/**
 * The count of instants that indexes the delay lines of a clock that are rings : IOTA for
 * the clock of the samples, a count of its own for the clock of a guard.
 */
string ScalarCompiler::iotaName(const string& guard)
{
    if (guard.empty()) {
        return "IOTA";
    }
    auto i = fRegionIotas.find(guard);
    if (i == fRegionIotas.end()) {
        i = fRegionIotas.insert({guard, getFreshID("IOTA")}).first;
    }
    return i->second;
}

/**
 * The exit of a region : a variable that keeps the last value computed by the region. It is
 * assigned in the region, under its guard, and read outside ; it is 0 as long as the region
 * has computed nothing, and it is kept from a call of compute to the next.
 */
string ScalarCompiler::generateExit(Tree up)
{
    auto v = fExitNames.find(up);
    if (v != fExitNames.end()) {
        return v->second;
    }
    string ctype, vname, vperm;
    Type   t = getCertifiedSigType(up);
    if (Tree bclk, phase; isSigBraid(up)) {
        // The exit of an interleaved circuit : the results of a frame are kept in an array of the
        // object, the buffer of the frame, written in the region once per frame and read by
        // the phase outside. It is 0 as long as no frame is complete.
        tvec ys;
        isSigBraid(up, bclk, phase, ys);
        getTypedNames(t, "Frame", ctype, vname);
        fExitNames[up] = vname;
        fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, vname, T(int(ys.size()))));
        fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0[j] = 0; }", vname, T(int(ys.size()))));
        const string block = zonePath(fZones->zoneOf(Zones::exitKey(up)));
        for (size_t j = 0; j < ys.size(); j++) {
            const string value = CS(ys[j]);
            fClass->addExecCode(Statement(block, subst("$0[$1] = $2;", vname, T(int(j)), value)));
        }
        return vname;
    }
    if (isSigSpecOut(up)) {
        // The exit of a spectral processing : the bins of a frame are written in the buffer of
        // the synthesis, in the region, transformed back and added to the output buffer
        vname          = getFreshID("fSpecOut");
        fExitNames[up] = vname;
        generateSpecExit(up, vname);
        return vname;
    }
    Tree       clk, y;
    const bool exits = isSigUp(up, clk, y);
    faustassert(exits);
    getTypedNames(t, "Up", ctype, vname);
    getTypedNames(t, "UpPerm", ctype, vperm);
    fExitNames[up]     = vname;
    const string value = CS(y);
    fClass->addDeclCode(subst("$0 \t$1;", ctype, vperm));
    fClass->addClearCode(subst("$0 = 0;", vperm));
    fClass->addZone2(subst("$0 \t$1 = $2;", ctype, vname, vperm));
    const string block = zonePath(fZones->zoneOf(Zones::exitKey(up)));
    fClass->addExecCode(Statement(block, subst("$0 = $1;", vname, value)));
    fClass->addZone4(subst("$0 = $1;", vperm, vname));
    return vname;
}

/**
 * The entries of an input of an interleaved circuit : the samples of a frame are kept in an array
 * of the object, the buffer of the frame of the input. A sample is written at each instant of
 * the parent of the frames, at the cell that the phase names ; the region reads the cells.
 */
string ScalarCompiler::generateEntry(Tree key)
{
    auto v = fExitNames.find(key);
    if (v != fExitNames.end()) {
        return v->second;
    }
    Tree       clk, phase, x;
    const bool entry = Zones::isEntryKey(key, clk, phase, x);
    faustassert(entry);
    const int k = Zones::entrySize(key);
    string    ctype, vname;
    getTypedNames(getCertifiedSigType(x), "InFrame", ctype, vname);
    fExitNames[key] = vname;
    fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, vname, T(k)));
    fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0[j] = 0; }", vname, T(k)));
    const string block = zonePath(fZones->zoneOf(key));
    const string value = CS(x);
    const string index = CS(phase);
    fClass->addExecCode(Statement(block, subst("$0[$1] = $2;", vname, index, value)));
    return vname;
}

/**
 * spectral(N, R, d, P), -lang ocpp. A processing (a clock of the frames) has one object of the
 * template FaustSpectral (spectral_code.hh) : the transforms, their tables, and the schedule of
 * their work over the instants of a frame (spectral_schedule.hh), a table of the class given at
 * the end of the compilation, when the numbers of inputs and outputs are known. Each input has
 * a ring of g samples and the buffers of its frames in flight : at each instant of the parent
 * clock, push writes its sample, and at the ends of grains copies the grain into the frames and
 * runs their units ; P reads the bins of the frame that ended dp instants before (the bin k at
 * the place rev k, the bin N/2 at the place N/2). Each output has the buffers of its frames in
 * flight, where the results of P are written, and a ring of g samples : at each instant of the
 * parent clock, pull runs at the ends of grains the units of the frames and adds their samples of
 * the next g instants, then reads and clears its sample. time, (t + 1) mod L, places the samples.
 * FAUST_OPT=FAUST_SPECTRAL_ONE_BLOCK runs every unit of a frame at the instant of P : the
 * transforms in one piece, the reference of the schedule. The bins 1 .. N/2 - 1 of an output of P
 * computed the same way are written as one loop over their places (planSpecLoops, emitSpecLoop) ;
 * FAUST_OPT=FAUST_SPECTRAL_NO_LOOP writes each bin apart, the reference of the loop.
 */
static int spectralPlace(int n, int k)
{
    const int m = n / 2;
    if (k == m) {
        return m;
    }
    int lm = 0;
    while ((1 << lm) < m) {
        lm++;
    }
    int p = 0;
    for (int b = 0; b < lm; b++) {
        if (k & (1 << b)) {
            p |= 1 << (lm - 1 - b);
        }
    }
    return p;
}

// the stride of the buffer of a frame : N/2 + 1 places, and a gap of a cache line
static int spectralStride(int n)
{
    return n / 2 + 1 + 64;
}

void ScalarCompiler::declareFFTKernel()
{
    if (!fFFTKernel) {
        fFFTKernel = true;
        fClass->addDeclCode(kFaustFFTCode);
    }
}

string ScalarCompiler::generateSpecHelper(Tree clk, int n, int r, int d)
{
    auto h = fSpecHelpers.find(clk);
    if (h != fSpecHelpers.end()) {
        return h->second.name;
    }
    if (fSpecHelpers.empty()) {
        fClass->addIncludeFile("<cmath>");
        declareFFTKernel();
        fClass->addDeclCode(kFaustSpectralCode);
    }
    const SpectralLayout l    = spectralLayout(n, r, d);
    const string         name = getFreshID("fSpec");
    fSpecHelpers[clk]         = SpecHelper{name, n, r, d, 0, 0};
    const string params = subst("$0, $1, $2, $3, $4, $5, $6, $7",
                                std::vector<string>{T(n), T(l.hop), T(l.grain), T(l.dp), T(d), T(l.inFrames),
                                                    T(l.outFrames), T(l.span)});
    fClass->addDeclCode(subst("FaustSpectral<$0, $1> $2;", params, ifloat(), name));
    fClass->addInitCode(subst("$0.init($0Table());", name));
    return name;
}

/**
 * The tables of the schedules of the spectral processings, once their inputs and outputs are
 * counted : a static function of the class per processing, that gives its table.
 */
void ScalarCompiler::generateSpecTables()
{
    const bool oneBlock  = global::isOpt("FAUST_SPECTRAL_ONE_BLOCK");
    const bool loopWhole = global::isOpt("FAUST_SPECTRAL_LOOP_AT_P");
    for (const auto& h : fSpecHelpers) {
        const SpecHelper&      sh   = h.second;
        const int              span = loopWhole ? 0 : spectralLoopSpan(sh.n, sh.r, sh.d);
        const SpectralSchedule sch =
            spectralSchedule(sh.n, sh.r, sh.d, sh.inputs, sh.outputs, oneBlock, sh.loopWeight, span);
        std::vector<int>        tab;
        tab.push_back(int(sch.stageKind.size()));
        tab.push_back(int(sch.preStart.size()) - 1);
        tab.push_back(int(sch.postStart.size()) - 1);
        tab.push_back(int(sch.entStage.size()));
        for (const std::vector<int>* v : {&sch.stageKind, &sch.stageQ, &sch.preStart, &sch.postStart, &sch.entStage,
                                          &sch.entB0, &sch.entB1, &sch.entK0, &sch.entK1}) {
            tab.insert(tab.end(), v->begin(), v->end());
        }
        std::stringstream code;
        code << "static const int* " << sh.name << "Table() {\n\tstatic const int t[" << tab.size() << "] = {";
        for (size_t i = 0; i < tab.size(); i++) {
            code << (i == 0 ? "" : ", ") << ((i % 24 == 0) ? "\n\t\t" : "") << tab[i];
        }
        code << "};\n\treturn t;\n}";
        fClass->addDeclCode(code.str());
        if (sh.loopWeight > 0) {
            // the places of the loops of the bins at each slot after P : the number of slots, the
            // starts of the slots, then (low, high) per entry
            std::vector<int> pt;
            pt.push_back(int(sch.pStart.size()) - 1);
            pt.insert(pt.end(), sch.pStart.begin(), sch.pStart.end());
            for (size_t e = 0; e < sch.pLo.size(); e++) {
                pt.push_back(sch.pLo[e]);
                pt.push_back(sch.pHi[e]);
            }
            std::stringstream pcode;
            pcode << "static const int* " << sh.name << "Places() {\n\tstatic const int t[" << pt.size() << "] = {";
            for (size_t i = 0; i < pt.size(); i++) {
                pcode << (i == 0 ? "" : ", ") << ((i % 24 == 0) ? "\n\t\t" : "") << pt[i];
            }
            pcode << "};\n\treturn t;\n}";
            fClass->addDeclCode(pcode.str());
        }
    }
}

string ScalarCompiler::generateSpecIn(Tree key)
{
    auto v = fExitNames.find(key);
    if (v != fExitNames.end()) {
        return v->second;
    }
    Tree       clk, time, x;
    int        n, r, d;
    const bool input = Zones::isSpecInKey(key, clk, time, x, n, r, d);
    faustassert(input);
    const string         helper = generateSpecHelper(clk, n, r, d);
    const SpectralLayout l      = spectralLayout(n, r, d);
    const int            size   = l.inFrames * spectralStride(n);
    fSpecHelpers[clk].inputs++;
    const string name = getFreshID("fSpecIn");
    fExitNames[key]   = name;
    fClass->addDeclCode(subst("$0 \t$1Ring[$2];", ifloat(), name, T(l.grain)));
    fClass->addDeclCode(subst("alignas(64) $0 \t$1R[$2];", ifloat(), name, T(size)));
    fClass->addDeclCode(subst("alignas(64) $0 \t$1I[$2];", ifloat(), name, T(size)));
    fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0Ring[j] = 0; }", name, T(l.grain)));
    fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0R[j] = 0; $0I[j] = 0; }", name, T(size)));
    const string block = zonePath(fZones->zoneOf(key));
    const string t     = CS(time);
    const string value = CS(x);
    fClass->addExecCode(
        Statement(block, subst("$0.push($1Ring, $1R, $1I, $2($3), $4);", helper, name, ifloat(), value, t)));
    return name;
}

/**
 * A control read by a spectral processing, SpecHold(c, time, x, n, r, d) : a field of the class,
 * written in the loop of the parent of c at each end of a frame (time = 0 modulo h), read by P.
 * P computes the frame dp instants after its end, possibly in a later call of compute : the
 * field gives it the value of the control at the end of the frame, whatever dp and the grain.
 */
string ScalarCompiler::generateSpecHoldKey(Tree key)
{
    auto v = fExitNames.find(key);
    if (v != fExitNames.end()) {
        return v->second;
    }
    Tree       hold, clk, time, x;
    int        n, r, d;
    const bool held = Zones::isSpecHoldKey(key, hold) && isSigSpecHold(hold, clk, time, x, n, r, d);
    faustassert(held);
    string ctype, vname;
    getTypedNames(getCertifiedSigType(x), "SpecHold", ctype, vname);
    fExitNames[key] = vname;
    fClass->addDeclCode(subst("$0 \t$1;", ctype, vname));
    fClass->addClearCode(subst("$0 = 0;", vname));
    const string block = zonePath(fZones->zoneOf(key));
    const string t     = CS(time);
    const string value = CS(x);
    fClass->addExecCode(Statement(block, subst("if (($0 & $1) == 0) { $2 = $3; }", t, T(n / r - 1), vname, value)));
    return vname;
}

string ScalarCompiler::generateSpecHold(Tree sig)
{
    const string vname = generateSpecHoldKey(Zones::specHoldKey(sig));
    return generateCacheCode(sig, vname);
}

string ScalarCompiler::generateSpecBin(Tree sig)
{
    Tree       clk, time, x;
    int        n, r, d, b;
    const bool bin = isSigSpecBin(sig, clk, time, x, n, r, d, b);
    faustassert(bin);
    const string frame  = generateSpecIn(Zones::specInKey(sig));
    const string helper = generateSpecHelper(clk, n, r, d);
    const int    place  = spectralPlace(n, b / 2);
    const string t      = CS(time);
    return generateCacheCode(
        sig, subst("$0$1[$2.inFrame($3) + $4]", frame, (b & 1) ? "I" : "R", helper, t, T(place)));
}

void ScalarCompiler::generateSpecExit(Tree out, const string& base)
{
    Tree       clk, time;
    int        n, r, d;
    tvec       ys;
    const bool exits = isSigSpecOut(out, clk, time, n, r, d, ys);
    faustassert(exits);
    const string         helper = generateSpecHelper(clk, n, r, d);
    const SpectralLayout l      = spectralLayout(n, r, d);
    const int            size   = l.outFrames * spectralStride(n);
    fSpecHelpers[clk].outputs++;
    fClass->addDeclCode(subst("alignas(64) $0 \t$1R[$2];", ifloat(), base, T(size)));
    fClass->addDeclCode(subst("alignas(64) $0 \t$1I[$2];", ifloat(), base, T(size)));
    fClass->addDeclCode(subst("$0 \t$1Acc[$2];", ifloat(), base, T(l.grain)));
    fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0R[j] = 0; $0I[j] = 0; }", base, T(size)));
    fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0Acc[j] = 0; }", base, T(l.grain)));
    const string block = zonePath(fZones->zoneOf(Zones::exitKey(out)));
    const string t     = CS(time);
    const bool   loop  = fSpecLoops.count(out) > 0;
    for (int b = 0; b < n + 2; b++) {
        if (loop && b >= 2 && b < n) {
            continue;  // the bins 1 .. N/2 - 1, computed by the loop
        }
        const string value = CS(ys[b]);
        fClass->addExecCode(Statement(block, subst("$0$1[$2.outFrame($3) + $4] = $5;", base, (b & 1) ? "I" : "R",
                                                   helper, t, T(spectralPlace(n, b / 2)), value)));
    }
    if (loop) {
        emitSpecLoop(out, base, helper, t);
    }
}

string ScalarCompiler::generateSpecOut(Tree sig)
{
    Tree       clk, time;
    int        n, r, d;
    tvec       ys;
    const bool exits = isSigSpecOut(sig, clk, time, n, r, d, ys);
    faustassert(exits);
    const string base   = generateExit(sig);
    const string helper = generateSpecHelper(clk, n, r, d);
    const string block  = zonePath(fZones->zoneOf(sig));
    const string t      = CS(time);
    const string vname  = getFreshID("fSpecY");
    fClass->addExecCode(
        Statement(block, subst("$0 $1 = $2.pull($3R, $3I, $3Acc, $4);", ifloat(), vname, helper, base, t)));
    if (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) {
        return generateCacheCode(sig, vname);
    }
    return vname;
}

/**
 * The exit of a region, as a signal of the parent clock : its variable, and a delay line of
 * the parent clock when the exit is delayed there.
 */
string ScalarCompiler::generateUp(Tree sig, Tree y)
{
    (void)y;
    const string vname = generateExit(sig);
    if (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) {
        return generateCacheCode(sig, vname);
    }
    return vname;
}

/**
 * An output of a selection of circuits : a variable of the instant, that the circuit chosen
 * assigns. It is not kept : a circuit runs at each instant of the parent of their clocks.
 */
string ScalarCompiler::oneOfName(Tree sig)
{
    auto v = fExitNames.find(sig);
    if (v == fExitNames.end()) {
        string ctype, vname;
        getTypedNames(getCertifiedSigType(sig), "One", ctype, vname);
        fClass->addZone2(subst("$0 \t$1 = 0;", ctype, vname));
        v = fExitNames.insert({sig, vname}).first;
    }
    return v->second;
}

/// The assignment of an output of a selection by the circuit number i, in its case
void ScalarCompiler::generateCase(Tree sig, int i)
{
    const string block = zonePath(fZones->zoneOf(Zones::caseKey(sig, i)));
    const string value = CS(sig->branch(2 + 2 * i));
    const string vname = oneOfName(sig);
    fClass->addExecCode(Statement(block, subst("$0 = $1;", vname, value)));
}

/// An output of a selection, as a signal of the parent clock : its variable, and a delay line of
/// the parent clock when the output is delayed there
string ScalarCompiler::generateOneOf(Tree sig)
{
    const string vname = oneOfName(sig);
    if (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) {
        return generateCacheCode(sig, vname);
    }
    return vname;
}

#if 0
void ScalarCompiler::conditionStatistics(Tree l)
{
    for (const auto& p : fConditionProperty) {
        fConditionStatistics[p.second]++;
    }
    std::cout << "\nConditions statistics" << std::endl;
    for (const auto& p : fConditionStatistics) {
        std::cout << ppsig(p.first) << ":" << p.second << std::endl;
        
    }
}
#endif

void ScalarCompiler::conditionStatistics(Tree l)
{
    map<Tree, int, treeorder>
        fConditionStatistics;  // used with the new X,Y:enable --> sigEnable(X*Y,Y>0) primitive
    for (const auto& p : fConditionProperty) {
        for (Tree lc = p.second; !isNil(lc); lc = tl(lc)) {
            fConditionStatistics[hd(lc)]++;
        }
    }
    std::cout << "\nConditions statistics" << std::endl;
    for (const auto& p : fConditionStatistics) {
        std::cout << ppsig(p.first) << ":" << p.second << std::endl;
    }
}

/**
 * spec LE-SELECTN : recognize the ba.selectn spelling -- balanced trees
 * of select2 over monotone comparisons of a common selector against
 * constant thresholds -- and certify by interval propagation that the
 * leaves receive the exact anchored saturated partition (-inf,0], {1}
 * (or grouped runs), ..., [N-1,+inf). Two threshold modes : integer
 * (all four monotone ops) and real-integral (kGE/kLT only : every
 * split is then half-open [k,..) and [k,k+1) identifies with the
 * integer pair, so int(x), in its defined form, is an exact selector :
 * NaN converts to the leaf its failed comparisons reach).
 * Verify-everything-or-drop ; N >= 3.
 * No tree surgery : certified roots enter fSelectNInfo, the spelling
 * stays in place.
 */
void ScalarCompiler::computeSelectNInfo(Tree L)
{
    fSelectNInfo.clear();
    // the intervals of the real selectors : the trees are not typed yet (the condition
    // annotation precedes the typing of the program), they are solved on demand
    const Tree                  roots = L;
    std::unique_ptr<TypeSolver> solver;
    // family collection : select2 grouped by comparison base (casts stripped)
    std::map<Tree, std::vector<Tree>> families;    // monotone selectors (V1)
    std::map<Tree, std::vector<Tree>> eqFamilies;  // ==/!= selectors (V1.2 chains)
    std::set<Tree>                    seenC;
    std::function<Tree(Tree, bool&)> baseOf = [&](Tree sel, bool& isEq) -> Tree {
        int  op;
        Tree a, b, xx;
        if (isSigBinOp(sel, &op, a, b) &&
            (op == kGT || op == kLT || op == kGE || op == kLE || op == kEQ || op == kNE)) {
            isEq = (op == kEQ || op == kNE);
            Tree base = a;
            if (isSigIntCast(a, xx)) {
                base = xx;
            }
            int    iv;
            double rv;
            if (isSigInt(b, &iv) || isSigReal(b, &rv)) {
                return base;
            }
        }
        return nullptr;
    };
    std::function<void(Tree)> walkC = [&](Tree t) {
        if (!seenC.insert(t).second) {
            return;
        }
        Tree sel, x, y, var, body;
        if (isSigSelect2(t, sel, x, y)) {
            bool isEq = false;
            Tree base = baseOf(sel, isEq);
            if (base != nullptr) {
                (isEq ? eqFamilies : families)[base].push_back(t);
            }
        }
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                walkC(body);
            }
            return;
        }
        for (int k = 0; k < t->arity(); k++) {
            walkC(t->branch(k));
        }
    };
    while (isList(L)) {
        walkC(hd(L));
        L = tl(L);
    }
    const long long INF = 0x3FFFFFFFFFFFLL;
    for (const auto& f : families) {
        if ((int)f.second.size() < 2) {
            continue;
        }
        std::set<Tree> infam(f.second.begin(), f.second.end());
        std::set<Tree> ischild;
        for (Tree t : f.second) {
            Tree sel, x, y;
            isSigSelect2(t, sel, x, y);
            if (infam.count(x)) {
                ischild.insert(x);
            }
            if (infam.count(y)) {
                ischild.insert(y);
            }
        }
        for (Tree root : f.second) {
            if (ischild.count(root)) {
                continue;
            }
            struct IvLeaf {
                long long lo, hi;
                Tree      leaf;
            };
            std::vector<IvLeaf> leaves;
            bool                ok       = true;
            bool                realMode = false;
            Tree                selLhs   = nullptr;  // the comparisons' actual LHS (cast kept)
            std::function<void(Tree, long long, long long)> dive =
                [&](Tree t, long long lo, long long hi) {
                    if (!ok || lo > hi) {
                        ok = false;
                        return;
                    }
                    if (!infam.count(t)) {
                        leaves.push_back({lo, hi, t});
                        return;
                    }
                    Tree sel, x, y, a, b;
                    int  op, k;
                    isSigSelect2(t, sel, x, y);
                    if (!isSigBinOp(sel, &op, a, b)) {
                        ok = false;
                        return;
                    }
                    if (selLhs == nullptr) {
                        selLhs = a;
                    } else if (selLhs != a) {
                        ok = false;  // one selector expression, cast included
                        return;
                    }
                    if (isSigInt(b, &k)) {
                        if (realMode) {
                            ok = false;  // no mixed modes
                            return;
                        }
                    } else {
                        double rr;
                        if (!isSigReal(b, &rr) || rr != (double)(long long)rr ||
                            (op != kGE && op != kLT)) {
                            ok = false;
                            return;
                        }
                        realMode = true;
                        k        = (int)(long long)rr;
                    }
                    long long tlo, thi, flo, fhi;  // convention select2(c,x,y) = c ? y : x
                    switch (op) {
                        case kGE: tlo = k;      thi = hi;    flo = lo;    fhi = k - 1; break;
                        case kGT: tlo = k + 1;  thi = hi;    flo = lo;    fhi = k;     break;
                        case kLT: tlo = lo;     thi = k - 1; flo = k;     fhi = hi;    break;
                        case kLE: tlo = lo;     thi = k;     flo = k + 1; fhi = hi;    break;
                        default:  ok = false; return;
                    }
                    dive(x, std::max(flo, lo), std::min(fhi, hi));
                    dive(y, std::max(tlo, lo), std::min(thi, hi));
                };
            dive(root, -INF, INF);
            if (!ok || leaves.size() < 3) {
                continue;  // N >= 3 (spec, decisions actees)
            }
            std::sort(leaves.begin(), leaves.end(),
                      [](const IvLeaf& u, const IvLeaf& v) { return u.lo < v.lo; });
            bool part = leaves.front().lo == -INF && leaves.front().hi == 0 &&
                        leaves.back().hi == INF && leaves.back().lo < 4096;
            for (size_t i = 1; part && i < leaves.size(); i++) {
                if (leaves[i].lo != leaves[i - 1].hi + 1) {
                    part = false;
                }
            }
            if (!part) {
                continue;
            }
            SelectNInfo info;
            info.selEff = selLhs;
            if (realMode) {
                // the selector converted in its defined form : a value beyond the integers
                // saturates into the first or the last leaf, as its comparisons do. A NaN
                // fails every comparison, select2(c, x, y) = c ? y : x takes x down to its
                // leaf : NaN converts to an index of that leaf
                Tree t = root;
                Tree sel, x, y;
                while (infam.count(t) && isSigSelect2(t, sel, x, y)) {
                    t = x;
                }
                int nan = 0;
                for (const auto& lf : leaves) {
                    if (lf.leaf == t) {
                        nan = (int)std::max(lf.lo, 0LL);
                        break;
                    }
                }
                if (!solver) {
                    solver = std::make_unique<TypeSolver>(roots, /*deferIntervals*/ true);
                }
                info.selEff = definedIntCast(selLhs, solver->interval(selLhs), nan);
            }
            int N       = (int)leaves.back().lo + 1;
            for (const auto& lf : leaves) {
                long long a = std::max(lf.lo, 0LL);
                long long b = std::min(lf.hi, (long long)(N - 1));
                for (long long k = a; k <= b; k++) {
                    Tree atom;
                    if (k == 0) {
                        atom = sigBinOp(kLE, info.selEff, sigInt(0));
                    } else if (k == N - 1) {
                        atom = sigBinOp(kGE, info.selEff, sigInt(N - 1));
                    } else {
                        atom = sigBinOp(kEQ, info.selEff, sigInt((int)k));
                    }
                    info.leaves.push_back({lf.leaf, {atom}});
                }
            }
            fSelectNInfo[root] = info;
        }
    }
    // ---- V2 : DISPATCH by real domains (spec section 11) -------------
    // Any tree of monotone comparisons of a common base against
    // constants tiles the real line by construction (each split makes
    // complementary halves : no gap, no overlap possible). No index
    // mapping, no anchoring : the object is the partition itself --
    // quantizedChords dispatches on its pitch-quantizer boundaries
    // (1.88775...). Exact open/closed boundary bookkeeping ; empty
    // leaves (contradictory nesting) are dead code, skipped ; the NaN
    // corner is the gatequiv-admitted one (all guards false -> the
    // zero-init survives, where the cascade lands on one leaf).
    // Tried on monotone roots the V1 certificate did not take.
    for (const auto& f : families) {
        if ((int)f.second.size() < 2) {
            continue;
        }
        std::set<Tree> infam(f.second.begin(), f.second.end());
        std::set<Tree> ischild;
        for (Tree t : f.second) {
            Tree sel, x, y;
            isSigSelect2(t, sel, x, y);
            if (infam.count(x)) {
                ischild.insert(x);
            }
            if (infam.count(y)) {
                ischild.insert(y);
            }
        }
        for (Tree root : f.second) {
            if (ischild.count(root) || fSelectNInfo.count(root)) {
                continue;  // internal, or already V1-certified
            }
            struct RLeaf {
                long double lo, hi;
                bool        loIn, hiIn;
                Tree        leaf;
            };
            std::vector<RLeaf>              leaves;
            std::map<long double, Tree>     thr;   // threshold value -> its constant tree
            bool                            ok   = true;
            Tree                            base = nullptr;
            const long double               RINF = 1e300L;
            std::function<void(Tree, long double, bool, long double, bool)> dive =
                [&](Tree t, long double lo, bool loIn, long double hi, bool hiIn) {
                    if (!ok) {
                        return;
                    }
                    bool empty = lo > hi || (lo == hi && !(loIn && hiIn));
                    if (!infam.count(t)) {
                        if (!empty) {
                            leaves.push_back({lo, hi, loIn, hiIn, t});
                        }
                        return;
                    }
                    if (empty) {
                        return;  // dead subtree : its leaves are unreachable
                    }
                    Tree sel, x, y, a, b;
                    int  op, iv;
                    double rv;
                    isSigSelect2(t, sel, x, y);
                    isSigBinOp(sel, &op, a, b);
                    if (base == nullptr) {
                        base = a;
                    } else if (base != a) {
                        ok = false;
                        return;
                    }
                    long double k;
                    if (isSigInt(b, &iv)) {
                        k = (long double)iv;
                    } else if (isSigReal(b, &rv)) {
                        k = (long double)rv;
                    } else {
                        ok = false;
                        return;
                    }
                    thr.emplace(k, b);
                    // convention select2(c,x,y)=c?y:x -- y is the true side
                    switch (op) {
                        case kGE: dive(y, k, true, hi, hiIn);  dive(x, lo, loIn, k, false); break;
                        case kGT: dive(y, k, false, hi, hiIn); dive(x, lo, loIn, k, true);  break;
                        case kLT: dive(y, lo, loIn, k, false); dive(x, k, true, hi, hiIn);  break;
                        case kLE: dive(y, lo, loIn, k, true);  dive(x, k, false, hi, hiIn); break;
                        default:  ok = false; return;
                    }
                };
            dive(root, -RINF, false, RINF, false);
            if (!ok || leaves.size() < 3 || leaves.size() > 65) {
                continue;
            }
            std::sort(leaves.begin(), leaves.end(), [](const RLeaf& u, const RLeaf& v) {
                return u.lo < v.lo || (u.lo == v.lo && u.loIn && !v.loIn);
            });
            SelectNInfo info;
            info.selEff = base;
            for (const auto& lf : leaves) {
                std::vector<Tree> atoms;
                if (lf.lo > -RINF / 2) {
                    atoms.push_back(sigBinOp(lf.loIn ? kGE : kGT, base, thr[lf.lo]));
                }
                if (lf.hi < RINF / 2) {
                    atoms.push_back(sigBinOp(lf.hiIn ? kLE : kLT, base, thr[lf.hi]));
                }
                info.leaves.push_back({lf.leaf, atoms});
            }
            fSelectNInfo[root] = info;
        }
    }
    // ---- V1.2 : equality CHAINS with a default branch ----------------
    // select2(base==k, CONT, TAKEN) nested through the continuation side
    // (kNE : sides swapped). The dispatch atoms ARE the original
    // comparison nodes (hash-consed, already typed) ; the default is
    // guarded by the conjunction of built negations. No clamp, no index
    // math -- the emission reproduces the nested ternaries exactly,
    // NaN corner included (every == false lands on the default, as the
    // cascade does). Chains only : a branch that is itself an eq member
    // rejects the candidate (trees stay in their spelling).
    for (const auto& f : eqFamilies) {
        if ((int)f.second.size() < 2) {
            continue;
        }
        std::set<Tree> infam(f.second.begin(), f.second.end());
        std::set<Tree> ischild;
        for (Tree t : f.second) {
            Tree sel, x, y;
            isSigSelect2(t, sel, x, y);
            if (infam.count(x)) {
                ischild.insert(x);
            }
            if (infam.count(y)) {
                ischild.insert(y);
            }
        }
        for (Tree root : f.second) {
            if (ischild.count(root)) {
                continue;
            }
            SelectNInfo    info;
            std::set<Tree> kseen;
            bool           ok   = true;
            Tree           cur  = root;
            Tree           base = nullptr;
            std::vector<Tree> negs;
            while (ok) {
                Tree sel, x, y, a, b;
                int  op;
                isSigSelect2(cur, sel, x, y);
                isSigBinOp(sel, &op, a, b);
                if (base == nullptr) {
                    base = a;
                } else if (base != a) {
                    ok = false;
                    break;
                }
                if (!kseen.insert(b).second) {
                    ok = false;  // duplicate constant : later test is dead
                    break;
                }
                Tree branch = (op == kEQ) ? y : x;
                Tree cont   = (op == kEQ) ? x : y;
                if (infam.count(branch)) {
                    ok = false;  // a tree, not a chain
                    break;
                }
                info.leaves.push_back({branch, {(op == kEQ) ? sel : sigBinOp(kEQ, a, b)}});
                negs.push_back(sigBinOp(kNE, a, b));
                if (infam.count(cont)) {
                    cur = cont;
                    continue;
                }
                info.leaves.push_back({cont, negs});  // the default entry
                break;
            }
            if (!ok || info.leaves.size() < 3 || info.leaves.size() > 65) {
                continue;  // entries + default >= 3 (spec N >= 3)
            }
            info.selEff = base;
            fSelectNInfo[root] = info;
        }
    }
}

void ScalarCompiler::conditionAnnotation(Tree l)
{
    if (gGlobal->optionApplies(global::ScopedOption::kSelectN)) {
        computeSelectNInfo(l);
    }
    while (isList(l)) {
        conditionAnnotation(hd(l), gGlobal->nil);
        l = tl(l);
    }
}

// State boundaries of the lazy-select condition propagation : below these
// nodes the condition is forced to nil (unconditional). Everything feeding a
// state sink (delay lines, recursions, filters, tables, soundfiles) must run every
// sample whatever the selection -- Faust's strict state semantics : an
// unheard echo still ages. Observables (bargraphs, attach) and foreign
// functions (side effects) are boundaries too.
static bool isConditionBoundary(Tree t)
{
    int     i;
    Tree    x, y, u, v, lbl, mn, mx;
    if (isSigDelay(t, x, y) || isSigDelay1(t, x) || isSigPrefix(t, x, y)) {
        return true;
    }
    if (isProj(t, &i, x) || isRec(t, x, y)) {
        return true;
    }
    // the stateful nodes of the normal form : an IIR and an IRM read their own past, a FIR
    // the past of its input, a register delays it. Guarded, the state of a branch that is
    // not selected would be shifted without being computed
    if (isSigIIR(t) || isSigIRM(t) || isSigFIR(t) || isSigRegister(t, &i, x)) {
        return true;
    }
    if (isSigWRTbl(t, x, y) || isSigWRTbl(t, x, y, u, v) || isSigRDTbl(t, x, y) ||
        isSigGen(t, x)) {
        return true;
    }
    if (isSigSoundfileBuffer(t, x, y, u, v) || isSigWaveform(t)) {
        return true;
    }
    // a convolution keeps the past of its input and counts the instants
    if (isSigConvolve(t)) {
        return true;
    }
    if (isSigHBargraph(t, lbl, mn, mx, x) || isSigVBargraph(t, lbl, mn, mx, x) ||
        isSigAttach(t, x, y) || isSigEnable(t, x, y) || isSigControl(t, x, y)) {
        return true;
    }
    if (Tree ff, largs; isSigFFun(t, ff, largs)) {
        return true;
    }
    return false;
}

// (sel==0) v (sel!=0) = TRUE : a condition holding two complementary
// singleton atoms on the same selector is a tautology -- collapse to nil
// (unconditional) instead of emitting an always-true guard.
static Tree collapseComplements(Tree dnf)
{
    if (dnf == gGlobal->nil) {
        return dnf;
    }
    std::vector<Tree> eqs, nes;
    for (Tree c = dnf; isList(c); c = tl(c)) {
        Tree andl = hd(c);
        if (isList(andl) && isNil(tl(andl))) {
            int  op;
            Tree x, y;
            if (isSigBinOp(hd(andl), &op, x, y)) {
                if (op == kEQ) {
                    eqs.push_back(hd(andl));
                } else if (op == kNE) {
                    nes.push_back(hd(andl));
                }
            }
        }
    }
    for (Tree e : eqs) {
        int  op1, op2;
        Tree x1, y1, x2, y2;
        isSigBinOp(e, &op1, x1, y1);
        for (Tree n : nes) {
            isSigBinOp(n, &op2, x2, y2);
            if (x1 == x2 && y1 == y2) {
                return gGlobal->nil;  // complementary pair : always true
            }
        }
    }
    return dnf;
}

void ScalarCompiler::conditionAnnotation(Tree t, Tree nc)
{
    // fine boundary for STATIC table reads : the read itself is pure --
    // the condition reaches its INDEX cone (the four taps of a cubic
    // tabulate are exactly the expensive guarded work), only the table
    // DEFINITION stays unconditional. The blunt boundary made every
    // tabulate-based select side strict : quantizedChords paid all seven
    // cubic blends per sample where one is taken.
    Tree tb_, ix_;
    bool rdFine = gGlobal->optionApplies(global::ScopedOption::kLazySelect) && isSigRDTbl(t, tb_, ix_);
    if (gGlobal->optionApplies(global::ScopedOption::kLazySelect) && !rdFine && isConditionBoundary(t)) {
        nc = gGlobal->nil;  // the node and its subtree stay unconditional
    }
    if (gGlobal->optionApplies(global::ScopedOption::kLazySelect) && nc != gGlobal->nil) {
        // a condition is an OPTIMIZATION : beyond a few OR-terms the guard
        // costs more than it saves, and on deep select cascades (dx7 : 32
        // algorithms) the DNF growth is combinatorial -- collapse to nil
        // (unconditional, always sound ; nil is the lattice top, so the
        // re-annotation converges immediately)
        int  n  = 0;
        Tree cc = nc;
        while (isList(cc) && n <= 4) {
            for (Tree aa = hd(cc); isList(aa) && n <= 4; aa = tl(aa)) {
                n++;  // count ATOMS (OR-terms x AND-lengths) : a guard of
                      // more than 4 atoms costs more than it saves
            }
            cc = tl(cc);
        }
        // limit 4, and it is a CLIFF, not a dial : at 8 the DNF growth
        // on dx7's 32-algorithm cascade is combinatorial (compiler
        // crash, stack exhausted beyond 2 GB) ; at 4 with the fine
        // table-read boundary below, the quantizer family keeps 95% of
        // its lazy win (63.3 vs 60.0 ns isolated -- the boundary was
        // the big lock, not the depth).
        const int lzlim = 4;
        if (n > lzlim) {
            nc = gGlobal->nil;
        }
    }
    // Check if we need to annotate the tree with new conditions
    auto p = fConditionProperty.find(t);
    if (p != fConditionProperty.end()) {
        Tree cc = p->second;
        Tree xc = _OR_(cc, nc);
        if (gGlobal->optionApplies(global::ScopedOption::kLazySelect)) {
            xc = collapseComplements(xc);
        }
        if (cc == xc) {
            // Tree t already correctly annotated, nothing to change
            return;
        } else {
            // we need to re-annotate the tree with a new condition
            nc        = xc;
            p->second = nc;
        }
    } else {
        // first visit
        fConditionProperty[t] = nc;
    }

    // Annotate the subtrees with the new condition nc
    // which is either the nc passed as argument or nc <- (cc v nc)
    Tree x, y;
    if (isSigControl(t, x, y)) {
        // specific annotation case for SigControl
        conditionAnnotation(y, nc);
        conditionAnnotation(x, _AND_(nc, _CND_(y)));
    } else if (gGlobal->optionApplies(global::ScopedOption::kSelectN) && fSelectNInfo.count(t)) {
        // spec LE-SELECTN : a certified root dispatches with ONE
        // saturating atom per index (the Codex-blocking correction :
        // k=0 is sel<=0 and k=N-1 is sel>=N-1, never ==, because the
        // clamp keeps the extreme branches alive out of bounds). The
        // spine below is never compiled from here -- not descended.
        const SelectNInfo& info = fSelectNInfo[t];
        conditionAnnotation(info.selEff, nc);
        for (const auto& lf : info.leaves) {
            Tree c = nc;
            for (Tree a : lf.atoms) {
                c = _AND_(c, _CND_(a));
            }
            conditionAnnotation(lf.branch, c);
        }
    } else if (Tree sel; gGlobal->optionApplies(global::ScopedOption::kLazySelect) && isSigSelect2(t, sel, x, y)) {
        // lazy select : the selector decides, so it is needed under the
        // SAME condition as the select itself ; each branch's stateless
        // crown inherits the branch condition (the boundary rule above
        // keeps every stateful part unconditional). Emitted statements
        // then guard themselves via getConditionCode -- the machinery
        // built for sigControl serves unchanged. Convention :
        // select2(sel, x, y) = sel ? y : x.
        conditionAnnotation(sel, nc);
        conditionAnnotation(x, _AND_(nc, _CND_(sigBinOp(kEQ, sel, sigInt(0)))));
        conditionAnnotation(y, _AND_(nc, _CND_(sigBinOp(kNE, sel, sigInt(0)))));
    } else if (Tree tb, ix; rdFine && isSigRDTbl(t, tb, ix)) {
        // fine boundary : a STATIC table read is pure -- the condition
        // reaches the index cone, never the table definition
        conditionAnnotation(ix, nc);
        conditionAnnotation(tb, gGlobal->nil);
    } else {
        // general annotation case
        // Annotate the sub signals with nc
        tvec subsig;
        int  n = getSubSignals(t, subsig);
        if (n > 0 && !isSigGen(t)) {
            for (int i = 0; i < n; i++) {
                conditionAnnotation(subsig[i], nc);
            }
        }
    }
}

/*****************************************************************************
 CS : compile a signal
 *****************************************************************************/

/**
 * Test if a signal is already compiled
 * @param sig the signal expression to compile.
 * @param name the string representing the compiled expression.
 * @return true is already compiled
 */
bool ScalarCompiler::getCompiledExpression(Tree sig, string& cexp)
{
    return fCompileProperty.get(sig, cexp);
}

/**
 * Set the string of a compiled expression is already compiled
 * @param sig the signal expression to compile.
 * @param cexp the string representing the compiled expression.
 * @return the cexp (for commodity)
 */
string ScalarCompiler::setCompiledExpression(Tree sig, const string& cexp)
{
    string old;
    if (fCompileProperty.get(sig, old) && (old != cexp)) {
        // stringstream error;
        // error << "ERROR already a compiled expression attached : " << old << " replaced by " <<
        // cexp << endl; throw faustexception(error.str());
    }

    fCompileProperty.set(sig, cexp);
    return cexp;
}

/*****************************************************************************
 vector name property
 *****************************************************************************/

/**
 * Set the vector name property of a signal, the name of the vector used to
 * store the previous values of the signal to implement a delay.
 * @param sig the signal expression.
 * @param vecname the string representing the vector name.
 * @return true is already compiled
 */

void ScalarCompiler::setVectorNameProperty(Tree sig, const string& vecname)
{
    faustassert(vecname.size() > 0);
    fVectorProperty.set(sig, vecname);
}

/**
 * Get the vector name property of a signal, the name of the vector used to
 * store the previous values of the signal to implement a delay.
 * @param sig the signal expression.
 * @param vecname the string where to store the vector name.
 * @return true if the signal has this property, false otherwise
 */

bool ScalarCompiler::getVectorNameProperty(Tree sig, string& vecname)
{
    return fVectorProperty.get(sig, vecname);
}

/**
 * Make sure sig has a vector name property, if not use the one passed in parameter.
 * @param a name in case not already named
 * @param sig the signal expression.
 * @return the vector name associated with sig
 */

std::string ScalarCompiler::ensureVectorNameProperty(const std::string altname, Tree sig)
{
    std::string vecname;
    if (!getVectorNameProperty(sig, vecname)) {
        vecname = altname;
        setVectorNameProperty(sig, vecname);
    }
    return vecname;
}

/**
 * Compile a signal
 * @param sig the signal expression to compile.
 * @return the C code translation of sig as a string
 */

string ScalarCompiler::CS(Tree sig)
{
    if (fControlContext) {
        return controlCS(sig);
    }
    if (fCutOn) {
        return cutCS(sig);
    }
    return CSplain(sig);
}

string ScalarCompiler::CSplain(Tree sig)
{
    // contextor contextRecursivness;
    string code;

    if (!getCompiledExpression(sig, code)) {
// not compiled yet
/*
 if (getRecursivness(sig) != contextRecursivness.get()) {
    contextRecursivness.set(getRecursivness(sig));
 }
 */
#ifdef TRACE
        int step = gGlobal->gSTEP;
        std::cerr << "\n"
                  << step << " [order: " << fScheduleOrder[sig] << "] "
                  << "::" << sig << "\t: generateCode( " << ppsig(sig, 10) << " )" << std::endl;
#endif
        if (fSettled && !fClass->fConeMode && inCone(sig)) {
            // a root of the cone read outside it : its value in a temporary declared before the
            // loop, written by the cone, which the settled loop reads as a constant
            fClass->fConeMode = true;
            code              = generateCode(sig);
            static const std::regex simple(R"(^\s*[A-Za-z_][A-Za-z0-9_]*\s*$|^\s*[-+0-9.eEf]+\s*$)");
            if (!std::regex_match(code, simple)) {
                std::string ctype, vname;
                getTypedNames(getCertifiedSigType(sig), "Temp", ctype, vname);
                fClass->addExecCode(Statement("", subst("$0 \t$1 = $2;", ctype, vname, code)));
                code = vname;
            }
            fClass->fConeMode = false;
        } else if (fClass->fConeMode && !inCone(sig)) {
            fClass->fConeMode = false;
            code              = generateCode(sig);
            fClass->fConeMode = true;
        } else {
            code = generateCode(sig);
        }
        setCompiledExpression(sig, code);

#ifdef TRACE
        std::cerr << "\n"
                  << step << " [order: " << fScheduleOrder[sig] << "] "
                  << "::" << sig << "\t: ============> " << code << std::endl;
#endif
    }
    return code;
}

/*****************************************************************************
 Loop-split emission (experimental, -ls / -ls-sched / -ls-R / -ls-U)
 *****************************************************************************/

/**
 * Thrown during the pre-scan when the program uses a construct the loop-split
 * emitter does not handle yet; the caller falls back to classic emission.
 */
class LoopSplitUnsupported {
   public:
    std::string fWhat;
    bool        fIntentional;  // deliberate route to classic, not a coverage gap
    LoopSplitUnsupported(const std::string& w, bool intentional = false)
        : fWhat(w), fIntentional(intentional)
    {
    }
};

/**
 * Emit the program as a DAG of loops (one per materialized signal: recursive
 * projection, delayed signal, shared sample-rate subexpression, output),
 * instead of one big sample loop. Mutually dependent signals (recursive
 * groups and their satellites) are collapsed into a single loop (Tarjan)
 * whose members are computed in instantaneous-dependency order.
 *
 * Every materialized signal owns a buffer of gVecSize (+ maxDelay) samples;
 * cross-loop reads are indexed accesses, delayed reads look back into the
 * buffer prefix, which is shifted at the end of each sub-block. This is the
 * loop structure of the loop-merging model (../loop-splitting), emitted for
 * real, with a selectable intra-loop op order:
 *   df    depth-first (the control: the natural recursive order)
 *   bf    breadth-first by dependency levels (maximal ILP exposure)
 *   model pressure-aware list scheduler under (R, U), calls preferring
 *         cycles with at most 8 live values (the callee-saved constraint)
 */
class LoopSplitEmitter {
   public:
    LoopSplitEmitter(ScalarCompiler* C, OccMarkup* occ, Tree key)
        : fC(C), fClass(C->fClass), fSN(occ, key)
    {
    }

    void emit(Tree L, const std::vector<Tree>& sched, int nouts);

   private:
    ScalarCompiler* fC;
    Klass*          fClass;
    SuperNodeGraph  fSN;  // the partition (single source of truth)

    // per-buffer emission decisions (materialized index -> ...)
    std::vector<std::string> fBufName;
    std::vector<int>         fAliasIx;  // tap aliasing: member -> producer index (-1: own buffer)
    std::vector<int>         fAliasD;   //   and the constant delay into the producer's history
    std::vector<int>         fMaxD;
    std::vector<bool>        fIsInt;
    std::vector<bool>        fLocal;  // maxDelay == 0: chunk-local buffer
    std::vector<bool> fRing;      // maxDelay > gMaxCopyDelay: masked ring buffer
    std::vector<int>  fRingMask;  // per ring buffer: size - 1 (power of two)
    bool              fHasRing = false;  // at least one ring: emit the fLSIota index

    // per-loop op DAG under scheduling
    struct LSOp {
        std::string code;              // expression, or full statement for stores
        std::vector<int> deps;
        bool isStore = false;
        bool isCall  = false;
        bool isInt   = false;
        int  shape   = 0;  // shadow-side shape tag (emitted ops use their
                           // digit-erased code string instead; see emitLoop)
        int  weight  = 1;  // issue slots consumed (composite ops : a matrix
                           // row op is one INDIVISIBLE op priced at its
                           // vectorized reduction tariff, see the Sum arm)
    };
    std::vector<LSOp>   fOps;
    std::map<Tree, int, treeorder> fOpOf;      // sample-rate op tree -> index in fOps
    std::map<int, int>  fStoreOf;   // materialized index -> its store op
    int                 fLoopNo = 0;  // emission counter, gives each loop a stable id

    // the matrix form (spec LA-FORME-MATRICE) : detected families and the
    // row-op emission regime gate (-mxr)
    MatrixPlans fMatrix;
    bool        fRowOp = false;

    // the hierarchical grouping (spec LE-GROUPEMENT-HIERARCHIQUE) : the
    // deposit tree. Producers : the super-node partition (Loop layer)
    // and the matrix families (Atomic "matrix-row"). The walk consults
    // the tree ; the regimes keep their private data (fMatrix).
    GroupPlan fPlan;

    void buildGroupPlan()
    {
        fPlan = GroupPlan();
        std::map<int, int> loopNode;  // block -> Loop node id
        for (int b = 0; b < fSN.blockCount(); b++) {
            GroupNode ln{GroupNode::kLoop};
            int       lid = fPlan.add(std::move(ln), 0);
            loopNode[b]   = lid;
            for (int m : fSN.blockMembers(b)) {
                Tree s   = fSN.materialized()[m];
                auto row = fMatrix.rowOf.find(s);
                if (fRowOp && row != fMatrix.rowOf.end()) {
                    // a materialized matrix row : Atomic wrapping its leaf
                    GroupNode an{GroupNode::kAtomic};
                    an.regime     = "matrix-row";
                    an.a          = row->second.first;
                    an.b          = row->second.second;
                    const int n   = (int)fMatrix.families[an.a].tuple.size();
                    an.weight     = std::max(1, (n + 3) / 4 + (n + 2) / 4);
                    int aid       = fPlan.add(std::move(an), lid);
                    fPlan.atomOf.emplace(s, aid);
                    fPlan.leaf(s, m, aid);
                } else {
                    fPlan.leaf(s, m, lid);
                }
            }
        }
        if (fRowOp) {
            // non-materialized rows (claimed expressions) : Atomic under
            // the root -- their loop is only known at consumption time
            for (auto& [s, fr] : fMatrix.rowOf) {
                if (fPlan.atomOf.count(s)) {
                    continue;
                }
                GroupNode an{GroupNode::kAtomic};
                an.regime   = "matrix-row";
                an.a        = fr.first;
                an.b        = fr.second;
                const int n = (int)fMatrix.families[an.a].tuple.size();
                an.weight   = std::max(1, (n + 3) / 4 + (n + 2) / 4);
                int aid     = fPlan.add(std::move(an), 0);
                fPlan.atomOf.emplace(s, aid);
                fPlan.leaf(s, -1, aid);
            }
        }
    }
    std::map<int, std::string> fMatTable;  // family -> coefficient table field
    std::map<int, bool>        fMatRecBlock;  // block -> carries a recurrence

    // a block carries a recurrence iff its in-block reference graph has a
    // cycle. The row regime claims ONLY those spans : there the sample
    // loop is serial anyway and the row shape wins ; in a feedforward
    // span clang vectorizes ACROSS SAMPLES, and the gather array's
    // per-iteration overwrite is a WAR dependence that kills it
    // (matrix.dsp : x1.73 against the chain, measured).
    bool blockHasRecurrence(int b)
    {
        if (b < 0) {
            return false;  // output-only spans are feedforward
        }
        auto it = fMatRecBlock.find(b);
        if (it != fMatRecBlock.end()) {
            return it->second;
        }
        const std::vector<int>& mem = fSN.blockMembers(b);
        std::set<int>           inb(mem.begin(), mem.end());
        bool                    cyc = false;
        for (int s : mem) {
            std::vector<int> st{s};
            std::set<int>    vis;
            while (!st.empty() && !cyc) {
                int u = st.back();
                st.pop_back();
                for (int v : fSN.refs(u)) {
                    if (v == s) {
                        cyc = true;
                        break;
                    }
                    if (inb.count(v) && vis.insert(v).second) {
                        st.push_back(v);
                    }
                }
            }
            if (cyc) {
                break;
            }
        }
        fMatRecBlock[b] = cyc;
        return cyc;
    }
    // family -> (operand vector name, its gather op ids), valid for the
    // CURRENT loop span only (reset with fOpOf)
    std::map<int, std::pair<std::string, std::vector<int>>> fMatGather;
    std::map<int, std::vector<bool>> fMatResolved;  // which columns are gathered
    // (first gather op id, (vector name, size)) : emitLoop declares the
    // vectors whose gather ops fall in its [lo, hi) span
    std::vector<std::pair<int, std::pair<std::string, int>>> fMatDecls;

    // shorthands into the shared criteria
    static bool isNum(Tree t) { return SuperNodeGraph::isNum(t); }
    static bool isSlow(Tree t) { return SuperNodeGraph::isSlow(t); }
    static Tree defOf(Tree m) { return SuperNodeGraph::defOf(m); }
    static bool isCallPrim(const std::string& n) { return SuperNodeGraph::isCallPrim(n); }
    static void delayBounds(Tree y, int& dmin, int& dmax, bool& dvar)
    {
        SuperNodeGraph::delayBounds(y, dmin, dmax, dvar);
    }

    // ---- pre-scan: refuse constructs the emitter cannot handle yet.
    // Mirrors walk()'s dispatch exactly, and throws BEFORE anything has been
    // written, so the caller can fall back to classic emission cleanly.

    void prescan(Tree t, std::set<Tree, treeorder>& seen)
    {
        int  i;
        Tree x, y, z, sel, w, ff, largs, tb, size, gen, ri, label;
        if (seen.count(t)) {
            return;
        }
        seen.insert(t);
        if (isNum(t) || isSigInput(t, &i)) {
            return;
        }
        if (isSigAttach(t, x, y) && !isSlow(y)) {
            prescan(x, seen);
            prescan(y, seen);
            return;
        }
        if (isSlow(t)) {
            return;  // handled by the scalar machinery, outside the loops
        }
        if (isSigDelay(t, x, y)) {
            prescan(x, seen);
            prescan(y, seen);
            return;
        }
        if (isProj(t, &i, w)) {
            Occurrences* o = fC->fOccMarkup ? fC->fOccMarkup->retrieve(t) : nullptr;
            if (o && o->getMaxDelay() == 0) {
                // zero-delay recursion (a feedback the rewriting reduced to
                // nothing, echo_bug) : the classic emitter has a dedicated
                // idiom (a plain local), the -ls emission would reference
                // its name across worlds -- route the whole program back
                throw LoopSplitUnsupported("zero-delay recursive projection");
            }
            prescan(defOf(t), seen);
            return;
        }
        if (isSigBinOp(t, &i, x, y)) {
            prescan(x, seen);
            prescan(y, seen);
            return;
        }
        if (sigXtendedData(t)) {
            for (int k = 0; k < t->arity(); k++) {
                prescan(t->branch(k), seen);
            }
            return;
        }
        if (isSigFFun(t, ff, largs)) {
            for (int k = 0; k < ffarity(ff); k++) {
                prescan(nth(largs, k), seen);
            }
            return;
        }
        if (isSigSelect2(t, sel, x, y)) {
            prescan(sel, seen);
            prescan(x, seen);
            prescan(y, seen);
            return;
        }
        if (isSigIntCast(t, x) || isSigBitCast(t, x) || isSigFloatCast(t, x)) {
            prescan(x, seen);
            return;
        }
        if (isSigRDTbl(t, tb, ri)) {
            if (isSigWRTbl(tb, size, gen)) {
                prescan(ri, seen);  // read-only table: fine
                return;
            }
            throw LoopSplitUnsupported("rwtable");
        }
        if (isSigVBargraph(t, label, x, y, z) || isSigHBargraph(t, label, x, y, z)) {
            prescan(z, seen);
            return;
        }
        if (isSigAssertBounds(t, x, y, z)) {
            prescan(z, seen);
            return;
        }
        if (isSigTemp(t, x)) {
            // staging barrier : transparent here -- the split emitter
            // stages per instruction anyway, the barrier dissolves into
            // its machine model
            prescan(x, seen);
            return;
        }
        if (tvec V; isSigSum(t, V) || kernelWorkVec(t, V)) {
            // the n-ary Sum and the FIR : V = terms for Sum, [source,
            // c0..cn] for FIR
            for (Tree b : V) {
                prescan(b, seen);
            }
            return;
        }
        if (tvec V; isSigIIR(t, V)) {
            for (size_t k = 0; k < V.size(); k++) {  // the input, then the coefficients
                prescan(V[k], seen);
            }
            return;
        }
        if (Tree p; isIrmNode(t, x, p)) {
            // the node reads itself at delay 1 : the occurrences give it a history
            prescan(x, seen);
            prescan(p, seen);
            if (Tree wx = irmInputWeight(p)) {
                prescan(wx, seen);
            }
            return;
        }
        if (isSigBpf(t)) {
            if (BpfTable bt; bpfTableOf(t, bt)) {
                throw LoopSplitUnsupported("Bpf table");
            }
            for (int k = 0; k < t->arity(); k++) {
                prescan(t->branch(k), seen);
            }
            return;
        }
        if (Tree c, a, b; isSigProd(t) || isSigNeg(t, x) || isSigFrac(t, x) || isSigCfrac(t, x) ||
                          isSigTpt(t, x) || isSigMix(t, c, a, b) || isComputeSignal(t)) {
            for (int k = 0; k < t->arity(); k++) {
                prescan(t->branch(k), seen);
            }
            return;
        }
        std::ostringstream what;
        what << "signal " << t->node();
        throw LoopSplitUnsupported(what.str());
    }

    // ---- body construction: expression walk producing the op DAG ----

    int newOp(const std::string& code, std::vector<int> deps, bool isStore, bool isCall,
              bool isInt)
    {
        LSOp op;
        op.code    = code;
        op.deps    = std::move(deps);
        op.isStore = isStore;
        op.isCall  = isCall;
        op.isInt   = isInt;
        fOps.push_back(op);
        return (int)fOps.size() - 1;
    }

    // an operand is either an inline leaf (kind 0) or an op reference (kind 1)
    struct Operand {
        int         op = -1;   // -1: inline leaf
        std::string code;
    };

    std::string operandCode(const Operand& o) const
    {
        return (o.op < 0) ? o.code : subst("tls$0", T(o.op));
    }

    void addDep(std::vector<int>& deps, const Operand& o)
    {
        if (o.op >= 0) {
            deps.push_back(o.op);
        }
    }

    static Operand leafOperand(const std::string& code)
    {
        Operand o;
        o.code = code;
        return o;
    }

    // the walk of t gave a name or a number computed outside the loops : a slow signal
    // that has no buffer of its own (a delayed slow signal is read from its buffer)
    bool slowLeaf(Tree t, const Operand& o) const
    {
        return o.op < 0 && getCertifiedSigType(t)->variability() < kSamp && fSN.indexOf(t) < 0;
    }

    // an operation of the body : $0, $1... in the pattern are the codes of the operands
    Operand bodyOp(const std::string& pattern, const std::vector<Operand>& args, bool isInt,
                   bool isCall = false)
    {
        std::vector<int>         deps;
        std::vector<std::string> codes;
        for (const Operand& a : args) {
            addDep(deps, a);
            codes.push_back(operandCode(a));
        }
        Operand o;
        o.op = newOp(subst(pattern, codes), deps, false, isCall, isInt);
        return o;
    }

    // a part of a definition slower than the sample, an expression of slow names (a leaf),
    // stored at its rate as the scalar emission stores it ; an operation of the body stays
    // as it is, the same value
    Operand slowStore(int variability, const Operand& a, bool isInt)
    {
        if (a.op >= 0 || (variability != kKonst && variability != kBlock)) {
            return a;
        }
        return leafOperand(fC->compoundSlowStore(variability, a.code, isInt));
    }

    // the operations of emitSum and emitProd (sumLayout.hh) on the body : the slow prefix of
    // the chain stays an expression of slow names, so that it can be stored at its rate
    struct RatedOperand {
        Operand o;
        bool    slow = true;
    };
    struct ChainOps {
        LoopSplitEmitter* fE;
        int               fScc;
        bool              fInt;

        RatedOperand term(Tree t)
        {
            RatedOperand r;
            r.o    = fE->walk(t, fScc, false);
            r.slow = fE->slowLeaf(t, r.o);
            return r;
        }
        RatedOperand negatedTerm(Tree t) { return term(t); }
        RatedOperand combine(const char* real, const char* wrap, const RatedOperand& a,
                             const RatedOperand& b, bool w)
        {
            const char*  pattern = (fInt && w) ? wrap : real;
            RatedOperand r;
            r.slow = a.slow && b.slow;
            if (r.slow) {
                r.o = leafOperand(subst(pattern, a.o.code, b.o.code));
            } else {
                r.o = fE->bodyOp(pattern, {a.o, b.o}, fInt);
            }
            return r;
        }
        RatedOperand add(const RatedOperand& a, const RatedOperand& b, bool w)
        {
            return combine("($0 + $1)", "faust_wrap_add($0, $1)", a, b, w);
        }
        RatedOperand sub(const RatedOperand& a, const RatedOperand& b, bool w)
        {
            return combine("($0 - $1)", "faust_wrap_sub($0, $1)", a, b, w);
        }
        RatedOperand mul(const RatedOperand& a, const RatedOperand& b, bool w)
        {
            return combine("($0 * $1)", "faust_wrap_mul($0, $1)", a, b, w);
        }
        RatedOperand neg(const RatedOperand& a, bool w)
        {
            const char*  pattern = (fInt && w) ? "faust_wrap_sub(0, $0)" : "(-$0)";
            RatedOperand r;
            r.slow = a.slow;
            r.o    = r.slow ? leafOperand(subst(pattern, a.o.code)) : fE->bodyOp(pattern, {a.o}, fInt);
            return r;
        }
        RatedOperand zero()
        {
            RatedOperand r;
            r.o = leafOperand("0");
            return r;
        }
    };

    // the operations of the layout of the filters (sumLayout.hh, emitFIR and emitIIR) in this
    // lowering : the taps read the members' buffers, an int filter wraps
    struct FilterOps {
        LoopSplitEmitter* fE;
        int               fScc;
        Tree              fNode;  // the FIR or the IIR
        int               fSrc;   // the buffer of the source of the FIR, or of the fused FIR
        bool              real;

        bool    fixed(Tree) { return true; }
        Operand input()
        {
            tvec V;
            isSigIIR(fNode, V);
            return fE->walk(V[0], fScc, false);
        }
        Operand self(int d) { return fE->refOperand(fE->fSN.indexOf(fNode), T(d), false, fScc); }
        Operand tap(int d) { return fE->refOperand(fSrc, T(d), d == 0, fScc); }
        Operand firTap(int d) { return fE->refOperand(fSrc, T(d), d == 0, fScc); }
        bool    fusable(Tree fir)
        {
            // fused only when the FIR is no member of its own (a member is computed and stored
            // where the schedule puts it, and read here) and its source is one, and when it
            // occurs once and is neither lowered in this loop nor compiled
            tvec F;
            isSigFIR(fir, F);
            fSrc = (fE->fSN.indexOf(fir) < 0 && fE->fOpOf.find(fir) == fE->fOpOf.end() && fE->fC->firOccursOnce(fir))
                       ? fE->fSN.indexOf(F[0])
                       : -1;
            return fSrc >= 0;
        }
        Operand coef(Tree c, bool) { return fE->walk(c, fScc, false); }
        Operand mul(const Operand& a, const Operand& b)
        {
            return fE->bodyOp(real ? "($0 * $1)" : "faust_wrap_mul($0, $1)", {a, b}, !real);
        }
        Operand add(const Operand& a, const Operand& b)
        {
            return fE->bodyOp(real ? "($0 + $1)" : "faust_wrap_add($0, $1)", {a, b}, !real);
        }
        Operand sub(const Operand& a, const Operand& b)
        {
            return fE->bodyOp(real ? "($0 - $1)" : "faust_wrap_sub($0, $1)", {a, b}, !real);
        }
        Operand neg(const Operand& a) { return fE->bodyOp("(-$0)", {a}, false); }
        Operand negAdd(const Operand& a, const Operand& b) { return fE->bodyOp("(-($0 + $1))", {a, b}, false); }
        Operand zero() { return leafOperand("0"); }
    };

    // read access into a materialized signal's buffer
    std::string accessCode(int idx, const std::string& dcode) const
    {
        if (fAliasIx[idx] >= 0) {
            // aliased tap: every read redirects into the producer's history
            // (only instantaneous reads exist -- maxDelayOf == 0 guard)
            faustassert(dcode == "0");
            return accessCode(fAliasIx[idx], T(fAliasD[idx]));
        }
        if (fMaxD[idx] == 0) {
            return subst("$0[i]", fBufName[idx]);
        }
        if (fRing[idx]) {
            if (dcode == "0") {
                return subst("$0[(fLSIota+i)&$1]", fBufName[idx], T(fRingMask[idx]));
            }
            return subst("$0[(fLSIota+i-($2))&$1]", fBufName[idx], T(fRingMask[idx]), dcode);
        }
        if (dcode == "0") {
            return subst("$0[$1+i]", fBufName[idx], T(fMaxD[idx]));
        }
        return subst("$0[$1+i-($2)]", fBufName[idx], T(fMaxD[idx]), dcode);
    }

    // store destination for a materialized signal's buffer
    std::string storeCode(int idx) const
    {
        if (fMaxD[idx] == 0) {
            return subst("$0[i]", fBufName[idx]);
        }
        if (fRing[idx]) {
            return subst("$0[(fLSIota+i)&$1]", fBufName[idx], T(fRingMask[idx]));
        }
        return subst("$0[$1+i]", fBufName[idx], T(fMaxD[idx]));
    }

    // the value of materialized idx at the LAST sample of the chunk, read
    // d samples back -- valid after the loops and before the Zone3Post
    // shifts (where the display captures are taken)
    std::string lastCode(int idx, int d) const
    {
        if (fAliasIx[idx] >= 0) {
            return lastCode(fAliasIx[idx], fAliasD[idx] + d);
        }
        if (fMaxD[idx] == 0) {
            faustassert(d == 0);
            return subst("$0[count-1]", fBufName[idx]);
        }
        if (fRing[idx]) {
            return subst("$0[(fLSIota+count-1-$2)&$1]", fBufName[idx], T(fRingMask[idx]), T(d));
        }
        return subst("$0[$1+count-1-$2]", fBufName[idx], T(fMaxD[idx]), T(d));
    }

    // a display capture point resolves to the input buffer, to its own
    // vector, or to the writer's history under a constant delay
    bool captureResolvable(Tree p) const
    {
        int  k, dmin, dmax;
        bool dvar;
        Tree x, y;
        if (isSigInput(p, &k) || fSN.indexOf(p) >= 0) {
            return true;
        }
        if (isSigDelay(p, x, y)) {
            delayBounds(y, dmin, dmax, dvar);
            return !dvar && fSN.indexOf(x) >= 0;
        }
        return false;
    }
    std::string captureCode(Tree p) const
    {
        int  k, dmin, dmax;
        bool dvar;
        Tree x, y;
        if (isSigInput(p, &k)) {
            // the block's buffer, not input<k> : that one points into the current chunk
            return subst("$1input[$0][count-1]", T(k), icast());
        }
        int ix = fSN.indexOf(p);
        if (ix >= 0) {
            return lastCode(ix, 0);
        }
        faustassert(isSigDelay(p, x, y));
        delayBounds(y, dmin, dmax, dvar);
        return lastCode(fSN.indexOf(x), dmin);
    }
    void emitDisplayCaptures();

    // reference to materialized idx read at delay dcode. An instantaneous
    // read of a producer living in the SAME loop is scalarized: it
    // references the producer's root value directly (a register), not the
    // buffer -- this is what makes fusion pay. The store still happens for
    // external readers; d0-topological member order guarantees the root
    // exists. Variable delays that may be 0 keep the buffer access with a
    // dependency on the store (the runtime delay may be positive).
    std::map<int, Operand> fRootOf;  // materialized index -> its body root

    // per-loop streams : read keys (buffer, delay/16 -- delays within one
    // cache line form ONE stream for the prefetcher ; -1 : variable
    // delay) and written buffers. Filled during the current block's walk,
    // read by emitLoop, cleared between blocks.
    std::set<std::pair<int, int>> fCurReadStreams;
    std::set<int>                 fCurWriteStreams;
    // rotation locals for SELF-history reads (grain fin, lfBoost autopsy) :
    // materialized index -> max delay read this loop. A delayed read of the
    // current block's own short history through the slice buffer loads
    // slots ADJACENT to the store -- SLP bait : clang packs them into a
    // 2-lane reduction whose cross-lane add and shuffle ride the serial
    // chain (x1.6 on lfBoost against the same filter one sign away).
    // Rotating locals reproduce the classic idiom -- the state lives in
    // registers -- while the buffer store remains for the tails.
    std::map<int, int> fCurRotDepth;

    Operand refOperand(int idx, const std::string& dcode, bool maybeInstant, int curScc)
    {
        Operand o;
        if (maybeInstant && fSN.blockOf(idx) == curScc && fAliasIx[idx] < 0) {
            return fRootOf.at(idx);
        }
        {
            // a self-history read may arrive DIRECT (constant dcode) or as
            // an ALIASED TAP (the materialized read redirecting into its
            // producer's history) : resolve to the host and its delay
            int host = (fAliasIx[idx] >= 0) ? fAliasIx[idx] : idx;
            int dR   = -1;
            if (fAliasIx[idx] >= 0) {
                dR = fAliasD[idx];
            } else if (!dcode.empty() &&
                       dcode.find_first_not_of("0123456789") == std::string::npos) {
                dR = atoi(dcode.c_str());
            }
            if (curScc >= 0 && dR >= 1 && fSN.blockOf(host) == curScc && !fRing[host] &&
                fMaxD[host] > 0 && fMaxD[host] <= gGlobal->gMaxCopyDelay) {
                int& dep = fCurRotDepth[host];
                dep      = std::max(dep, dR);
                o.code   = subst("wr$0d$1", T(host), T(dR));
                return o;  // register-resident history, no memory stream
            }
        }
        o.code = accessCode(idx, dcode);
        {
            int host = (fAliasIx[idx] >= 0) ? fAliasIx[idx] : idx;
            int d    = atoi(dcode.c_str());  // constant delays only reach here
            fCurReadStreams.insert({host, d / 16});
        }
        // an instantaneous read that goes THROUGH a buffer (aliased tap at
        // zero offset) reads the very slot the host's store writes this
        // iteration : inside the host's own loop the write must precede the
        // read. The direct-root path above gets that ordering for free ; the
        // buffer path must carry the RAW edge explicitly -- without it every
        // intra-loop order beyond creation order is legally allowed to emit
        // the read first (model and df disagreed bit-exactly on zitaRev and
        // reverbTank precisely here).
        if (maybeInstant) {
            int host = (fAliasIx[idx] >= 0) ? fAliasIx[idx] : idx;
            int dEff = (fAliasIx[idx] >= 0) ? fAliasD[idx] : 0;  // dcode == "0"
            if (dEff == 0 && fSN.blockOf(host) == curScc) {
                auto st = fStoreOf.find(host);
                if (st != fStoreOf.end()) {
                    o.op = newOp(o.code, {st->second}, false, false, fIsInt[idx]);
                    o.code.clear();
                }
            }
        }
        return o;
    }

    Operand walk(Tree t, int curScc, bool root)
    {
        int     i;
        int64_t i64;
        double  r;
        Tree    x, y, z, sel, ff, largs, tb, size, gen, ri, label;
        Operand o;

        // shared sample-rate op already walked in this loop
        auto shared = fOpOf.find(t);
        if (!root && shared != fOpOf.end()) {
            o.op = shared->second;
            return o;
        }

        // materialized signals referenced from a body become buffer reads
        if (!root && fSN.indexOf(t) >= 0) {
            return refOperand(fSN.indexOf(t), "0", true, curScc);
        }
        if (isSigInt(t, &i)) {
            o.code = T(i);
            return o;
        }
        if (isSigInt64(t, &i64)) {
            o.code = T(i64);
            return o;
        }
        if (isSigReal(t, &r)) {
            o.code = realLiteral(r);
            return o;
        }
        if (isSigInput(t, &i)) {
            o.code = subst("$1input$0[i]", T(i), icast());
            fCurReadStreams.insert({-1000 - i, 0});  // one stream per input channel
            return o;
        }
        if (isSigAttach(t, x, y) && !isSlow(y)) {
            Operand ox = walk(x, curScc, false);
            Operand oy = walk(y, curScc, false);
            std::vector<int> deps;
            addDep(deps, ox);
            addDep(deps, oy);
            o.op = newOp(operandCode(ox), deps, false, false,
                         getCertifiedSigType(t)->nature() == kInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSlow(t)) {
            o.code = fC->CS(t);  // scalar machinery, code lives outside the loops
            return o;
        }
        if (tvec V; kernelWorkVec(t, V)) {
            // stage 1 : plain weighted taps (the scalar regimes -- sliding
            // sum, symmetric pre-add -- need chunk-carried state and wait).
            // V[0] = source read at delays 0..n-1 ; taps at delay >= 1 give
            // the source occurrence marks that MATERIALIZE it (inputs
            // included, as copy members)
            if (V.size() == 2) {  // simple gain, source read at 0 only
                Operand a = walk(V[0], curScc, false);
                Operand c = walk(V[1], curScc, false);
                std::vector<int> deps;
                addDep(deps, a);
                addDep(deps, c);
                o.op = newOp(subst("($0) * ($1)", operandCode(c), operandCode(a)), deps,
                             false, false, getCertifiedSigType(t)->nature() == kInt);
                fOpOf[t] = o.op;
                return o;
            }
            const int ix = fSN.indexOf(V[0]);
            faustassert(ix >= 0);
            // lowering at scheduling time : one product op per tap, then a chain of adds, in
            // the layout of generateFIR (sumLayout.hh, emitFIR)
            FilterOps fops{this, curScc, t, ix, getCertifiedSigType(t)->nature() != kInt};
            o = emitFIR<Operand>(t, V, fops);
            if (o.op >= 0) {
                fOpOf[t] = o.op;
            }
            return o;
        }
        if (isSigDelay(t, x, y)) {
            int  dmin, dmax;
            bool dvar;
            delayBounds(y, dmin, dmax, dvar);
            int ix = fSN.indexOf(x);
            if (ix < 0) {
                // delay of a non-materialized signal: slow/constant, transparent
                return walk(x, curScc, false);
            }
            if (!dvar) {
                return refOperand(ix, T(dmin), dmin == 0, curScc);
            }
            Operand oy = walk(y, curScc, false);
            std::string acc = accessCode(ix, operandCode(oy));
            fCurReadStreams.insert({(fAliasIx[ix] >= 0) ? fAliasIx[ix] : ix, -1});
            std::vector<int> deps;
            addDep(deps, oy);
            if (dmin == 0 && fSN.blockOf(ix) == curScc) {
                deps.push_back(fStoreOf.at(ix));
            }
            o.op = newOp(acc, deps, false, false, fIsInt[ix]);
            return o;
        }
        if (tvec V; isSigSum(t, V)) {
            const bool wrapInt = (getCertifiedSigType(t)->nature() == kInt);
            if (fRowOp && !wrapInt && fPlan.isAtomic(t) && blockHasRecurrence(curScc)) {
                // MATRIX ROW OP (the -ls regime of the fourth gathering) :
                // the row is ONE indivisible op spelled as an unrolled dot
                // product over TWO CONTIGUOUS ARRAYS -- the family's
                // coefficient table (a field, refilled at control rate
                // like the fSlow it copies) and a per-sample operand
                // vector gathered once per family per loop. Contiguity is
                // the point : the same rows spelled over scattered fSlow
                // scalars stayed scalar (56 live coefficients overflow 32
                // registers -- 66 reloads/sample -- and the interleaved
                // schedule starves clang's SLP seeds), while two dense
                // arrays give vector loads and a uniform reduction
                // (statespace : the 9.46 vs 7.49 residual). Zero cells
                // are gathered and multiplied too : uniformity buys the
                // vector shape, the <=10% budget bounds the waste.
                // Association follows the family's canonical column order
                // (ulp-class vs the source order, legal at onset ; the
                // regime stays out of the impulse-gate option sets). Int
                // rows stay on the chain (wrapInt spelling, excluded v1).
                const GroupNode&    at  = fPlan.atomic(t);  // regime "matrix-row"
                const int           fam = at.a, row = at.b;
                const MatrixFamily& F = fMatrix.families[fam];
                const int           n = (int)F.tuple.size();
                if (!fMatTable.count(fam)) {
                    // the table field, declared once and refilled at
                    // control rate right after the coefficients' own
                    // slow code (zone2 appends in call order)
                    std::string tab = fC->getFreshID("fMat");
                    fClass->addDeclCode(subst("$0 \t$1[$2];", ifloat(), tab,
                                              T(n * (int)F.rows.size())));
                    for (size_t r2 = 0; r2 < F.rows.size(); r2++) {
                        for (int j = 0; j < n; j++) {
                            // numeric cells (zero padding, literal
                            // weights) are spelled directly : CS's
                            // generateNumber needs an occurrence mark
                            // numbers reached only through the plan
                            // never received (the DNN crash)
                            Tree        cf = F.coef[r2][j];
                            int         ci;
                            int64_t     cl;
                            double      cr;
                            std::string cc = isSigInt(cf, &ci)     ? T(ci)
                                             : isSigInt64(cf, &cl) ? T(cl)
                                             : isSigReal(cf, &cr)  ? realLiteral(cr)
                                                                   : fC->CS(cf);
                            fClass->addZone2(subst("$0[$1] = $2;", tab,
                                                   T((int)r2 * n + j), cc));
                        }
                    }
                    fMatTable[fam] = tab;
                }
                auto git = fMatGather.find(fam);
                if (git == fMatGather.end()) {
                    // the operand vector, gathered once per loop span and
                    // shared by every row of the family in it. Cells
                    // start as constant-0 placeholder stores : a family
                    // may straddle loops, and a span must never compute
                    // operands only FOREIGN rows read (the DNN crash --
                    // walking a column no local row uses reached signals
                    // with no occurrence record). Columns are resolved
                    // below, on the first local row that reads them.
                    std::string      arr = "mxv" + T(fam);
                    std::vector<int> gops;
                    for (int j = 0; j < n; j++) {
                        gops.push_back(newOp(subst("$0[$1] = 0;", arr, T(j)), {},
                                             true, false, false));
                    }
                    fMatDecls.push_back({gops[0], {arr, n}});
                    git = fMatGather.insert({fam, {arr, gops}}).first;
                    fMatResolved[fam].assign(n, false);
                }
                {
                    std::vector<bool>& res = fMatResolved[fam];
                    for (int j = 0; j < n; j++) {
                        if (!res[j] && !isZero(F.coef[row][j])) {
                            res[j]              = true;
                            Operand          ox = walk(F.tuple[j], curScc, false);
                            std::vector<int> gd;
                            addDep(gd, ox);
                            const int g  = git->second.second[j];
                            fOps[g].code = subst("$0[$1] = $2;", git->second.first,
                                                 T(j), operandCode(ox));
                            fOps[g].deps = gd;
                        }
                    }
                }
                const std::string& tab = fMatTable[fam];
                const std::string& arr = git->second.first;
                std::string        code;
                for (int j = 0; j < n; j++) {
                    std::string term =
                        subst("$0[$1] * $2[$3]", tab, T(row * n + j), arr, T(j));
                    code = j ? code + " + " + term : term;
                }
                o.op = newOp("(" + code + ")", git->second.second, false, false, false);
                fOps[o.op].shape  = 14;
                fOps[o.op].weight = at.weight;  // the Atomic's declared weight
                fOpOf[t]          = o.op;
                return o;
            }
            // LOWERING AT SCHEDULING TIME : the revealed sum becomes a left
            // chain of BINARY ops -- each one an atom the RUM scheduler
            // places, so isomorphic kernels interleave (the monolithic
            // emission was an opaque brick for isoadj/SLP). The chain of
            // emitSum, the one of the scalar generateSum : the same
            // association, the negated terms subtracted, the slow prefix
            // stored at its rate, bit-exact ; INT sums wrap pairwise.
            ChainOps ops{this, curScc, wrapInt};
            o = emitSum<RatedOperand>(t, V, ops).o;
            if (o.op >= 0) {
                fOpOf[t] = o.op;
            }
            return o;
        }
        if (tvec V; isSigIIR(t, V)) {
            // stage 1 : DIRECT form only (y = X + sum ci*y@i) -- under -ls
            // the transposed election stands down, so the occurrence
            // self-marks size this member's buffer.
            faustassert(fSN.indexOf(t) >= 0);
            // lowering at scheduling time : the recurrence stays a chain PER KERNEL (its
            // nature) but fifty kernels' chains interleave BETWEEN them -- which is where plain
            // fusion's win on the modal banks came from. The layout of generateIIR
            // (sumLayout.hh, emitIIR), bit-exact.
            FilterOps fops{this, curScc, t, -1, getCertifiedSigType(t)->nature() != kInt};
            o = emitIIR<Operand>(t, V, fops);
            if (o.op >= 0) {
                fOpOf[t] = o.op;
            }
            return o;
        }

        // generic n-ary operation: walk the arguments, then build the op
        std::vector<Tree> args;
        std::string       code;
        bool              call  = false;
        bool              isInt = getCertifiedSigType(t)->nature() == kInt;

        if (tvec V; isSigProd(t, V)) {
            // the chain of emitProd, the one of the scalar generateProd
            ChainOps ops{this, curScc, isInt};
            o = emitProd<RatedOperand>(t, V, ops).o;
            if (o.op >= 0) {
                fOpOf[t] = o.op;
            }
            return o;
        }
        if (isSigNeg(t, x)) {
            // as generateNeg : an int negation wraps
            Operand a = walk(x, curScc, false);
            o         = bodyOp(isInt ? "faust_wrap_mul(-1, $0)" : "(-$0)", {a}, isInt);
            fOpOf[t]  = o.op;
            return o;
        }
        bool fracApprox = false;
        if (isCfFrac(t, x, fracApprox) || isSigCfrac(t, x)) {
            // as generateRemainder : x - floor(x), x - rint(x), the floor the node chose
            xtended* round = isSigCfrac(t, x) ? gGlobal->gRintPrim
                             : fracApprox     ? gGlobal->gFloorApproxPrim
                                              : gGlobal->gFloorPrim;
            Operand     a     = walk(x, curScc, false);
            std::string rcode = static_cast<xtendedCodegen*>(round)->generateCode(
                fClass, {operandCode(a)}, {getCertifiedSigType(x)});
            std::vector<int> deps;
            addDep(deps, a);
            Operand r;
            r.op     = newOp(rcode, deps, false, isCallPrim(round->name()), false);
            o        = bodyOp("($0 - $1)", {a, r}, false);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigTpt(t, x)) {
            // as generateTpt : x / (x + 1)
            Operand a = walk(x, curScc, false);
            Operand d = bodyOp("($0 + $1)", {a, leafOperand(realLiteral(1.0))}, false);
            o         = bodyOp("($0 / $1)", {a, d}, false);
            fOpOf[t]  = o.op;
            return o;
        }
        MixForm mixf = MixForm::kFromA;
        if (Tree c, a, b; isCfMix(t, c, a, b, mixf)) {
            // as generateMix : the interpolation from b, 1 - c stored at the rate of c,
            // when c may be near 1, from a otherwise (the form of the node)
            Operand oa = walk(a, curScc, false);
            Operand ob = walk(b, curScc, false);
            if (mixf == MixForm::kFromWeight) {
                // c written 1 - t : b + t * (a - b) (mixForm.hh)
                Tree tw;
                faustassert(mixComplementOf(c, tw));
                Operand ot  = walk(tw, curScc, false);
                Operand dif = bodyOp("($0 - $1)", {oa, ob}, false);
                Operand m   = bodyOp("($0 * $1)", {ot, dif}, false);
                o           = bodyOp("($0 + $1)", {ob, m}, false);
                fOpOf[t]    = o.op;
                return o;
            }
            Operand oc = walk(c, curScc, false);
            if (mixf == MixForm::kFromB) {
                const int vrc = getCertifiedSigType(c)->variability();
                Operand   w   = slowLeaf(c, oc) ? leafOperand(subst("($0 - $1)", realLiteral(1.0), oc.code))
                                            : bodyOp("($0 - $1)", {leafOperand(realLiteral(1.0)), oc}, false);
                if (vrc < getCertifiedSigType(t)->variability() && vrc != kSamp) {
                    w = slowStore(vrc, w, false);
                }
                Operand dif = bodyOp("($0 - $1)", {oa, ob}, false);
                Operand m   = bodyOp("($0 * $1)", {w, dif}, false);
                o           = bodyOp("($0 + $1)", {ob, m}, false);
            } else {
                Operand dif = bodyOp("($0 - $1)", {ob, oa}, false);
                Operand m   = bodyOp("($0 * $1)", {oc, dif}, false);
                o           = bodyOp("($0 + $1)", {oa, m}, false);
            }
            fOpOf[t] = o.op;
            return o;
        }
        bool phInv = false;
        if (Tree a, p; isCfPhase(t, a, p, phInv)) {
            // as generatePhase : (x % p) / p, the division by a product by 1/p when
            // the node says so
            const bool pInt = getCertifiedSigType(a)->nature() == kInt &&
                              getCertifiedSigType(p)->nature() == kInt;
            Operand ox = walk(a, curScc, false);
            Operand op = walk(p, curScc, false);
            Operand r;
            if (pInt) {
                r = bodyOp("($0 % $1)", {ox, op}, true);
                r = bodyOp(std::string(ifloat()) + "($0)", {r}, false);
                if (phInv) {
                    const std::string inv =
                        subst("($0 / $2($1))", realLiteral(1.0), operandCode(op), ifloat());
                    Operand oi = slowLeaf(p, op)
                                     ? slowStore(getCertifiedSigType(p)->variability(), leafOperand(inv), false)
                                     : bodyOp("(" + realLiteral(1.0) + " / " + ifloat() + "($0))", {op}, false);
                    o = bodyOp("($0 * $1)", {r, oi}, false);
                    fOpOf[t] = o.op;
                    return o;
                }
                op = bodyOp(std::string(ifloat()) + "($0)", {op}, false);
            } else {
                std::string rcode = static_cast<xtendedCodegen*>(gGlobal->gFmodPrim)
                                        ->generateCode(fClass, {operandCode(ox), operandCode(op)},
                                                       {getCertifiedSigType(a), getCertifiedSigType(p)});
                std::vector<int> deps;
                addDep(deps, ox);
                addDep(deps, op);
                r.op = newOp(rcode, deps, false, isCallPrim(gGlobal->gFmodPrim->name()), false);
            }
            o        = bodyOp("($0 / $1)", {r, op}, false);
            fOpOf[t] = o.op;
            return o;
        }
        IrmForm irmf = IrmForm::kFromState;
        if (Tree ix, ip; isCfIrm(t, ix, ip, irmf)) {
            // as generateIRM, in the form of the node : y = mix(p, x, y@1), y@1 the member's
            // own history
            const int ixSelf = fSN.indexOf(t);
            faustassert(ixSelf >= 0);
            Operand   prev = refOperand(ixSelf, "1", false, curScc);
            Operand   sx   = walk(ix, curScc, false);
            Operand   sp   = walk(ip, curScc, false);
            Tree      w    = irmInputWeight(ip);
            const int vr = std::max(getCertifiedSigType(ix)->variability(), getCertifiedSigType(ip)->variability());
            bool wslow  = false;  // the weight is a slow leaf
            auto weight = [&]() {
                // w, or 1 - p
                if (w) {
                    Operand ow = walk(w, curScc, false);
                    wslow      = slowLeaf(w, ow);
                    return ow;
                }
                wslow = slowLeaf(ip, sp);
                return wslow ? leafOperand(subst("($0 - $1)", realLiteral(1.0), sp.code))
                             : bodyOp("($0 - $1)", {leafOperand(realLiteral(1.0)), sp}, false);
            };
            if (irmf == IrmForm::kWeightedInput) {
                // ix the weighted input (1 - p) * x, a node of the computation form
                Operand m = bodyOp("($0 * $1)", {sp, prev}, false);
                o         = bodyOp("($0 + $1)", {sx, m}, false);
            } else if (irmf == IrmForm::kFromStateWeight) {
                // ip the weight, a node of the computation form
                Operand dif = bodyOp("($0 - $1)", {sx, prev}, false);
                Operand m   = bodyOp("($0 * $1)", {sp, dif}, false);
                o           = bodyOp("($0 + $1)", {prev, m}, false);
            } else if (irmf == IrmForm::kWeighted || irmf == IrmForm::kError) {
                // 1 - p from p, as generateIRM, even when the pole is written 1 - w : for p
                // in [1/2, 1], 1 - p is exact and the static gain exactly 1. The error form
                // needs the code of the block (irmErrorForm.hh), which this emission does not
                // give a node : its weighted sum
                wslow      = slowLeaf(ip, sp);
                Operand sw = wslow ? leafOperand(subst("($0 - $1)", realLiteral(1.0), sp.code))
                                   : bodyOp("($0 - $1)", {leafOperand(realLiteral(1.0)), sp}, false);
                Operand wx = (wslow && slowLeaf(ix, sx))
                                 ? slowStore(vr, leafOperand(subst("($0 * $1)", sw.code, sx.code)), false)
                                 : bodyOp("($0 * $1)", {sw, sx}, false);
                Operand m  = bodyOp("($0 * $1)", {sp, prev}, false);
                o          = bodyOp("($0 + $1)", {wx, m}, false);
            } else if (irmf == IrmForm::kFromX) {
                Operand dif = bodyOp("($0 - $1)", {prev, sx}, false);
                Operand m   = bodyOp("($0 * $1)", {sp, dif}, false);
                o           = bodyOp("($0 + $1)", {sx, m}, false);
            } else {
                Operand sw = weight();
                if (!w && wslow) {
                    const int vrp = getCertifiedSigType(ip)->variability();
                    if (vrp != kSamp) {
                        sw = slowStore(vrp, sw, false);  // 1 - p at the rate of p
                    }
                }
                Operand dif = bodyOp("($0 - $1)", {sx, prev}, false);
                Operand m   = bodyOp("($0 * $1)", {sw, dif}, false);
                o           = bodyOp("($0 + $1)", {prev, m}, false);
            }
            fOpOf[t] = o.op;
            return o;
        }
        if (Tree bx; isSigBpf(t)) {
            // as generateBpf : the chain of comparisons, x < t1 ? r0 : (x < t2 ? r1 : ... rn)
            tvec th, rg;
            isSigBpf(t, bx, th, rg);
            Operand              sx = walk(bx, curScc, false);
            std::vector<Operand> st, sr;
            for (Tree ti : th) st.push_back(walk(ti, curScc, false));
            for (Tree ri : rg) sr.push_back(walk(ri, curScc, false));
            Operand acc = sr.back();
            for (size_t k = th.size(); k-- > 0;) {
                acc = bodyOp("(($0 < $1) ? $2 : $3)", {sx, st[k], sr[k], acc}, isInt);
            }
            o = acc;
            if (o.op >= 0) {
                fOpOf[t] = o.op;
            }
            return o;
        }

        if (isSigBinOp(t, &i, x, y)) {
            Operand a = walk(x, curScc, false), b = walk(y, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            addDep(deps, b);
            call = (i == kRem) && !isInt;
            const char* wrap = binOpWraps(t, i, x, y) ? wrapHelper(i) : nullptr;
            o.op = newOp(wrap ? subst("$0($1, $2)", wrap, operandCode(a), operandCode(b))
                              : subst("($0 $1 $2)", operandCode(a), gBinOpTable[i]->fName,
                                      operandCode(b)),
                         deps, false, call, isInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (sigXtendedData(t)) {
            xtendedCodegen* p = static_cast<xtendedCodegen*>((xtended*)sigXtendedData(t));
            std::vector<std::string> acodes;
            std::vector<Type>        types;
            std::vector<int>         deps;
            for (int k = 0; k < t->arity(); k++) {
                Operand a = walk(t->branch(k), curScc, false);
                addDep(deps, a);
                acodes.push_back(operandCode(a));
                types.push_back(getCertifiedSigType(t->branch(k)));
            }
            xtendedCodegen::CallSite site(isPairedCall(t));
            o.op = newOp(p->generateCode(fClass, acodes, types), deps, false,
                         isCallPrim(p->name()), isInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigFFun(t, ff, largs)) {
            fC->addIncludeFile(ffincfile(ff));
            fC->addLibrary(fflibfile(ff));
            std::string      fcode = ffname(ff);
            std::vector<int> deps;
            fcode += '(';
            std::string sep = "";
            for (int k = 0; k < ffarity(ff); k++) {
                Operand a = walk(nth(largs, k), curScc, false);
                addDep(deps, a);
                fcode += sep + operandCode(a);
                sep = ", ";
            }
            fcode += ')';
            o.op = newOp(fcode, deps, false, true, isInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigSelect2(t, sel, x, y)) {
            Operand s = walk(sel, curScc, false);
            Operand a = walk(x, curScc, false);
            Operand b = walk(y, curScc, false);
            std::vector<int> deps;
            addDep(deps, s);
            addDep(deps, a);
            addDep(deps, b);
            o.op = newOp(subst("(($0) ? $1 : $2)", operandCode(s), operandCode(b),
                               operandCode(a)),
                         deps, false, false, isInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigIntCast(t, x)) {
            Operand a = walk(x, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            // unary plus : same type-id-parse guard as the scalar casts
            o.op = newOp(subst("int(+$0)", operandCode(a)), deps, false, false, true);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigBitCast(t, x)) {
            Operand a = walk(x, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            // the bits in the precision of the program, as generateBitCast
            const char* bits = (gGlobal->gFloatSize == 2) ? "faust_double_bits($0)" : "faust_float_bits($0)";
            o.op = newOp(subst(bits, operandCode(a)), deps, false, false, true);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigFloatCast(t, x)) {
            Operand a = walk(x, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            o.op = newOp(subst("$1(+$0)", operandCode(a), ifloat()), deps, false, false, false);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigRDTbl(t, tb, ri) && isSigWRTbl(tb, size, gen)) {
            std::string tblname;
            if (!fC->getCompiledExpression(tb, tblname)) {
                tblname = fC->setCompiledExpression(tb, fC->generateStaticTable(tb, size, gen));
            }
            Operand a = walk(ri, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            o.op = newOp(subst("$0[$1]", tblname, operandCode(a)), deps, false, false, isInt);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigVBargraph(t, label, x, y, z) || isSigHBargraph(t, label, x, y, z)) {
            // replicate the declaration side of generateXBargraph; the store
            // happens inside OUR loop, as a store-op
            std::string varname = fC->getFreshID("fbargraph");
            fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
            Tree uipath   = reverse(tl(label));
            Tree uiwidget = uiWidget(hd(label), tree(varname), t);
            fC->fUITree.addUIWidget(uipath, uiwidget);
            Operand a = walk(z, curScc, false);
            std::vector<int> deps;
            addDep(deps, a);
            int st = newOp(subst("$0 = $1;", varname, operandCode(a)), deps, true, false, false);
            o.op   = newOp(varname, {st}, false, false, false);
            fOpOf[t] = o.op;
            return o;
        }
        if (isSigAssertBounds(t, x, y, z)) {
            return walk(z, curScc, false);
        }
        if (isSigTemp(t, x)) {
            return walk(x, curScc, false);  // barrier transparent (see prescan)
        }

        std::ostringstream what;
        what << "signal " << t->node();
        throw LoopSplitUnsupported(what.str());
    }

    // ---- intra-loop scheduling strategies ----

    void emitLoop(std::ostringstream& out, int lo, int hi);
    void dumpSuperNodesDot(std::ostream& out);

    // returns the emission order of ops in [lo, hi)
    std::vector<int> scheduleSpan(int lo, int hi)
    {
        int n = hi - lo;
        std::vector<int> order;
        order.reserve(n);
        if (gGlobal->gLSSched == 0) {
            // df: creation order is the deps-first depth-first order
            for (int k = lo; k < hi; k++) {
                order.push_back(k);
            }
            return order;
        }
        if (gGlobal->gLSSched == 4 || gGlobal->gLSSched == 5) {
            // cs2/cs2b: the compositional scheduler at the op grain
            // (Schedule.hh csschedule2) -- dominator blocks, Pareto beam,
            // (R,U) grid combination. Same contract as model: deps are the
            // only constraints. cs2b = breadth-first spine.
            digraph<int> G;
            for (int k = lo; k < hi; k++) {
                G.add(k);
                for (int d : fOps[k].deps) {
                    if (d >= lo && d < hi) {
                        G.add(k, d, 0);
                    }
                }
            }
            schedule<int> S = csschedule2(G, gGlobal->gLSRegisters, gGlobal->gLSWidth, 4,
                                          nullptr, 1000000, nullptr, gGlobal->gLSSched == 5);
            for (int k : S.elements()) {
                order.push_back(k);
            }
            return order;
        }
        // dependency levels restricted to the span
        std::vector<int> level(n, 0);
        for (int k = lo; k < hi; k++) {
            int lv = 0;
            for (int d : fOps[k].deps) {
                if (d >= lo && d < hi) {
                    lv = std::max(lv, level[d - lo] + 1);
                }
            }
            level[k - lo] = lv;
        }
        if (gGlobal->gLSSched == 1) {
            // bf: stable sort by level (ties keep df order)
            std::vector<int> idx(n);
            for (int k = 0; k < n; k++) {
                idx[k] = k;
            }
            std::stable_sort(idx.begin(), idx.end(),
                             [&](int a, int b) { return level[a] < level[b]; });
            for (int k : idx) {
                order.push_back(lo + k);
            }
            return order;
        }
        if (gGlobal->gLSSched == 3) {
            // layers: natural levels with COLORS grouped inside each level --
            // the intra-loop port of the day's winning recipe at Tree grain
            // (phase-coherent monochromatic runs are what the superword
            // vectorizer packs). The shape of an op is its code with digit
            // runs erased: identifiers lose their indices, numeric literals
            // become holes -- textual isomorphism, exactly SLP's grain.
            auto norm = [](const std::string& c) {
                std::string r;
                r.reserve(c.size());
                for (char ch : c) {
                    if (!isdigit((unsigned char)ch)) {
                        r += ch;
                    }
                }
                return r;
            };
            std::vector<std::string> sh(n);
            for (int k = 0; k < n; k++) {
                sh[k] = norm(fOps[lo + k].code);
            }
            std::vector<int> idx(n);
            for (int k = 0; k < n; k++) {
                idx[k] = k;
            }
            std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) {
                if (level[a] != level[b]) {
                    return level[a] < level[b];
                }
                return sh[a] < sh[b];
            });
            for (int k : idx) {
                order.push_back(lo + k);
            }
            return order;
        }
        // model: the pressure-aware list scheduler
        order = modelSchedule(fOps, lo, hi, gGlobal->gLSRegisters, gGlobal->gLSWidth, nullptr,
                              nullptr);
        return order;
    }

    /**
     * The pressure-aware list scheduler under (R, U); calls prefer cycles
     * with at most 8 live values (callee-saved constraint). Works on any op
     * vector: the emission path passes fOps, the fusion cost oracle passes a
     * side-effect-free shadow DAG. Optionally reports the schedule length in
     * cycles and the cumulated over-pressure (sum over cycles of
     * max(0, live - R): the spill proxy).
     */
    static std::vector<int> modelSchedule(const std::vector<LSOp>& ops, int lo, int hi, int R,
                                          int U, int* cyclesOut, long* overROut,
                                          int* peakOut = nullptr,
                                          const std::vector<std::string>* shapes = nullptr)
    {
        const int        RCALLEE = 8;
        int              n       = hi - lo;
        std::vector<int> order;
        order.reserve(n);
        std::vector<int>              pending(n, 0);
        std::vector<int>              consumers(n, 0);
        std::vector<std::vector<int>> users(n);
        for (int k = lo; k < hi; k++) {
            for (int d : ops[k].deps) {
                if (d >= lo && d < hi) {
                    pending[k - lo]++;
                    consumers[d - lo]++;
                    users[d - lo].push_back(k - lo);
                }
            }
        }
        std::vector<int> height(n, 0);
        for (int k = n - 1; k >= 0; k--) {
            for (int u : users[k]) {
                height[k] = std::max(height[k], height[u] + 1);
            }
        }
        std::vector<int>  remaining = consumers;  // unread results = live
        std::vector<bool> emitted(n, false);
        std::vector<int>  birth(n, 0);  // emission index of each producer
        std::vector<int>  emittedThisCycle;
        int  live = 0, done = 0, cycles = 0, peak = 0;
        long overR = 0;
        std::vector<int> ready;
        for (int k = 0; k < n; k++) {
            if (pending[k] == 0) {
                ready.push_back(k);
            }
        }
        while (done < n) {
            emittedThisCycle.clear();
            // ops becoming ready THIS cycle wait for the next one (latency 1)
            std::vector<int> readyNow = ready;
            for (int slot = 0; slot < U && !readyNow.empty();
                 /* advanced per emitted op's weight below */) {
                // pick the best candidate (k below is span-relative)
                int best = -1, bestScore = INT_MIN;
                for (size_t c = 0; c < readyNow.size(); c++) {
                    int k = readyNow[c];
                    // freed = deps whose last use this would be
                    int freed = 0;
                    for (int d : ops[lo + k].deps) {
                        if (d >= lo && d < hi && remaining[d - lo] == 1) {
                            freed++;
                        }
                    }
                    int creates = (consumers[k] > 0) ? 1 : 0;
                    int score;
                    if (live >= R + U) {
                        // DRAIN THE OLDEST : among pressure-relieving ops,
                        // prefer the one consuming the longest-lived value.
                        // Kernel banks feeding a mix chain are the motive :
                        // height-first postponed the mix, so every kernel
                        // output stayed live until the end (bells, 53/20) ;
                        // age-first folds each kernel into the mix as soon
                        // as it lands -- the natural tile. The R+U margin
                        // (one issue width, the fastest possible reaction)
                        // leaves populations that graze R untouched : at
                        // exactly R the height order was already healthy,
                        // and disturbing it cost fu 7% on the bells.
                        int age = 0;
                        for (int d : ops[lo + k].deps) {
                            if (d >= lo && d < hi && remaining[d - lo] > 0) {
                                age = std::max(age, done - birth[d - lo]);
                            }
                        }
                        score = 1000 * (freed - creates) + std::min(age, 900);
                    } else if (live >= R) {
                        score = 1000 * (freed - creates) + height[k];
                    } else {
                        score = 1000 * height[k] + freed;
                    }
                    // calls prefer low-live cycles: penalize a call issued
                    // while more than RCALLEE values are live
                    if (ops[lo + k].isCall && live > RCALLEE) {
                        score -= 500000;
                    }
                    // STICKY-SHAPE probe (spec LE-GROUPEMENT-HIERARCHIQUE,
                    // question 1) : a mid-order affinity for the last
                    // emitted op's shape -- does DECLARED adjacency pay in
                    // the completion ? Below the 1000-scale regime terms,
                    // above the freed tie-breaks.
                    if (shapes && !order.empty() &&
                        (*shapes)[k] == (*shapes)[order.back() - lo]) {
                        score += 500;
                    }
                    if (score > bestScore) {
                        bestScore = score;
                        best      = (int)c;
                    }
                }
                if (best < 0) {
                    break;
                }
                int k = readyNow[best];
                readyNow.erase(readyNow.begin() + best);
                emitted[k] = true;
                birth[k]   = done;
                done++;
                order.push_back(lo + k);
                emittedThisCycle.push_back(k);
                // composite ops (matrix rows) consume their weight in slots
                slot += ops[lo + k].weight;
                for (int d : ops[lo + k].deps) {
                    if (d >= lo && d < hi) {
                        if (--remaining[d - lo] == 0) {
                            live--;
                        }
                    }
                }
                if (consumers[k] > 0) {
                    live++;
                }
            }
            // update the ready set: newly enabled ops become ready next cycle
            std::vector<int> newReady;
            for (int k : ready) {
                if (!emitted[k]) {
                    newReady.push_back(k);
                }
            }
            for (int k : emittedThisCycle) {
                for (int u : users[k]) {
                    if (--pending[u] == 0) {
                        newReady.push_back(u);
                    }
                }
            }
            ready = std::move(newReady);
            faustassert(!(emittedThisCycle.empty() && ready.empty() && done < n));
            cycles++;
            overR += std::max(0, live - R);
            peak = std::max(peak, live);
        }
        if (cyclesOut) {
            *cyclesOut = cycles;
        }
        if (overROut) {
            *overROut = overR;
        }
        if (peakOut) {
            *peakOut = peak;
        }
        return order;
    }

    /**
     * Fusion cost oracle: estimated per-chunk cost of running the given
     * member set as ONE loop. A side-effect-free shadow of walk() builds the
     * op/dependency structure (no CS on slow leaves, no table or UI
     * declarations, no code strings), the model scheduler prices it:
     *
     *   cost = N * (cycles + SPILL_W * overPressure) + C_L
     *
     * with N the chunk size, C_L the per-loop overhead and SPILL_W the
     * cycles charged per register-cycle above R (the spill proxy). The
     * merged-versus-separate comparison then accounts for both the saved
     * loop overhead and the pressure risk of oversized bodies.
     */
    long blockCostShadow(const std::vector<int>& members, long* overROut = nullptr,
                         int* peakOut = nullptr, bool constantsLive = true,
                         int loadWOverride = -1, bool* hasCallOut = nullptr,
                         std::vector<LSOp>* sopsOut = nullptr,
                         const std::set<int>* noBoundary = nullptr)
    {
        const long CL = gGlobal->gLSCl, SPILLW = gGlobal->gLSSpillW;
        const std::vector<Tree>& mat = fSN.materialized();
        std::vector<LSOp>        sops;
        std::map<Tree, int, treeorder>      memo;
        std::map<int, int>       rootOf;  // member -> shadow op index (-1: leaf)
        // member -> the m ops of its carried history window (see the
        // register-window pricing in the sigDelay case)
        std::map<int, std::vector<int>> carriedOps;
        std::set<int>            inSet(members.begin(), members.end());

        // a buffer load costs an issue slot (the model's Read): this is what
        // makes fusion visibly profitable to the oracle -- scalarized in-set
        // reads cost nothing, the same reads across a boundary cost a slot
        const int loadW = (loadWOverride >= 0) ? loadWOverride : gGlobal->gLSLoadW;
        // the row regime prices only member sets carrying a recurrence
        // (mirror of blockHasRecurrence : same criterion as emission)
        bool shadowRowRegime = false;
        if (fRowOp) {
            for (int s : members) {
                std::vector<int> st{s};
                std::set<int>    vis;
                while (!st.empty() && !shadowRowRegime) {
                    int u = st.back();
                    st.pop_back();
                    for (int v : fSN.refs(u)) {
                        if (v == s) {
                            shadowRowRegime = true;
                            break;
                        }
                        if (inSet.count(v) && vis.insert(v).second) {
                            st.push_back(v);
                        }
                    }
                }
                if (shadowRowRegime) {
                    break;
                }
            }
        }
        auto load = [&](Tree t, std::vector<int> deps) -> int {
            if (loadW == 0) {
                return -1;  // loads free (leaf)
            }
            int id = -1;
            for (int w = 0; w < loadW; w++) {
                LSOp o;
                o.shape = 11;
                if (id >= 0) {
                    o.deps.push_back(id);  // heavier loads: a chain of slots
                } else {
                    for (int d : deps) {
                        if (d >= 0) {
                            o.deps.push_back(d);
                        }
                    }
                }
                sops.push_back(o);
                id = (int)sops.size() - 1;
            }
            memo[t] = id;
            return id;
        };

        std::function<int(Tree, bool)> sw = [&](Tree t, bool root) -> int {
            if (!root) {
                auto sh = memo.find(t);
                if (sh != memo.end()) {
                    return sh->second;
                }
                int idx = fSN.indexOf(t);
                if (idx >= 0 && !(noBoundary && noBoundary->count(idx))) {
                    // in-set instantaneous reads are scalarized (the root
                    // value); everything else is a buffer load. A
                    // noBoundary index prices the Dissolve move : the
                    // walk descends into the definition instead.
                    if (inSet.count(idx) && rootOf.count(idx)) {
                        return rootOf[idx];
                    }
                    return load(t, {});
                }
            }
            int     i;
            Tree    x, y, z, sel, ff, largs, tb, size, gen, ri, label;
            auto op = [&](std::vector<int> deps, bool call, int shp = 0) -> int {
                LSOp o;
                for (int d : deps) {
                    if (d >= 0) {
                        o.deps.push_back(d);
                    }
                }
                o.isCall = call;
                o.shape  = shp;
                sops.push_back(o);
                int id = (int)sops.size() - 1;
                memo[t] = id;
                return id;
            };
            // shape tag of an external name (userdata, foreign functions):
            // stable small hash, offset out of the fixed tags' range
            auto nameShape = [](const std::string& nm) -> int {
                int h = 0;
                for (char c : nm) {
                    h = (h * 31 + (unsigned char)c) % 700;
                }
                return 200 + h;
            };
            // constants and slow leaves are LIVE VALUES: materialized once
            // (one shadow op, no deps, memoized per distinct tree across the
            // whole member set) and consumed at each use -- the scheduler
            // tracks their liveness like any value. This is the pressure the
            // R=16 optimum revealed: ~90 live fConst in a big body occupy
            // registers the signal-only model did not count. Sharing a
            // constant across fused members is now a fusion benefit the
            // oracle can see. (Inputs stay free: per-iteration loads, not
            // resident values -- a separate refinement.)
            if (SuperNodeGraph::isNum(t)) {
                return constantsLive ? op({}, false, 10) : -1;
            }
            if (isSigInput(t, &i)) {
                return -1;
            }
            if (isSigAttach(t, x, y) && !SuperNodeGraph::isSlow(y)) {
                return op({sw(x, false), sw(y, false)}, false, 1);
            }
            if (SuperNodeGraph::isSlow(t)) {
                return constantsLive ? op({}, false, 10) : -1;
            }
            if (tvec V; kernelWorkVec(t, V)) {
                // FAITHFUL kernel body (the bells lesson : a 3-tap kernel
                // priced as one op made every fusion comparison a fiction).
                // Per non-zero tap : a source read -- carried window when
                // the source is a fused member with a short line, a buffer
                // load otherwise, exactly like sigDelay -- a multiply for
                // non-unit coefficients (the coefficient is a live slow
                // value), and the adds that chain the taps.
                int  ix     = fSN.indexOf(V[0]);
                bool inset  = (ix >= 0) && inSet.count(ix);
                bool window = inset && fSN.maxDelayOf(mat[ix]) <= gGlobal->gMaxCopyDelay;
                int  m      = (ix >= 0) ? fSN.maxDelayOf(mat[ix]) : 0;
                if (window && m > 0) {
                    auto& w = carriedOps[ix];
                    if (w.empty()) {
                        for (int k = 0; k < m; k++) {
                            LSOp o;
                            o.shape = 13;  // carried history value
                            sops.push_back(o);
                            w.push_back((int)sops.size() - 1);
                        }
                    }
                }
                int acc = -1;
                for (size_t k2 = 1; k2 < V.size(); k2++) {
                    if (isZero(V[k2])) {
                        continue;
                    }
                    int d   = int(k2) - 1;
                    int src = -1;
                    if (d == 0 && inset && rootOf.count(ix)) {
                        src = rootOf[ix];
                    } else if (window && d >= 1 && d <= m) {
                        src = carriedOps[ix][d - 1];
                    } else if (ix >= 0) {
                        src = load(t, {});
                    } else {
                        src = sw(V[0], false);  // inlined source, costed once
                    }
                    int prod = isOne(V[k2])
                                   ? src
                                   : op({src, sw(V[k2], false)}, false, 100 + kMul);
                    acc = (acc < 0) ? prod : op({acc, prod}, false, 100 + kAdd);
                }
                return (acc >= 0) ? acc : op({}, false, 7);
            }
            if (isSigDelay(t, x, y)) {
                int  dmin, dmax;
                bool dvar;
                SuperNodeGraph::delayBounds(y, dmin, dmax, dvar);
                int ix = fSN.indexOf(x);
                if (ix >= 0) {
                    if (inSet.count(ix) && dmin == 0 && !dvar && rootOf.count(ix)) {
                        return rootOf[ix];
                    }
                    if (inSet.count(ix) && !dvar &&
                        fSN.maxDelayOf(mat[ix]) <= gGlobal->gMaxCopyDelay) {
                        // Carried history window : inside the fused loop a
                        // short line (copy class, mxd <= mcd) rides in
                        // registers -- LLVM promotes the loop-carried
                        // reads -- so a read costs no load. It is not
                        // free either : the window is m RESIDENT VALUES,
                        // priced like the live constants, and the
                        // over-pressure penalty arbitrates -- a body that
                        // can afford mxd+1 registers fuses, one that
                        // cannot is refused by its own spill cost (the
                        // budget question, answered by the model instead
                        // of a rigid mxd threshold). Across blocks the
                        // same read pays the boundary load below ; a long
                        // ring stays a load on both sides (the line
                        // persists, fusion saves nothing there).
                        int   m = fSN.maxDelayOf(mat[ix]);
                        auto& w = carriedOps[ix];
                        if (w.empty()) {
                            for (int k = 0; k < m; k++) {
                                LSOp o;
                                o.shape = 13;  // carried history value
                                sops.push_back(o);
                                w.push_back((int)sops.size() - 1);
                            }
                        }
                        int d = std::min(std::max(dmin, 1), m);
                        return w[d - 1];
                    }
                    if (dvar && !SuperNodeGraph::isSlow(y)) {
                        return load(t, {sw(y, false)});  // indexed load
                    }
                    return load(t, {});  // constant-delay buffer load
                }
                return sw(x, false);
            }
            if (isSigBinOp(t, &i, x, y)) {
                bool call = (i == kRem) && (getCertifiedSigType(t)->nature() == kReal);
                return op({sw(x, false), sw(y, false)}, call, 100 + i);
            }
            if (sigXtendedData(t)) {
                std::vector<int> deps;
                for (int k = 0; k < t->arity(); k++) {
                    deps.push_back(sw(t->branch(k), false));
                }
                const std::string nm = ((xtended*)sigXtendedData(t))->name();
                return op(deps, SuperNodeGraph::isCallPrim(nm), nameShape(nm));
            }
            if (isSigFFun(t, ff, largs)) {
                std::vector<int> deps;
                for (int k = 0; k < ffarity(ff); k++) {
                    deps.push_back(sw(nth(largs, k), false));
                }
                return op(deps, true, nameShape(ffname(ff)));
            }
            if (isSigSelect2(t, sel, x, y)) {
                return op({sw(sel, false), sw(x, false), sw(y, false)}, false, 2);
            }
            if (isSigIntCast(t, x) || isSigBitCast(t, x) || isSigFloatCast(t, x)) {
                return op({sw(x, false)}, false, 3);
            }
            if (isSigRDTbl(t, tb, ri) && isSigWRTbl(tb, size, gen)) {
                return op({sw(ri, false)}, false, 4);
            }
            if (isSigVBargraph(t, label, x, y, z) || isSigHBargraph(t, label, x, y, z)) {
                return op({sw(z, false)}, false, 5);
            }
            if (isSigAssertBounds(t, x, y, z)) {
                return sw(z, false);
            }
            if (tvec V; isSigSum(t, V)) {
                if (fRowOp && fMatrix.isRow(t) &&
                    getCertifiedSigType(t)->nature() != kInt && shadowRowRegime) {
                    // MATRIX ROW OP : the shadow mirrors the emission --
                    // per term a live coefficient and the operand (the
                    // per-term product ops disappear into the composite),
                    // one op whose weight is the vectorized reduction
                    // tariff : ceil(n/4) multiply slots + ceil((n-1)/4)
                    // add slots.
                    std::vector<int> deps;
                    int              nz = 0;
                    for (Tree b : V) {
                        if (isZero(b)) {
                            continue;
                        }
                        nz++;
                        Tree a2, b2;
                        if (isSigMul(b, a2, b2) && (SuperNodeGraph::isSlow(a2) !=
                                                    SuperNodeGraph::isSlow(b2))) {
                            deps.push_back(sw(SuperNodeGraph::isSlow(a2) ? a2 : b2, false));
                            deps.push_back(sw(SuperNodeGraph::isSlow(a2) ? b2 : a2, false));
                        } else {
                            deps.push_back(sw(b, false));
                        }
                    }
                    int id           = op(deps, false, 14);
                    sops[id].weight  = std::max(1, (nz + 3) / 4 + (nz + 2) / 4);
                    return id;
                }
                std::vector<int> deps;
                for (Tree b : V) {
                    if (!isZero(b)) {
                        deps.push_back(sw(b, false));
                    }
                }
                return op(deps, false, 6);
            }
            if (tvec V; isSigIIR(t, V)) {
                // y = X + sum a_i * y@i : the state window is 'order'
                // RESIDENT VALUES (the transposed emission keeps them in
                // scalars), each non-zero tap a multiply by a live slow
                // coefficient and an add into the recurrence.
                int acc = sw(V[0], false);
                for (size_t k2 = 1; k2 < V.size(); k2++) {
                    if (isZero(V[k2])) {
                        continue;
                    }
                    LSOp st;
                    st.shape = 13;  // carried state value
                    sops.push_back(st);
                    int sid  = (int)sops.size() - 1;
                    int prod = isOne(V[k2])
                                   ? sid
                                   : op({sid, sw(V[k2], false)}, false, 100 + kMul);
                    acc = (acc >= 0) ? op({acc, prod}, false, 100 + kAdd) : prod;
                }
                return (acc >= 0) ? acc : op({}, false, 8);
            }
            return op({}, false, 9);  // unknown: one slot, no deps
        };

        for (int m : members) {
            Tree d      = SuperNodeGraph::defOf(mat[m]);
            int  r      = sw(d, d == mat[m]);
            rootOf[m]   = r;
            LSOp store;
            if (r >= 0) {
                store.deps.push_back(r);
            }
            store.isStore = true;
            store.shape   = 12;
            sops.push_back(store);
        }
        int  cycles = 0;
        long overR  = 0;
        int  peak   = 0;
        modelSchedule(sops, 0, (int)sops.size(), gGlobal->gLSRegisters, gGlobal->gLSWidth,
                      &cycles, &overR, &peak);
        if (hasCallOut) {
            *hasCallOut = false;
            for (const LSOp& o : sops) {
                if (o.isCall) {
                    *hasCallOut = true;
                    break;
                }
            }
        }
        if (overROut) {
            *overROut = overR;
        }
        if (peakOut) {
            *peakOut = peak;
        }
        if (sopsOut) {
            *sopsOut = std::move(sops);
        }
        return (long)gGlobal->gVecSize * (cycles + SPILLW * overR) + CL;
    }

    /**
     * Normative scorer (CSFUSE par.4.1): replay ANY topological order of a
     * shadow on the (R, U) machine -- latency 1, U slots per cycle, empty
     * cycles impossible (latency 1 bounds a stall to the next cycle) --
     * with the liveness SAMPLED AT THE END OF EACH CYCLE, births counted
     * and deaths deducted. modelSchedule samples the same way; scoring
     * every scheduler's order through this one function is what makes the
     * portfolio's notes comparable by construction.
     */
    static void replayOrderScore(const std::vector<LSOp>& ops, const std::vector<int>& order,
                                 int R, int U, int* cyclesOut, long* overROut,
                                 int* peakOut = nullptr)
    {
        int              n = (int)ops.size();
        std::vector<int> consumers(n, 0);
        for (int k = 0; k < n; k++) {
            for (int d : ops[k].deps) {
                consumers[d]++;
            }
        }
        std::vector<int> remaining = consumers;
        std::vector<int> cyc(n, -1);
        int              cur = 0, slots = 0, live = 0, peak = 0;
        long             overR  = 0;
        auto             closeCycle = [&] {
            overR += std::max(0, live - R);
            peak = std::max(peak, live);
            cur++;
            slots = 0;
        };
        for (int o : order) {
            int lo = 0;
            for (int d : ops[o].deps) {
                lo = std::max(lo, cyc[d] + 1);
            }
            while (cur < lo || slots == U) {
                closeCycle();
            }
            cyc[o] = cur;
            slots++;
            for (int d : ops[o].deps) {
                if (--remaining[d] == 0 && consumers[d] > 0) {
                    live--;
                }
            }
            if (consumers[o] > 0) {
                live++;
            }
        }
        if (slots > 0) {
            closeCycle();  // the final partial cycle is sampled too
        }
        if (cyclesOut) {
            *cyclesOut = cur;
        }
        if (overROut) {
            *overROut = overR;
        }
        if (peakOut) {
            *peakOut = peak;
        }
    }

    /**
     * Order-sensitive SLP-visible features of a shadow order (RUM stage B
     * candidates): iso-adjacency and 4-packs mirror emitLoop's computation
     * with the shadow shape tag standing in for the digit-erased code
     * string ; dist is the mean order-distance from a value to its
     * consumers (x1000), the locality clang's window actually sees.
     */
    static void orderFeatures(const std::vector<LSOp>& ops, const std::vector<int>& order,
                              int* isoOut, int* packs4Out, long* distX1000Out)
    {
        int              isoadj = 0, packs4 = 0, runlen = 0, prevIx = -1;
        int              prevSh = -1;
        std::vector<int> pos(ops.size(), 0);
        for (size_t p = 0; p < order.size(); p++) {
            pos[order[p]] = (int)p;
        }
        long distSum = 0, distCnt = 0;
        for (int k : order) {
            bool dep = false;
            for (int d : ops[k].deps) {
                if (d == prevIx) {
                    dep = true;
                }
                distSum += pos[k] - pos[d];
                distCnt++;
            }
            int sh = ops[k].shape;
            if (prevIx >= 0 && sh == prevSh && !dep) {
                isoadj++;
                runlen++;
            } else {
                packs4 += (runlen + 1) / 4;
                runlen = 0;
            }
            prevSh = sh;
            prevIx = k;
        }
        packs4 += (runlen + 1) / 4;
        if (isoOut) {
            *isoOut = isoadj;
        }
        if (packs4Out) {
            *packs4Out = packs4;
        }
        if (distX1000Out) {
            *distX1000Out = distCnt ? (distSum * 1000) / distCnt : 0;
        }
    }
};

// -sng: the super-node DAG as graphviz clusters -- the -ls counterpart of
// -sg (signal graph) and -tg (task graph). One cluster per super-node,
// annotated with the model's view of its body (emission-isomorphic shadow:
// ops, peak pressure / R); one node per materialized signal (blue: recursive
// projection, green: delayed, yellow: shared instantaneous); solid edges:
// instantaneous reads (they order the members), dashed: delayed reads.
// Output loops and d >= chunk free reads are not part of the partition and
// do not appear.
void LoopSplitEmitter::dumpSuperNodesDot(std::ostream& out)
{
    const std::vector<Tree>& mat = fSN.materialized();
    out << "digraph supernodes {\n";
    out << "  rankdir=BT; node [style=filled, fontname=\"helvetica\"];\n";
    for (int b = 0; b < fSN.blockCount(); b++) {
        long overR = 0;
        int  peak  = 0;
        blockCostShadow(fSN.blockMembers(b), &overR, &peak, false, 0);
        out << "  subgraph cluster_" << b << " {\n";
        out << "    label=\"loop " << b << "  ·  " << fSN.opsEstimate(b)
            << " ops  ·  pressure " << peak << "/" << gGlobal->gLSRegisters
            << (overR > 0 ? "  ·  over-pressure!" : "") << "\";\n";
        out << "    style=rounded; color=\"#4477cc\";\n";
        for (int m : fSN.blockMembers(b)) {
            Tree        t = mat[m];
            int         i;
            Tree        w;
            const char* color = "#fdf1c9";  // shared instantaneous
            const char* kind  = "shared";
            if (isProj(t, &i, w)) {
                color = "#cfe0f5";  // recursive projection
                kind  = "rec";
            } else if (fSN.maxDelayOf(t) > 0) {
                color = "#d8ecd2";  // delayed
                kind  = "delayed";
            }
            out << "    s" << m << " [label=\"s" << m << " (" << kind;
            if (int d = fSN.maxDelayOf(t)) {
                out << ", maxd " << d;
            }
            out << ")\", fillcolor=\"" << color << "\"];\n";
        }
        out << "  }\n";
    }
    for (int i = 0; i < (int)mat.size(); i++) {
        for (int j : fSN.refs(i)) {
            bool inst = fSN.refs0(i).count(j) > 0;
            out << "  s" << j << " -> s" << i
                << (inst ? ";" : " [style=dashed, color=\"#cc7733\"];") << "\n";
        }
    }
    out << "}\n";
}

void LoopSplitEmitter::emit(Tree L, const std::vector<Tree>& sched, int nouts)
{
    // 0. refuse unsupported constructs before writing anything
    {
        std::set<Tree, treeorder> seen;
        for (Tree l = L; isList(l); l = tl(l)) {
            prescan(hd(l), seen);
        }
        for (Tree p : fC->fDisplayCapturePoints) {
            prescan(p, seen);  // the display captures are emitted too
        }
    }

    // 0-bis. the matrix form : detect the families ON THE EMITTED LIST
    // (same trees the walk will see -- hash-consing makes the plan's keys
    // pointer-exact). The row-op regime is gated while experimental.
    if (gGlobal->optionApplies(global::ScopedOption::kMatrixRows)) {
        fMatrix = revealMatrix(L);
        fRowOp  = !fMatrix.families.empty();
    }

    // 1-2. the partition (materialization, reference graph, blocks).
    // References with certified delay >= the chunk size do not constrain
    // grouping: cycles with long feedback edges split legally (the d < N
    // restriction of LOOPMERGING.md)
    // the display captures (spec SIGNAUX-ATTACHES, split path) : each
    // capture point owns a vector -- FORCED materialization -- except an
    // input (read straight from the input buffer) and a constant-delay
    // read (the writer's history holds the value)
    {
        std::set<Tree, treeorder> forced;
        for (Tree p : fC->fDisplayCapturePoints) {
            int  k, dmin, dmax;
            bool dvar;
            Tree x, y;
            if (isSigInput(p, &k)) {
                continue;
            }
            if (isSigDelay(p, x, y)) {
                delayBounds(y, dmin, dmax, dvar);
                if (!dvar) {
                    continue;
                }
            }
            forced.insert(p);
        }
        fSN.setForced(std::move(forced));
    }
    fSN.build(L, sched, gGlobal->gVecSize);

    // 2a-bis. the Dissolve move : a signal materialized ONLY for sharing
    // (not a projection, never read delayed, not an output) may be
    // cheaper INLINED in each consumer than computed once and joined --
    // the bells' mode sum wants per-mode locality, freeverb's comb sum
    // wants the shared member (x0.97). No static rule separates them
    // (three falsified in one day) : the faithful shadow oracle prices
    // both worlds per candidate, duplication included.
    if (gGlobal->gLSFuse) {
        std::set<Tree, treeorder> outs;
        for (Tree l = L; isList(l); l = tl(l)) {
            outs.insert(hd(l));
        }
        const std::vector<Tree>&  mat = fSN.materialized();
        std::set<Tree, treeorder> dissolved;
        for (int m = 0; m < int(mat.size()); m++) {
            Tree t = mat[m];
            int  pi;
            Tree pw;
            if (isProj(t, &pi, pw) || fSN.maxDelayOf(t) > 0 || outs.count(t) ||
                fSN.isForced(t)) {
                continue;
            }
            int mb = fSN.blockOf(m);
            if (fSN.blockMembers(mb).size() != 1) {
                continue;  // v1 : only singleton blocks dissolve cleanly
            }
            // consumer blocks
            std::set<int> cbs;
            for (int i = 0; i < int(mat.size()); i++) {
                if (i != m && fSN.refs(i).count(m)) {
                    cbs.insert(fSN.blockOf(i));
                }
            }
            cbs.erase(mb);
            if (cbs.empty()) {
                continue;
            }
            std::set<int>  excl{m};
            long           with = blockCostShadow(fSN.blockMembers(mb));
            long           without = 0;
            for (int cb : cbs) {
                with += blockCostShadow(fSN.blockMembers(cb));
                without += blockCostShadow(fSN.blockMembers(cb), nullptr, nullptr, true, -1,
                                           nullptr, nullptr, &excl);
            }
            if (without < with) {
                dissolved.insert(t);
            }
        }
        if (!dissolved.empty()) {
            fSN.setExcluded(std::move(dissolved));
            fSN.reset();
            fSN.build(L, sched, gGlobal->gVecSize);
        }
    }
    // every display capture must resolve to a vector (or the input
    // buffer) -- checked BEFORE anything is written, like the prescan, so
    // the classic emitter can still take over
    for (Tree p : fC->fDisplayCapturePoints) {
        if (!captureResolvable(p)) {
            throw LoopSplitUnsupported("display capture without a vector");
        }
    }

    // 2b. greedy single-consumer fusion (-ls-fuse): contract a block into
    // its only consumer when legal (quotient stays acyclic) and the merged
    // body fits the op budget. The policy of the predictor, as a walk in
    // the lattice of legal partitions.
    if (gGlobal->gLSFuse) {
        std::map<int, long> costMemo;  // block id -> shadow cost (per campaign step)
        // -- STREAM term of the oracle (prefetcher budget, measured
        // S ~ 10-16 on karplus : G4 has 9 streams and wins, G8 has 17 and
        // stalls). A stream : a real HISTORY buffer (maxDelay >= 16
        // floats -- small hot locals do not count, else the budget would
        // block the big winning fusions like frenchBell), read or
        // written, plus the input channels. Per-member keys computed
        // ONCE ; the refusal weighs the UNION of both blocks' streams.
        long streamBudget = 12;
        std::map<int, std::vector<long>> memberStreams;
        {
            const std::vector<Tree>& matv = fSN.materialized();
            for (int m = 0; m < int(matv.size()); m++) {
                std::set<long>            keys;
                std::set<Tree>            seen;
                std::function<void(Tree)> walks = [&](Tree t) {
                    if (!seen.insert(t).second) {
                        return;
                    }
                    Tree x, y;
                    int  ich;
                    if (isSigDelay(t, x, y)) {
                        int ix = fSN.indexOf(x);
                        if (ix >= 0 && fSN.maxDelayOf(matv[ix]) >= 16) {
                            interval I    = getCertifiedSigType(y)->getInterval();
                            int      dmin = int(I.lo());
                            keys.insert(long(ix) * 1000 + (dmin >= 1 ? dmin / 16 % 997 : 998));
                        }
                    } else if (isSigInput(t, &ich)) {
                        keys.insert(-1000 - ich);
                    }
                    for (int k = 0; k < t->arity(); k++) {
                        Tree br = t->branch(k);
                        if (fSN.indexOf(br) >= 0) {
                            continue;
                        }
                        walks(br);
                    }
                };
                walks(SuperNodeGraph::defOf(matv[m]));
                if (fSN.maxDelayOf(matv[m]) >= 16) {
                    keys.insert(long(m) * 1000 + 999);  // its own write
                }
                if (!keys.empty()) {
                    memberStreams[m] = std::vector<long>(keys.begin(), keys.end());
                }
            }
        }
        auto streamsUnion = [&](int b, int c) -> long {
            std::set<long> u;
            for (int blk : {b, c}) {
                for (int m : fSN.blockMembers(blk)) {
                    auto it = memberStreams.find(m);
                    if (it != memberStreams.end()) {
                        u.insert(it->second.begin(), it->second.end());
                    }
                }
            }
            return long(u.size());
        };
        auto costOfBlock = [&](int b) -> long {
            auto it = costMemo.find(b);
            if (it != costMemo.end()) {
                return it->second;
            }
            long c      = blockCostShadow(fSN.blockMembers(b));
            costMemo[b] = c;
            return c;
        };
        // fuse iff the merged loop is estimated cheaper than the two
        // separate ones (the saved C_L and the over-pressure penalty are
        // both inside the shadow cost)
        auto tryContract = [&](int b, int c) -> bool {
            if (fSN.opsEstimate(b) + fSN.opsEstimate(c) > gGlobal->gLSFuseOps) {
                return false;  // compile-time guard only: the cost oracle decides
            }
            if (!fSN.canContract(b, c)) {
                return false;
            }
            if (streamBudget > 0 && streamsUnion(b, c) > streamBudget) {
                return false;  // prefetcher stream budget
            }
            long costM = blockCostShadow(fSN.orderedUnion(b, c));
            if (costM >= costOfBlock(b) + costOfBlock(c)) {
                return false;
            }
            fSN.contract(std::min(b, c), std::max(b, c));
            costMemo.clear();  // block ids shifted
            return true;
        };
        // BEST-GAIN greedy: at each step, evaluate every candidate --
        // vertical (producer into its only consumer) and horizontal
        // (independent siblings sharing a consumer or an input) -- and apply
        // the contraction with the LARGEST estimated gain. First-win order
        // was path-dependent: on the 9x9 filter matrix it followed the
        // chains (vertical first) and locked out the measurably better
        // square tiles the oracle itself prefers when allowed to compare.
        auto gainOf = [&](int b, int c) -> long {
            if (fSN.opsEstimate(b) + fSN.opsEstimate(c) > gGlobal->gLSFuseOps) {
                return 0;  // compile-time guard only: the cost oracle decides
            }
            if (!fSN.canContract(b, c)) {
                return 0;
            }
            if (streamBudget > 0 && streamsUnion(b, c) > streamBudget) {
                return 0;  // prefetcher stream budget
            }
            long costM = blockCostShadow(fSN.orderedUnion(b, c));
            return costOfBlock(b) + costOfBlock(c) - costM;
        };
        bool changed = true;
        while (changed) {
            changed = false;
            int  nb = fSN.blockCount();
            std::set<std::pair<int, int>> cands;
            for (int b = 0; b < nb; b++) {
                std::set<int> cons = fSN.blockConsumers(b);
                if (cons.size() == 1) {
                    int c = *cons.begin();
                    cands.insert({std::min(b, c), std::max(b, c)});
                }
            }
            std::map<int, std::vector<int>> byConsumer;
            std::map<int, std::vector<int>> byInput;
            for (int b = 0; b < nb; b++) {
                for (int c : fSN.blockConsumers(b)) {
                    byConsumer[c].push_back(b);
                }
                for (int in : fSN.blockIns(b)) {
                    byInput[in].push_back(b);
                }
            }
            // third affinity: same topological depth. Disjoint parallel
            // chains (the 9x9 filter matrix: 9 ins, 9 outs, no shared sum)
            // offer no consumer/input affinity, yet same-stage segments
            // across chains are exactly the profitable square tiles. Window
            // the pairs to keep the candidate count linear.
            std::map<int, std::vector<int>> byDepth;
            {
                std::vector<int> depth(nb, 0);
                for (int b = 0; b < nb; b++) {  // blocks are topo-ordered
                    for (int d : fSN.blockDeps(b)) {
                        depth[b] = std::max(depth[b], depth[d] + 1);
                    }
                    byDepth[depth[b]].push_back(b);
                }
            }
            for (auto* groups : {&byConsumer, &byInput, &byDepth}) {
                for (auto& g : *groups) {
                    size_t win = (groups == &byDepth) ? 8 : g.second.size();
                    for (size_t i = 0; i < g.second.size(); i++) {
                        for (size_t j = i + 1; j < g.second.size() && j <= i + win; j++) {
                            cands.insert({std::min(g.second[i], g.second[j]),
                                          std::max(g.second[i], g.second[j])});
                        }
                    }
                }
            }
            long bestGain = 0;
            int  bestA = -1, bestB = -1;
            for (auto& bc : cands) {
                long g = gainOf(bc.first, bc.second);
                if (g > bestGain) {
                    bestGain = g;
                    bestA    = bc.first;
                    bestB    = bc.second;
                }
            }
            if (bestA >= 0) {
                fSN.contract(bestA, bestB);
                costMemo.clear();
                changed = true;
            }
        }
        fSN.retopo();
    }
    if (gGlobal->gDrawSuperNodes) {
        std::ofstream dotfile(subst("$0-sn.dot", gGlobal->makeDrawPath()).c_str());
        dumpSuperNodesDot(dotfile);
    }

    // 2c. degenerate partition: everything in ONE super-node (or none), and
    // the model says the body fits the register bank with room to spare
    // (peak < R, no over-pressure). Splitting has nothing to offer -- there
    // is no partition to exploit -- and the -ls emission style only adds its
    // taxes: chunk buffers where the classic emission keeps short recurrences
    // in rotating locals that live in registers (measured x1.7 on a single
    // resonlp). So route to classic emission. When the body SATURATES the
    // bank (peak == R: frenchBell 20/20, x1.9 over classic) or overflows it
    // (over-pressure: fdnRev 0.877 vs classic), the register-aware order is
    // precisely what -ls brings: keep it.
    {
        // constantsLive = false and loads free here: this check compares the
        // -ls monobloc against CLASSIC emission, so the shadow must be
        // isomorphic to what -ls would EMIT (the per-loop annotation's DAG:
        // inline delayed reads, hoisted constants), not to the oracle's
        // fusion currency where loads and constants are priced. What
        // discriminates monobloc-vs-classic is the pressure of the flowing
        // temporaries alone: m33 13/20 (classic wins, measured) vs
        // frenchBell 20/20 (-ls wins x1.9, measured).
        //
        // Two further guards, both tied to the MECHANISM of the classic
        // advantage (short recurrences as rotating locals in registers,
        // where our chunk buffers pay memory traffic -- x1.7 on m11): it
        // only exists where every member's history is short enough for the
        // rotation idiom (maxDelay <= gMaxCopyDelay), and it is voided by
        // opaque calls, where the -ls order works around the callee-saved
        // register clobber (dbmeter, log10-saturated: fused 0.51 vs
        // classic; echo, ring-buffered long delay: 0.41 -- both measured
        // AGAINST the blind version of this rule).
        long overR   = 0;
        int  peak    = 0;
        bool hasCall = false;
        bool shortD  = true;
        if (fSN.blockCount() == 1) {
            blockCostShadow(fSN.blockMembers(0), &overR, &peak, false, 0, &hasCall);
            for (int m : fSN.blockMembers(0)) {
                if (fSN.maxDelayOf(fSN.materialized()[m]) > gGlobal->gMaxCopyDelay) {
                    shortD = false;
                    break;
                }
            }
        }
        // grain fin (spec GRAIN-FIN.md) : a single super-node may still be
        // worth splitting when the OUTPUT TAILS it feeds carry real work.
        // Emitted as separate loops they are stateless -- no carried
        // dependency -- and auto-vectorize (the vec mechanism : the four
        // shelving filters at 1.46, kernel+tail split measured at vec
        // parity). The scalar shadow cannot price SIMD, so the tail term
        // is explicit : serial ops saved, minus the vectorized cost at
        // width 4, minus a per-loop tax (buffer round-trip, loop
        // overhead). Split as soon as the sum gains.
        long tailGain = 0;
        if (fSN.blockCount() <= 1) {
            std::function<long(Tree, std::set<Tree>&)> tailOps = [&](Tree t,
                                                                     std::set<Tree>& seen) -> long {
                if (seen.count(t)) {
                    return 0;  // shared sub-expression : counted once
                }
                seen.insert(t);
                int  itmp;
                Tree ff, largs, ftype, fname, ffile;
                if (isClock(t)) {
                    return 0;  // the clock of an operation that counts time : not a signal
                }
                if (isNum(t) || isSlow(t) || isSigInput(t, &itmp) || fSN.indexOf(t) >= 0) {
                    return 0;  // buffer read, constant or slow : not tail work
                }
                // descriptor-carrying signals : their structural branches
                // (signature, name, file) are not signals and must not be
                // walked -- only the real arguments count as tail work
                if (isSigFFun(t, ff, largs)) {
                    long n = 1;
                    for (Tree l = largs; isList(l); l = tl(l)) {
                        n += tailOps(hd(l), seen);
                    }
                    return n;
                }
                if (isSigFConst(t, ftype, fname, ffile) || isSigFVar(t, ftype, fname, ffile)) {
                    return 1;  // a plain external read, no signal branches
                }
                // widgets carry a label PATH (a list) among their branches :
                // a bargraph's only signal is its value arm, a soundfile
                // descriptor has none (the slow widgets never get here)
                Tree wpath, wmin, wmax, wval;
                if (isSigVBargraph(t, wpath, wmin, wmax, wval) ||
                    isSigHBargraph(t, wpath, wmin, wmax, wval)) {
                    return 1 + tailOps(wval, seen);
                }
                if (isSigSoundfile(t, wpath)) {
                    return 1;
                }
                if (isSigConvolve(t)) {
                    return 1 + tailOps(t->branch(5), seen);  // the clock and the path are not signals
                }
                long n = 1;
                for (int k = 0; k < t->arity(); k++) {
                    n += tailOps(t->branch(k), seen);
                }
                return n;
            };
            for (Tree l = L; isList(l); l = tl(l)) {
                std::set<Tree> seen;
                long           ops = tailOps(hd(l), seen);
                if (ops >= 2) {
                    tailGain += ops - (ops + 3) / 4 - 2;  // saved - simd cost - tax
                }
            }
        }
        // stream term : a monobloc that interleaves MANY output/input
        // streams in one loop defeats the prefetcher and the store
        // buffer even with ZERO compute ops (UITester : 30 constant
        // splats + 6 passthroughs, 9.9 ns monobloc against 2.2 split --
        // below -vec's 3.4). One stream at a time streams perfectly ;
        // the split-emission loops are exactly that. Threshold 8 : a
        // stereo program stays monobloc, the M-series prefetcher
        // tracks ~8 streams.
        bool manyStreams = (nouts + fC->fClass->inputs()) > 8;
        if (fSN.blockCount() <= 1 && overR == 0 && peak < gGlobal->gLSRegisters && !hasCall &&
            shortD && tailGain <= 0 && !manyStreams) {
            throw LoopSplitUnsupported("single super-node within the register budget", true);
        }
    }
    const std::vector<Tree>& mat = fSN.materialized();
    int                      n   = (int)mat.size();

    // 2d. the deposit tree (spec LE-GROUPEMENT-HIERARCHIQUE) : the
    // partition is FINAL here (dissolution and fusion moves done) --
    // record it, with the matrix families' Atomic deposits, before any
    // emission decision reads it.
    buildGroupPlan();

    // 3. buffers. Three flavors, by maxDelay m:
    //    m == 0                 chunk-local vector, no state
    //    0 < m <= gMaxCopyDelay class member of m+vecSize samples, the last m
    //                           shifted to the prefix at end of chunk
    //    m > gMaxCopyDelay      masked power-of-two ring buffer (a shift
    //                           would copy m samples per chunk), indexed by
    //                           the shared fLSIota advanced once per chunk
    fBufName.resize(n);
    fMaxD.resize(n);
    fIsInt.resize(n);
    fLocal.resize(n);
    fRing.resize(n);
    fRingMask.resize(n);
    // 3a. tap aliasing: a materialized CONSTANT-delay read of another
    // materialized signal owns no storage of its own -- the producer's
    // history already holds the value (the occurrences size it from this
    // very read), so every access redirects there: taps read the line.
    // The read must not be read with delay itself (maxDelayOf == 0).
    // The PARTITION is deliberately left untouched: removing taps from
    // the materialized set reshapes the greedy's affinity graph and was
    // measured +6% on the 9x9 filter matrix; emission-only elision was
    // measured time-neutral with the compute() stack divided by 3.
    fAliasIx.assign(n, -1);
    fAliasD.assign(n, 0);
    for (int i = 0; i < n; i++) {
        Tree x, y;
        if (fSN.maxDelayOf(mat[i]) != 0 || !isSigDelay(mat[i], x, y)) {
            continue;
        }
        int  dmin, dmax;
        bool dvar;
        delayBounds(y, dmin, dmax, dvar);
        int ix = fSN.indexOf(x);
        if (dvar || dmin != dmax || ix < 0) {
            continue;
        }
        fAliasIx[i] = ix;
        fAliasD[i]  = dmin;
    }
    for (int i = 0; i < n; i++) {  // resolve alias chains (delay of delay)
        while (fAliasIx[i] >= 0 && fAliasIx[fAliasIx[i]] >= 0) {
            fAliasD[i] += fAliasD[fAliasIx[i]];
            fAliasIx[i] = fAliasIx[fAliasIx[i]];
        }
    }
    int vs = gGlobal->gVecSize;
    for (int i = 0; i < n; i++) {
        fMaxD[i]  = fSN.maxDelayOf(mat[i]);
        fIsInt[i] = getCertifiedSigType(mat[i])->nature() == kInt;
        fLocal[i] = (fMaxD[i] == 0);
        fRing[i]  = (fMaxD[i] > gGlobal->gMaxCopyDelay);
        if (fAliasIx[i] >= 0) {
            fBufName[i] = "<aliased>";  // never emitted: accessCode redirects
            continue;
        }
        const char* ctype = fIsInt[i] ? "int" : ifloat();
        std::string base  = fC->getFreshID("Wls");
        if (fLocal[i]) {
            fBufName[i] = base;
            fClass->addZone2b(subst("$0 $1[$2];", ctype, base, T(vs)));
        } else if (fRing[i]) {
            int sz = 1;
            while (sz < fMaxD[i] + vs) {
                sz *= 2;
            }
            fRingMask[i] = sz - 1;
            fBufName[i]  = "f" + base;
            fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, fBufName[i], T(sz)));
            fClass->addClearCode(
                subst("for (int k=0; k<$1; k++) $0[k] = 0;", fBufName[i], T(sz)));
            fHasRing = true;
        } else {
            fBufName[i] = "f" + base;
            fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, fBufName[i], T(vs + fMaxD[i])));
            fClass->addClearCode(subst("for (int k=0; k<$1; k++) $0[k] = 0;", fBufName[i],
                                       T(vs + fMaxD[i])));
            // end-of-block shift: keep the last maxDelay samples as prefix
            fClass->addZone3Post(subst("for (int k=0; k<$1; k++) $0[k] = $0[count+k];",
                                       fBufName[i], T(fMaxD[i])));
        }
    }
    if (fHasRing) {
        fClass->addDeclCode("int \tfLSIota;");
        fClass->addClearCode("fLSIota = 0;");
        fClass->addZone3Post("fLSIota += count;");
    }

    // ---- output placement : under fusion, outputs are ordinary
    // candidates rather than one pinned loop per channel (the
    // state-space lesson : the pinned C rows sat at 43% occupancy,
    // re-reading the same streams once per channel). Each output gets a
    // HOME block -- the one producing most of the member streams it
    // reads -- and joins that block's loop when the machine model
    // accepts the pressure ; the leftovers merge with each other under
    // the same rule. Without -ls-fuse the former one-loop-per-channel
    // behaviour is kept (the plain split stays the reference).
    struct OutPlan {
        Tree expr;
        int  chan;
        int  home;
        bool placed;
    };
    std::vector<OutPlan> outPlans;
    {
        int i = 0;
        for (Tree l1 = L; isList(l1); l1 = tl(l1), i++) {
            int home = -1;
            if (gGlobal->gLSFuse) {
                std::set<Tree>            seen;
                std::map<int, int>        byBlock;
                std::function<void(Tree)> rec = [&](Tree u) {
                    if (!seen.insert(u).second) {
                        return;
                    }
                    int ix = fSN.indexOf(u);
                    if (ix >= 0) {
                        byBlock[fSN.blockOf((fAliasIx[ix] >= 0) ? fAliasIx[ix] : ix)]++;
                        return;
                    }
                    Tree var, body;
                    if (isRec(u, var, body)) {
                        if (body) {
                            rec(body);
                        }
                        return;
                    }
                    for (int k = 0; k < u->arity(); k++) {
                        rec(u->branch(k));
                    }
                };
                rec(hd(l1));
                // the LEGAL home is the LAST producing block : adopted
                // there, every stream the output reads -- at any delay --
                // has already been written this chunk (an earlier-block
                // home would read the previous chunk : bells/karplus32
                // caught it at the gate)
                for (auto& [b2, nn] : byBlock) {
                    (void)nn;
                    if (b2 > home) {
                        home = b2;
                    }
                }
            }
            outPlans.push_back({hd(l1), i, home, false});
        }
        faustassert(i == nouts);
    }
    // the unconditional build of one output's ops in the current range
    auto buildOutput = [&](OutPlan& q, int curScc) {
        fCurWriteStreams.insert(-2000 - q.chan);
        Operand          root = walk(q.expr, curScc, false);
        std::vector<int> deps;
        addDep(deps, root);
        newOp(subst("output$0[i] = $2$1;", T(q.chan), operandCode(root), xcast()), deps, true,
              false, false);
    };
    // tentative adoption : build, ask the model, roll back on refusal
    auto adoptOutput = [&](OutPlan& q, int lo, int curScc) -> bool {
        auto savedReads  = fCurReadStreams;
        auto savedWrites = fCurWriteStreams;
        auto savedRot    = fCurRotDepth;
        int  lo2         = (int)fOps.size();
        buildOutput(q, curScc);
        int  cycles = 0, peak = 0;
        long overR = 0;
        modelSchedule(fOps, lo, (int)fOps.size(), gGlobal->gLSRegisters, gGlobal->gLSWidth,
                      &cycles, &overR, &peak);
        if (overR == 0) {
            return true;  // the model absorbs it : adopted
        }
        // rollback : the merged body would spill
        fOps.resize(lo2);
        for (auto it = fOpOf.begin(); it != fOpOf.end();) {
            it = (it->second >= lo2) ? fOpOf.erase(it) : std::next(it);
        }
        fCurReadStreams  = savedReads;
        fCurWriteStreams = savedWrites;
        fCurRotDepth     = savedRot;
        return false;
    };

    // 4. loop bodies, one per block, in dependencies-first order (members
    // already come in instantaneous-dependency order) ; each block then
    // adopts the outputs it is home to, if the model accepts
    std::ostringstream loops;
    for (int b = 0; b < fSN.blockCount(); b++) {
        int lo = (int)fOps.size();
        fOpOf.clear();  // tls temporaries are loop-scoped
        fMatGather.clear();
        fMatResolved.clear();
        fCurReadStreams.clear();
        fCurWriteStreams.clear();
        fCurRotDepth.clear();
        for (int m : fSN.blockMembers(b)) {
            if (fAliasIx[m] >= 0) {
                continue;  // aliased tap: no body, no store -- reads redirect
            }
            fCurWriteStreams.insert(m);
            Tree             d    = defOf(mat[m]);
            Operand          root = walk(d, b, d == mat[m]);
            fRootOf[m]            = root;
            std::vector<int> deps;
            addDep(deps, root);
            int st = newOp(subst("$0 = $1;", storeCode(m), operandCode(root)), deps, true,
                           false, fIsInt[m]);
            fStoreOf[m] = st;
        }
        // output adoption is OPT-IN (-ls-adopt) : the campaign that
        // followed its unconditional landing measured x1.26-1.83 fusion
        // regressions on ten programs (six bells, wfs, drums, djembe,
        // modularInterp) -- two extra output stores in a large host
        // flipped clang's vectorization of the whole body -- against a
        // single -2% win (statespace fibfu, a non-elected lane). The
        // oracle that accepted it prices registers and slots, not
        // clang's SLP moods : the urns arbitrate instead.
        if (gGlobal->gLSAdopt) {
            for (auto& q : outPlans) {
                if (!q.placed && q.home == b && adoptOutput(q, lo, b)) {
                    q.placed = true;
                }
            }
        }
        int hi = (int)fOps.size();
        emitLoop(loops, lo, hi);
    }

    // 5. leftover output loops : merged greedily while the model accepts
    {
        for (size_t k = 0; k < outPlans.size(); k++) {
            if (outPlans[k].placed) {
                continue;
            }
            int lo = (int)fOps.size();
            fOpOf.clear();
            fMatGather.clear();
            fMatResolved.clear();
            fCurReadStreams.clear();
            fCurWriteStreams.clear();
            fCurRotDepth.clear();
            buildOutput(outPlans[k], -1);
            outPlans[k].placed = true;
            if (gGlobal->gLSFuse && gGlobal->gLSAdopt) {
                for (size_t j = k + 1; j < outPlans.size(); j++) {
                    if (!outPlans[j].placed && adoptOutput(outPlans[j], lo, -1)) {
                        outPlans[j].placed = true;
                    }
                }
            }
            emitLoop(loops, lo, (int)fOps.size());
        }
    }

    fClass->addZone3(loops.str());

    // 6. the display captures : once per chunk, AFTER the loops and before
    // the Zone3Post shifts, each capture scalar takes the last element of
    // its vector ; the block-rate tail (Zone4, emitted by the compiler once
    // the emission is done) computes the crowns from these scalars
    emitDisplayCaptures();
}

void LoopSplitEmitter::emitDisplayCaptures()
{
    int k = 0;
    for (Tree p : fC->fDisplayCapturePoints) {
        Type        ty    = getCertifiedSigType(p);
        std::string ctype = (ty->nature() == kInt) ? "int" : ifloat();
        std::string name  = subst("fDpyCap$0", T(k++));
        fClass->addZone2(subst("$0 \t$1;", ctype, name));
        if (int i; isSigInput(p, &i)) {
            // read before the loops, once : computed in place (-inpl), an
            // output overwrites the input buffer
            fClass->addZone2(subst("if (count > 0) $0 = $1;", name, captureCode(p)));
        } else {
            fClass->addZone3(subst("$0 = $1;", name, captureCode(p)));
        }
        fC->fDisplayCaptures[p] = name;
    }
}

// emit one inner loop covering ops [lo, hi) under the selected strategy,
// annotated with the model estimate of its quality: a perfect loop keeps
// its peak pressure within R and occupies every issue unit (occupancy 100%)
void LoopSplitEmitter::emitLoop(std::ostringstream& out, int lo, int hi)
{
    if (lo == hi) {
        return;
    }
    std::vector<int> order = scheduleSpan(lo, hi);
    int  R = gGlobal->gLSRegisters, U = gGlobal->gLSWidth;
    int  cycles = 0, peak = 0;
    long overR = 0;
    modelSchedule(fOps, lo, hi, R, U, &cycles, &overR, &peak);
    int n   = hi - lo;
    int occ = (cycles > 0) ? (100 * n) / (cycles * U) : 0;
    // iso runs at the op grain : digit-erased code strings as shapes,
    // a run breaks on shape change or direct dependency
    int isoadj = 0, packs4 = 0, runlen = 0, prevIx = -1;
    std::string prevSh;
    std::vector<int> harvest;  // solver-formed iso runs (size >= 4)
    for (int k : order) {
        std::string sh;
        sh.reserve(fOps[k].code.size());
        for (char ch : fOps[k].code) {
            if (!isdigit((unsigned char)ch)) {
                sh += ch;
            }
        }
        bool dep = false;
        if (prevIx >= 0) {
            for (int d : fOps[k].deps) {
                if (d == prevIx) {
                    dep = true;
                }
            }
        }
        if (prevIx >= 0 && sh == prevSh && !dep) {
            isoadj++;
            runlen++;
        } else {
            packs4 += (runlen + 1) / 4;
            if (runlen + 1 >= 4) {
                harvest.push_back(runlen + 1);
            }
            runlen = 0;
        }
        prevSh = sh;
        prevIx = k;
    }
    packs4 += (runlen + 1) / 4;
    if (runlen + 1 >= 4) {
        harvest.push_back(runlen + 1);
    }
    out << "// loop " << fLoopNo++ << ": " << n << " ops, model(R=" << R << ",U=" << U << "): " << cycles
        << " cycles, pressure " << peak << "/" << R << ", occupancy " << occ << "%"
        << ", iso " << isoadj << " adj / " << packs4 << " packs4"
        << ", streams " << fCurReadStreams.size() << "r+" << fCurWriteStreams.size() << "w";
    if (overR > 0) {
        out << ", over-pressure " << overR << " (spill risk)";
    }
    for (const auto& rot : fCurRotDepth) {
        // seam init : local d holds the value stored d iterations before
        // i == 0, i.e. the buffer's carried history at h - d
        for (int d = 1; d <= rot.second; d++) {
            out << "\n\t\t\t" << (fIsInt[rot.first] ? "int" : ifloat()) << " wr" << rot.first
                << "d" << d << " = " << fBufName[rot.first] << "[" << (fMaxD[rot.first] - d)
                << "];";
        }
    }
    for (const auto& d : fMatDecls) {
        // operand vectors of the matrix families gathered in this span
        if (d.first >= lo && d.first < hi) {
            out << "\n\t\t\t" << ifloat() << " " << d.second.first << "[" << d.second.second
                << "];";
        }
    }
    out << "\n\t\t\tfor (int i=0; i<count; i++) {";
    for (int k : order) {
        const LSOp& op = fOps[k];
        out << "\n\t\t\t\t";
        if (op.isStore) {
            out << op.code;
        } else {
            out << (op.isInt ? "int" : ifloat()) << " tls" << k << " = " << op.code << ";";
        }
    }
    for (const auto& rot : fCurRotDepth) {
        // rotate LAST : during the body every local still holds the
        // previous iteration's chain, whatever order the scheduler chose
        for (int d = rot.second; d >= 2; d--) {
            out << "\n\t\t\t\twr" << rot.first << "d" << d << " = wr" << rot.first << "d"
                << (d - 1) << ";";
        }
        const Operand& r = fRootOf.at(rot.first);
        if (r.op >= 0) {
            out << "\n\t\t\t\twr" << rot.first << "d1 = tls" << r.op << ";";
        } else {
            // root inlined as pure code : read the freshly stored slot back
            out << "\n\t\t\t\twr" << rot.first << "d1 = " << fBufName[rot.first] << "["
                << fMaxD[rot.first] << "+i];";
        }
    }
    out << "\n\t\t\t}\n\t\t\t";
}

// weighted depth of the tight (distance-1) recursion nests -- the
// per-sample recurrence bound II >= recMII no schedule can beat. The
// static selector of the auto-regime hybrid (-ss 10).
static int ocppTightRecMII(Tree L)
{
    auto lat2 = [](Tree t) -> int {
        int  op, i;
        Tree x, y, ff, largs;
        if (isSigInput(t, &i) || isSigDelay(t, x, y)) {
            return 4;
        }
        if (isSigBinOp(t, &op, x, y)) {
            return (op == kDiv || op == kRem)                    ? 10
               : (op == kMul || op == kAdd || op == kSub)        ? 3
                                                                 : 2;
        }
        if (isSigFFun(t, ff, largs)) {
            return 25;
        }
        return 2;
    };
    auto H      = graph2dag(cut(fullGraph(L), 2));
    int  recmii = 0;
    for (const auto& scc : H.nodes()) {
        if (scc.nodes().size() > 1) {
            auto                sk = cut(scc, 1);
            schedule<Tree>      ds = dfschedule(sk);
            std::map<Tree, int> depth;
            for (const auto& n : ds.elements()) {
                int d = 0;
                for (const auto& e : sk.destinations(n)) {
                    auto it = depth.find(e.first);
                    if (it != depth.end()) {
                        d = std::max(d, it->second);
                    }
                }
                depth[n] = d + lat2(n);
                recmii   = std::max(recmii, depth[n]);
            }
        }
    }
    return recmii;
}

/*****************************************************************************
 compileMultiSignal
 *****************************************************************************/

void ScalarCompiler::compileMultiSignal(Tree L)
{
    if (gGlobal->optionApplies(global::ScopedOption::kLazySelect)) {
        // the guarded (conditional) region is NOT pre-compiled by the
        // scheduler : it compiles in ONE recursive plunge at the first
        // guarded statement. With deep conditions kept (atom limit 8)
        // and table-index cones conditional, dx7's cascade overflows any
        // ordinary stack -- same remedy as the reveal section : a thread
        // with a 2 GB stack. Lazy-select only, the default path is
        // untouched.
        std::function<void()> body = [&]() { compileMultiSignalAux(L); };
        callWithLargeStack(body);
        return;
    }
    compileMultiSignalAux(L);
}

/*****************************************************************************
 -cut : the per-sample loop of a chunk cut in two loops (LA-COUPE-DANS-LE-SCALAIRE)
 *****************************************************************************/

namespace {

// the name of the function of the C library a node calls, empty when it calls none
static std::string cutMathCall(Tree t)
{
    static const std::set<std::string> calls = {
        "sin",  "cos",  "tan",  "asin",      "acos", "atan",  "atan2", "exp",   "exp2",  "exp10", "log",
        "log2", "log10", "pow", "remainder", "fmod", "sinh",  "cosh",  "tanh",  "asinh", "acosh", "atanh"};
    if (sigXtendedData(t) != nullptr) {
        std::string nm = ((xtended*)sigXtendedData(t))->sname();
        if (calls.count(nm)) {
            return nm;
        }
    }
    return "";
}

// the weight of a node, an estimate of its operations : n - 1 for an n-ary sum or product, 4 for
// a division or a remainder, 8 for a function of the C library, 2n - 3 for a filter of n operands,
// 0 for a projection, an input, a bargraph or an attach, 1 otherwise
int cutWeight(Tree t)
{
    tvec V;
    int  op, i;
    Tree x, y, ff, largs, label, mn, mx;
    if (isSigSum(t, V) || isSigProd(t, V)) {
        return std::max(0, int(V.size()) - 1);
    }
    if (isSigBinOp(t, &op, x, y)) {
        return (op == kDiv || op == kRem) ? 4 : 1;
    }
    if (isSigFFun(t, ff, largs)) {
        return 8;
    }
    if (sigXtendedData(t) != nullptr) {
        return cutMathCall(t).empty() ? 1 : 8;
    }
    if (isSigFIR(t, V) || isSigIIR(t, V) || kernelWorkVec(t, V)) {
        return std::max(1, 2 * int(V.size()) - 3);
    }
    if (isSigVBargraph(t, label, mn, mx, x) || isSigHBargraph(t, label, mn, mx, x) ||
        isSigAttach(t, x, y) || isProj(t, &i, x) || isSigInput(t, &i)) {
        return 0;
    }
    return 1;
}

}  // namespace

/**
 * A node every loop may read as it is : a number, a value computed once per block or less often,
 * an input (each loop reads its buffer), unless the node is read with a delay
 */
bool ScalarCompiler::cutAnywhere(Tree sig)
{
    int  k;
    Tree w;
    if (isProj(sig, &k, w)) {
        return false;  // a recursion is computed in the loop, whatever its type
    }
    // a node read with a delay writes its line in the loop, whatever its rate, a number as well
    Occurrences* o = fOccMarkup->retrieve(sig);
    if (o != nullptr && o->getMaxDelay() > 0) {
        return false;
    }
    if (isNum(sig) || !sig->getType()) {
        return true;
    }
    return getCertifiedSigType(sig)->variability() < kSamp || isSigInput(sig, &k);
}

/**
 * The breadth-first order of loop k of a cut (k < 0 : the whole loop) on the graph of its statements.
 * A statement is a node the loop stores (stmt) ; any other node is an expression compiled inside the
 * statement that reads it. A statement depends on the statements its expression reads ; a value of
 * the other loop is read in its buffer inside the expression, and is no statement of the loop. The
 * register pressure of the loop is the largest number of statement values live at once in that
 * order. Returns the nodes of the loop : each statement after the nodes of its expression
 */
static std::vector<int> cutBreadthFirst(int n, const std::vector<std::vector<int>>& preds, const std::vector<int>& part,
                                        const std::vector<char>& stmt, int k, int& pressure)
{
    auto         inLoop = [&](int v) { return k < 0 || part[v] == k; };
    digraph<int> H;
    // the statements a statement reads, through the nodes of its expression
    std::vector<char> seen(n, 0);
    for (int s = 0; s < n; s++) {
        if (!inLoop(s) || !stmt[s]) {
            continue;
        }
        H.add(s);
        std::vector<int> work(preds[s].begin(), preds[s].end());
        std::fill(seen.begin(), seen.end(), 0);
        while (!work.empty()) {
            int p = work.back();
            work.pop_back();
            if (!inLoop(p) || seen[p]) {
                continue;
            }
            seen[p] = 1;
            if (stmt[p]) {
                H.add(s, p);
            } else {
                work.insert(work.end(), preds[p].begin(), preds[p].end());
            }
        }
    }
    schedule<int> B = bfschedule(H);
    pressure        = squality(H, B.elements(), 8, 4).peak;
    // each statement after the nodes of its expression, in post-order
    std::vector<int>  order;
    std::vector<char> done(n, 0);
    auto              emit = [&](int s) {
        std::vector<std::pair<int, size_t>> stack{{s, 0}};
        done[s] = 1;
        while (!stack.empty()) {
            int    v = stack.back().first;
            size_t i = stack.back().second;
            if (i < preds[v].size()) {
                stack.back().second++;
                int p = preds[v][i];
                if (inLoop(p) && !stmt[p] && !done[p]) {
                    done[p] = 1;
                    stack.push_back({p, 0});
                }
            } else {
                order.push_back(v);
                stack.pop_back();
            }
        }
    };
    for (int s : B.elements()) {
        emit(s);
    }
    for (int v = 0; v < n; v++) {
        if (inLoop(v) && !done[v]) {
            emit(v);
        }
    }
    return order;
}

void ScalarCompiler::cutSelect(int p)
{
    fCutCur = p;
    fClass->selectCutLoop(p);
}

/**
 * The loop of every node computed at every sample, by a minimum cut of the graph of the loop.
 * The nodes that must share a loop are merged : a delayed read and the signal it reads (its line
 * is written by one loop), a filter and its source, the projections of a recursive group and
 * their definitions, the reads of one table, the nodes of a family. The edges at delay 0 left
 * between the classes order them ; the strongly connected components of that graph are the
 * vertices of the cut. A bipartition keeps the first loop closed upstream, and costs one buffer
 * per value of the first loop read by the second. The candidates are the minimum cuts between
 * two seeds, the components before beta - delta and after beta + delta of three weighted
 * topological orders (by ASAP levels, by ALAP levels, depth first) ; the cut kept has a balance
 * of at least 0.4, at most 2 buffers per 100 of the weight of the loop, and the fewest buffers, the
 * better balance between equals. A loop of the cut is cut again by the same search, up to four
 * loops per chunk.
 *
 * With columns (-fircol), two loops around the FIR computed by columns : the first one computes
 * its input, the last one reads its output, the rest goes where the fewest values need a buffer.
 * The line of the input holds the whole slice after the first loop : the last loop reads it as it
 * is. Returns false when the loop is not cut
 */
bool ScalarCompiler::planCut(Tree Lg, const std::vector<Tree>& S0, bool columns)
{
    const std::string what = columns ? "fircol" : "cut";
    if (columns && analyzeDelayType(fColumnX) != DelayType::kDenseDelay) {
        fClass->addZone3("// fircol: not cut, the line of the input is not dense");
        return false;
    }
    // the schedule, then the capture points of the displays it does not hold
    std::vector<Tree> S = S0;
    {
        std::unordered_set<Tree> inS(S.begin(), S.end());
        for (Tree p : fDisplayCapturePoints) {
            if (!inS.count(p)) {
                S.push_back(p);
                Lg = cons(p, Lg);
            }
        }
    }
    digraph<Tree> F = fullGraph(Lg);
    // a node typed slower than the sample that reads a node of the sample (a recursion at delay 0)
    // is computed in the loop as well
    std::unordered_map<Tree, bool>  sampled;
    std::function<bool(Tree)>       readsSample = [&](Tree u) -> bool {
        auto it = sampled.find(u);
        if (it != sampled.end()) {
            return it->second;
        }
        sampled[u] = false;
        bool r     = false;
        for (const auto& e : F.destinations(u)) {
            Tree c = e.first;
            if (c != u && !isNum(c) && (!cutAnywhere(c) || readsSample(c))) {
                r = true;
                break;
            }
        }
        sampled[u] = r;
        return r;
    };
    std::vector<Tree>             V;
    std::unordered_map<Tree, int> ix;
    for (Tree s : S) {
        if ((!cutAnywhere(s) || (!isNum(s) && readsSample(s))) && ix.emplace(s, int(V.size())).second) {
            V.push_back(s);
        }
    }
    const int n = int(V.size());
    for (Tree t : V) {
        auto c = fConditionProperty.find(t);
        if (c != fConditionProperty.end() && c->second != nullptr && !isNil(c->second)) {
            fClass->addZone3(subst("// $0: $1, the loop has conditional statements", what, columns ? "not cut" : "none"));
            return false;
        }
    }
    // the classes of the nodes that share a loop
    std::vector<int> uf(n);
    for (int v = 0; v < n; v++) {
        uf[v] = v;
    }
    auto root = [&uf](int a) {
        while (uf[a] != a) {
            uf[a] = uf[uf[a]];
            a     = uf[a];
        }
        return a;
    };
    auto unite = [&](Tree a, Tree b) {
        auto ia = ix.find(a);
        auto ib = ix.find(b);
        if (ia != ix.end() && ib != ix.end()) {
            int ra = root(ia->second);
            int rb = root(ib->second);
            if (ra != rb) {
                uf[std::max(ra, rb)] = std::min(ra, rb);
            }
        }
    };
    std::vector<std::vector<int>>  preds(n);  // the nodes read at delay 0
    std::unordered_map<Tree, Tree> groups, tables;
    for (int v = 0; v < n; v++) {
        Tree t = V[v];
        for (const auto& e : F.destinations(t)) {
            auto j = ix.find(e.first);
            if (j == ix.end() || j->second == v) {
                continue;
            }
            for (int d : e.second) {
                if (d >= 1) {
                    if (columns && e.first == fColumnX) {
                        continue;  // a past value of the input, in both loops
                    }
                    unite(t, e.first);
                } else {
                    preds[v].push_back(j->second);
                }
            }
        }
        // a negation is a signed read of its operand : a sum, a filter read the operand of a
        // negated term or coefficient
        for (const auto& e : F.destinations(t)) {
            if (e.second.count(0) == 0) {
                continue;
            }
            Tree y = e.first, x;
            while (isSigNeg(y, x)) {
                auto j = ix.find(x);
                if (j != ix.end() && j->second != v) {
                    preds[v].push_back(j->second);
                }
                y = x;
            }
        }
        Tree x, y, w, tbl, ri;
        tvec W, Fv;
        int  i;
        if (columns && (t == fColumnFir || (isSigDelay(t, x, y) && x == fColumnX) ||
                        (kernelWorkVec(t, W) && W[0] == fColumnX))) {
            // the FIR is computed between the loops ; the line of its input is read in both
        } else if (isSigDelay(t, x, y)) {
            unite(t, x);
        } else if (isSigIIR(t, W)) {
            if (fusedFirInput(t) && firFusedIntoIIR(W[0]) && isSigFIR(W[0], Fv)) {
                unite(t, Fv[0]);
            }
        } else if (isSigFIR(t, W) || kernelWorkVec(t, W)) {
            unite(t, W[0]);
        } else if (isProj(t, &i, w)) {
            Tree id, le;
            if (isRec(w, id, le)) {
                unite(t, nth(le, i));
            }
            auto g = groups.emplace(w, t);
            if (!g.second) {
                unite(t, g.first->second);
            }
        } else if (isSigRDTbl(t, tbl, ri)) {
            auto e = tables.emplace(tbl, t);
            if (!e.second) {
                unite(t, e.first->second);
            }
            Tree size, gen, wi, ws;
            if (isSigWRTbl(tbl, size, gen, wi, ws)) {
                if (!columns || wi != fColumnX) {
                    unite(t, wi);
                }
                if (!columns || ws != fColumnX) {
                    unite(t, ws);
                }
            }
        }
    }
    {
        // a family is computed in one loop, at its first host ; an automaton with the families
        // accumulated in its loop
        std::vector<Tree> famRep(fFamilies.size(), nullptr);
        for (size_t k = 0; k < fFamilies.size(); k++) {
            const Family& f = fFamilies[k];
            if (f.dismantled) {
                continue;
            }
            auto join = [&](Tree a) {
                if (!ix.count(a)) {
                    return;
                }
                if (famRep[k] == nullptr) {
                    famRep[k] = a;
                } else {
                    unite(famRep[k], a);
                }
            };
            for (Tree a : f.plan.members) {
                join(a);
            }
            for (Tree a : f.plan.priv) {
                join(a);
            }
            for (Tree a : f.plan.hosts) {
                join(a);
            }
            if (f.plan.group != nullptr) {
                auto g = groups.find(f.plan.group);
                if (g != groups.end()) {
                    join(g->second);
                }
            }
        }
        for (size_t k = 0; k < fFamilies.size(); k++) {
            for (int j : fFamilies[k].fused) {
                if (famRep[k] != nullptr && j >= 0 && j < int(famRep.size()) && famRep[j] != nullptr) {
                    unite(famRep[k], famRep[j]);
                }
            }
        }
    }
    // the statements of the loop : what generateCacheCode stores (a node shared or read with a
    // delay), a projection, an output, a node read by no other node of the loop or by several
    std::vector<char> stmt(n, 0);
    {
        std::vector<int> nread(n, 0);
        for (int v = 0; v < n; v++) {
            std::vector<int> ps = preds[v];
            std::sort(ps.begin(), ps.end());
            ps.erase(std::unique(ps.begin(), ps.end()), ps.end());
            for (int p : ps) {
                nread[p]++;
            }
        }
        for (Tree o = Lg; !isNil(o); o = tl(o)) {
            auto j = ix.find(hd(o));
            if (j != ix.end()) {
                stmt[j->second] = 1;
            }
        }
        for (int v = 0; v < n; v++) {
            Tree         w;
            int          i;
            Occurrences* o = fOccMarkup->retrieve(V[v]);
            stmt[v] = stmt[v] || nread[v] != 1 || isProj(V[v], &i, w) || getSharingCount(V[v], fSharingKey) > 1 ||
                      (o != nullptr && (o->getMaxDelay() > 0 || o->hasMultiOccurrences()));
        }
    }
    // what a node reads inline, through the nodes of the sample compiled in their reader : the calls
    // of the C library, the inputs, the delayed reads ; and its memory streams
    std::vector<std::vector<std::pair<long, long>>> skeys(n);
    {
        std::map<std::string, Tree> callRep;
        for (int v = 0; v < n; v++) {
            std::vector<Tree>        work{V[v]};
            std::unordered_set<Tree> seen{V[v]};
            while (!work.empty()) {
                Tree u = work.back();
                work.pop_back();
                Tree        x, y;
                int         ich;
                std::string nm = cutMathCall(u);
                if (!nm.empty()) {
                    auto r = callRep.emplace(nm, V[v]);
                    if (!r.second) {
                        unite(r.first->second, V[v]);
                    }
                }
                if (isSigInput(u, &ich)) {
                    skeys[v].push_back({-1000L - ich, 0});
                } else if (isSigDelay(u, x, y)) {
                    Occurrences* ox = fOccMarkup->retrieve(x);
                    if (ox && ox->getMaxDelay() >= 16) {
                        interval I    = getCertifiedSigType(y)->getInterval();
                        int      dmin = int(I.lo());
                        auto     jx   = ix.find(x);
                        skeys[v].push_back({jx == ix.end() ? -3L : long(jx->second), dmin >= 1 ? dmin / 16 : -1 - v});
                    }
                }
                for (const auto& e : F.destinations(u)) {
                    // a node slower than the sample is computed outside the loop
                    if (e.second.count(0) && !ix.count(e.first) && e.first->getType() &&
                        getCertifiedSigType(e.first)->variability() >= kSamp && seen.insert(e.first).second) {
                        work.push_back(e.first);
                    }
                }
            }
            Occurrences* ot = fOccMarkup->retrieve(V[v]);
            if (ot && ot->getMaxDelay() >= 16) {
                skeys[v].push_back({long(v), -100000L});
            }
        }
        long o = 0;
        for (Tree l = Lg; !isNil(l); l = tl(l), o++) {
            auto j = ix.find(hd(l));
            if (j != ix.end()) {
                skeys[j->second].push_back({-2000L - o, 0});
            }
        }
    }
    std::vector<int> cls(n), clsOf(n, -1);
    int              k = 0;
    for (int v = 0; v < n; v++) {
        int r = root(v);
        if (clsOf[r] < 0) {
            clsOf[r] = k++;
        }
        cls[v] = clsOf[r];
    }

    // the strongly connected components of the classes, the edges going from a value to its readers
    std::vector<std::vector<int>> cs(k);
    for (int v = 0; v < n; v++) {
        for (int p : preds[v]) {
            if (cls[p] != cls[v]) {
                cs[cls[p]].push_back(cls[v]);
            }
        }
    }
    std::vector<int>  idx(k, -1), low(k, 0), ccomp(k, -1), st;
    std::vector<char> onst(k, 0);
    int               counter = 0, m = 0;
    for (int r = 0; r < k; r++) {
        if (idx[r] >= 0) {
            continue;
        }
        std::vector<std::pair<int, size_t>> work{{r, 0}};
        while (!work.empty()) {
            int    v = work.back().first;
            size_t i = work.back().second;
            work.pop_back();
            if (i == 0) {
                idx[v] = low[v] = counter++;
                st.push_back(v);
                onst[v] = 1;
            }
            bool descended = false;
            for (size_t j = i; j < cs[v].size(); j++) {
                int w = cs[v][j];
                if (idx[w] < 0) {
                    work.push_back({v, j + 1});
                    work.push_back({w, 0});
                    descended = true;
                    break;
                }
                if (onst[w]) {
                    low[v] = std::min(low[v], idx[w]);
                }
            }
            if (descended) {
                continue;
            }
            if (low[v] == idx[v]) {
                while (true) {
                    int w = st.back();
                    st.pop_back();
                    onst[w]  = 0;
                    ccomp[w] = m;
                    if (w == v) {
                        break;
                    }
                }
                m++;
            }
            if (!work.empty()) {
                int u  = work.back().first;
                low[u] = std::min(low[u], low[v]);
            }
        }
    }
    std::vector<int> comp(n);
    for (int v = 0; v < n; v++) {
        comp[v] = ccomp[cls[v]];
    }
    std::vector<long>          cw(m, 0);
    std::vector<std::set<int>> cpred(m), csucc(m);
    for (int v = 0; v < n; v++) {
        cw[comp[v]] += cutWeight(V[v]);
        for (int p : preds[v]) {
            if (comp[p] != comp[v]) {
                cpred[comp[v]].insert(comp[p]);
                csucc[comp[p]].insert(comp[v]);
            }
        }
    }
    // the values : a node read by another component, with the components that read it
    std::vector<std::set<int>> readers(n);
    for (int v = 0; v < n; v++) {
        for (int p : preds[v]) {
            if (comp[p] != comp[v]) {
                readers[p].insert(comp[v]);
            }
        }
    }
    // a number is read as it is in both loops (cutCS), it needs no buffer
    std::vector<int> values;
    for (int u = 0; u < n; u++) {
        if (int d; !readers[u].empty() && !isNum(V[u]) && !(columns && columnLineRead(V[u], d))) {
            values.push_back(u);
        }
    }
    long W = 0;
    for (long c : cw) {
        W += c;
    }

    // the components the first loop must hold : what is already compiled, the cone of the settled
    // regime (printed with the first loop), and everything they read
    std::vector<char> first(m, 0);
    for (int v = 0; v < n; v++) {
        std::string code;
        if (getCompiledExpression(V[v], code) || (fSettled && inCone(V[v]))) {
            first[comp[v]] = 1;
        }
    }
    {
        std::vector<int> work;
        for (int c = 0; c < m; c++) {
            if (first[c]) {
                work.push_back(c);
            }
        }
        while (!work.empty()) {
            int c = work.back();
            work.pop_back();
            for (int p : cpred[c]) {
                if (!first[p]) {
                    first[p] = 1;
                    work.push_back(p);
                }
            }
        }
    }

    auto buffers = [&](const std::vector<char>& in1) {
        int b = 0;
        for (int u : values) {
            if (in1[comp[u]]) {
                for (int d : readers[u]) {
                    if (!in1[d]) {
                        b++;
                        break;
                    }
                }
            }
        }
        return b;
    };
    // under the settled regime, a node of the cone is computed once before the loops of a settled
    // block : the second loop of that block reads it as it is (Klass::printCutLoops)
    std::vector<char> cone(n, 0);
    for (int v = 0; v < n; v++) {
        cone[v] = fSettled && inCone(V[v]);
    }

    // the streams of the whole loop, and of the two loops of a cut (each buffer is a stream of both)
    auto streamsOf = [&](const std::vector<char>* in1, int& s1, int& s2) {
        std::set<std::pair<long, long>> a, b;
        for (int v = 0; v < n; v++) {
            auto& d = (in1 == nullptr || (*in1)[comp[v]]) ? a : b;
            d.insert(skeys[v].begin(), skeys[v].end());
        }
        int nbuf = (in1 == nullptr) ? 0 : buffers(*in1);
        s1       = int(a.size()) + nbuf;
        s2       = int(b.size()) + nbuf;
    };
    int ML, ML2;
    streamsOf(nullptr, ML, ML2);
    // the register pressure of the whole loop in breadth-first order. A loop that is not cut keeps
    // the order of the schedule : the whole loop in breadth-first order is slower under g++ on the
    // banks of resonators (bells, harpe)
    int RL = 0;
    cutBreadthFirst(n, preds, std::vector<int>(n, 0), stmt, -1, RL);
    int                chosenS1 = 0, chosenS2 = 0;
    std::vector<char> chosen;  // per component, 1 : the first loop
    std::ostringstream why;
    // the search of the cut of one loop, the components inS : the same search for the whole loop
    // and for a loop of a cut. A value of the loop read by a later loop has its buffer
    // already, the cut does not count it ; the buffers the loop already reads or writes count among
    // its streams. Returns false and the reason when no cut is admitted
    auto bisect = [&](const std::vector<char>& inS, const std::vector<char>& forced, const std::vector<int>& loopOfC,
                      int loopIdx, bool top, std::vector<char>& result, long& resW1, int& resS1, int& resS2,
                      int& resML, std::string& msg) -> bool {
        long WS = 0;
        int  mS = 0;
        for (int c = 0; c < m; c++) {
            if (inS[c]) {
                WS += cw[c];
                mS++;
            }
        }
        if (mS < 2) {
            msg = subst("// cut: none, W = $0 in one component", T(int(WS)));
            return false;
        }
        // the values of the loop, with their readers in the loop
        std::vector<int>              valS;
        std::vector<std::vector<int>> readS;
        for (int u : values) {
            if (!inS[comp[u]]) {
                continue;
            }
            bool             outside = false;
            std::vector<int> rs;
            for (int d : readers[u]) {
                if (inS[d]) {
                    rs.push_back(d);
                } else {
                    outside = true;
                }
            }
            if (!outside && !rs.empty()) {
                valS.push_back(u);
                readS.push_back(rs);
            }
        }
        // the buffers the loop already writes or reads, one stream each
        std::vector<std::vector<std::pair<long, long>>> oldKeys(n);
        if (!top) {
            for (int v = 0; v < n; v++) {
                if (!inS[comp[v]]) {
                    continue;
                }
                if (!isNum(V[v])) {
                    for (int d : readers[v]) {
                        if (!inS[d]) {
                            oldKeys[v].push_back({-5000L - v, 0});
                            break;
                        }
                    }
                }
                for (int p : preds[v]) {
                    if (!isNum(V[p]) && loopOfC[comp[p]] < loopIdx) {
                        oldKeys[v].push_back({-5000L - p, 0});
                    }
                }
            }
        }
        auto buffersS = [&](const std::vector<char>& in1) {
            int b = 0;
            for (size_t j = 0; j < valS.size(); j++) {
                if (in1[comp[valS[j]]]) {
                    for (int d : readS[j]) {
                        if (!in1[d]) {
                            b++;
                            break;
                        }
                    }
                }
            }
            return b;
        };
        auto streamsS = [&](const std::vector<char>* in1, int& s1, int& s2) {
            std::set<std::pair<long, long>> a, b;
            for (int v = 0; v < n; v++) {
                if (!inS[comp[v]]) {
                    continue;
                }
                auto& d = (in1 == nullptr || (*in1)[comp[v]]) ? a : b;
                d.insert(skeys[v].begin(), skeys[v].end());
                d.insert(oldKeys[v].begin(), oldKeys[v].end());
            }
            int nbuf = (in1 == nullptr) ? 0 : buffersS(*in1);
            s1       = int(a.size()) + nbuf;
            s2       = int(b.size()) + nbuf;
        };
        int MLS, MLS2;
        streamsS(nullptr, MLS, MLS2);
        resML = MLS;
        // the weighted topological orders of the components
        std::vector<int> order, indeg(m, 0);
        for (int c = 0; c < m; c++) {
            if (inS[c]) {
                for (int p : cpred[c]) {
                    indeg[c] += inS[p] ? 1 : 0;
                }
            }
        }
        std::vector<int> ready;
        for (int c = 0; c < m; c++) {
            if (inS[c] && indeg[c] == 0) {
                ready.push_back(c);
            }
        }
        while (!ready.empty()) {
            int c = ready.back();
            ready.pop_back();
            order.push_back(c);
            for (int s : csucc[c]) {
                if (inS[s] && --indeg[s] == 0) {
                    ready.push_back(s);
                }
            }
        }
        faustassert(int(order.size()) == mS);
        std::vector<int> asap(m, 0), alap(m, 0);
        for (int c : order) {
            for (int p : cpred[c]) {
                if (inS[p]) {
                    asap[c] = std::max(asap[c], asap[p] + 1);
                }
            }
        }
        int top0 = 0;
        for (int c = 0; c < m; c++) {
            if (inS[c]) {
                top0 = std::max(top0, asap[c]);
            }
        }
        for (int c = 0; c < m; c++) {
            alap[c] = top0;
        }
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            for (int s : csucc[*it]) {
                if (inS[s]) {
                    alap[*it] = std::min(alap[*it], alap[s] - 1);
                }
            }
        }
        auto byLevel = [&](const std::vector<int>& lev) {
            std::vector<int> o;
            for (int c = 0; c < m; c++) {
                if (inS[c]) {
                    o.push_back(c);
                }
            }
            std::stable_sort(o.begin(), o.end(), [&lev](int a, int b) { return lev[a] != lev[b] ? lev[a] < lev[b] : a < b; });
            return o;
        };
        std::vector<int> dfs;
        {
            // depth first from the sinks in turn : a chain finishes before the next one starts
            std::vector<char> seen(m, 0);
            for (int r = 0; r < m; r++) {
                if (!inS[r] || seen[r]) {
                    continue;
                }
                bool sink = true;
                for (int s : csucc[r]) {
                    sink = sink && !inS[s];
                }
                if (!sink) {
                    continue;
                }
                seen[r] = 1;
                std::vector<std::pair<int, std::set<int>::const_iterator>> stack{{r, cpred[r].begin()}};
                while (!stack.empty()) {
                    int   c      = stack.back().first;
                    auto& it     = stack.back().second;
                    bool  pushed = false;
                    while (it != cpred[c].end()) {
                        int p = *it;
                        ++it;
                        if (inS[p] && !seen[p]) {
                            seen[p] = 1;
                            stack.push_back({p, cpred[p].begin()});
                            pushed = true;
                            break;
                        }
                    }
                    if (!pushed) {
                        dfs.push_back(c);
                        stack.pop_back();
                    }
                }
            }
            faustassert(int(dfs.size()) == mS);
        }
        // the ancestors of the forced components may not be seeds of the second loop
        std::vector<std::vector<char>> cands;
        std::vector<long>              candW1;
        int                            nv  = int(valS.size());
        long                           big = nv + 1;
        for (const std::vector<int>& ord : {byLevel(asap), byLevel(alap), dfs}) {
            std::vector<double> ps(m), pe(m);
            long                acc = 0;
            for (int c : ord) {
                ps[c] = double(acc) / double(WS);
                acc += cw[c];
                pe[c] = double(acc) / double(WS);
            }
            for (int b = 1; b < 20; b++) {
                for (double dl : {0.0, 0.05, 0.1, 0.2, 0.3}) {
                    double            beta = b / 20.0;
                    std::vector<int>  ss, ts;
                    std::vector<char> inss(m, 0);
                    for (int c : ord) {
                        if (pe[c] <= beta - dl) {
                            ss.push_back(c);
                            inss[c] = 1;
                        }
                    }
                    for (int c : ord) {
                        if (forced[c]) {
                            continue;
                        }
                        if (dl == 0.0 ? !inss[c] : ps[c] >= beta + dl) {
                            ts.push_back(c);
                        }
                    }
                    if (ss.empty() || ts.empty()) {
                        continue;
                    }
                    const int s = m + nv, t = m + nv + 1;
                    CutFlow   G(m + nv + 2);
                    for (int c = 0; c < m; c++) {
                        if (!inS[c]) {
                            continue;
                        }
                        for (int p : cpred[c]) {
                            if (inS[p]) {
                                G.add(c, p, big);  // c in the first loop => p too
                            }
                        }
                        if (forced[c]) {
                            G.add(s, c, big);
                        }
                    }
                    for (int j = 0; j < nv; j++) {
                        int u = valS[j];
                        G.add(comp[u], t, 1);
                        G.add(s, m + j, 1);
                        for (int d : readS[j]) {
                            G.add(m + j, d, big);
                        }
                    }
                    for (int c : ss) {
                        G.add(s, c, big);
                    }
                    for (int c : ts) {
                        G.add(c, t, big);
                    }
                    std::vector<char> side = G.sourceSide(s, t);
                    std::vector<char> in1(m, 0);
                    long              w1 = 0;
                    for (int c = 0; c < m; c++) {
                        in1[c] = side[c] && inS[c];
                        if (in1[c]) {
                            w1 += cw[c];
                        }
                    }
                    if (w1 <= 0 || w1 >= WS || std::find(cands.begin(), cands.end(), in1) != cands.end()) {
                        continue;
                    }
                    cands.push_back(in1);
                    candW1.push_back(w1);
                }
            }
        }
        // the cuts that satisfy every constraint : the fewest buffers, then the fewest streams in
        // the larger loop, then the best balance. A cut costs, at every sample, a store and a load
        // per buffer ; what it saves (the spills of a loop too large for the registers, the streams
        // a loop follows) grows with the work of the loop. A cut is admitted when its buffers are at
        // most kDensity thousandths of the weight W of the loop, and each loop keeps at most
        // kStreams streams : halving a loop of a hundred streams leaves two loops beyond what the
        // prefetchers and the line fill buffers can follow, and then the cut only adds a loop.
        // Calibrated on rizen (Zen 5, clang 21 and g++ 15) : a denser cut loses when the spills it
        // saves are fewer than its buffers, when the loop runs at the latency of a recursion (the
        // work the cut moves out was hidden in that latency), or when a slow selector leaves the
        // work of a buffer dead
        const int  kStreams = 48;
        const long kDensity = 20;
        int        best = -1, bestS = 0, bestB = 0, nbal = 0;
        long       bestMin = 0;
        for (size_t j = 0; j < cands.size(); j++) {
            long   w1   = candW1[j];
            long   wmin = std::min(w1, WS - w1);
            double bal  = double(wmin) / double(WS);
            if (bal < 0.4) {
                continue;
            }
            nbal++;
            int s1, s2;
            streamsS(&cands[j], s1, s2);
            int sm = std::max(s1, s2);
            int nb = buffersS(cands[j]);
            if (1000L * nb > kDensity * WS || sm > kStreams) {
                continue;
            }
            // a loop of a cut is cut again only when neither of its two loops follows more streams
            // than it
            if (!top && sm > MLS) {
                continue;
            }
            bool better = best < 0 || nb < bestB || (nb == bestB && sm < bestS) || (nb == bestB && sm == bestS && wmin > bestMin);
            if (better) {
                best    = int(j);
                bestS   = sm;
                bestB   = nb;
                bestMin = wmin;
                resS1   = s1;
                resS2   = s2;
            }
        }
        if (best < 0) {
            if (nbal == 0) {
                msg = subst("// cut: none, W = $0, no cut of balance 0.4 among $1", T(int(WS)), T(int(cands.size())));
            } else {
                msg = subst("// cut: none, W = $0, $1 cuts of balance 0.4 among $2, none with at most $3 buffers per 1000 of W and $4 streams per loop",
                            T(int(WS)), T(nbal), T(int(cands.size())), T(int(kDensity)), T(kStreams));
            }
            return false;
        }
        result = cands[best];
        resW1  = candW1[best];
        msg    = subst("$0 candidates", T(int(cands.size())));
        return true;
    };
    if (columns) {
        // the FIR reads its input and nothing else of the loop ; its node is in the last loop, where
        // its value is read in the array of its outputs
        std::vector<int>  held;
        std::vector<char> side;
        for (int c = 0; c < m; c++) {
            if (first[c]) {
                held.push_back(c);
            }
        }
        held.push_back(comp[ix.at(fColumnX)]);
        std::vector<std::vector<int>> succ(m);
        for (int c = 0; c < m; c++) {
            succ[c].assign(csucc[c].begin(), csucc[c].end());
        }
        std::vector<PieceValue> crossing;
        for (int u : values) {
            crossing.push_back({comp[u], {readers[u].begin(), readers[u].end()}});
        }
        if (!splitPieces(succ, held, {comp[ix.at(fColumnFir)]}, crossing, side)) {
            fClass->addZone3("// fircol: not cut, a part of the loop is on both sides of the FIR");
            return false;
        }
        chosen.assign(m, 0);
        for (int c = 0; c < m; c++) {
            chosen[c] = side[c] == 1;
        }
        why << "W = " << W;
    } else if (W < gGlobal->gCutMin) {
        fClass->addZone3(subst("// cut: none, W = $0 < $1", T(int(W)), T(gGlobal->gCutMin)));
        return false;
    } else if (m < 2) {
        fClass->addZone3(subst("// cut: none, W = $0 in one component", T(int(W))));
        return false;
    } else {
        std::vector<char> all(m, 1), in1;
        std::vector<int>  loop0(m, 0);
        long              w1 = 0;
        int               s1 = 0, s2 = 0, ml = 0;
        std::string       msg;
        if (!bisect(all, first, loop0, 0, true, in1, w1, s1, s2, ml, msg)) {
            fClass->addZone3(msg);
            return false;
        }
        chosen   = in1;
        chosenS1 = s1;
        chosenS2 = s2;
        why << "W = " << W << ", first loop " << w1 << ", " << msg << ", streams " << ML << " -> " << chosenS1 << "/"
            << chosenS2;
    }

    // the loop of each component : up to kCutLoops loops, the heaviest loop not yet tried that
    // weighs at least -cut-min is cut in turn by the same search. A loop shorter between its
    // buffers lets more iterations overlap ; the guard on the streams keeps each half within what
    // the loop it comes from already follows
    std::vector<int> loopOfC(m);
    for (int c = 0; c < m; c++) {
        loopOfC[c] = chosen[c] ? 0 : 1;
    }
    // at most four loops per chunk : from two to eight loops, the basket runs within 4 % (rizen,
    // clang 21 and g++ 15)
    const int         kCutLoops = columns ? 2 : 4;
    const long        subMin    = gGlobal->gCutMin;
    int               nloops    = 2;
    std::vector<char> tried(nloops, 0);
    while (nloops < kCutLoops) {
        std::vector<long> lw(nloops, 0);
        for (int c = 0; c < m; c++) {
            lw[loopOfC[c]] += cw[c];
        }
        int k = -1;
        for (int j = 0; j < nloops; j++) {
            if (!tried[j] && lw[j] >= subMin && (k < 0 || lw[j] > lw[k])) {
                k = j;
            }
        }
        if (k < 0) {
            break;
        }
        std::vector<char> inS(m, 0), forced(m, 0), sub;
        for (int c = 0; c < m; c++) {
            inS[c]    = loopOfC[c] == k;
            forced[c] = inS[c] && k == 0 && first[c];
        }
        long        sw1 = 0;
        int         ss1 = 0, ss2 = 0, sml = 0;
        std::string smsg;
        if (!bisect(inS, forced, loopOfC, k, false, sub, sw1, ss1, ss2, sml, smsg)) {
            tried[k] = 1;
            why << "; loop " << k << " not cut (" << smsg.substr(std::min<size_t>(smsg.size(), 14)) << ")";
            continue;
        }
        for (int c = 0; c < m; c++) {
            if (loopOfC[c] > k) {
                loopOfC[c]++;
            } else if (inS[c] && !sub[c]) {
                loopOfC[c] = k + 1;
            }
        }
        tried.insert(tried.begin() + k + 1, 0);
        tried[k] = 0;
        nloops++;
        why << "; loop " << k << " cut, W = " << lw[k] << ", first " << sw1 << ", " << smsg << ", streams " << sml
            << " -> " << ss1 << "/" << ss2;
    }

    // the loops of the nodes, the buffers of the values read by a later loop
    for (int v = 0; v < n; v++) {
        fCutPart[V[v]] = loopOfC[comp[v]];
    }
    // each loop in breadth-first order on its own graph ; around a FIR, in the order of the schedule
    std::vector<int> Rk(nloops, 0);
    fCutOrder.clear();
    if (columns) {
        for (int k2 = 0; k2 < nloops; k2++) {
            for (int v = 0; v < n; v++) {
                if (loopOfC[comp[v]] == k2) {
                    fCutOrder.push_back(V[v]);
                }
            }
        }
    } else {
        std::vector<int> part(n);
        for (int v = 0; v < n; v++) {
            part[v] = loopOfC[comp[v]];
        }
        std::vector<std::vector<int>> ok(nloops);
        for (int k2 = 0; k2 < nloops; k2++) {
            ok[k2] = cutBreadthFirst(n, preds, part, stmt, k2, Rk[k2]);
        }
        for (int k2 = 0; k2 < nloops; k2++) {
            for (int v : ok[k2]) {
                fCutOrder.push_back(V[v]);
            }
        }
        why << ", registers " << RL << " -> ";
        for (int k2 = 0; k2 < nloops; k2++) {
            why << (k2 ? "/" : "") << Rk[k2];
        }
    }
    int nb = 0;
    for (int u : values) {
        bool later = false;
        for (int d : readers[u]) {
            later = later || loopOfC[d] > loopOfC[comp[u]];
        }
        if (later) {
            std::string ctype, vname;
            getTypedNames(getCertifiedSigType(V[u]), "Cut", ctype, vname);
            fClass->addZone1(subst("$0 \t$1[$2];", ctype, vname, T(gGlobal->gVecSize)));
            fCutBuf[V[u]] = vname;
            nb++;
        }
    }
    int nbCone = 0;
    for (int u : values) {
        nbCone += cone[u] && fCutBuf.count(V[u]);
    }
    if (nloops == 2) {
        fClass->addZone3(subst("// $3: two loops, $0, $1 buffers, $2 of the cone", why.str(), T(nb), T(nbCone), what));
    } else {
        fClass->addZone3(subst("// cut: $3 loops, $0, $1 buffers, $2 of the cone", why.str(), T(nb), T(nbCone), T(nloops)));
    }
    fCutOn = true;
    fClass->openCutLoops(nloops);
    cutSelect(0);
    // a value compiled before the cut (in the first loop) is stored after what is already written
    for (int u : values) {
        std::string code;
        auto        b = fCutBuf.find(V[u]);
        if (b != fCutBuf.end() && getCompiledExpression(V[u], code)) {
            fClass->addCutStore(Statement("", subst("$0[i] = $1;", b->second, code)));
            cutConeRead(V[u], b->second, code);
        }
    }
    if (columns) {
        fColumnOut = getFreshID("fFir");
    }
    return true;
}

/**
 * -fircol : sig is the input of the FIR, at delay 0, or a constant delay d of it. After the first
 * loop, its line holds every value of the slice : it needs no buffer
 */
bool ScalarCompiler::columnLineRead(Tree sig, int& d)
{
    Tree x, y;
    if (sig == fColumnX) {
        d = 0;
        return true;
    }
    return isSigDelay(sig, x, y) && x == fColumnX && isSigInt(y, &d);
}

/**
 * -fircol : the FIR between the two loops, sixteen outputs at once ; the last eight outputs at once
 * too, and fewer than eight one by one.
 * The value of x at the sample t of the slice is in the cell V - t of its line, y(t) goes to the
 * cell V - t of fColumnOut : the grain that starts at i0 reads the cells from V - 15 - i0, and
 * writes the outputs i0 to i0 + 15. The inputs after the end of a block shorter than its last
 * grain are written as zeros ; the outputs they give are not read
 */
void ScalarCompiler::generateColumnFir()
{
    const int   V = gGlobal->gVecSize;
    std::string line;
    if (!getVectorNameProperty(fColumnX, line)) {
        throw faustexception("ERROR : -fircol : the input of the FIR has no line\n");
    }
    // the coefficients, the zeros at both ends left out
    int lead = 0, end = int(fColumnCoefs.size());
    while (isZero(fColumnCoefs[lead])) {
        lead++;
    }
    while (isZero(fColumnCoefs[end - 1])) {
        end--;
    }
    const std::string coefs = getFreshID("fCoef");
    std::string       values;
    for (int k = lead; k < end; k++) {
        double r;
        int    i;
        if (isSigInt(fColumnCoefs[k], &i)) {
            r = i;
        } else {
            faustassert(isSigReal(fColumnCoefs[k], &r));
        }
        values += (k == lead ? "" : ", ") + realLiteral(r);
    }
    xtendedCodegen::fNeedFirColumns = ifloat();
    fClass->addZone1(subst("static const $0 $1[$2] = {$3};", ifloat(), coefs, T(end - lead), values));
    fClass->addZone2(subst("$0 \t$1[$2+1];", ifloat(), fColumnOut, T(V)));
    auto grain = [&](int halves, const std::string& indent) {
        const int w = 8 * halves;
        fClass->addCutBetween(subst("$6faustfircolumns<$0, $1>($2, $3Cache + $4 - i0, $5 - i0);", T(halves), T(end - lead),
                                    coefs, line, T(V + 1 - w + lead), subst("$0 + $1", fColumnOut, T(V + 1 - w)), indent));
    };
    fClass->addCutBetween(subst("// the FIR of $0 coefficients, by columns", T(end - lead)));
    fClass->addCutBetween("{");
    fClass->addCutBetween("\tint i0 = 0;");
    fClass->addCutBetween("\tfor (; count - i0 > 8; i0 += 16) {");
    fClass->addCutBetween(subst("\t\tfor (int r = count; r < i0 + 16; r++) { $0Cache[$1 - r] = 0; }", line, T(V)));
    grain(2, "\t\t");
    fClass->addCutBetween("\t}");
    fClass->addCutBetween("\tif (count - i0 == 8) {");
    grain(1, "\t\t");
    fClass->addCutBetween("\t} else {");
    fClass->addCutBetween(subst("\t\tfor (; i0 < count; i0++) { $0[$1 - i0] = faustfirrow<$2>($3, $4Cache + $5 - i0); }", fColumnOut,
                                T(V), T(end - lead), coefs, line, T(V + lead)));
    fClass->addCutBetween("\t}");
    fClass->addCutBetween("}");
    // the last loop reads the line of x from the sample i of the slice, as the first one did
    if (fClass->cutLoopMentions(1, line)) {
        cutSelect(1);
        fClass->addPreCode(Statement("", subst("const $0* $1 = $1Cache + $2 - i;", ifloat(), line, T(V))));
    }
}

/**
 * A buffered node of the cone of the settled regime : its value is a temporary computed once before
 * the loops of a settled block, which the second loop of that block reads as it is, without the
 * buffer (Klass::printCutLoops)
 */
void ScalarCompiler::cutConeRead(Tree sig, const std::string& buf, const std::string& code)
{
    static const std::regex name(R"(^[A-Za-z_][A-Za-z0-9_]*$)");
    if (fSettled && inCone(sig) && std::regex_match(code, name)) {
        fClass->addCutConeRead(buf, code);
    }
}

/**
 * A node compiled under -cut : in its loop. A value of the first loop read by the second is read
 * in its buffer, which the first loop writes right after computing it ; an input read by both
 * loops is read by each in the input buffer
 */
string ScalarCompiler::cutCS(Tree sig)
{
    std::string code;
    auto        pit = fCutPart.find(sig);
    if (pit == fCutPart.end()) {
        int k;
        if (getCompiledExpression(sig, code)) {
            auto c = fCutCompiledIn.find(sig);
            if (c != fCutCompiledIn.end() && c->second != fCutCur && !cutAnywhere(sig)) {
                std::ostringstream e;
                e << "ERROR : -cut : a node outside the cut read by both loops : " << ppsig(sig, 300) << "\n";
                throw faustexception(e.str());
            }
            if (c != fCutCompiledIn.end() && c->second != fCutCur && isSigInput(sig, &k)) {
                return subst("$1input$0[i]", T(k), icast());
            }
            return code;
        }
        fCutCompiledIn[sig] = fCutCur;
        return CSplain(sig);
    }
    const int  p     = pit->second;
    const int  cur   = fCutCur;
    const bool fresh = !getCompiledExpression(sig, code);
    if (fresh) {
        if (p != cur) {
            cutSelect(p);
        }
        fCutCompiledIn[sig] = p;
        code = CSplain(sig);
        auto b = fCutBuf.find(sig);
        if (b != fCutBuf.end()) {
            fClass->addCutStore(Statement("", subst("$0[i] = $1;", b->second, code)));
            cutConeRead(sig, b->second, code);
        }
        if (p != cur) {
            cutSelect(cur);
        }
    }
    if (p == cur || isNum(sig)) {
        return code;  // a number is read as it is, only its line is written in its loop
    }
    // a value slower than the sample named by a field or by a variable declared before the loops (a
    // constant whose operand is read with a delay, say) is read as it is : its reader may itself be
    // compiled outside the loops, in instanceConstants, where no buffer exists
    static const std::regex named(R"(^[A-Za-z_][A-Za-z0-9_]*$)"), temp(R"(^[fi]Temp[0-9]+$)");
    if (getCertifiedSigType(sig)->variability() < kSamp && std::regex_match(code, named) && !std::regex_match(code, temp)) {
        return code;
    }
    if (p < cur) {
        if (int d; fColumnFir != nullptr && !fColumnOut.empty() && columnLineRead(sig, d)) {
            std::string line;
            faustassert(getVectorNameProperty(fColumnX, line));
            return subst("$0[$1]", line, T(d));
        }
        auto b = fCutBuf.find(sig);
        if (b != fCutBuf.end()) {
            return subst("$0[i]", b->second);
        }
        std::ostringstream e;
        e << "ERROR : -cut : the second loop reads a value of the first without a buffer : " << ppsig(sig, 300)
          << "\n  while compiling : " << (fCutAt ? ppsig(fCutAt, 2000) : ppsig(sig, 0)) << "\n";
        throw faustexception(e.str());
    }
    std::ostringstream e;
    e << "ERROR : -cut : the first loop reads a value of the second : " << ppsig(sig, 300) << "\n";
    throw faustexception(e.str());
}

void ScalarCompiler::compileMultiSignalAux(Tree L)
{
    // contextor recursivness(0);
    L = prepare(L);  // optimize, share and annotate expression
    buildZones(L);
    if (fZones && (gGlobal->gSchedulerSwitch || gGlobal->gOpenMPSwitch)) {
        throw faustexception("ERROR : a clock region (ondemand, upsampling, downsampling, interleaved, oneof, spectral) is not compiled "
                             "yet by the scheduler and OpenMP modes\n");
    }
    censusAdjacentReads(L);
    censusProjectionReads(fFamRoot != nullptr ? fFamRoot : L);
    // the settled regime : one scalar loop, real numbers in float, double or quad
    fSettled = gGlobal->optionApplies(global::ScopedOption::kSettledRegime) && !fZones;
    if (fSettled && getenv("FAUST_SETTLED_COUNT")) {
        // the number of settled blocks, for the tests of the regime
        fClass->addDeclCode("int \tiSettledBlocks;");
        fClass->addClearCode("iSettledBlocks = 0;");
    }
    fMainCompilePhase = true;

    for (int i = 0; i < fClass->inputs(); i++) {
        fClass->addZone3(subst("$1* input$0 = &input[$0][index]; // Zone 3", T(i), xfloat()));
        // Deactivated for now
        // if (gGlobal->gInPlace) {
        //     CS(sigInput(i));
        // }
    }
    for (int i = 0; i < fClass->outputs(); i++) {
        fClass->addZone3(subst("$1* output$0 = &output[$0][index]; // Zone 3", T(i), xfloat()));
    }


    // -ss 10 : auto-regime hybrid -- the tight-nest recurrence bound
    // picks the pole of the bank-compositional family : deep nests want
    // locality (small R), shallow programs want bursts (large R)
    if (gGlobal->gSchedulingStrategy == 10) {
        int  rec      = ocppTightRecMII(L);
        bool locality = (rec >= 45);
        gGlobal->gLSRegisters        = locality ? 2 : 16;
        gGlobal->gLSWidth            = 4;
        gGlobal->gSchedulingStrategy = 9;
        std::cerr << "SS_AUTO recMII=" << rec
                  << " regime=" << (locality ? "localite(R2U4)" : "rafales(R16U4)")
                  << std::endl;
    }
    // force a specific compilation order. The display-stateful roots (S)
    // join the graph so they are scheduled and compiled at audio rate
    // even when the audio path never reads them -- but ONLY the
    // display-EXCLUSIVE ones : an S node the audio graph already reaches
    // is scheduled anyway, and rooting it again reorders the scheduler's
    // seeds, which reshuffles the whole order and the order-sensitive
    // mono elections with it (flanger : +70% for a bargraph displaying
    // the very delays the audio uses).
    Tree Lg = L;
    // under -ls the CAPTURE POINTS join the schedule too : the split
    // emitter reads each one as the last element of a materialized
    // vector, and only a scheduled signal gets a vector. Same
    // display-exclusive rule ; an input needs no vector (the capture
    // reads the input buffer directly)
    const bool rootCaptures = gGlobal->optionApplies(global::ScopedOption::kLoopSplit) && !fDisplayCapturePoints.empty();
    if (!fDisplayStateful.empty() || rootCaptures) {
        auto GA = immediateGraph(L);
        for (Tree sd : fDisplayStateful) {
            if (GA.nodes().count(sd) == 0) {
                Lg = cons(sd, Lg);
            }
        }
        if (rootCaptures) {
            int k;
            for (Tree p : fDisplayCapturePoints) {
                if (!isSigInput(p, &k) && GA.nodes().count(p) == 0) {
                    Lg = cons(p, Lg);
                }
            }
        }
    }
    if (fZones && Lg != L) {
        buildZones(Lg);  // the roots of the display are scheduled too
    }
    planFamilies();
    planSpecLoops(Lg);  // spectral : the bins of an output of P computed the same way, in a loop
    auto G = immediateGraph(Lg);
    famScheduleEdges(G);  // -fam : a family's loop, emitted at its first host, reads every input of its members
    int rfAdded = 0;
    {
        // READERS FIRST (default since 2026-08-12) : for every delayed
        // read t = sigDelay(x, y) with dmin >= 1, one SOFT edge x -> t
        // ("x depends on t" : the reader of the OLD value passes before
        // the writer overwrites it). Since the write is emitted at its
        // own scheduling position (generateDelayAccess no longer
        // compiles the writer), the order alone makes the scalar legal —
        // the scalarization peephole harvests. An edge that would close
        // a cycle is DROPPED : each preference cycle imposes one
        // sacrificed state, whose vector plays the temporary.
        // Corpus verdict (campaign-readersfirst-20260812) : 199/199
        // bit-exact, geomean 0.9978, cycles rare and always single
        // (78 of 9847 edges). The env var above is the forensic
        // opt-out for A/B comparisons, not a supported mode.
        auto reaches = [&G](Tree from, Tree to) -> bool {
            std::set<Tree>    seen;
            std::vector<Tree> work{from};
            while (!work.empty()) {
                Tree n = work.back();
                work.pop_back();
                if (n == to) {
                    return true;
                }
                if (!seen.insert(n).second) {
                    continue;
                }
                for (const auto& c : G.destinations(n)) {
                    work.push_back(c.first);
                }
            }
            return false;
        };
        int added = 0;
        std::vector<std::pair<Tree, Tree>> soft;
        for (const Tree& t : G.nodes()) {
            Tree x, y;
            if (isSigDelay(t, x, y)) {
                interval I = getCertifiedSigType(y)->getInterval();
                // (not with clock regions : the order of each zone is found on its own graph)
                if (int(I.lo()) >= 1 && G.nodes().count(x) && !fZones) {
                    soft.push_back({x, t});
                }
            }
        }
        for (auto& p : soft) {
            if (reaches(p.second, p.first)) {
                fRFSacrificedWriters.insert(p.first);
                continue;
            }
            G.add(p.first, p.second, 0);
            added++;
            fRFKeptWriters.insert(p.first);
        }
        // a writer with edges on both sides is sacrificed, not promised
        for (Tree s2 : fRFSacrificedWriters) {
            fRFKeptWriters.erase(s2);
        }
        rfAdded = added;
    }
    auto S = ocppSchedule(G);
    // THE PRESSURE GAUGE (PILE 24). Preferences are worth honoring only if
    // the program can host their liveness : the readers moved early keep
    // their values alive longer, and a program whose resident floor
    // already crowds the registers has nothing to offer them (nylonGuitar :
    // floor 26, peak 52 -> 65, -8.6% for three scalars). Both schedules
    // are computed and the FACT decides : the preferences are refused
    // whenever their peak exceeds both the budget and the baseline peak
    // by more than the margin. Stage-3 elections stand down with them.
    if (rfAdded > 0 && gGlobal->gSchedulingStrategy == 0) {
        // the gauge reschedules from scratch : affordable for the default
        // df, wasteful for the experimental strategies (ss 11 runs a full
        // compositional search) -- those run ungated
        int budget = 48, margin = 4;
        // the baseline is REBUILT from scratch : digraph copies share their
        // internal graph (shared_ptr), a plain copy would alias the mutated
        // one -- the very bug that made the gauge blind on its first run
        auto G0   = immediateGraph(Lg);  // the SAME roots as G (display S included)
        famScheduleEdges(G0);
        auto memf = std::function<bool(const Tree&)>(ocppIsMemNode);
        auto sq1  = squality(G, S.elements(), 8, 4, ocppShapeFunctor(G), memf, 3);
        auto S0   = ocppSchedule(G0);
        auto sq0  = squality(G0, S0.elements(), 8, 4, ocppShapeFunctor(G0), memf, 3);
        bool gated = sq1.peak > std::max(budget, sq0.peak + margin);
        if (gated) {
            G = G0;
            S = S0;
            fRFKeptWriters.clear();
            fRFSacrificedWriters.clear();
        }
    }
    if (fZones) {
        // Clock regions : each zone is ordered alone, and comes out in one piece at the
        // place of its node in the zone that contains it (zones.hh)
        schedule<Tree> zs;
        for (Tree n : fZones->order()) {
            zs.append(n);
        }
        S = zs;
    }
    // the FACT for the stage-3 mono election : the emitted order is S
    fSchedPos.clear();
    fConsumerMaxPos.clear();
    {
        int p2 = 0;
        for (const Tree& n2 : S.elements()) {
            fSchedPos[n2] = p2++;
        }
        // last consumer slot of every delayed-read node : a consumer's
        // emission pastes the read's value at the consumer's own slot,
        // so the read is order-protected iff its LAST consumer precedes
        // the writer (stage-3 necessity check for the forced temporary)
        for (const Tree& n2 : G.nodes()) {
            auto pn = fSchedPos.find(n2);
            if (pn == fSchedPos.end()) {
                continue;
            }
            for (const auto& d2 : G.destinations(n2)) {
                Tree xx, yy;
                if (isSigDelay(d2.first, xx, yy)) {
                    auto& mx = fConsumerMaxPos[d2.first];
                    mx       = std::max(mx, pn->second);
                }
            }
        }
    }
    checkFamilyOrder();  // -fam : a family whose inputs come after its first host is dismantled
    // self-describing artifact : the schedule's quality vector, on the
    // COMMON evaluation machine (R=8, U=4, M=3), as a comment at the top
    // of compute() -- campaigns and archaeology read it straight from
    // the generated code, no environment needed
    if (!fZones) {  // (the order of the zones holds exit keys, that the graph does not know)
        schedquality q = squality(G, S.elements(), 8, 4, ocppShapeFunctor(G),
                                  std::function<bool(const Tree&)>(ocppIsMemNode), 3);
        double fill = (q.cycles > 0) ? 100.0 * double(S.size()) / (double(q.cycles) * 4) : 0;
        // windowed stream peak : how many distinct memory streams does a
        // window of W consecutive instructions touch ? A stream :
        // (source, delay/16) for reads -- delays within one cache line
        // merge --, the source itself for writes (its buffer advances at
        // [i]), one per input channel. ORDER-sensitive : df visits the
        // buffers one by one, a level order interleaves them all -- the
        // prefetcher only follows a small number of streams.
        int speak = 0;
        double savg = 0;
        {
            int W = 64;
            struct Key { long a, b; bool operator<(const Key& o) const { return a != o.a ? a < o.a : b < o.b; } };
            std::vector<std::vector<Key>> touch;
            for (const auto& n : S.elements()) {
                std::vector<Key> ks;
                Tree x, y;
                int  ich;
                // a buffer that fits in one cache line (16 floats) has
                // fixed addresses : not a stream
                auto isStreamBuf = [&](Tree b) {
                    Occurrences* ob = fOccMarkup->retrieve(b);
                    return ob && ob->getMaxDelay() >= 16;
                };
                if (isSigDelay(n, x, y)) {
                    if (isStreamBuf(x)) {
                        interval I = getCertifiedSigType(y)->getInterval();
                        int dmin = int(I.lo());
                        // variable delay (or not certified >= 1) : still a
                        // stream, with its own key -- the read advances
                        ks.push_back({(long)(size_t)(void*)x, dmin >= 1 ? dmin / 16 : -1});
                    }
                } else if (isSigInput(n, &ich)) {
                    ks.push_back({-1000 - ich, 0});
                }
                if (isStreamBuf(n)) {
                    ks.push_back({(long)(size_t)(void*)n, -7});  // the buffer write
                }
                touch.push_back(ks);
            }
            int nwin = 0;
            for (size_t w0 = 0; w0 < touch.size(); w0 += 16) {
                std::set<Key> win;
                for (size_t k = w0; k < touch.size() && k < w0 + W; k++) {
                    for (const auto& key : touch[k]) {
                        win.insert(key);
                    }
                }
                speak = std::max(speak, int(win.size()));
                savg += double(win.size());
                nwin++;
            }
            if (nwin > 0) {
                savg /= nwin;
            }
        }
        std::ostringstream qc;
        qc << "// schedule: ss=" << gGlobal->gSchedulingStrategy << " nodes=" << S.size()
           << " cycles=" << q.cycles << " fill=" << int(fill) << "% peak=" << q.peak
           << " isoadj=" << q.isoadj << " packs4=" << q.packs4 << " aluMII=" << q.aluMII
           << " memMII=" << q.memMII << " recMII=" << ocppTightRecMII(L)
           << " streams(peak/avg,win64)=" << speak << "/" << int(savg + 0.5)
           << " (eval machine R=8 U=4 M=3)";
        fClass->addZone3(qc.str());
    }

    // -sig : the program's static signature, one line on stdout -- the raw
    // material of the automatic selector (layer 1 of fcautotool). Everything
    // computes without a bench : size, recurrence bound, compute/memory
    // counts, streams (total and windowed peak on the df order), shapes.
    if (gGlobal->gPrintSignature) {
        int nalu = 0, nmem = 0;
        for (const auto& n : G.nodes()) {
            if (ocppIsMemNode(n)) {
                nmem++;
            } else {
                nalu++;
            }
        }
        // streams : real keys (buffers >= 16), total + windowed peak (64)
        std::set<std::pair<long, long>> allk;
        int         speak = 0;
        {
            const int W = 64;
            std::vector<std::vector<std::pair<long, long>>> touch;
            for (const auto& n : S.elements()) {
                std::vector<std::pair<long, long>> ks;
                Tree x, y;
                int  ich;
                Occurrences* ob;
                if (isSigDelay(n, x, y) && (ob = fOccMarkup->retrieve(x)) && ob->getMaxDelay() >= 16) {
                    interval I = getCertifiedSigType(y)->getInterval();
                    int dmin = int(I.lo());
                    ks.push_back({(long)(size_t)(void*)x, dmin >= 1 ? dmin / 16 : -1});
                } else if (isSigInput(n, &ich)) {
                    ks.push_back({-1000 - ich, 0});
                }
                Occurrences* o = fOccMarkup->retrieve(n);
                if (o && o->getMaxDelay() >= 16) {
                    ks.push_back({(long)(size_t)(void*)n, -7});
                }
                for (auto& k : ks) {
                    allk.insert(k);
                }
                touch.push_back(ks);
            }
            for (size_t w0 = 0; w0 < touch.size(); w0 += 16) {
                std::set<std::pair<long, long>> win;
                for (size_t k = w0; k < touch.size() && k < w0 + W; k++) {
                    for (const auto& key : touch[k]) {
                        win.insert(key);
                    }
                }
                speak = std::max(speak, int(win.size()));
            }
        }
        // shapes : classes, bankable share (multiplicity >= 4), top-3
        std::map<long, int> cls;
        auto shf = ocppShapeFunctor(G);
        for (const auto& n : G.nodes()) {
            cls[shf(n)]++;
        }
        std::vector<int> sizes;
        long bank = 0;
        for (auto& [k, c] : cls) {
            sizes.push_back(c);
            if (c >= 4) {
                bank += c;
            }
        }
        std::sort(sizes.rbegin(), sizes.rend());
        // selects : the static signal of the -lazyselect dimension
        int nselect = 0;
        for (const auto& n : G.nodes()) {
            Tree sel_, sx_, sy_;
            if (isSigSelect2(n, sel_, sx_, sy_)) {
                nselect++;
            }
        }
        std::cout << "SS_SIG nodes=" << G.nodes().size() << " recmii=" << ocppTightRecMII(L)
                  << " nselect=" << nselect
                  << " nalu=" << nalu << " nmem=" << nmem << " nstreams=" << allk.size()
                  << " speak64=" << speak << " distinct=" << cls.size()
                  << " bankablepct=" << (100 * bank / std::max<size_t>(G.nodes().size(), 1))
                  << " top1=" << (sizes.size() > 0 ? sizes[0] : 0)
                  << " top2=" << (sizes.size() > 1 ? sizes[1] : 0)
                  << " top3=" << (sizes.size() > 2 ? sizes[2] : 0) << std::endl;
    }

    // register the compilation order S for debug purposes
    {
        int jj = 0;
        for (auto& s : S.elements()) {
            fScheduleOrder[s] = ++jj;
#if 0
            int  pnum;
            Tree rg;
            if (isProj(s, &pnum, rg)) {
                if (isSignalRecursive(s)) {
                    // std::cerr << jj << " proj " << pnum << " of " << *rg << " is recursive"
                    //<< std::endl;
                } else {
                    std::cerr << jj << " proj " << pnum << " of " << *rg
                              << " is NOT recursive and could be simplified: "
                              /*<< ppsig(getProjDefinition(s))*/
                              << std::endl;
                }
            }
#endif
        }
    }


#ifdef TRACE
    std::cerr << "\nBEFORE COMPILING" << std::endl;
    std::cerr << G << std::endl;
    std::cerr << S << std::endl;

    std::cerr << "\nCOMPILE SCHEDULE" << std::endl;
#endif
    // experimental loop-split emission (-ls): the materialized DAG becomes
    // separate loops; on unsupported constructs, fall back to classic
    // emission (the pre-scan throws before anything has been written)
    // -cut : a program with a clock region is not cut (its loop is the classic one)
    // -fircol : the loop is cut around the FIR computed by columns, and not cut again
    const bool around = fColumnFir != nullptr && planCut(Lg, S.elements(), /*columns*/ true);
    if (!around && gGlobal->optionApplies(global::ScopedOption::kCut) && !fZones) {
        planCut(Lg, S.elements(), /*columns*/ false);
    }
    bool loopSplitDone = false;
    const bool loopSplit = gGlobal->optionApplies(global::ScopedOption::kLoopSplit);
    if (loopSplit && fZones) {
        // The loop-split emission does not know the clock regions yet : a program that has
        // one is compiled by the classic emission, whose zones are blocks nested in the loop
        // over the samples, as -ls does for what it does not cover.
        std::cerr << "NOTE : -vec compiles the clock regions by the scalar emission" << std::endl;
    } else if (loopSplit) {
        try {
            LoopSplitEmitter(this, fOccMarkup, fSharingKey)
                .emit(L, S.elements(), fClass->outputs());
            loopSplitDone = true;
            // spec SIGNAUX-ATTACHES : the captures were taken by the
            // emitter (last element of each vector, once per chunk) ; the
            // block-rate display stores follow (Zone4, once per compute)
            emitDisplayWidgets();
        } catch (LoopSplitUnsupported& e) {
            if (e.fIntentional) {
                std::cerr << "NOTE : -ls chooses classic emission (" << e.fWhat << ")"
                          << std::endl;
            } else {
                std::cerr << "WARNING : -ls falls back to classic emission (" << e.fWhat << ")"
                          << std::endl;
            }
        }
    }

    if (!loopSplitDone) {
        // -cut : the nodes of the loop in the order of the cut, then the nodes outside the loop, in the
        // order of the schedule (what a node of the loop reads is compiled with it)
        std::vector<Tree> order = S.elements();
        if (!fCutOrder.empty()) {
            std::unordered_set<Tree> inS(S.elements().begin(), S.elements().end());
            std::unordered_set<Tree> inLoop;
            order.clear();
            for (Tree s : fCutOrder) {
                if (inS.count(s)) {
                    order.push_back(s);
                    inLoop.insert(s);
                }
            }
            for (Tree s : S.elements()) {
                if (!inLoop.count(s)) {
                    order.push_back(s);
                }
            }
        }
        // gGlobal->gSTEP = 0;
        fGuardEmission = true;  // from here a guard is computed where it is first asked
        for (auto& s : order) {
            if (isNil(s)) {
                std::cerr << "NOT SUPPOSED TO HAPPEN: We have a Nil in the schedule !"
                          << std::endl;
                faustassert(false);
            }
            [[maybe_unused]] int lSTEP = gGlobal->gSTEP;  // convenient for debug
            if (fFamPrivate.count(s)) {
                continue;  // -fam : computed in its family's loop, at the host
            }
            if (fCutOn) {
                auto p = fCutPart.find(s);
                if (p != fCutPart.end()) {
                    cutSelect(p->second);
                }
                fCutAt = s;
            }
            compileNode(s);
            gGlobal->gSTEP++;
        }
        if (fZones) {
            leaveBlocks("");  // every loop, every case is closed
        }

        std::map<Tree, int, treeorder> firstChan;
        for (int i = 0; isList(L); L = tl(L), i++) {
            Tree s = hd(L);
            if (auto dup = firstChan.find(s);
                dup != firstChan.end()) {
                // THE DUPLICATE-CHANNEL LAW (the bells dig) : storing the
                // SAME value to two arrays in one loop body poisons
                // clang's SLP vectorization of the WHOLE body -- the
                // stereo idiom output0[i] = output1[i] = mix cost the
                // modal banks their SIMD (englishBell under its elected
                // options : 36.9 -> 16.3 ns once split, x2.26). Value
                // identity is the trigger (different values are fine, a
                // +0.0f relay folds back and stays poisoned), so the
                // duplicate channels LEAVE the loop : a trivial copy
                // loop after it, reading the first channel back.
                fClass->addZone3Post(subst(
                    "for (int k=0; k<count; k++) output$0[k] = output$1[k];", T(i),
                    T(dup->second)));
                continue;
            }
            firstChan[s] = i;
            if (fCutOn) {
                auto p = fCutPart.find(s);
                cutSelect(p != fCutPart.end() ? p->second : fClass->cutLoopCount() - 1);
            }
            std::string out;
            if (int k; fCutOn && isSigInput(s, &k) && fCutCompiledIn.count(s) && fCutCompiledIn[s] != fCutCur) {
                out = CS(s);  // -cut : an input cached by the other loop, read in its buffer
            } else {
                out = generateCacheCode(s, CS(s));
            }
            fClass->addExecCode(Statement("", subst("output$0[i] = $2($1);  // Zone Exec Code",
                                                    T(i), out, xcast())));
        }

        // spec SIGNAUX-ATTACHES : captures at end of loop body, then the
        // block-rate display stores (Zone4, once per compute)
        emitDisplayList();
        emitAdjacentUpdates();

        // schedule-verified scalarization : a [2]-vector whose delayed reads
        // all precede its write in the EMITTED order degrades to a plain
        // scalar and its rotation dies. This restores what the group-wise
        // emission used to grant : freeverb's one-pole comb states live in
        // 2-definition groups, which the kMonoDelay criterion (singleton
        // self-recursions only) cannot serve.
        for (const auto& v : fSingleDelayScalarCandidates) {
            if (fCutOn) {
                // the vector lives in one of the loops
                for (int k = 0; k < fClass->cutLoopCount(); k++) {
                    cutSelect(k);
                    if (fClass->scalarizeSingleDelay(v)) {
                        break;
                    }
                }
            } else {
                fClass->scalarizeSingleDelay(v);
            }
        }
    }

    generateSpecTables();  // the schedules of the spectral processings, their inputs and outputs counted
    generateConvolvePrepare();
    generateMetaData();
    generateUserInterfaceTree(fUITree.prepareUserInterfaceTree(), true);
    generateMacroInterfaceTree("", fUITree.prepareUserInterfaceTree());
    if (fDescription) {
        fDescription->ui(fUITree.prepareUserInterfaceTree());
    }

    if (gGlobal->gPrintJSONSwitch) {
        ofstream xout(subst("$0.json", gGlobal->makeDrawPath()).c_str());
        xout << fJSON.JSON();
    }

    ensureIotaCode();
    if (around) {
        generateColumnFir();
    }
    if (fCutOn) {
        cutSelect(0);
    }
}

/*****************************************************************************
 compileSingleSignal
 *****************************************************************************/

void ScalarCompiler::compileSingleSignal(Tree sig)
{
    // contextor recursivness(0);
    sig = prepare2(sig);  // optimize and annotate expression

#ifdef TRACE
    std::cerr << "\nSTART COMPILING SINGLE SIGNAL: " << ppsig(sig, 20) << std::endl;
#endif
    // force a specific compilation order
    auto G = immediateGraph(cons(sig, gGlobal->nil));
    auto S = ocppSchedule(G);
#ifdef TRACE
    std::cerr << "\nBEFORE COMPILING SINGLE SIGNAL" << std::endl;
    std::cerr << G << std::endl;
    std::cerr << S << std::endl;
#endif
    // register the compilation order S for debug purposes
    {
        int jj = 1000;
        for (auto& s : S.elements()) {
            fScheduleOrder[s] += ++jj;
        }
    }
#ifdef TRACE
    std::cerr << "\nCOMPILE SINGLE SIGNAL SCHEDULE" << std::endl;
#endif
    std::vector<Tree> order = S.elements();
    buildZones(cons(sig, gGlobal->nil));
    if (fZones) {
        order = fZones->order();  // the generator of a table may have clock regions too
    }
    fGuardEmission = true;
    for (auto& s : order) {
        if (isNil(s)) {
            std::cerr << "NOT SUPPOSED TO HAPPEN: We have a Nil in the schedule !" << std::endl;
            faustassert(false);
        }
        [[maybe_unused]] int lSTEP = gGlobal->gSTEP;  // convenient for debug
        compileNode(s);
        gGlobal->gSTEP++;
    }
    if (fZones) {
        leaveBlocks("");  // every loop, every case is closed
    }

    fClass->addExecCode(Statement("", subst("output[i] = $0;", CS(sig))));
    generateUserInterfaceTree(fUITree.prepareUserInterfaceTree(), true);
    generateMacroInterfaceTree("", fUITree.prepareUserInterfaceTree());
    if (fDescription) {
        fDescription->ui(fUITree.prepareUserInterfaceTree());
    }

    ensureIotaCode();
}

/*****************************************************************************
 generateCode : dispatch according to signal
 *****************************************************************************/
/**
 * Main code generator dispatch.
 * @param sig the signal expression to compile.
 * @return the C code translation of sig
 */

/**
 * spec LE-SELECTN, emission : one result variable, one guarded
 * assignment per index -- the dispatch atoms are disjoint and covering
 * (saturating ends), so exactly one branch assigns per sample. Each
 * branch cone was condition-annotated with the SAME atom, so its own
 * statements land in the same guarded block (printlines groups equal
 * adjacent conditions) : native laziness through the existing
 * machinery, no switch printer needed. Delays and sharing of the root
 * ride the ordinary generateCacheCode.
 */
string ScalarCompiler::generateSelectN(Tree sig, const SelectNInfo& info)
{
    string selc = CS(info.selEff);
    Type   t    = getCertifiedSigType(sig);
    string vname, ctype;
    getTypedNames(t, "Sel", ctype, vname);
    // block-local, zero-init : the value is always assigned before any
    // read in the same sample (dominated placement, the lazyselect form)
    fClass->addZone2(subst("$0 \t$1 = 0;", ctype, vname));
    for (const auto& lf : info.leaves) {
        // the SAME CND path as the annotation : byte-identical condition
        // strings, so the branch cone's guarded statements group with the
        // final assignment into one if block
        Tree cnd = gGlobal->nil;
        for (Tree a : lf.atoms) {
            cnd = _AND_(cnd, _CND_(a));
        }
        string cond = CND2CODE(cnd);
        string bexp = CS(lf.branch);
        fClass->addExecCode(Statement(cond, subst("$0 = $1;", vname, bexp)));
    }
    return generateCacheCode(sig, vname);
}

string ScalarCompiler::generateCode(Tree sig)
{
    int     i;
    int64_t i64;
    double  r;
    Tree    size, gen, wi, ws, ri, c, sel, x, y, z, label, tb, ff, largs, type, name, file, sf;

    // printf("compilation of %p : ", sig); print(sig); printf("\n");

    if (gGlobal->optionApplies(global::ScopedOption::kSelectN) && !fControlContext) {
        // spec LE-SELECTN : a certified root compiles as an N-way
        // multiplex ; its select2 spine below is dead from this path.
        // Sample-rate roots only : a slow root multiplexed in the loop
        // would drag block-rate work to sample rate (drumkit) -- slow
        // spellings keep their ordinary zone-2 compilation.
        auto it = fSelectNInfo.find(sig);
        if (it != fSelectNInfo.end() &&
            getCertifiedSigType(sig)->variability() == kSamp) {
            return generateSelectN(sig, it->second);
        }
    }
    if (sigXtendedData(sig)) {
        return generateXtended(sig);
    } else if (isSigInt(sig, &i)) {
        return generateNumber(sig, T(i));
    } else if (isSigInt64(sig, &i64)) {
        return generateNumber(sig, T(i64));
    } else if (isSigReal(sig, &r)) {
        return generateNumber(sig, realLiteral(r));
    } else if (isSigWaveform(sig)) {
        return generateWaveform(sig);
    } else if (isSigInput(sig, &i)) {
        return generateInput(sig, T(i));
    } else if (isSigOutput(sig, &i, x)) {
        return generateOutput(sig, T(i), CS(x));
    }

    else if (isSigTemp(sig, x)) {
        // the staging barrier : compile x, then FORCE its materialization
        // into a named temporary whatever its sharing count (see
        // placeTemps.cpp for who decides where the barriers go)
        return forceCacheCode(sig, CS(x));
    } else if (Tree uc, uy; isSigUp(sig, uc, uy)) {
        return generateUp(sig, uy);
    } else if (isSigOneOf(sig)) {
        return generateOneOf(sig);
    } else if (isSigUnbraid(sig)) {
        // The entry of an interleaved circuit : a cell of the buffer of the frame of the input. The
        // sample j of the frame was written when the phase was (j + 1) mod k.
        Tree uclk, uphase, ux;
        int  uj, uk;
        isSigUnbraid(sig, uclk, uphase, ux, uj, uk);
        const string frame = generateEntry(Zones::entryKey(sig));
        return generateCacheCode(sig, subst("$0[$1]", frame, T((uj + 1) % uk)));
    } else if (isSigSpecBin(sig)) {
        return generateSpecBin(sig);
    } else if (isSigConvolve(sig)) {
        return generateConvolve(sig);
    } else if (isSigSpecHold(sig)) {
        return generateSpecHold(sig);
    } else if (isSigSpecOut(sig)) {
        return generateSpecOut(sig);
    } else if (isSigBraid(sig)) {
        // the exit of an interleaved circuit : the cell of the buffer of the frame that the phase names
        Tree bclk, phase;
        tvec ys;
        isSigBraid(sig, bclk, phase, ys);
        const string frame = generateExit(sig);
        const string index = CS(phase);
        return generateCacheCode(sig, subst("$0[$1]", frame, index));
    } else if (isSigDelay(sig, x, y) && fZones && isZero(y) && !fZones->sameClock(x, sig)) {
        // the view of a signal from a clock (insertViews) : the signal itself, kept at the
        // instants of the clock in a variable, or in a line of that clock
        return forceCacheCode(sig, CS(x));
    } else if (isSigDelay(sig, x, y)) {
        return generateDelayAccess(sig, x, y);
    } else if (tvec V; kernelWorkVec(sig, V)) {
        // the source's literal delay re-spelled as leading zeros : the
        // FIR emission serves the working vector
        return generateFIR(sig, V);
    } else if (tvec V; isSigIIR(sig, V)) {
        return generateIIR(sig, V);
    } else if (Tree ix, ip; isSigIRM(sig, ix, ip)) {
        faustassert(false);  // translated into the computation form (computeForm.hh)
        return "";
    } else if (IrmForm form; isCfIrm(sig, x, y, form)) {
        return generateIRM(sig, x, y, form);
    } else if (isSigBpf(sig)) {
        return generateBpf(sig);
    } else if (tvec subs; isSigSum(sig, subs)) {
        if (fFamHost.count(sig)) {
            return generateFamilySum(sig);  // -fam : the loop of its family, its lanes
        }
        return generateSum(sig, subs);
    } else if (tvec fs; isSigProd(sig, fs)) {
        return generateProd(sig, fs);
    } else if (isSigPrefix(sig, x, y)) {
        return generatePrefix(sig, x, y);
    } else if (isSigBinOp(sig, &i, x, y)) {
        return generateBinOp(sig, i, x, y);
    } else if (isSigNeg(sig, x)) {
        return generateNeg(sig, x);
    } else if (isSigFrac(sig, x)) {
        faustassert(false);  // translated into the computation form (computeForm.hh)
        return "";
    } else if (bool approx; isCfFrac(sig, x, approx)) {
        return generateRemainder(sig, x, approx ? gGlobal->gFloorApproxPrim : gGlobal->gFloorPrim);
    } else if (isSigCfrac(sig, x)) {
        return generateRemainder(sig, x, gGlobal->gRintPrim);
    } else if (isSigTpt(sig, x)) {
        return generateTpt(sig, x);
    } else if (isSigMix(sig, c, x, y)) {
        faustassert(false);  // translated into the computation form (computeForm.hh)
        return "";
    } else if (MixForm form; isCfMix(sig, c, x, y, form)) {
        return generateMix(sig, c, x, y, form);
    } else if (Tree a, p; isSigPhase(sig, a, p)) {
        faustassert(false);  // translated into the computation form (computeForm.hh)
        return "";
    } else if (bool inv; isCfPhase(sig, x, y, inv)) {
        return generatePhase(sig, x, y, inv);
    } else if (isSigFFun(sig, ff, largs)) {
        return generateFFun(sig, ff, largs);
    } else if (isSigFConst(sig, type, name, file)) {
        return generateFConst(sig, tree2str(file), tree2str(name));
    } else if (isSigFVar(sig, type, name, file)) {
        return generateFVar(sig, tree2str(file), tree2str(name));
    }

    else if (isSigWRTbl(sig, size, gen, wi, ws)) {
        return generateWRTbl(sig, size, gen, wi, ws);
    } else if (isSigRDTbl(sig, tb, ri)) {
        return generateRDTbl(sig, tb, ri);
    } else if (isSigGen(sig, x)) {
        return generateSigGen(sig, x);
    }

    else if (isSigSelect2(sig, sel, x, y)) {
        return generateSelect2(sig, sel, x, y);
    }

    else if (isProj(sig, &i, x)) {
        return generateRecProj(sig, x, i);
    }

    else if (isSigIntCast(sig, x)) {
        return generateIntCast(sig, x);
    } else if (isSigBitCast(sig, x)) {
        return generateBitCast(sig, x);
    } else if (isSigFloatCast(sig, x)) {
        return generateFloatCast(sig, x);
    }

    else if (isSigButton(sig, label)) {
        return generateButton(sig, label);
    } else if (isSigCheckbox(sig, label)) {
        return generateCheckbox(sig, label);
    } else if (isSigVSlider(sig, label, c, x, y, z)) {
        return generateVSlider(sig, label, c, x, y, z);
    } else if (isSigHSlider(sig, label, c, x, y, z)) {
        return generateHSlider(sig, label, c, x, y, z);
    } else if (isSigNumEntry(sig, label, c, x, y, z)) {
        return generateNumEntry(sig, label, c, x, y, z);
    }

    else if (isSigVBargraph(sig, label, x, y, z)) {
        return generateVBargraph(sig, label, x, y, CS(z));
    } else if (isSigHBargraph(sig, label, x, y, z)) {
        return generateHBargraph(sig, label, x, y, CS(z));
    }

    else if (isSigSoundfile(sig, label)) {
        return generateSoundfile(sig, label);
    } else if (isSigSoundfileLength(sig, sf, x)) {
        std::string ssf = CS(sf);
        std::string sx  = CS(x);
        return generateCacheCode(sig, subst("$0cache->fLength[$1]", ssf, sx));
    } else if (isSigSoundfileRate(sig, sf, x)) {
        std::string ssf = CS(sf);
        std::string sx  = CS(x);
        return generateCacheCode(sig, subst("$0cache->fSR[$1]", ssf, sx));
    } else if (isSigSoundfileBuffer(sig, sf, x, y, z)) {
        std::string ssf = CS(sf);
        std::string sx  = CS(x);
        std::string sy  = CS(y);
        std::string sz  = CS(z);
        // Channels beyond the real channel count of the soundfile wrap around (chan % fChannels),
        // channel 0 always exists
        string schan = (sx == "0") ? sx : subst("$0 % $1cache->fChannels", sx, ssf);
        return generateCacheCode(sig, subst("(($1)$0cache->fBuffers)[$2][$0cache->fOffset[$3]+$4]",
                                            ssf, ifloatptrptr(), schan, sy, sz));
    }

    else if (isSigAttach(sig, x, y)) {
        CS(y);
        return generateCacheCode(sig, CS(x));
    } else if (isSigControl(sig, x, y)) {
        return generateControl(sig, x, y);
    } else if (isSigAssertBounds(sig, x, y, z)) {
        /* no debug option for the moment */
        return generateCode(z);
    }
    /* we should not have any control at this stage */
    else {
        cerr << "ASSERT : when compiling, unrecognized signal : " << *sig << endl;
        faustassert(false);
    }
    return "error in generated code";
}

/*****************************************************************************
 NUMBERS
 *****************************************************************************/

string ScalarCompiler::generateNumber(Tree sig, const string& exp)
{
    string       ctype, vname;
    Occurrences* o = fOccMarkup->retrieve(sig);

    // check for number occuring in delays
    if (o->getMaxDelay() > 0) {
        getTypedNames(getCertifiedSigType(sig), "Vec", ctype, vname);
        generateDelayVec(sig, exp, ctype, vname, o->getMaxDelay(), o->getDelayCount());
    }
    return exp;
}

/*****************************************************************************
 FOREIGN CONSTANTS
 *****************************************************************************/

string ScalarCompiler::generateFConst(Tree sig, const string& file, const string& exp_aux)
{
    // Special case for 02/25/19 renaming
    string exp = (exp_aux == "fSamplingFreq") ? "fSampleRate" : exp_aux;

    string       ctype, vname;
    Occurrences* o = fOccMarkup->retrieve(sig);

    addIncludeFile(file);

    if (o->getMaxDelay() > 0) {
        getTypedNames(getCertifiedSigType(sig), "Vec", ctype, vname);
        generateDelayVec(sig, exp, ctype, vname, o->getMaxDelay(), o->getDelayCount());
    }
    return exp;
}

/*****************************************************************************
 FOREIGN VARIABLES
 *****************************************************************************/

string ScalarCompiler::generateFVar(Tree sig, const string& file, const string& exp)
{
    string ctype, vname;

    addIncludeFile(file);
    return generateCacheCode(sig, exp);
}

/*****************************************************************************
 INPUTS - OUTPUTS
 *****************************************************************************/

string ScalarCompiler::generateInput(Tree sig, const string& idx)
{
    if (gGlobal->gInPlace) {
        // inputs must be cached for in-place transformations
        return forceCacheCode(sig, subst("$1input$0[i]", idx, icast()));
    } else {
        return generateCacheCode(sig, subst("$1input$0[i]", idx, icast()));
    }
}

string ScalarCompiler::generateOutput(Tree sig, const string& idx, const string& arg)
{
    string dst = subst("output$0[i]", idx);
    fClass->addExecCode(Statement("", subst("$0 = $2$1;", dst, arg, xcast())));
    return dst;
}

/*****************************************************************************
 BINARY OPERATION
 *****************************************************************************/

string ScalarCompiler::generateBinOp(Tree sig, int opcode, Tree arg1, Tree arg2)
{
    // Special case for -1*a2 and a1*-1 : the negation is emitted as a
    // unary minus, inline even when shared (it costs nothing). Inlining
    // is legal only while nobody reads the node's history : a delayed
    // reader spells the node as a delay vector, and that vector is
    // declared by generateCacheCode alone, so a negation with a delayed
    // occurrence takes the cache route like every other operation.
    const char* wrap = binOpWraps(sig, opcode, arg1, arg2) ? wrapHelper(opcode) : nullptr;
    if ((opcode == kMul) && (isMinusOne(arg1) || isMinusOne(arg2)) && !wrap) {
        std::string res = CS(isMinusOne(arg1) ? arg2 : arg1);
        std::string neg = ((res[0] == '(') || (res[0] == 'f') || (res[0] == 'i'))
                              ? subst("-$0", res)
                              : subst("-($0)", res);
        Occurrences* o = fOccMarkup->retrieve(sig);
        return (o && o->getMaxDelay() > 0) ? generateCacheCode(sig, neg) : neg;
    }
    // CS compiles a whole subtree ; two of them as arguments of one call ran in
    // the order the C++ compiler picks. Sequenced left to right (see the same
    // change in InstructionsCompiler::generateBinOp).
    std::string s1 = CS(arg1);
    std::string s2 = CS(arg2);
    if (wrap) {
        return generateCacheCode(sig, subst("$0($1, $2)", wrap, s1, s2));
    }
    return generateCacheCode(sig, subst("($0 $1 $2)", s1, gBinOpTable[opcode]->fName, s2));
}

/**
 * neg(x) = -x : a signed read of x, inline wherever it is read, as the product by -1 (see
 * generateBinOp) ; the occurrences of the negation are its operand's, so a shared or slow x
 * is the one stored. A negation with a delayed occurrence takes the cache route, which
 * declares its delay vector. An integer negation wraps, through the product by -1.
 */
string ScalarCompiler::generateNeg(Tree sig, Tree x)
{
    const char* wrap = negWraps(sig, x) ? wrapHelper(kMul) : nullptr;
    if (wrap) {
        std::string sx = CS(x);
        return generateCacheCode(sig, subst("$0($1, $2)", wrap, T(-1), sx));
    }
    std::string  res = CS(x);
    std::string  neg = ((res[0] == '(') || (res[0] == 'f') || (res[0] == 'i')) ? subst("-$0", res)
                                                                             : subst("-($0)", res);
    Occurrences* o   = fOccMarkup->retrieve(sig);
    return (o && o->getMaxDelay() > 0) ? generateCacheCode(sig, neg) : neg;
}

/*****************************************************************************
 Compound operations : the node is the operation of FaustAlgebra, its children
 the arguments ; the emitter writes the definition, as for a sum or a FIR.
 *****************************************************************************/

/**
 * x read where the occurrences did not see it (the operand of a neg that a sum, a FIR or an
 * IIR subtracts) : stored at its rate when slower than the sample, as it is otherwise.
 */
string ScalarCompiler::operandAtRate(Tree x)
{
    return (getCertifiedSigType(x)->variability() < kSamp) ? compoundOperand(x) : CS(x);
}

/**
 * An operand that the definition reads twice : a name or a number as it is, an
 * expression in a variable of its own, placed at the operand's rate. The variable
 * becomes the operand's compiled expression : a second read finds it.
 */
string ScalarCompiler::compoundOperand(Tree x)
{
    static const std::regex simple("^-?([A-Za-z_][A-Za-z0-9_]*(\\[.*\\])?|[0-9][0-9.eE+-]*f?)$");
    std::string             sx = CS(x);
    if (std::regex_match(sx, simple)) {
        return sx;
    }
    return setCompiledExpression(x, generateVariableStore(x, sx));
}

/**
 * A part of a definition slower than its consumer, stored at its own rate : a constant
 * in the instance, a slow value at the block (what a slow node in a faster context is).
 */
string ScalarCompiler::compoundSlowStore(int variability, const string& exp, bool isInt)
{
    faustassert(variability == kKonst || variability == kBlock);
    string ctype = isInt ? "int" : ifloat();
    if (variability == kKonst) {
        string vname = subst("f$0", getFreshID("Const"));
        fClass->addDeclCode(subst("$0 \t$1; // step: $2", ctype, vname, T(gGlobal->gSTEP)));
        fClass->addInitCode(subst("$0 = $1; // step: $2", vname, exp, T(gGlobal->gSTEP)));
        return vname;
    }
    string vname = subst("f$0", getFreshID("Slow"));
    fClass->addFirstPrivateDecl(vname);
    fClass->addZone2(subst("$0 \t$1 = $2; // step: $3", ctype, vname, exp, T(gGlobal->gSTEP)));
    return vname;
}

/**
 * frac(x) = x - floor(x), cfrac(x) = x - rint(x) : x computed once, the rounding by its
 * primitive, then the subtraction.
 */
string ScalarCompiler::generateRemainder(Tree sig, Tree x, xtended* round)
{
    // the program's own rounding of x, when it holds one
    Tree held = (round == gGlobal->gRintPrim) ? fDefinitions.rintOf(x) : fDefinitions.floorOf(x);
    if (held != nullptr) {
        std::string sx = compoundOperand(x);
        std::string sr = compoundOperand(held);
        return generateCacheCode(sig, subst("($0 - $1)", sx, sr));
    }
    std::string                    sx = compoundOperand(x);
    const std::vector<std::string> args{sx};
    const std::vector<Type>        types{getCertifiedSigType(x)};
    std::string r = static_cast<xtendedCodegen*>(round)->generateCode(fClass, args, types);
    return generateCacheCode(sig, subst("($0 - $1)", sx, r));
}

/**
 * tpt(x) = x / (x + 1) : x computed once.
 */
string ScalarCompiler::generateTpt(Tree sig, Tree x)
{
    std::string sx = compoundOperand(x);
    if (Tree d = fDefinitions.plusOneOf(x)) {
        // the program's own x + 1
        return generateCacheCode(sig, subst("($0 / $1)", sx, compoundOperand(d)));
    }
    return generateCacheCode(sig, subst("($0 / ($0 + $1))", sx, realLiteral(1.0)));
}

/**
 * phase(x, p) = (x % p) / p : the program's own remainder when it holds one (the
 * definition of a counter, ba.period), read from its variable ; the division is real, a
 * product by 1/p when the node says so (byInverse, phaseByReciprocal on the certified p).
 */
string ScalarCompiler::generatePhase(Tree sig, Tree x, Tree p, bool byInverse)
{
    const bool  isInt = getCertifiedSigType(x)->nature() == kInt && getCertifiedSigType(p)->nature() == kInt;
    std::string sp    = compoundOperand(p);
    std::string sr;
    if (Tree held = fDefinitions.remOf(x, p)) {
        sr = compoundOperand(held);
    } else if (isInt) {
        sr = subst("($0 % $1)", compoundOperand(x), sp);
    } else {
        const std::vector<std::string> args{compoundOperand(x), sp};
        const std::vector<Type>        types{getCertifiedSigType(x), getCertifiedSigType(p)};
        sr = static_cast<xtendedCodegen*>(gGlobal->gFmodPrim)->generateCode(fClass, args, types);
    }
    if (isInt) {
        sr = subst("$1($0)", sr, ifloat());
        if (byInverse) {
            std::string inv = compoundSlowStore(getCertifiedSigType(p)->variability(),
                                                subst("($0 / $2($1))", realLiteral(1.0), sp, ifloat()));
            return generateCacheCode(sig, subst("($0 * $1)", sr, inv));
        }
        sp = subst("$1($0)", sp, ifloat());
    }
    return generateCacheCode(sig, subst("($0 / $1)", sr, sp));
}

/**
 * mix(c, a, b) = (1 - c) * a + c * b, computed as an interpolation from the operand whose
 * weight may be near 1 (the form of the node, itv::mixFromB on the certified c) :
 * b + (1 - c) * (a - b) when c >= 1/2, 1 - c being then exact, a + c * (b - a) otherwise.
 * Either keeps its fixed point exactly, and costs about one rounding of the result when the
 * weight of the difference is small (a slow smoother) ; the interval of the node bounds
 * this same computation.
 */
string ScalarCompiler::generateMix(Tree sig, Tree c, Tree a, Tree b, MixForm form)
{
    std::string sa = compoundOperand(a);
    std::string sb = compoundOperand(b);
    // c written 1 - t : b + t * (a - b), 1 - t never computed (mixForm.hh)
    if (form == MixForm::kFromWeight) {
        Tree t;
        faustassert(mixComplementOf(c, t));
        std::string st = compoundOperand(t);
        return generateCacheCode(sig, subst("($0 + $1 * ($2 - $0))", sb, st, sa));
    }
    std::string sc = compoundOperand(c);
    if (form == MixForm::kFromB) {
        const int   vrc = getCertifiedSigType(c)->variability();
        std::string w   = subst("($0 - $1)", realLiteral(1.0), sc);
        if (vrc < getCertifiedSigType(sig)->variability() && vrc != kSamp) {
            w = compoundSlowStore(vrc, w);  // 1 - c at the rate of c
        }
        return generateCacheCode(sig, subst("($0 + $1 * ($2 - $0))", sb, w, sa));
    }
    return generateCacheCode(sig, subst("($0 + $1 * ($2 - $0))", sa, sc, sb));
}

/*****************************************************************************
 Primitive Operations
 *****************************************************************************/

string ScalarCompiler::generateFFun(Tree sig, Tree ff, Tree largs)
{
    addIncludeFile(ffincfile(ff));  // printf("inc file %s\n", ffincfile(ff));
    addLibrary(fflibfile(ff));      // printf("lib file %s\n", fflibfile(ff));

    string code = ffname(ff);
    code += '(';
    string sep = "";
    for (int i = 0; i < ffarity(ff); i++) {
        code += sep;
        code += CS(nth(largs, i));
        sep = ", ";
    }
    code += ')';
    return generateCacheCode(sig, code);
}

/*****************************************************************************
 CACHE CODE
 *****************************************************************************/

void ScalarCompiler::getTypedNames(Type t, const string& prefix, string& ctype, string& vname)
{
    if (t->nature() == kInt) {
        ctype = "int";
        vname = subst("i$0", getFreshID(prefix));
    } else {
        ctype = ifloat();
        vname = subst("f$0", getFreshID(prefix));
    }
}

/**
 * @brief Avoid multiple computation of the same iota expression
 *
 * @param iota expression
 * @return variable name
 */
string ScalarCompiler::generateIotaCache(const std::string& exp0, bool headSafe)
{
    // the index of a ring of a clock region is computed where it is read : a variable
    // computed once per sample would be outside the block of the region, and outside the
    // loop of a subdivision, where the count of instants advances
    static const std::regex regionIota("IOTA[0-9]");
    if (std::regex_search(exp0, regionIota)) {
        return exp0;
    }
    // -cut : an index variable is declared in one loop, each loop has its own
    const std::string exp = fCutOn ? subst("$0|$1", T(fCutCur), exp0) : exp0;
    if (fIotaCache.find(exp) == fIotaCache.end()) {
        string vname = getFreshID("vIota");
        if (gGlobal->optionApplies(global::ScopedOption::kRingPreload) && headSafe) {
            // ring-preload prototype : an index whose delay amount is
            // sub-sample-rate (a literal, a sampling-rate constant, a
            // block-rate value -- everything already computed before the
            // loop) is a pure function of IOTA within the body, so it
            // declares at the HEAD, available to the preloaded ring reads
            // batched there. A per-sample amount stays at its slot : at the
            // head it would read the PREVIOUS tick's value of its inputs --
            // the one-sample class of bug, caught by the suite on
            // comb_delay2 when this hoist was unconditional.
            fClass->addPreCode(Statement("", subst("int $0 = $1;", vname, exp0)));
            fIotaHeadNames.insert(vname);
        } else {
            fClass->addExecCode(Statement("", subst("int $0 = $1;", vname, exp0)));
        }
        fIotaCache[exp] = vname;
    }
    return fIotaCache[exp];
}

string ScalarCompiler::generateCacheCode(Tree sig, const string& exp)
{
    if (fControlContext) {
        // the control context : a node with several control occurrences is
        // stored once in a block temporary, before the store that reads it
        if (fDisplayUses[sig] < 2) {
            return exp;
        }
        std::string ctype = (getCertifiedSigType(sig)->nature() == kInt) ? "int" : ifloat();
        std::string name  = getFreshID("fDpyTmp");
        fClass->addZone4(subst("$0 $1 = $2;", ctype, name, exp));
        return name;
    }
    string code;

    // check reentrance
    if (getCompiledExpression(sig, code)) {
        return code;
    }

    string       vname, ctype;
    int          sharing = getSharingCount(sig, fSharingKey);
    Occurrences* o       = fOccMarkup->retrieve(sig);
    faustassert(o);

    // check for expression occuring in delays
    if (o->getMaxDelay() > 0) {
        getTypedNames(getCertifiedSigType(sig), "Vec", ctype, vname);
        if (sharing > 1) {
            return generateDelayVec(sig, generateVariableStore(sig, exp), ctype, vname,
                                    o->getMaxDelay(), o->getDelayCount());
        } else {
            return generateDelayVec(sig, exp, ctype, vname, o->getMaxDelay(), o->getDelayCount());
        }

    } else if ((sharing > 1) || (o->hasMultiOccurrences()) || (fZones && fZones->hoisted(sig))) {
        return generateVariableStore(sig, exp);

    } else if (sharing == 1) {
        // -stage <K> : a DEEP single-use expression gains a temporary too.
        // Two motivations, one mechanism : (1) in one-sample recursive
        // loops, staged temps let the C compiler interleave independent
        // work inside the latency shadow of the recurrence chain, where a
        // mega-expression tends to be emitted as one contiguous block
        // (measured x1.3-1.46 on the oberheim/korg35 family after the
        // letrec dissolution removed the projection boundaries that used
        // to stage them accidentally) ; (2) named stages are schedulable
        // units for the intra-loop model -- a mega-expression is opaque
        // to it. The size proxy is free : this emitter parenthesizes
        // every operation, so counting '(' counts operations.
        if (gGlobal->optionApplies(global::ScopedOption::kStaging) &&
            std::count(exp.begin(), exp.end(), '(') >= gGlobal->gStagingOps) {
            return generateVariableStore(sig, exp);
        }
        return exp;

    } else {
        cerr << "ASSERT : sharing count (" << sharing << ") for " << *sig << endl;
        faustassert(false);
        return {};
    }
}

// like generateCacheCode but we force caching like if sharing was always > 1
string ScalarCompiler::forceCacheCode(Tree sig, const string& exp)
{
    string code;

    // check reentrance
    if (getCompiledExpression(sig, code)) {
        return code;
    }

    string       vname, ctype;
    Occurrences* o = fOccMarkup->retrieve(sig);
    faustassert(o);

    // check for expression occuring in delays
    if (o->getMaxDelay() > 0) {
        getTypedNames(getCertifiedSigType(sig), "Vec", ctype, vname);
        return generateDelayVec(sig, generateVariableStore(sig, exp), ctype, vname,
                                o->getMaxDelay(), o->getDelayCount());
    } else {
        return generateVariableStore(sig, exp);
    }
}

// a value that calls a costly function of the libm or divides : its cost is worth a test. The
// helpers of the code (powers, min and max, wrapping operations), the casts and the roundings
// are a few instructions, which the C++ compiler computes anyway beside a select.
static bool isCostlyValue(const string& exp)
{
    static const std::regex call("([A-Za-z_][A-Za-z0-9_:]*)\\(");
    if (exp.find(" / ") != string::npos || exp.find(" % ") != string::npos) {
        return true;
    }
    for (auto it = std::sregex_iterator(exp.begin(), exp.end(), call); it != std::sregex_iterator();
         ++it) {
        if (isCostlyMathFunction((*it)[1])) {
            return true;
        }
    }
    return false;
}

// The value of a temporary read only in one branch of a select2 whose selector is computed
// once per block : computed under that selector, 0 in the other branch, where it is never read
// (selectGuards.hh), when it calls a costly function of the libm or divides. The selector is
// compiled before its branches ; a selector that is not a variable leaves the temporary as it
// is.
string ScalarCompiler::guardedValue(Tree sig, const string& exp)
{
    auto   g = fSelectGuards.find(sig);
    string sel;
    if (g == fSelectGuards.end() || !getCompiledExpression(g->second.selector, sel) || sel.empty() ||
        !std::all_of(sel.begin(), sel.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; }) ||
        std::isdigit((unsigned char)sel[0]) || !isCostlyValue(exp)) {
        return exp;
    }
    return g->second.second ? subst("(($0) ? $1 : 0)", sel, exp) : subst("(($0) ? 0 : $1)", sel, exp);
}

/// A variable that helps the computation of sig, read by its statements only : declared where it
/// is computed or, in the block of a region, before the loop and assigned in that block. 'decl'
/// is the type and the space that follows it
void ScalarCompiler::addLocalValue(Tree sig, const string& decl, const string& name, const string& value)
{
    const string block = getConditionCode(sig);
    if (block.empty()) {
        fClass->addExecCode(Statement("", subst("$0$1 = $2;", decl, name, value)));
    } else {
        fClass->addZone2(subst("$0$1 = 0;", decl, name));
        fClass->addExecCode(Statement(block, subst("$0 = $1;", name, value)));
    }
}

// Definition of variables: Const (computed at init time), Slow (computed at control rate) and
// "Temp" (computed at sample rate)
string ScalarCompiler::generateVariableStore(Tree sig, const string& exp)
{
    string       vname, vname_perm, ctype;
    Type         t = getCertifiedSigType(sig);
    Occurrences* o = fOccMarkup->retrieve(sig);
    faustassert(o);

    switch (t->variability()) {
        case kKonst:
            getTypedNames(t, "Const", ctype, vname);
            // The variable is used in compute (kBlock or kSamp), so define is as a field in the DSP
            // struct
            if (o->getOccurrence(kBlock) || o->getOccurrence(kSamp)) {
                fClass->addDeclCode(subst("$0 \t$1; // step: $2", ctype, vname, T(gGlobal->gSTEP)));
                fClass->addInitCode(subst("$0 = $1; // step: $2", vname, exp, T(gGlobal->gSTEP)));
            } else {
                // Otherwise it can stay as a local variable
                // fClass->addInitCode(subst("$0 \t$1 = $2; // step: $3", ctype, vname, exp,
                // T(gGlobal->gSTEP))); FIX Bug const ???
                fClass->addDeclCode(subst("$0 \t$1; // step: $2", ctype, vname, T(gGlobal->gSTEP)));
                fClass->addInitCode(subst("$0 = $1; // step: $2", vname, exp, T(gGlobal->gSTEP)));
            }
            break;

        case kBlock:
            getTypedNames(t, "Slow", ctype, vname);
            fClass->addFirstPrivateDecl(vname);
            fClass->addZone2(
                subst("$0 \t$1 = $2; // step: $3", ctype, vname, exp, T(gGlobal->gSTEP)));
            break;

        case kSamp:
            getTypedNames(t, "Temp", ctype, vname);
            if (getConditionCode(sig) == "") {
                fClass->addExecCode(Statement("", subst("$0 \t$1 = $2; // step: $3", ctype, vname,
                                                        guardedValue(sig, exp), T(gGlobal->gSTEP))));
            } else if (fMainCompilePhase && !fHasEnableControl) {
                // dominated placement : without enable/control in the
                // program, a condition can only come from select2 branch
                // annotation, and every consumer then SELECTS this value
                // away outside the condition -- a stale or zero value is
                // read by the ternary but never used. An ordinary
                // block-local assigned under guard suffices ; the TempPerm
                // form below (permanent field + per-block copies) exists
                // for enable/control's hold semantics only, where the
                // consumer genuinely uses the last computed value.
                // Adjacent same-condition assignments group into a single
                // if block at print time.
                fClass->addZone2(
                    subst("$0 \t$1 = 0; // step: $2", ctype, vname, T(gGlobal->gSTEP)));
                fClass->addExecCode(
                    Statement(getConditionCode(sig), subst("$0 = $1;", vname, exp)));
            } else {
                getTypedNames(t, "TempPerm", ctype, vname_perm);
                // need to be preserved because of new enable and control primitives
                fClass->addDeclCode(subst("$0 \t$1;", ctype, vname_perm));
                fClass->addInitCode(subst("$0 = 0;", vname_perm));
                // copy the object variable to the local one
                fClass->addZone2(subst("$0 \t$1 = $2;", ctype, vname, vname_perm));
                // execute the code
                fClass->addExecCode(
                    Statement(getConditionCode(sig), subst("$0 = $1;", vname, exp)));
                // copy the local variable to the object one
                fClass->addZone4(subst("$0 = $1;", vname_perm, vname));
            }
            break;
    }
    return vname;
}

/*****************************************************************************
 CASTING
 *****************************************************************************/

// The functional casts carry a unary plus : "(float(int(id)))" is a valid
// TYPE-ID (function type, id as parameter name), and in cast position --
// after '*', '+', '(' -- C++ resolves the ambiguity in favour of the type
// (insects : "(-1) * (float(int(fTemp116))) + ..." swallowed the tail as
// the cast operand). "+id" cannot be a declarator, closing the parse class
// whatever parenthesization the consumers add. Unary plus is an exact
// no-op on arithmetic values.
string ScalarCompiler::generateIntCast(Tree sig, Tree x)
{
    return generateCacheCode(sig, subst("int(+$0)", CS(x)));
}

string ScalarCompiler::generateBitCast(Tree sig, Tree x)
{
    // The bits are copied by helpers that Klass::printAdditionalCode emits in
    // -ftz 2 mode: taking the address of the operand fails on an expression.
    if (gGlobal->gFloatSize == 1) {
        return generateCacheCode(sig, subst("faust_float_bits($0)", CS(x)));
    } else if (gGlobal->gFloatSize == 2) {
        return generateCacheCode(sig, subst("faust_double_bits($0)", CS(x)));
    } else {
        faustassert(false);
        return "";
    }
}

string ScalarCompiler::generateFloatCast(Tree sig, Tree x)
{
    return generateCacheCode(sig, subst("$1(+$0)", CS(x), ifloat()));
}

/*****************************************************************************
 User interface elements
 *****************************************************************************/

string ScalarCompiler::generateButton(Tree sig, Tree path)
{
    string varname = getFreshID("fbutton");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    fClass->addInitUICode(subst("$0 = 0.0;", varname));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    // return generateCacheCode(sig, varname);
    return generateCacheCode(sig, subst("$1($0)", varname, ifloat()));
}

string ScalarCompiler::generateCheckbox(Tree sig, Tree path)
{
    string varname = getFreshID("fcheckbox");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    fClass->addInitUICode(subst("$0 = 0.0;", varname));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    // return generateCacheCode(sig, varname);
    return generateCacheCode(sig, subst("$1($0)", varname, ifloat()));
}

string ScalarCompiler::generateVSlider(Tree sig, Tree path, Tree cur, Tree min, Tree max, Tree step)
{
    string varname = getFreshID("fslider");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    fClass->addInitUICode(subst("$0 = $1;", varname, T(tree2double(cur))));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    // return generateCacheCode(sig, varname);
    return generateCacheCode(sig, subst("$1($0)", varname, ifloat()));
}

string ScalarCompiler::generateHSlider(Tree sig, Tree path, Tree cur, Tree min, Tree max, Tree step)
{
    string varname = getFreshID("fslider");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    fClass->addInitUICode(subst("$0 = $1;", varname, T(tree2double(cur))));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    // return generateCacheCode(sig, varname);
    return generateCacheCode(sig, subst("$1($0)", varname, ifloat()));
}

string ScalarCompiler::generateNumEntry(Tree sig, Tree path, Tree cur, Tree min, Tree max,
                                        Tree step)
{
    string varname = getFreshID("fentry");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    fClass->addInitUICode(subst("$0 = $1;", varname, T(tree2double(cur))));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    // return generateCacheCode(sig, varname);
    return generateCacheCode(sig, subst("$1($0)", varname, ifloat()));
}

//-----------------------------------------------------------------------------------------
// The display frontier (spec SIGNAUX-ATTACHES) : the display list D.
//
// Harvest (recursive, one treeRewritePaired pass) : attach(x,y) dissolves
// into x -- the rebuilt y is walked for its bargraphs and otherwise
// DROPPED (the elimination rule : a display signal without a bargraph
// feeds no widget and computes nothing observable) ; every bargraph node
// dissolves into its pass-through and its REBUILT form joins D. Nested
// attaches and bargraphs are handled by the rewrite recursion itself :
// the harvest reaches its fixpoint in one pass.
//-----------------------------------------------------------------------------------------
Tree ScalarCompiler::harvestDisplay(Tree L)
{
    // Conditioned subtrees keep the LEGACY path : under enable/control the
    // old bargraph store is conditional -- the widget latches its last
    // value when the condition is off, and downstream audio reads the
    // latch. The block-rate transformation would compute always : a
    // semantic change the impulse suite catches (the enable family).
    // A pre-scan marks every node under a sigEnable/sigControl body ;
    // marked attaches and bargraphs are left untouched.
    std::set<Tree> conditioned;
    {
        std::set<Tree>    seen;
        std::vector<Tree> work{L};
        std::function<void(Tree, bool)> scan = [&](Tree t, bool u) {
            auto it = seen.find(t);
            if (it != seen.end() && !u) {
                return;  // already walked unconditioned ; conditioned walk may still need to mark
            }
            if (u && conditioned.count(t)) {
                return;
            }
            seen.insert(t);
            if (u) {
                conditioned.insert(t);
            }
            Tree a, b, var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    scan(body, u);
                }
                return;
            }
            bool cu = u || isSigEnable(t, a, b) || isSigControl(t, a, b);
            for (int k = 0; k < t->arity(); k++) {
                scan(t->branch(k), cu);
            }
        };
        scan(L, false);
    }
    // An attach dissolves ONLY when its attached cone is fully
    // harvestable : at least one bargraph (otherwise dropping the cone
    // would also drop its input widgets from the built interface -- an
    // observable UI change : the virtualAnalog "gain" slider, a
    // MIDI-mapped name, exists only through its attach), and none of its
    // bargraphs conditioned (a conditioned bargraph stays legacy in
    // place ; dropping the cone would silently lose its widget). Every
    // other attach stays on the legacy path, widgets declared as before.
    // bgMask bit 1 : cone holds a harvestable bargraph ; bit 2 : cone
    // holds a conditioned one.
    std::map<Tree, char>     bgMemo;
    std::function<int(Tree)> bgMask = [&](Tree t) -> int {
        auto it = bgMemo.find(t);
        if (it != bgMemo.end()) {
            return (it->second < 0) ? 0 : it->second;  // in-progress : cycles add nothing
        }
        bgMemo[t] = -1;
        Tree p, mn, mx, x, var, body;
        int  m = 0;
        if (isSigVBargraph(t, p, mn, mx, x) || isSigHBargraph(t, p, mn, mx, x)) {
            m |= conditioned.count(t) ? 2 : 1;
        }
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                m |= bgMask(body);
            }
        } else {
            for (int k = 0; k < t->arity(); k++) {
                m |= bgMask(t->branch(k));
            }
        }
        bgMemo[t] = (char)m;
        return m;
    };
    std::vector<Tree>                rakes;
    std::set<Tree>                   visitedP;
    std::function<void(Tree)>        collectPreserved = [&](Tree t) {
        if (!visitedP.insert(t).second) {
            return;
        }
        Tree p, c1, mn, mx, c2, x2, y2, var, body;
        if (isSigButton(t, p) || isSigCheckbox(t, p) || isSigVSlider(t, p, c1, mn, mx, c2) ||
            isSigHSlider(t, p, c1, mn, mx, c2) || isSigNumEntry(t, p, c1, mn, mx, c2)) {
            fDisplayPreserved.insert(t);
        }
        if (isSigAttach(t, x2, y2)) {
            collectPreserved(x2);
            if (bgMask(y2) == 1) {
                collectPreserved(y2);  // an inner eliminated cone (mask 0) dies whole
            }
            return;
        }
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                collectPreserved(body);
            }
            return;
        }
        for (int k = 0; k < t->arity(); k++) {
            collectPreserved(t->branch(k));
        }
    };
    bool                             changed = false;
    std::unordered_map<Tree, Tree>   memo;
    std::function<Tree(Tree, Tree)>  rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree x, y, path, mn, mx, c1, c2;
        if (isSigButton(orig, path) || isSigCheckbox(orig, path) ||
            isSigVSlider(orig, path, c1, mn, mx, c2) ||
            isSigHSlider(orig, path, c1, mn, mx, c2) ||
            isSigNumEntry(orig, path, c1, mn, mx, c2)) {
            // UI preservation : every input widget is recorded. A widget
            // whose cone a dissolving attach drops (the midiTester MIDI
            // clock checkboxes feed no bargraph) is declared at emission
            // time -- declaration only, no computation ; widgets the
            // audio path or a harvested bargraph compiles are skipped
            // there. Recording is not a change (collected BEFORE the
            // conditioned cut so conditioned cones lose nothing).
            rakes.push_back(rebuilt);
            return rebuilt;
        }
        if (conditioned.count(orig)) {
            return rebuilt;  // legacy path for the enable family
        }
        if (isSigAttach(orig, x, y)) {
            int m = bgMask(y);
            if (m & 2) {
                return rebuilt;  // conditioned bargraph in the cone : legacy attach
            }
            if (m == 1) {
                // harvestable cone : its bargraphs are already collected ;
                // its input widgets are marked PRESERVED so the emission
                // declares the strays no path compiles (midiTester)
                collectPreserved(y);
            }
            // m == 0 : the aggressive elimination -- an attach without a
            // bargraph computes nothing observable, the cone dies whole,
            // dead input widgets included (the virtualAnalog "gain"
            // slider goes away WITH its per-sample smoothing)
            changed = true;
            return rebuilt->branch(0);
        }
        if (isSigVBargraph(orig, path, mn, mx, x) || isSigHBargraph(orig, path, mn, mx, x)) {
            rakes.push_back(rebuilt);      // the widget store, block-rate
            changed = true;
            return rebuilt->branch(3);     // the pass-through stays audio
        }
        return rebuilt;
    };
    Tree L2 = treeRewritePaired(L, rule, memo);
    if (!changed) {
        // nothing harvested : keep the ORIGINAL tree, not the rebuild
        // (the rewrite is not always pointer-identity on rec-heavy trees,
        // and a spurious rebuild shifts the schedule by a node -- dx7)
        return L;
    }
    // A bargraph that displays a signal of a clock region is written once per block, outside :
    // it displays the exit of the signal, the last value that the region computed.
    if (hasClockRegion(L)) {
        for (Tree& t : rakes) {
            Tree       path, mn, mx, x;
            const bool vertical = isSigVBargraph(t, path, mn, mx, x);
            if (!vertical && !isSigHBargraph(t, path, mn, mx, x)) {
                continue;
            }
            Tree clk = sigClockOf(x);
            if (clkLeq(clkSamples(), clk)) {
                continue;
            }
            for (; clk != clkSamples(); clk = clkParent(clk)) {
                x = sigUp(clk, x);
            }
            t = vertical ? sigVBargraph(path, mn, mx, x) : sigHBargraph(path, mn, mx, x);
        }
    }
    Tree D  = gGlobal->nil;
    for (auto it = rakes.rbegin(); it != rakes.rend(); ++it) {
        D = cons(*it, D);
    }
    fDisplayList = D;
    return L2;
}

// The roots of the program : the outputs, then the harvested bargraphs. The
// analyses that decide how a node is computed (conditions) see the display
// uses as well as the audio ones (spec LE-CONTEXTE-DES-OCCURRENCES).
Tree ScalarCompiler::programRoots(Tree L2)
{
    std::vector<Tree> roots;
    for (Tree l = L2; isList(l); l = tl(l)) {
        roots.push_back(hd(l));
    }
    if (fDisplayList != nullptr) {
        for (Tree l = fDisplayList; isList(l); l = tl(l)) {
            if (isSigVBargraph(hd(l)) || isSigHBargraph(hd(l))) {
                roots.push_back(hd(l));
            }
        }
    }
    Tree R = gGlobal->nil;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        R = cons(*it, R);
    }
    return R;
}

// A rewrite of the final program (-mindelay, -reassoc, -temp) : the outputs
// and the operands of the harvested bargraphs are rewritten together, in
// one call, so that a node shared by both stays one node and the display
// reads the program the outputs compute. The bargraphs are rebuilt on
// their rewritten operands ; the outputs are returned.
Tree ScalarCompiler::rewriteProgram(Tree L2, const std::function<Tree(Tree)>& rewrite)
{
    std::vector<Tree> roots;
    for (Tree l = L2; isList(l); l = tl(l)) {
        roots.push_back(hd(l));
    }
    const size_t nout = roots.size();
    if (fDisplayList != nullptr) {
        for (Tree l = fDisplayList; isList(l); l = tl(l)) {
            Tree path, mn, mx, x;
            if (isSigVBargraph(hd(l), path, mn, mx, x) || isSigHBargraph(hd(l), path, mn, mx, x)) {
                roots.push_back(x);
            }
        }
    }
    Tree all = gGlobal->nil;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        all = cons(*it, all);
    }
    std::vector<Tree> res;
    for (Tree l = rewrite(all); isList(l); l = tl(l)) {
        res.push_back(hd(l));
    }
    faustassert(res.size() == roots.size());
    Tree L = gGlobal->nil;
    for (size_t k = nout; k-- > 0;) {
        L = cons(res[k], L);
    }
    if (fDisplayList != nullptr) {
        std::vector<Tree> items;
        size_t            k = nout;
        for (Tree l = fDisplayList; isList(l); l = tl(l)) {
            Tree path, mn, mx, x;
            if (isSigVBargraph(hd(l), path, mn, mx, x)) {
                items.push_back(sigVBargraph(path, mn, mx, res[k++]));
            } else if (isSigHBargraph(hd(l), path, mn, mx, x)) {
                items.push_back(sigHBargraph(path, mn, mx, res[k++]));
            } else {
                items.push_back(hd(l));
            }
        }
        Tree D = gGlobal->nil;
        for (auto it = items.rbegin(); it != items.rend(); ++it) {
            D = cons(*it, D);
        }
        fDisplayList = D;
    }
    return L;
}

// The stateless operators a display may compute once per block : the
// generator emits them in the control context (spec
// LE-CONTEXTE-DES-OCCURRENCES). Any other sample-rate node is of audio
// usage rate : computed in the loop, its end-of-block value captured.
static bool displayStateless(Tree t)
{
    int  op;
    Tree x, y, sel;
    return isSigBinOp(t, &op, x, y) || isSigIntCast(t, x) || isSigFloatCast(t, x) ||
           isSigSelect2(t, sel, x, y) || isSigSum(t) || isSigProd(t) || isSigNeg(t, x) ||
           (sigXtendedData(t) != nullptr);
}

// The stateful nodes : their state is written at every sample, an audio
// occurrence of themselves.
static bool displayStateful(Tree t)
{
    int  i;
    Tree x, y, g, id, body;
    tvec V;
    return isProj(t, &i, g) || isSigDelay(t, x, y) || isSigPrefix(t, x, y) || isSigFIR(t, V) ||
           isSigIIR(t, V) || isIrmNode(t) || isRec(t, id, body) || isSigUp(t) || isSigOneOf(t) || isSigBraid(t) ||
           isSigUnbraid(t);
}

// The contexts of the occurrences (spec LE-CONTEXTE-DES-OCCURRENCES) : the
// outputs are audio occurrences, the harvested bargraphs control ones. A
// node of control usage rate -- a stateless node without an audio
// occurrence -- passes the control context to its operands ; any other
// node passes the audio context. A negation is a signed read of its
// operand, never a value of its own : it passes its own occurrences to its
// operand, and a sum reads the operands of its negated terms. A recursive
// definition receives one audio occurrence through its door. One Kahn
// descent (descendAttribute) : each node and each edge once.
//
// The frontier follows : the CAPTURE POINTS are the sample-rate nodes of
// audio usage rate read by the control part ; those not computed for the
// outputs already root their stateful parts (fDisplayStateful : the writer
// under a delayed read, made a scheduling and marking root).
void ScalarCompiler::computeDisplayFrontier(Tree L2)
{
    if (fDisplayList == nullptr || !isList(fDisplayList)) {
        return;
    }
    struct OccCount {
        int audio   = 0;
        int control = 0;
    };
    std::set<Tree, treeorder>                   displayRoots;
    std::vector<std::pair<Tree, OccCount>>      roots;
    for (Tree l = L2; isList(l); l = tl(l)) {
        roots.push_back({hd(l), OccCount{1, 0}});
    }
    for (Tree l = fDisplayList; isList(l); l = tl(l)) {
        Tree path, mn, mx, x;
        if (isSigVBargraph(hd(l), path, mn, mx, x) || isSigHBargraph(hd(l), path, mn, mx, x)) {
            roots.push_back({hd(l), OccCount{0, 1}});
            displayRoots.insert(hd(l));
        }
    }
    auto audioRate = [&](Tree t, const OccCount& a) {
        return a.audio > 0 || (!displayStateless(t) && displayRoots.count(t) == 0);
    };
    std::map<Tree, OccCount, treeorder> occ = descendAttribute<OccCount>(
        roots,
        [&](Tree p, int, const OccCount& a) {
            if (negationOperand(p)) {
                return a;  // a signed read : the occurrences of the negation are its operand's
            }
            return audioRate(p, a) ? OccCount{1, 0} : OccCount{0, 1};
        },
        [](const OccCount& a, const OccCount& b) { return OccCount{a.audio + b.audio, a.control + b.control}; },
        [](Tree) { return OccCount{1, 0}; });

    // the nodes the outputs compute anyway : their cones are scheduled and marked
    std::set<Tree, treeorder> audioCone;
    {
        std::vector<Tree> work;
        for (Tree l = L2; isList(l); l = tl(l)) {
            work.push_back(hd(l));
        }
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!audioCone.insert(t).second) {
                continue;
            }
            for (int k = 0; k < t->arity(); k++) {
                work.push_back(t->branch(k));
            }
        }
    }

    std::set<Tree>    seenS, seenC, walked;
    std::vector<Tree> work;  // the control part, from the bargraphs
    std::vector<Tree> below;  // under a capture the outputs do not compute
    for (Tree l = fDisplayList; isList(l); l = tl(l)) {
        Tree path, mn, mx, x;
        if (isSigVBargraph(hd(l), path, mn, mx, x) || isSigHBargraph(hd(l), path, mn, mx, x)) {
            work.push_back(x);
        }
    }
    // a stateful node is rooted through its writer : a delayed read has no
    // immediate edge to its writer, so rooting the read alone would never
    // compile (nor declare) the line
    auto rootStateful = [&](Tree t) {
        Tree root = t;
        Tree dx, dy;
        while (isSigDelay(root, dx, dy)) {
            root = dx;
        }
        if (seenS.insert(root).second) {
            fDisplayStateful.push_back(root);
        }
    };
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!walked.insert(t).second) {
            continue;
        }
        if (getCertifiedSigType(t)->variability() < kSamp) {
            continue;  // consts and slow : compiled at their own rate
        }
        if (Tree x = negationOperand(t)) {
            // never captured : the control part reads its operand
            fDisplayUses[t] = occ[t].control;
            work.push_back(x);
            continue;
        }
        if (!audioRate(t, occ[t])) {
            fDisplayUses[t] = occ[t].control;  // control usage rate : computed once per block
            if (tvec V; isSigSum(t, V)) {
                for (const auto& [positive, u] : signedTerms(V)) {
                    work.push_back(u);  // what the sum reads : the operands of its negations
                }
            } else {
                for (int k = 0; k < t->arity(); k++) {
                    work.push_back(t->branch(k));
                }
            }
            continue;
        }
        // audio usage rate : computed in the loop, captured at its end
        if (seenC.insert(t).second) {
            fDisplayCapturePoints.push_back(t);
        }
        if (audioCone.count(t)) {
            continue;
        }
        if (displayStateful(t)) {
            rootStateful(t);
        } else {
            below.push_back(t);
        }
    }
    // a captured node the outputs do not compute (an input, a table read...)
    // may sit above stateful parts : only the frontier can root them
    std::set<Tree> walkedBelow;
    while (!below.empty()) {
        Tree t = below.back();
        below.pop_back();
        if (!walkedBelow.insert(t).second || audioCone.count(t)) {
            continue;
        }
        if (displayStateful(t)) {
            rootStateful(t);
            continue;
        }
        for (int k = 0; k < t->arity(); k++) {
            below.push_back(t->branch(k));
        }
    }
}

// Sets the context of the generator for its lifetime ; the previous one is
// restored on exit, an exception included.
namespace {
struct ContextGuard {
    bool& fContext;
    bool  fSaved;
    ContextGuard(bool& context, bool value) : fContext(context), fSaved(context) { fContext = value; }
    ~ContextGuard() { fContext = fSaved; }
};
}  // namespace

// A signal compiled in the control context, once per block : a capture
// for a node of audio usage rate, its own rate for a slow one, and the
// common generator, with the memo of the context, for a node of control
// usage rate.
std::string ScalarCompiler::controlCS(Tree sig)
{
    if (auto it = fDisplayCaptures.find(sig); it != fDisplayCaptures.end()) {
        return it->second;
    }
    if (getCertifiedSigType(sig)->variability() < kSamp) {
        ContextGuard audio(fControlContext, false);  // const or slow : loop-independent, compiled at its rate
        return CS(sig);
    }
    if (auto it = fControlCode.find(sig); it != fControlCode.end()) {
        return it->second;
    }
    faustassert(fDisplayUses.count(sig) != 0);  // a node of control usage rate
    std::string code = generateCode(sig);
    fControlCode[sig] = code;
    return code;
}

// Emission : the capture stores at the end of the loop body, then one
// Zone4 store per widget -- the whole display list evaluates once per
// compute, on the block-final values.
void ScalarCompiler::emitDisplayList()
{
    if (fDisplayList == nullptr || !isList(fDisplayList)) {
        return;
    }
    int k = 0;
    for (Tree p : fDisplayCapturePoints) {
        Type        ty    = getCertifiedSigType(p);
        std::string ctype = (ty->nature() == kInt) ? "int" : ifloat();
        std::string name  = subst("fDpyCap$0", T(k++));
        fClass->addZone2(subst("$0 \t$1;", ctype, name));
        if (fCutOn) {
            // the loop of the captured value, or of its first compilation
            auto pp = fCutPart.find(p);
            auto pc = fCutCompiledIn.find(p);
            cutSelect(pp != fCutPart.end() ? pp->second : pc != fCutCompiledIn.end() ? pc->second : fClass->cutLoopCount() - 1);
        }
        fClass->addExecCode(Statement("", subst("$0 = $1;", name, CS(p))));
        fDisplayCaptures[p] = name;
    }
    emitDisplayWidgets();
}

// The widget stores : one Zone4 store per harvested bargraph, computed
// from the capture scalars -- taken at the end of the loop body on the
// classic path, as the last element of each vector on the split path. A
// block of no sample captures nothing : the stores are guarded, and a
// bargraph keeps its value.
void ScalarCompiler::emitDisplayWidgets()
{
    if (fDisplayList == nullptr || !isList(fDisplayList)) {
        return;
    }
    bool guarded = false;
    for (Tree l = fDisplayList; isList(l); l = tl(l)) {
        Tree d = hd(l);
        Tree path, mn, mx, x;
        if (!isSigVBargraph(d, path, mn, mx, x) && !isSigHBargraph(d, path, mn, mx, x)) {
            // input widget item : declare it if nothing else will (the UI
            // must not lose a control), compute nothing. The compiled
            // expression is registered so a later CS on the same widget
            // (a slider under a harvested bargraph) reuses the name
            // instead of re-declaring it.
            Tree        c, stp;
            std::string done;
            if (getCompiledExpression(d, done)) {
                continue;  // audio (or an earlier item) declared it
            }
            if (fDisplayPreserved.count(d) == 0) {
                continue;  // only a widget of a HARVESTED cone earns the
                           // declaration ; one whose only life was an
                           // eliminated attach cone dies with it
            }
            std::string vn, init;
            if (isSigButton(d, path)) {
                vn   = getFreshID("fbutton");
                init = "0.0";
            } else if (isSigCheckbox(d, path)) {
                vn   = getFreshID("fcheckbox");
                init = "0.0";
            } else if (isSigVSlider(d, path, c, mn, mx, stp) ||
                       isSigHSlider(d, path, c, mn, mx, stp)) {
                vn   = getFreshID("fslider");
                init = T(tree2double(c));
            } else if (isSigNumEntry(d, path, c, mn, mx, stp)) {
                vn   = getFreshID("fentry");
                init = T(tree2double(c));
            } else {
                continue;
            }
            fClass->addDeclCode(subst("$1 \t$0;", vn, xfloat()));
            fClass->addInitUICode(subst("$0 = $1;", vn, init));
            Tree uipath   = reverse(tl(path));
            Tree uiwidget = uiWidget(hd(path), tree(vn), d);
            fUITree.addUIWidget(uipath, uiwidget);
            setCompiledExpression(d, subst("$1($0)", vn, ifloat()));
            continue;
        }
        std::string varname = getFreshID("fbargraph");
        fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
        fClass->addInitUICode(subst("$0 = 0;", varname));  // its value before the first block
        Tree uipath   = reverse(tl(path));
        Tree uiwidget = uiWidget(hd(path), tree(varname), d);
        fUITree.addUIWidget(uipath, uiwidget);
        if (!guarded) {
            fClass->addZone4("if (count > 0) {");
            guarded = true;
        }
        std::string code;
        {
            ContextGuard control(fControlContext, true);
            code = CS(x);
        }
        fClass->addZone4(subst("    $0 = $1;", varname, code));
    }
    if (guarded) {
        fClass->addZone4("}");
    }
}

string ScalarCompiler::generateVBargraph(Tree sig, Tree path, Tree min, Tree max, const string& exp)
{
    string varname = getFreshID("fbargraph");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    Type t = getCertifiedSigType(sig);
    switch (t->variability()) {
        case kKonst:
            fClass->addInitUICode(subst("$0 = $1;", varname, exp));
            break;

        case kBlock:
            fClass->addZone2(subst("$0 = $1;", varname, exp));
            break;

        case kSamp:
            fClass->addExecCode(Statement(getConditionCode(sig), subst("$0 = $1;", varname, exp)));
            break;
    }

    // return varname;
    return generateCacheCode(sig, varname);
}

string ScalarCompiler::generateHBargraph(Tree sig, Tree path, Tree min, Tree max, const string& exp)
{
    string varname = getFreshID("fbargraph");
    fClass->addDeclCode(subst("$1 \t$0;", varname, xfloat()));
    Tree uipath   = reverse(tl(path));
    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);
    fUITree.addUIWidget(uipath, uiwidget);

    Type t = getCertifiedSigType(sig);
    switch (t->variability()) {
        case kKonst:
            fClass->addInitUICode(subst("$0 = $1;", varname, exp));
            break;

        case kBlock:
            fClass->addZone2(subst("$0 = $1;", varname, exp));
            break;

        case kSamp:
            fClass->addExecCode(Statement(getConditionCode(sig), subst("$0 = $1;", varname, exp)));
            break;
    }

    // return varname;
    return generateCacheCode(sig, varname);
}

/*****************************************************************************
 Soundfile
 *****************************************************************************/

string ScalarCompiler::generateSoundfile(Tree sig, Tree path)
{
    string varname = getFreshID("fSoundfile");

    Tree uipath   = reverse(tl(path));

    Tree uiwidget = uiWidget(hd(path), tree(varname), sig);

    fUITree.addUIWidget(uipath, uiwidget);

    // the pointer is read before any UI writes it (instanceResetUserInterface
    // tests it for null) : an indeterminate value there is undefined
    // behaviour, and clang -O2 has been seen deleting the exit of the table
    // fill loop that precedes the read (faustlibraries loop_test)
    fClass->addDeclCode(subst("Soundfile* \t$0 = nullptr;", varname));

    fClass->addInitUICode(subst("if (uintptr_t($0) == 0) $0 = defaultsound;", varname));
    fClass->addFirstPrivateDecl(subst("$0cache", varname));

    fClass->addZone2(subst("Soundfile* $0cache = $0;", varname));
    fClass->addZone4(subst("$0 = $0cache;", varname));
    return varname;
}

/*****************************************************************************
                                TABLES
 *****************************************************************************/

/*----------------------------------------------------------------------------
                        sigGen : initial table content
----------------------------------------------------------------------------*/

string ScalarCompiler::generateSigGen(Tree sig, Tree content)
{
    string klassname = getFreshID("SIG");
    string signame   = getFreshID("sig");

    fClass->addSubKlass(signal2klass(fClass, klassname, content));
    fClass->addInitCode(subst("$0 $1;", klassname, signame));
    fInstanceInitProperty.set(content, pair<string, string>(klassname, signame));

    return signame;
}

string ScalarCompiler::generateStaticSigGen(Tree sig, Tree content)
{
    string klassname = getFreshID("SIG");
    string signame   = getFreshID("sig");

    // The generator of a constant table is a class of the program, filled by its classInit
    Klass* top = fClass->getTopParentKlass();
    top->addSubKlass(signal2klass(top, klassname, content));
    top->addStaticInitCode(subst("$0 $1;", klassname, signame));
    fStaticInitProperty.set(content, pair<string, string>(klassname, signame));

    return signame;
}

/*----------------------------------------------------------------------------
                        sigTable : table declaration
----------------------------------------------------------------------------*/

string ScalarCompiler::generateTable(Tree sig, Tree tsize, Tree content)
{
    int  size;
    bool res = isSigInt(tsize, &size);
    // Size type is previously checked in sigWriteReadTable or sigReadOnlyTable
    faustassert(res);

    string generator(CS(content));
    Tree   g;
    string cexp;
    string ctype, vname;

    // Already compiled but check if we need to add declarations
    faustassert(isSigGen(content, g));
    pair<string, string> kvnames;
    if (!fInstanceInitProperty.get(g, kvnames)) {
        // Not declared here, we add a declaration
        bool b = fStaticInitProperty.get(g, kvnames);
        faustassert(b);
        fClass->addInitCode(subst("$0 $1;", kvnames.first, kvnames.second));
        // declared once : another table may be filled by the same generator (the same
        // table written under two clocks is two tables)
        fInstanceInitProperty.set(g, kvnames);
    }

    // Define table name and type
    getTypedNames(getCertifiedSigType(content), "tbl", ctype, vname);

    // Table declaration
    fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, vname, T(size)));

    // Initialization of the content generator
    fClass->addInitCode(subst("$0.init(sample_rate);", generator));
    // Filling the table
    fClass->addInitCode(subst("$0.fill($1,$2);", generator, T(size), vname));

    // Returning the table name
    return vname;
}

string ScalarCompiler::generateStaticTable(Tree sig, Tree tsize, Tree content)
{
    int  size;
    bool res = isSigInt(tsize, &size);
    // Size type is previously checked in sigWriteReadTable or sigReadOnlyTable
    faustassert(res);

    Tree   g;
    string cexp;
    string ctype, vname;

    faustassert(isSigGen(content, g));

    // A constant table belongs to the program : a static member of the top class, filled once by
    // its classInit, whatever the generators that read it (LES-TABLES-DU-PROGRAMME)
    Klass* top = fClass->getTopParentKlass();
    if (top->getConstantTable(sig, vname)) {
        return vname;
    }

    if (!getCompiledExpression(content, cexp)) {
        cexp = setCompiledExpression(content, generateStaticSigGen(content, g));
    } else {
        // already compiled but check if we need to add declarations
        pair<string, string> kvnames;
        if (!fStaticInitProperty.get(g, kvnames)) {
            // not declared here, we add a declaration
            bool b = fInstanceInitProperty.get(g, kvnames);
            faustassert(b);
            top->addStaticInitCode(subst("$0 $1;", kvnames.first, kvnames.second));
            fStaticInitProperty.set(g, kvnames);  // declared once
        }
    }

    // Define table name and type
    getTypedNames(getCertifiedSigType(content), "tbl", ctype, vname);
    top->setConstantTable(sig, vname);

    // Table declaration
    if (gGlobal->gMemoryManager >= 0) {
        top->addDeclCode(subst("static $0* \t$1;", ctype, vname));
        top->addStaticFields(subst("$0* \t$1::$2 = 0;", ctype, top->getClassName(), vname));
        top->addStaticInitCode(subst(
            "$0 = static_cast<$1*>(fManager->allocate(sizeof($1) * $2));", vname, ctype, T(size)));
        top->addStaticDestroyCode(subst("fManager->destroy($0);", vname));
    } else {
        top->addDeclCode(subst("static $0 \t$1[$2];", ctype, vname, T(size)));
        top->addStaticFields(
            subst("$0 \t$1::$2[$3];", ctype, top->getClassName(), vname, T(size)));
    }

    // Initialization of the content generator
    top->addStaticInitCode(subst("$0.init(sample_rate);", cexp));
    // Filling the table
    top->addStaticInitCode(subst("$0.fill($1,$2);", cexp, T(size), vname));

    // Returning the table name
    return vname;
}

/*----------------------------------------------------------------------------
                        sigWRTable : table assignement
----------------------------------------------------------------------------*/

string ScalarCompiler::generateWRTbl(Tree sig, Tree size, Tree gen, Tree wi, Tree ws)
{
    string tblName = generateTable(sig, size, gen);
    // std::cerr << "wi = " << *wi << " ws = " << *ws << "\n";
    std::string swi = CS(wi);
    std::string sws = CS(ws);

    switch (getCertifiedSigType(sig)->variability()) {
        case kKonst:
            fClass->addInitCode(subst("$0[$1] = $2;", tblName, swi, sws));
            break;
        case kBlock:
            fClass->addZone2(subst("$0[$1] = $2;", tblName, swi, sws));
            break;
        default:
            fClass->addExecCode(
                Statement(getConditionCode(sig), subst("$0[$1] = $2;", tblName, swi, sws)));
            break;
    }

    // Return table access
    return tblName;
}

/*----------------------------------------------------------------------------
                        sigRDTable : table access
----------------------------------------------------------------------------*/

string ScalarCompiler::generateRDTbl(Tree sig, Tree tbl, Tree ri)
{
    // Test the special case of a read only table that can be compiled as a static member
#ifdef TRACE
    Occurrences* o = fOccMarkup->retrieve(sig);
    std::cerr << "generateRDTbl : " << sig << "; mxd=" << o->getMaxDelay()
              << "; delay count=" << o->getDelayCount() << "\n";
#endif
    Tree size, gen;
    if (isSigWRTbl(tbl, size, gen)) {
        // rdtable
        string tblname;
        if (!getCompiledExpression(tbl, tblname)) {
            tblname = setCompiledExpression(tbl, generateStaticTable(tbl, size, gen));
        }
        std::string ricode = CS(ri);
        std::string instr  = subst("$0[$1]", tblname, ricode);
        std::string result = generateCacheCode(sig, instr);
        return result;
    } else {
        // rwtable
        std::string tblcode = CS(tbl);
        std::string ricode  = CS(ri);
        return generateCacheCode(sig, subst("$0[$1]", tblcode, ricode));
    }
}

/*****************************************************************************
                               RECURSIONS
*****************************************************************************/

/**
 * Generate code for a projection of a group of mutually recursive definitions
 */
string ScalarCompiler::generateRecProj(Tree sig, Tree r, int i)
{
    if (std::string a; famAutoRead(sig, "0", a)) {
        return a;  // -fam : a projection of an automaton's group, its current generation
    }
    string pname, ctype;
    Tree   var, le;

    // if (!getVectorNameProperty(sig, vname)) {
    //     faustassert(isRec(r, var, le));
    //     // generateRec(r, var, le);
    //     // faustassert(getVectorNameProperty(sig, vname));
    //     std::string ctype;
    //     Type        ty = getCertifiedSigType(sig);
    //     getTypedNames(ty, "Reec", ctype, vname);
    //     setVectorNameProperty(sig, vname);
    //     int  delay = fOccMarkup->retrieve(sig)->getMaxDelay();
    //     int  count = fOccMarkup->retrieve(sig)->getDelayCount();
    //     bool mono  = isSigSimpleRec(sig);
    //     Tree def   = nth(le, i);
    //     fClass->addDeclCode(subst("// Recursion delay $0 is of type $1", vname,
    //     nameDelayType(analyzeDelayType(sig)))); fClass->addDeclCode(subst("// While its
    //     definition is of type $0", nameDelayType(analyzeDelayType(def))));
    //     generateDelayLine(analyzeDelayType(sig), ctype, vname, delay, count, mono, CS(def),
    //     getConditionCode(def));
    // }

    Tree w;
    int  k;
    if (foldedProjection(sig, w, k)) {
        // read only delayed, in the ring of w (generateDelayAccess) : nothing to emit, the
        // value w@k spelled out without its index variable
        std::string wtype, wpname;
        getTypedNames(getCertifiedSigType(w), "Veeec", wtype, wpname);
        int N = pow2limit(fOccMarkup->retrieve(w)->getMaxDelay() + 1);
        const std::string wname = ensureVectorNameProperty(wpname, w);
        const std::string wiota = iotaOf(w);
        return subst("$0[faust_wrap_sub($3, $1)&$2]", wname, T(k), T(N - 1), wiota);
    }

    Type ty = getCertifiedSigType(sig);
    getTypedNames(ty, "Riiic", ctype, pname);
    string vecname = ensureVectorNameProperty(pname, sig);
    int    delay   = fOccMarkup->retrieve(sig)->getMaxDelay();
    int    count   = fOccMarkup->retrieve(sig)->getDelayCount();
    bool   mono    = isSigSimpleRec(sig);

    faustassert(isRec(r, var, le));
    Tree def = nth(le, i);
    fClass->addDeclCode(subst("// Recursion delay $0 is of type $1", vecname,
                              nameDelayType(analyzeDelayType(sig))));
    fClass->addDeclCode(
        subst("// While its definition is of type $0", nameDelayType(analyzeDelayType(def))));
    DelayType   dtype = analyzeDelayType(sig);
    std::string cond  = getConditionCode(def);
    std::string code = CS(def);
    std::string dl0  = generateDelayLine(dtype, ctype, vecname, delay, count, mono, code, cond, inSpectral(def));

    return dl0;
}

/**
 * IRM(x; p) = y, y = mix(p, x, y'), as InstructionsCompiler::generateIRM : the weighted sum
 * (1 - p) * x + p * y', 1 - p from p rounded, when the source wrote the pole (si.smooth) and
 * for a pole written 1 - w with a slow target and pole, unless the node reaches a decision ;
 * in single precision, a slow smoother written by its error (irmErrorForm.hh) ; otherwise
 * the interpolation from the state y' + w * (x - y') (a TPT state). The value is
 * stored in the node's line, read back at delay 1. In the forms written out by the
 * computation form (lowerComposites.hh), (1 - p) * x and w are operands of the node : only
 * under -fx are they computed here.
 */
/**
 * The cone of the settled regime in ocpp, as InstructionsCompiler::inCone : a node at the sample rate,
 * without a condition, outside the families, by a stateless operation whose operands are numbers, slow
 * values or nodes of the cone ; a node read with a delay writes its line at every sample and is not in
 * it ; a smoother of a slow target and pole is, when only its own update reads its past (in a scalar or
 * in a vector of two, its write moves to the head of the loop) or, written by its error, without a line
 */
bool ScalarCompiler::inCone(Tree sig)
{
    auto it = fConeMemo.find(sig);
    if (it != fConeMemo.end()) {
        return it->second;
    }
    fConeMemo[sig] = false;  // a cycle is not in the cone
    bool         r = false;
    Occurrences* o = fOccMarkup->retrieve(sig);
    Tree         x, y, z, ff, largs;
    int          op;
    IrmForm      f;
    MixForm      mf;
    bool         approx;
    const bool   irm = isCfIrm(sig, x, y, f) || isSigIRM(sig, x, y);
    if (o != nullptr && sig->getType() && getCertifiedSigType(sig)->variability() == kSamp &&
        getConditionCode(sig).empty() && !fFamPrivate.count(sig) && (irm || o->getMaxDelay() == 0)) {
        auto operand = [&](Tree b) {
            return isNum(b) || (b->getType() && getCertifiedSigType(b)->variability() <= kBlock) || inCone(b);
        };
        if (irm) {
            bool slow = getCertifiedSigType(x)->variability() <= kBlock && getCertifiedSigType(y)->variability() <= kBlock;
            if (isCfIrm(sig, x, y, f) && f == IrmForm::kError) {
                r = slow && o->getMaxDelay() == 0;
            } else {
                DelayType dt = analyzeDelayType(sig);
                r = slow && o->getMaxDelay() == 1 && o->getDelayCount() == 1 &&
                    (dt == DelayType::kMonoDelay || dt == DelayType::kSingleDelay);
            }
        } else if (tvec V; isSigSum(sig, V) || isSigProd(sig, V)) {
            r = true;
            for (Tree v : V) {
                r = r && operand(v);
            }
        } else if (tvec T, R; isSigBpf(sig, x, T, R)) {
            // the thresholds and the regions are signals too
            r = operand(x);
            for (Tree v : T) {
                r = r && operand(v);
            }
            for (Tree v : R) {
                r = r && operand(v);
            }
        } else if (isSigBinOp(sig, &op, x, y)) {
            r = operand(x) && operand(y);
        } else if (isSigSelect2(sig, x, y, z) || isCfMix(sig, x, y, z, mf) || isSigMix(sig, x, y, z)) {
            r = operand(x) && operand(y) && operand(z);
        } else if (isSigIntCast(sig, x) || isSigFloatCast(sig, x) || isCfFrac(sig, x, approx) || isSigNeg(sig, x) ||
                   isSigFrac(sig, x) || isSigCfrac(sig, x)) {
            r = operand(x);
        } else if (isSigFFun(sig, ff, largs)) {
            r = true;
            for (Tree l = largs; r && isList(l); l = tl(l)) {
                r = operand(hd(l));
            }
        } else if (sigXtendedData(sig) != nullptr) {
            r = true;
            for (Tree b : sig->branches()) {
                r = r && operand(b);
            }
        }
    }
    fConeMemo[sig] = r;
    return r;
}

string ScalarCompiler::generateIRM(Tree sig, Tree x, Tree p, IrmForm form)
{
    if (form == IrmForm::kError) {
        return generateIRMError(sig, x, p);
    }
    Type         ty = getCertifiedSigType(sig);
    Occurrences* o  = fOccMarkup->retrieve(sig);
    faustassert(o);
    std::string vname, ctype;
    getTypedNames(ty, "IRM", ctype, vname);
    Tree        w = irmInputWeight(p);
    std::string code;
    std::string prev = generateDelayAccessRaw(sig, sig, 1);
    std::string sx   = compoundOperand(x);
    const int   vr   = std::max(getCertifiedSigType(x)->variability(), getCertifiedSigType(p)->variability());
    if (form == IrmForm::kWeightedInput) {
        // x the weighted input (1 - p) * x, a node of the computation form
        code = subst("($0 + $1 * $2)", sx, compoundOperand(p), prev);
    } else if (form == IrmForm::kFromStateWeight) {
        // p the weight, a node of the computation form
        code = subst("($0 + $1 * ($2 - $0))", prev, compoundOperand(p), sx);
    } else if (form == IrmForm::kWeighted) {
        const int   vrp = getCertifiedSigType(p)->variability();
        std::string sw  = subst("($0 - $1)", realLiteral(1.0), compoundOperand(p));
        if (vrp != kSamp) {
            sw = compoundSlowStore(vrp, sw);  // 1 - p at the rate of p
        }
        std::string wx = subst("($0 * $1)", sw, sx);
        if (vr != kSamp) {
            wx = compoundSlowStore(vr, wx);  // (1 - p) * x at the rate of x and p
        }
        const std::string sp = compoundOperand(p);
        code                 = subst("($0 + $1 * $2)", wx, sp, prev);
    } else if (form == IrmForm::kFromX) {
        code = subst("($0 + $1 * ($2 - $0))", sx, compoundOperand(p), prev);
    } else {
        std::string sw;
        if (w) {
            sw = compoundOperand(w);
        } else {
            const int vrp = getCertifiedSigType(p)->variability();
            sw            = subst("($0 - $1)", realLiteral(1.0), compoundOperand(p));
            if (vrp != kSamp) {
                sw = compoundSlowStore(vrp, sw);  // 1 - p at the rate of p
            }
        }
        code = subst("($0 + $1 * ($2 - $0))", prev, sw, sx);
    }
    if (fClass->fConeMode) {
        // the settled regime : the update of the state at the head of a moving loop only ; before the
        // loop, the current value is the past one (a vector of two), and the block settles when the
        // update leaves the state as it is
        const std::string suffix = (gGlobal->gFloatSize == 1) ? "f" : (gGlobal->gFloatSize == 3) ? "l" : "";
        fClass->fConeTests.push_back(subst("faustdiff$0($1, $2)", suffix, code, prev));
        xtendedCodegen::fNeedMemoHelpers = true;
        fClass->fConeUpdateMode = true;
        std::string r           = generateDelayVec(sig, code, ctype, vname, o->getMaxDelay(), o->getDelayCount());
        fClass->fConeUpdateMode = false;
        std::string line;
        if (analyzeDelayType(sig) == DelayType::kSingleDelay && getVectorNameProperty(sig, line)) {
            fClass->fConeHead.push_back(subst("$0[0] = $0[1];", line));
        }
        return r;
    }
    return generateDelayVec(sig, code, ctype, vname, o->getMaxDelay(), o->getDelayCount());
}

/**
 * IRM(x; p) written by its error, as InstructionsCompiler::generateIRMError (irmErrorForm.hh) :
 * the error and the previous x fields of their own, the jump of x added once per block, the
 * error in a local copy during the loop, y = x + e bounded on a side the certificate does not
 * cover for this form ; a line only when a delay reads the node.
 */
string ScalarCompiler::generateIRMError(Tree sig, Tree x, Tree p)
{
    Type         ty = getCertifiedSigType(sig);
    Occurrences* o  = fOccMarkup->retrieve(sig);
    faustassert(o);
    std::string vname, ctype;
    getTypedNames(ty, "IRM", ctype, vname);
    IrmErrorBounds b;
    irmErrorBounds(sig, x, p, b);
    const std::string ename = subst("f$0", getFreshID("IRMe"));
    const std::string xname = subst("f$0", getFreshID("IRMx"));
    const std::string lname = ename + "Loop";
    const std::string zero  = realLiteral(0.0);
    for (const std::string& n : {ename, xname}) {
        fClass->addDeclCode(subst("$0 \t$1;", ctype, n));
        fClass->addClearCode(subst("$0 = $1;", n, zero));
    }
    const std::string sx   = compoundOperand(x);
    const std::string tiny = realLiteral(std::numeric_limits<float>::min());
    fClass->addZone2(subst("$0 = $0 + ($1 - $2);", ename, xname, sx));
    fClass->addZone2(subst("$0 = $1;", xname, sx));
    fClass->addZone2(subst("if ((($0 + $1) == $0) || (($1 > -$2) && ($1 < $2))) $1 = $3;", sx, ename, tiny, zero));
    const std::string sp = compoundOperand(p);
    // before and after the sample loops
    fClass->addZone2(subst("$0 \t$1 = $2;", ctype, lname, ename));
    fClass->addZone3Post(subst("$0 = $1;", ename, lname));
    if (fClass->fConeMode) {
        // the settled regime : the update in place in a moving loop only, settled when it leaves the
        // error as it is
        const std::string suffix = (gGlobal->gFloatSize == 1) ? "f" : (gGlobal->gFloatSize == 3) ? "l" : "";
        fClass->fConeTests.push_back(subst("faustdiff$0($1 * $2, $2)", suffix, sp, lname));
        xtendedCodegen::fNeedMemoHelpers = true;
        fClass->fConeUpdates.push_back(Statement("", subst("$0 = $1 * $0;", lname, sp)));
    } else {
        fClass->addExecCode(Statement(getConditionCode(sig), subst("$0 = $1 * $0;", lname, sp)));
    }
    std::string code = subst("($0 + $1)", sx, lname);
    if (b.clampLo || b.clampHi) {
        const std::string t = subst("f$0", getFreshID("Temp"));
        addLocalValue(sig, ctype + " ", t, code);
        const std::string hi = b.clampHi ? subst("(($0 > $1) ? $1 : $0)", t, realLiteral(b.hi)) : t;
        code = b.clampLo ? subst("(($0 < $1) ? $1 : $2)", t, realLiteral(b.lo), hi) : hi;
    }
    if (o->getMaxDelay() == 0) {
        return generateCacheCode(sig, code);
    }
    return generateDelayVec(sig, code, ctype, vname, o->getMaxDelay(), o->getDelayCount());
}

/**
 * Bpf(x; t1, ..., tn; r0, ..., rn) : the chain of comparisons of ba.bpf, x computed once,
 * x < t1 ? r0 : (x < t2 ? r1 : ... rn) ; the regions are computed as the branches of a
 * select2.
 */
string ScalarCompiler::generateBpf(Tree sig)
{
    Tree x;
    tvec t, r;
    isSigBpf(sig, x, t, r);
    if (BpfTable tb; bpfTableOf(sig, tb)) {
        return generateBpfTable(sig, x, tb);
    }
    const std::string sx = compoundOperand(x);
    std::vector<std::string> st, sr;
    for (Tree ti : t) st.push_back(CS(ti));
    for (Tree ri : r) sr.push_back(CS(ri));
    std::string acc = sr.back();
    for (size_t i = t.size(); i-- > 0;) {
        acc = subst("(($0 < $1) ? $2 : $3)", sx, st[i], sr[i], acc);
    }
    return generateCacheCode(sig, acc);
}

/**
 * Bpf by its table of cells (bpf_table.hh) : static arrays of the class, the region of x in
 * constant time, then a[r] + b[r] * (xc - c[r]).
 */
string ScalarCompiler::generateBpfTable(Tree sig, Tree x, const BpfTable& tb)
{
    const string ctype = ifloat();
    auto declare       = [&](const string& type, const string& prefix, const vector<string>& values) {
        const string name = subst("$0$1", prefix, getFreshID("Bpf"));
        string       content;
        for (size_t k = 0; k < values.size(); k++) content += (k ? "," : "{") + values[k];
        content += "}";
        fClass->addDeclCode(subst("static $0 \t$1[$2];", type, name, T(int(values.size()))));
        fClass->getTopParentKlass()->addStaticFields(
            subst("$0 \t$1::$2[$3] = ", type, fClass->getFullClassName(), name, T(int(values.size()))) + content + ";");
        return name;
    };
    auto reals = [](const vector<double>& v) {
        vector<string> s;
        for (double d : v) s.push_back(realLiteral(d));
        return s;
    };
    vector<string> cells, uses;
    for (int k : tb.cell) cells.push_back(T(k));
    for (int k : tb.useU) uses.push_back(T(k));
    const string lo = declare(ctype, "f", reals(tb.lo)), hi = declare(ctype, "f", reals(tb.hi));
    const string a = declare(ctype, "f", reals(tb.a)), b = declare(ctype, "f", reals(tb.b)), c = declare(ctype, "f", reals(tb.c));
    const string cell = declare("int", "i", cells);
    const string use  = tb.u ? declare("int", "i", uses) : string();
    const string sx   = compoundOperand(x);
    const string su   = tb.u ? compoundOperand(tb.u) : string();
    const string t1 = realLiteral(tb.t1), tn = realLiteral(tb.tn);
    const string xc = subst("f$0", getFreshID("BpfX")), k = subst("i$0", getFreshID("BpfK")),
                 reg = subst("i$0", getFreshID("BpfR"));
    const string cond = getConditionCode(sig);
    fClass->addExecCode(Statement(cond, subst("$0 \t$1 = (($2 < $3) ? $3 : (($2 < $4) ? $2 : $3));", ctype, xc, sx, t1, tn)));
    fClass->addExecCode(Statement(cond, subst("int \t$0 = int(($1 - $2) * $3);", k, xc, t1, realLiteral(tb.invh))));
    fClass->addExecCode(Statement(cond, subst("$0 = (($0 < $1) ? $0 : $2);", k, T(tb.K), T(tb.K - 1))));
    fClass->addExecCode(Statement(cond, subst("int \t$0 = $1[$2];", reg, cell, k)));
    fClass->addExecCode(Statement(cond, subst("$0 += (($1 >= $2[$0]) ? 1 : 0);", reg, xc, hi)));
    fClass->addExecCode(Statement(cond, subst("$0 += (($1 >= $2[$0]) ? 1 : 0);", reg, xc, hi)));
    fClass->addExecCode(Statement(cond, subst("$0 -= (($1 < $2[$0]) ? 1 : 0);", reg, xc, lo)));
    fClass->addExecCode(
        Statement(cond, subst("$0 = (($1 < $2) ? 0 : (($1 < $3) ? $0 : $4));", reg, sx, t1, tn, T(tb.n))));
    if (tb.u == nullptr) {
        return generateCacheCode(sig, subst("($0[$1] + $2[$1] * ($3 - $4[$1]))", a, reg, b, xc, c));
    }
    // the regions written in u : u inside [t1, tn[, 0 outside (the outer regions are constants)
    const string uc = subst("f$0", getFreshID("BpfU"));
    fClass->addExecCode(Statement(cond, subst("$0 \t$1 = (($2 < $3) ? 0 : (($2 < $4) ? $5 : 0));", ctype, uc, sx, t1, tn, su)));
    return generateCacheCode(sig, subst("($0[$1] + $2[$1] * ((($3[$1]) ? $4 : $5) - $6[$1]))", a, reg, b, use, uc, xc, c));
}

/**
 * @brief Check if sig is a simple recursive signal that can be expressed using a single variable
 *
 * @param sig the signal to analyse, typically proj(i,X)
 * @return true if sig is of type x = f(x') and x' is used only once. In this case the same variable
 * can be used both for x and x'
 * @return false
 */
bool ScalarCompiler::isSigSimpleRec(Tree sig)
{
    int  i;
    Tree x;

    // sig is a recursive projection
    if (isProj(sig, &i, x)) {
        Tree var, le;
        // the recursive group contains only one recursive signal
        if (isRec(x, var, le) && (len(le) == 1)) {
            int mxd   = fOccMarkup->retrieve(sig)->getMaxDelay();
            int count = fOccMarkup->retrieve(sig)->getDelayCount();
            // The maximum delay of sig is 1 and the delay count is 1
            if ((mxd == 1) && (count == 1)) {
                // sig@1 has only a single occurence (therefore in the definition of sig)
                // (a delay of its own clock : from another clock it is read through a view)
                Tree clk = fZones ? fZones->signalClock(sig) : clkSamples();
                Tree one = sigInt(1);
                Tree f   = sigDelay(clk, sig, one);  // check if it is a delay
                if (fOccMarkup->retrieve(f)) {
                    // this projection is used
                    return !fOccMarkup->retrieve(f)->hasMultiOccurrences();
                }
            }
        }
    }
    return false;
}

/**
 * needle is computed by def in the same sample : it is reached from def through operations
 * of the current sample only. A delay, a prefix, a filter or a table stores a value of an
 * earlier sample : what lies under it does not have to be computed before def. Projections
 * are opaque leaves : the walk must not escape into sibling definitions through the
 * recursive node.
 */
static bool occursNow(Tree needle, Tree def)
{
    std::set<Tree>    seen;
    std::vector<Tree> work{def};
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (t == needle) {
            return true;
        }
        if (!seen.insert(t).second) {
            continue;
        }
        int  i;
        Tree g, x, y, z, w;
        tvec v;
        if (isProj(t, &i, g) || isSigDelay(t, x, y) || isSigPrefix(t, x, y) || isSigFIR(t, v) ||
            isSigIIR(t, v) || isIrmNode(t, x, y) || isSigWRTbl(t, x, y, z, w) || isSigRDTbl(t, x, y)) {
            continue;
        }
        for (int k = 0; k < t->arity(); k++) {
            work.push_back(t->branch(k));
        }
    }
    return false;
}

/**
 * @brief indicate best delay implementation type for a signal according to its max delay and
 * various compilation options.
 *
 * @param sig
 * @return DelayType
 */
DelayType ScalarCompiler::analyzeDelayType(Tree sig)
{
    DelayType dt = analyzeDelayTypeAux(sig);
    return dt;
}

DelayType ScalarCompiler::analyzeDelayTypeAux(Tree sig)
{
    Occurrences* occ = fOccMarkup->retrieve(sig);
    faustassert(occ != nullptr);
    int mxd   = occ->getMaxDelay();
    int count = occ->getDelayCount();

    if (mxd == 0) {
        return DelayType::kZeroDelay;
    }
    if (mxd == 1) {
        // The mono election, in three stages of decreasing comfort. A state
        // of depth 1 can live in one scalar iff every read of its OLD value
        // is emitted before its write.
        if (hasKernelDelayedTap(sig)) {
            // a kernel reads the old value through an internal tap : that
            // read is inseparable from the kernel's tap 0, so it can never
            // precede the write -- and it is invisible to the delayed-read
            // counters below (the readers are sigDelay nodes)
            return DelayType::kSingleDelay;
        }
        int  i;
        Tree x, var, le;
        if (isProj(sig, &i, x) && isRec(x, var, le)) {
            Tree         clk = fZones ? fZones->signalClock(sig) : clkSamples();
            Tree         one = sigInt(1);
            Tree         f   = sigDelay(clk, sig, one);
            Occurrences* fo = fOccMarkup->retrieve(f);
            if (fo) {
                bool unique = (count == 1) && !fo->hasMultiOccurrences();
                // stages 1 and 2 -- the unique delayed read lives in sig's own
                // definition, computed in the same sample : the write needs the
                // read, which comes first whatever the order of the members. A
                // read under a delay of the definition (R = (x + g*R')@4) feeds
                // the delay line, not the write : the write may come first.
                if (unique && occursNow(f, nth(le, i))) {
                    return DelayType::kMonoDelay;
                }
                // stage 3 -- cross readers : safe iff the readers-first
                // promise holds for this writer (every soft edge kept), the
                // write is unconditional, and the schedule is the witness.
                // The node f is computed once at its scheduled position and
                // FORCED into a temporary there (generateDelayAccess) : the
                // soft edge only orders the node, an inlined read would be
                // emitted at its consumer's slot, possibly after the write
                // (nylonGuitar under -ss 11 : the noise state read moved
                // past its own update).
                if (fRFKeptWriters.count(sig) && !fRFSacrificedWriters.count(sig) &&
                    getConditionCode(sig).empty()) {
                    auto pf = fSchedPos.find(f);
                    auto px = fSchedPos.find(sig);
                    if (pf != fSchedPos.end() && px != fSchedPos.end()) {
                        // the witness : a kept edge sig -> f is a schedule
                        // constraint ; its violation is a scheduler bug
                        faustassert(pf->second < px->second);
                        // the election requires the ORDER to protect every
                        // read site : the last consumer of f must precede
                        // the write, because an inlined read is emitted at
                        // its consumer's slot. When a consumer sits after
                        // the write, we do NOT elect -- the kSingleDelay
                        // fallback ([2]-vector, rotation) is order-robust
                        // by distinct cells and costs the same storage as
                        // mono + a forced capture, without hoisting a live
                        // range across the body (brassMIDI +30% when the
                        // capture was forced instead).
                        auto cm = fConsumerMaxPos.find(f);
                        if (cm == fConsumerMaxPos.end() || cm->second < px->second) {
                            fRFStage3Elected.insert(sig);
                            return DelayType::kMonoDelay;
                        }
                    }
                }
            }
        }
        return DelayType::kSingleDelay;
    }
    if (mxd <= gGlobal->gMaxCopyDelay) {
        return DelayType::kCopyDelay;
    }
    int dnsty = (100 * count) / mxd;
    // (a dense line slides by one cell per sample in a window sized for a block : in the
    // loop of a subdivision it would slide several times per sample)
    if ((mxd <= gGlobal->gMaxDenseDelay) && (dnsty >= gGlobal->gMinDensity) &&
        !inLoop(getConditionCode(sig))) {
        return DelayType::kDenseDelay;
    }
    if (mxd <= gGlobal->gMaskDelayLineThreshold) {
        return DelayType::kMaskRingDelay;
    }
    return DelayType::kSelectRingDelay;
}

/**
 * Generate code for a group of mutually recursive definitions
 */
void ScalarCompiler::generateRec(Tree sig, Tree var, Tree le)
{
    faustassert(false);

    int N = len(le);

    vector<bool>   used(N);
    vector<int>    delay(N);
    vector<int>    count(N);
    vector<Tree>   exp(N);
    vector<string> vname(N);
    vector<string> ctype(N);
    vector<bool>   mono(N);

    // prepare each element of a recursive definition
    for (int i = 0; i < N; i++) {
        Tree e = sigProj(i, sig);  // recreate each recursive definition
        if (fOccMarkup->retrieve(e)) {
            // this projection is used
            used[i] = true;
            getTypedNames(getCertifiedSigType(e), "Rec", ctype[i], vname[i]);
            setVectorNameProperty(e, vname[i]);
            delay[i] = fOccMarkup->retrieve(e)->getMaxDelay();
            count[i] = fOccMarkup->retrieve(e)->getDelayCount();
            mono[i]  = isSigSimpleRec(e);
            exp[i]   = e;

        } else {
            // this projection is not used therefore
            // we should not generate code for it
            used[i] = false;
        }
    }
    // generate delayline for each element of a recursive definition
    for (int i = 0; i < N; i++) {
        if (used[i]) {
            Tree def = nth(le, i);
            fClass->addDeclCode(subst("// Recursion delay $0 is of type $1", vname[i],
                                      nameDelayType(analyzeDelayType(exp[i]))));
            fClass->addDeclCode(subst("// While its definition is of type $0",
                                      nameDelayType(analyzeDelayType(def))));
            DelayType   dtype = analyzeDelayType(exp[i]);
            std::string code  = CS(def);
            std::string cond  = getConditionCode(def);
            generateDelayLine(dtype, ctype[i], vname[i], delay[i], count[i], mono[i], code, cond,
                              inSpectral(def));
        }
    }
}

/*****************************************************************************
 Control
 *****************************************************************************/

string ScalarCompiler::generateControl(Tree sig, Tree x, Tree y)
{
    CS(y);
    return generateCacheCode(x, CS(x));
}

/*****************************************************************************
 PREFIX, DELAY A PREFIX VALUE
 *****************************************************************************/

string ScalarCompiler::generatePrefix(Tree sig, Tree x, Tree e)
{
    string vperm = getFreshID("pfPerm");
    string vtemp = getFreshID("pfTemp");
    string type  = (getCertifiedSigType(sig)->nature() == kInt) ? "int" : ifloat();

    fClass->addDeclCode(subst("$0 \t$1;", type, vperm));
    fClass->addInitCode(subst("$0 = $1;", vperm, CS(x)));

    fClass->addExecCode(
        Statement(getConditionCode(sig), subst("$0 \t$1 = $2;", type, vtemp, vperm)));

    /*
    string res = CS(e);
    string vname;
    if (getVectorNameProperty(e, vname)) {
        setVectorNameProperty(sig, vname);
    } else {
        faustassert(false);
    }
    */

    std::string cond = getConditionCode(sig);
    std::string ve   = CS(e);
    fClass->addExecCode(Statement(cond, subst("$0 = $1;", vperm, ve)));
    return vtemp;
}

/*****************************************************************************
 SELECT
 *****************************************************************************/

string ScalarCompiler::generateSelect2(Tree sig, Tree sel, Tree s1, Tree s2)
{
    std::string csel = CS(sel);
    std::string cs2  = CS(s2);
    std::string cs1  = CS(s1);
    return generateCacheCode(sig, subst("(($0) ? $1 : $2)", csel, cs2, cs1));
}

/*****************************************************************************
 EXTENDED
 *****************************************************************************/

string ScalarCompiler::generateXtended(Tree sig)
{
    xtendedCodegen* p = static_cast<xtendedCodegen*>((xtended*)sigXtendedData(sig));
    vector<string> args;
    vector<Type>   types;

    for (int i = 0; i < sig->arity(); i++) {
        args.push_back(CS(sig->branch(i)));
        types.push_back(getCertifiedSigType(sig->branch(i)));
    }

    if (isSettlingCall(sig) && gGlobal->optionApplies(global::ScopedOption::kCallMemo)) {
        return generateMemoCall(sig, p, args, types);
    }

    xtendedCodegen::CallSite site(isPairedCall(sig));
    if (p->needCache()) {
        return generateCacheCode(sig, p->generateCode(fClass, args, types));
    } else {
        return p->generateCode(fClass, args, types);
    }
}

/**
 * A costly call whose arguments settle (isSettlingCall, computeForm.hh) : its arguments that are not
 * constants in temporaries, the last ones and the value in fields, called again only when an argument changed,
 * compared bit for bit (faustdiff), or before the first call after instanceClear. The same value
 * as the call, f being a pure function of its arguments (InstructionsCompiler::generateMemoCall).
 */
std::string ScalarCompiler::generateMemoCall(Tree sig, xtendedCodegen* p, std::vector<std::string>& args,
                                             std::vector<Type>& types)
{
    const std::string k      = getFreshID("Memo");
    const std::string ok     = subst("i$0Ok", k);
    const std::string val    = subst("f$0V", k);
    const std::string suffix = (gGlobal->gFloatSize == 1) ? "f" : (gGlobal->gFloatSize == 3) ? "l" : "";
    fClass->addDeclCode(subst("int \t$0;", ok));
    fClass->addClearCode(subst("$0 = 0;", ok));
    fClass->addDeclCode(subst("$0 \t$1;", ifloat(), val));
    fClass->addClearCode(subst("$0 = 0;", val));
    std::string              cond = subst("($0 == 0)", ok);
    std::string              stores;
    std::vector<std::string> targs;
    for (size_t i = 0; i < args.size(); i++) {
        if (types[i]->variability() == kKonst) {
            // a constant : passed as it is, never compared
            targs.push_back(args[i]);
            continue;
        }
        const bool        isInt = types[i]->nature() == kInt;
        const std::string ctype = isInt ? "int" : ifloat();
        const std::string last  = subst("$0$1A$2", isInt ? "i" : "f", k, T(int(i)));
        const std::string temp  = subst("$0$1", isInt ? "i" : "f", getFreshID("Temp"));
        fClass->addDeclCode(subst("$0 \t$1;", ctype, last));
        fClass->addClearCode(subst("$0 = 0;", last));
        addLocalValue(sig, ctype + " \t", temp, args[i]);
        cond += subst(" | $0($1, $2)", isInt ? "faustdiffi" : "faustdiff" + suffix, temp, last);
        stores += subst("$0 = $1; ", last, temp);
        targs.push_back(temp);
    }
    xtendedCodegen::fNeedMemoHelpers = true;
    xtendedCodegen::CallSite site(isPairedCall(sig));
    fClass->addExecCode(Statement(getConditionCode(sig), subst("if ($0) { $1$2 = $3; $4 = 1; }", cond, stores, val,
                                                               p->generateCode(fClass, targs, types), ok)));
    return generateCacheCode(sig, val);
}

/*****************************************************************************
 N-SAMPLE FIXED DELAY : sig = exp@delay

 case 1-sample max delay :
 Y(t-0)	Y(t-1)
 V[0]	V[1]

 case max delay < gMaxCopyDelay :
 Y(t-0)	Y(t-1)	Y(t-2)  ...
 V[0]	V[1]	V[2]	...

 case max delay >= gMaxCopyDelay :
 Y(t-0)	Y(t-1)	Y(t-2)  ...
 V[0]	V[1]	V[2]	...

 *****************************************************************************/

/**
 * Generate code for accessing a delayed signal. The generated code depend of
 * the maximum delay attached to exp.
 */
/**
 * Raw access to a delayed signal with a string index -- used by the FIR
 * accumulation loop. No caching : the index may be the loop variable.
 */
/**
 * Adjacent-pair collapse, census side (spec PAIRE-ADJACENTE) : record every
 * CONSTANT, UNCONDITIONAL read delay per delayed signal. Pairs (d-1, d)
 * found here turn the d read into a carried scalar at emission time.
 */
void ScalarCompiler::censusAdjacentReads(Tree L)
{
    std::set<Tree>            seen;
    std::function<void(Tree)> walkT = [&](Tree t) {
        if (!seen.insert(t).second) {
            return;
        }
        Tree x, y, var, body;
        int  d;
        // (Not in a program with clock regions. Two reads of neighbouring delays are served
        // by scalars that are shifted at each sample : it pays when the reads are made at each
        // sample, not when a region makes them once in a while, as the k reads of a frame.)
        if (isSigDelay(t, x, y) && isSigInt(y, &d) && d >= 1 && getConditionCode(t).empty() && !fZones) {
            fAdjDelaySets[x].insert(d);
        }
        if (isSigEnable(t, x, y) || isSigControl(t, x, y)) {
            fHasEnableControl = true;
        }
        if (isRec(t, var, body)) {
            // recursive groups do not expose their definitions through
            // arity() -- the cycle ; every walker descends explicitly
            if (body != nullptr) {
                walkT(body);
            }
            return;
        }
        for (int k = 0; k < t->arity(); k++) {
            walkT(t->branch(k));
        }
    };
    walkT(L);
}

/**
 * The projections read other than by a constant, unconditional delay d >= 1 (foldedProjection) :
 * every parent of a projection is visited once, over every root the emitter compiles
 */
void ScalarCompiler::censusProjectionReads(Tree Lx)
{
    std::set<Tree>            seen;
    std::function<void(Tree)> walkT = [&](Tree t) {
        if (!seen.insert(t).second) {
            return;
        }
        Tree x, y, var, body;
        int  d;
        bool constRead = isSigDelay(t, x, y) && isSigInt(y, &d) && d >= 1 && getConditionCode(t).empty();
        for (int k = 0; k < t->arity(); k++) {
            int  j;
            Tree g;
            // branch 1 of a delay is its delayed operand (branch 0 is its clock)
            if (isProj(t->branch(k), &j, g) && !(constRead && k == 1)) {
                fProjOtherReads.insert(t->branch(k));
            }
        }
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                walkT(body);
            }
            return;
        }
        for (int k = 0; k < t->arity(); k++) {
            walkT(t->branch(k));
        }
    };
    walkT(Lx);
}

/**
 * P = proj(i, rec) defined by w@k, k constant, read only at constant delays d >= 1 : P@d is
 * w@(k + d), which the ring of w still holds when k + d < N, the size of the ring (the cells
 * of the ring are the N last values of w, the current one included once written, so a delay
 * between 1 and N - 1 never reads the cell written this sample). Not under -fam (a group of an
 * automaton is read in its arrays), -ls or -vec
 */
bool ScalarCompiler::foldedProjection(Tree P, Tree& w, int& k)
{
    int  i;
    Tree r, var, le, kd;
    if (gGlobal->optionApplies(global::ScopedOption::kLoopSplit) || !isProj(P, &i, r) || !isRec(r, var, le) ||
        fFamGroup.count(r) || fProjOtherReads.count(P) || !getConditionCode(P).empty()) {
        return false;
    }
    Occurrences* occ = fOccMarkup->retrieve(P);
    if (occ == nullptr || occ->hasOutDelayOccurrences() || occ->getMaxDelay() < 1) {
        return false;
    }
    Tree def = nth(le, i);
    if (!isSigDelay(def, w, kd) || !isSigInt(kd, &k) || k < 1 || !getConditionCode(def).empty()) {
        return false;
    }
    DelayType dw = analyzeDelayType(w);
    if (dw != DelayType::kMaskRingDelay && dw != DelayType::kSelectRingDelay) {
        return false;
    }
    Occurrences* ow = fOccMarkup->retrieve(w);
    return ow != nullptr && k + occ->getMaxDelay() <= pow2limit(ow->getMaxDelay() + 1) - 1;
}

/**
 * Adjacent-pair collapse, refresh side : at the end of every loop body the
 * carried scalars shift, HIGHEST delay first in the EMITTED text (a chain
 * d+2, d+1 must move before its source is overwritten -- and postcode is
 * a stack, so the append order is the reverse). Runs after the whole schedule
 * compiled, so every source variable exists ; iteration follows CREATION
 * order (the schedule's), never a pointer-keyed map -- determinism.
 * The IOTA increment is itself an earlier post statement, so the memory
 * fallback reads at d, not d-1 (the index has already advanced).
 */
void ScalarCompiler::emitAdjacentUpdates()
{
    std::vector<Tree> exps;
    for (const auto& h : fAdjHighs) {
        if (std::find(exps.begin(), exps.end(), h.exp) == exps.end()) {
            exps.push_back(h.exp);
        }
    }
    for (Tree e : exps) {
        if (fCutOn) {
            auto pp = fCutPart.find(e);
            cutSelect(pp != fCutPart.end() ? pp->second : 0);
        }
        std::vector<const AdjHigh*> hs;
        for (const auto& h : fAdjHighs) {
            if (h.exp == e) {
                hs.push_back(&h);
            }
        }
        // addPostCode STACKS (push_front, printed in reverse of addition) :
        // append lowest delay first so the EMITTED order is highest first,
        // each link reading its source before that source's own refresh.
        // Appending highest first emits the chain reversed and the fresh
        // value floods every carried scalar (guitarix : the 133-tap
        // cabinet convolution collapsed onto its most recent samples).
        std::sort(hs.begin(), hs.end(),
                  [](const AdjHigh* a, const AdjHigh* b) { return a->d < b->d; });
        for (const AdjHigh* h : hs) {
            std::string src;
            for (const auto& hh : fAdjHighs) {
                if (hh.exp == e && hh.d == h->d - 1) {
                    src = hh.name;
                }
            }
            if (src.empty()) {
                for (const auto& lo : fAdjLows) {
                    if (lo.exp == e && lo.d == h->d - 1) {
                        src = lo.var;
                    }
                }
            }
            if (src.empty()) {
                // safety net : re-read from memory, post-increment index
                std::string vecname;
                if (!getVectorNameProperty(e, vecname)) {
                    continue;
                }
                int N = pow2limit(fOccMarkup->retrieve(e)->getMaxDelay() + 1);
                src   = subst("$0[faust_wrap_sub(IOTA, $1)&$2]", vecname, T(h->d), T(N - 1));
            }
            fClass->addPostCode(Statement("", subst("$0 = $1;", h->name, src)));
        }
    }
}

string ScalarCompiler::generateDelayAccessRaw(Tree sig, Tree exp, const string& delayidx)
{
    if (std::string a; famAutoRead(exp, delayidx, a)) {
        return a;  // -fam : a projection of an automaton's group, read in its arrays
    }
    std::string ctype, pname;
    getTypedNames(getCertifiedSigType(sig), "Veeec", ctype, pname);
    string    vecname = ensureVectorNameProperty(pname, exp);
    int       mxd     = fOccMarkup->retrieve(exp)->getMaxDelay();
    DelayType dt      = analyzeDelayType(exp);
    switch (dt) {
        case DelayType::kNotADelay:
            faustexception("Try to compile as a delay something that is not a delay");
            return "";
        case DelayType::kZeroDelay:
        case DelayType::kMonoDelay:
            return vecname;
        case DelayType::kSingleDelay:
        case DelayType::kCopyDelay:
        case DelayType::kDenseDelay:
            return subst("$0[$1]", vecname, delayidx);
        case DelayType::kMaskRingDelay:
        case DelayType::kSelectRingDelay:
        default: {
            int N = pow2limit(mxd + 1);
            // the index cannot be cached : it may depend on the loop variable
            const std::string iota = iotaOf(exp);
            return subst("$0[faust_wrap_sub($3, $1)&$2]", vecname, delayidx, T(N - 1), iota);
        }
    }
}

string ScalarCompiler::generateDelayAccessRaw(Tree sig, Tree exp, int delay)
{
    return generateDelayAccessRaw(sig, exp, T(delay));
}

/**
 * Generate code for an IIR kernel IIR[X,C1..Cn] : y = X + C1*y@1 + ... + Cn*y@n. The node
 * reads ITSELF through the standard delay machinery (its occurrences case declares the
 * self reads, which size the delay line). The direct form is the chain of the definition,
 * the association of its interval : X, then the taps from the first delay to the last, a
 * neg(c) or -1 coefficient subtracted (the same value, bit for bit).
 */
/**
 * 3f.5 : the FIR input of an IIR occurs once, at delay 0, in one context and under one
 * condition (its occurrences), and is not shared.
 */
bool ScalarCompiler::firOccursOnce(Tree fir)
{
    Occurrences* o = fOccMarkup ? fOccMarkup->retrieve(fir) : nullptr;
    return o != nullptr && !o->hasMultiOccurrences() && o->getMaxDelay() == 0 &&
           getSharingCount(fir, fSharingKey) <= 1;
}

/**
 * 3f.5 : whether the code of an IIR may take in the taps of its FIR input, besides the mark
 * of the computation form (fusedFirInput) : the FIR occurs once (firOccursOnce), and its
 * code, when the schedule compiled it before the IIR (as it does : ocpp compiles the
 * operands first), was not stored in a variable or a line (fStoredFirs) : an expression
 * compiled in line and never read is no code (as InstructionsCompiler::fusableFirInput).
 * A FIR stored or read elsewhere is computed once, and the IIR reads it.
 */
bool ScalarCompiler::fusableFirInput(Tree fir)
{
    return firOccursOnce(fir) && fStoredFirs.count(fir) == 0;
}

string ScalarCompiler::generateIIR(Tree sig, const tvec& coefs)
{
    Type         ty = getCertifiedSigType(sig);
    Occurrences* o  = fOccMarkup->retrieve(sig);
    faustassert(o);
    faustassert(coefs.size() > 1);

    std::string vname, ctype;
    getTypedNames(ty, "IIR", ctype, vname);

    const int order = int(coefs.size()) - 1;
    if (sig->getProperty(tree(symbol("SIGIIRTRANSPOSED"))) != nullptr) {
        // TRANSPOSED all-pole (DF-IIt pole half) : y = X + s1' ;
        // si = ci*y + s(i+1)' ; sk = ck*y. The states are 1-delay
        // scalars updated in order (each reads the OLD next state) ; the
        // kernel never reads its own history -- its occurrences case
        // declared no self reads under this flag. External delayed
        // readers of the node still go through generateDelayVec below.
        std::vector<std::string> sname(order);
        for (int i2 = 0; i2 < order; i2++) {
            std::string dummy;
            getTypedNames(ty, "St", dummy, sname[i2]);
            fClass->addDeclCode(subst("$0 \t$1State; // IIRt state", ctype, sname[i2]));
            fClass->addClearCode(subst("$0State = 0;", sname[i2]));
            fClass->addZone2(subst("$0 \t$1;", ctype, sname[i2]));
            fClass->addZone3(subst("$0 = $0State;", sname[i2]));
            fClass->addZone3Post(subst("$0State = $0;", sname[i2]));
        }
        std::string y = subst("($0 + $1)", CS(coefs[0]), sname[0]);
        // no external delayed reader -> plain sample variable (the self
        // reads that sized the direct form's line are gone by design)
        std::string ycached =
            (o->getMaxDelay() > 0)
                ? generateDelayVec(sig, y, ctype, vname, o->getMaxDelay(), o->getDelayCount())
                : generateVariableStore(sig, y);
        for (int i2 = 0; i2 < order; i2++) {
            Tree        c    = coefs[1 + i2];
            std::string prod = isZero(c)      ? std::string("0")
                               : isOne(c)     ? ycached
                                              : subst("($0) * $1", CS(c), ycached);
            std::string ccs = getConditionCode(sig);
            if (i2 < order - 1) {
                fClass->addExecCode(
                    Statement(ccs, subst("$0 = $1 + $2; /* IIRt */", sname[i2], prod, sname[i2 + 1])));
            } else {
                fClass->addExecCode(Statement(ccs, subst("$0 = $1; /* IIRt */", sname[i2], prod)));
            }
        }
        return ycached;
    }

    // the layout of the filters (sumLayout.hh, emitIIR) ; an int recurrence wraps
    struct Ops {
        ScalarCompiler* fC;
        Tree            fSig;
        const tvec&     fIIR;
        bool            real;
        bool   fixed(Tree) { return true; }
        string input() { return fC->CS(fIIR[0]); }
        string self(int d) { return fC->generateDelayAccessRaw(fSig, fSig, d); }
        string tap(int) { faustassert(false); return ""; }
        string firTap(int d)
        {
            tvec fir;
            isSigFIR(fIIR[0], fir);
            return fC->generateDelayAccessRaw(fIIR[0], fir[0], d);
        }
        bool   fusable(Tree f) { return fC->fusableFirInput(f); }
        string coef(Tree c, bool negated) { return negated ? fC->operandAtRate(c) : fC->CS(c); }
        string mul(const string& a, const string& b) { return subst(real ? "($0 * $1)" : "faust_wrap_mul($0, $1)", a, b); }
        string add(const string& a, const string& b) { return subst(real ? "($0 + $1)" : "faust_wrap_add($0, $1)", a, b); }
        string sub(const string& a, const string& b) { return subst(real ? "($0 - $1)" : "faust_wrap_sub($0, $1)", a, b); }
        string neg(const string& a) { return subst("(-$0)", a); }
        string negAdd(const string& a, const string& b) { return subst("(-($0 + $1))", a, b); }
        string zero() { return "0"; }
    } ops{this, sig, coefs, ty->nature() != kInt};
    return generateDelayVec(sig, emitIIR<string>(sig, coefs, ops), ctype, vname, o->getMaxDelay(), o->getDelayCount());
}

/**
 * Prod(f0, ..., fn) : the chain of the node (emitProd) ; an int product wraps.
 */
string ScalarCompiler::generateProd(Tree sig, const tvec& factors)
{
    struct Ops {
        ScalarCompiler* fC;
        bool            fInt;
        string          term(Tree t) { return fC->CS(t); }
        string mul(const string& a, const string& b, bool w) { return w ? subst("faust_wrap_mul($0, $1)", a, b) : subst("($0 * $1)", a, b); }
    } ops{this, getCertifiedSigType(sig)->nature() == kInt};
    return generateCacheCode(sig, emitProd<string>(sig, factors, ops));
}

/**
 * Sum(t0, ..., tn) : the chain of the node (emitSum).
 */
string ScalarCompiler::generateSum(Tree sig, const tvec& subs)
{
    // An int sum wraps through the faust_wrap_add/sub helpers where a partial sum may
    // overflow, like every Int32 add, sub and mul of this emitter : a signed chain is UB on
    // overflow, and clang -O3 reassociates it under the no-overflow assumption, false for
    // anything that lives off the wrap (the LCG noise family).
    struct Ops {
        ScalarCompiler* fC;
        bool            fInt;
        string          term(Tree t) { return fC->CS(t); }
        string          negatedTerm(Tree t) { return fC->operandAtRate(t); }
        string add(const string& a, const string& b, bool w) { return w ? subst("faust_wrap_add($0, $1)", a, b) : subst("($0 + $1)", a, b); }
        string sub(const string& a, const string& b, bool w) { return w ? subst("faust_wrap_sub($0, $1)", a, b) : subst("($0 - $1)", a, b); }
        string neg(const string& a, bool w) { return w ? subst("faust_wrap_sub(0, $0)", a) : subst("(-$0)", a); }
        string zero() { return "0"; }
    } ops{this, getCertifiedSigType(sig)->nature() == kInt};
    return generateCacheCode(sig, emitSum<string>(sig, subs, ops));
}

/**
 * Generate code for a FIR kernel FIR[X,C0,C1,...] = C0.X + C1.X@1 + ...
 */
string ScalarCompiler::generateFIR(Tree sig, const tvec& coefs)
{
    if (sig == fColumnFir && !fColumnOut.empty()) {
        return generateCacheCode(sig, subst("$0[$1 - i]", fColumnOut, T(gGlobal->gVecSize)));
    }
    // the layout of the filters (sumLayout.hh, emitFIR) ; an int FIR wraps
    struct Ops {
        ScalarCompiler* fC;
        Tree            fSig;
        Tree            fX;
        bool            real;
        bool   fixed(Tree) { return true; }
        string input() { faustassert(false); return ""; }
        string self(int) { faustassert(false); return ""; }
        string tap(int d) { return fC->generateDelayAccessRaw(fSig, fX, d); }
        string firTap(int) { faustassert(false); return ""; }
        bool   fusable(Tree) { return false; }
        string coef(Tree c, bool negated) { return negated ? fC->operandAtRate(c) : fC->CS(c); }
        string mul(const string& a, const string& b) { return subst(real ? "($0 * $1)" : "faust_wrap_mul($0, $1)", a, b); }
        string add(const string& a, const string& b) { return subst(real ? "($0 + $1)" : "faust_wrap_add($0, $1)", a, b); }
        string sub(const string& a, const string& b) { return subst(real ? "($0 - $1)" : "faust_wrap_sub($0, $1)", a, b); }
        string neg(const string& a) { return subst("(-$0)", a); }
        string negAdd(const string& a, const string& b) { return subst("(-($0 + $1))", a, b); }
        string zero() { return "0"; }
    } ops{this, sig, coefs[0], getCertifiedSigType(sig)->nature() != kInt};
    // -fftfir : a long FIR of constant coefficients, by the construction of convolve
    {
        std::vector<double> h;
        int                 d = 0;
        if (fftFirChosen(sig, h, d)) {
            return generateFFTFir(sig, coefs[0], h, d);
        }
    }
    const string e = emitFIR<string>(sig, coefs, ops);
    const string r = generateCacheCode(sig, e);
    if (r != e) {
        fStoredFirs.insert(sig);  // stored : an IIR reading it does not fuse it (fusableFirInput)
    }
    return r;
}

string ScalarCompiler::generateDelayAccess(Tree sig, Tree exp, Tree delay)
{
    if (int d; isSigInt(delay, &d)) {
        if (std::string a; famAutoRead(exp, T(d), a)) {
            return a;  // -fam : a projection of an automaton's group, read in its arrays
        }
    }
#if OLDDELAY
    // cerr << "ScalarCompiler::generateDelayAccess sig = " << *sig << endl;
    // cerr << "ScalarCompiler::generateDelayAccess exp = " << *exp << endl;
    // cerr << "ScalarCompiler::generateDelayAccess del = " << *delay << endl;

    string code  = CS(exp);  // ensure exp is compiled to have a vector name
    int    mxd   = fOccMarkup->retrieve(exp)->getMaxDelay();
    int    count = fOccMarkup->retrieve(exp)->getDelayCount();
    bool   mono  = isSigSimpleRec(exp);
    string vecname;

    if (!getVectorNameProperty(exp, vecname)) {
        if (mxd == 0) {
            // cerr << "it is a pure zero delay : " << code << endl;
            return code;
        } else {
            cerr << "ASSERT : no vector name for : " << ppsig(exp, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }
    }

    if (mono || mxd == 0) {
        // not a real vector name but a scalar name
        return vecname;

    } else if (mxd <= count * gGlobal->gMaxCopyDelay) {
        return generateCacheCode(sig, subst("$0[$1]", vecname, CS(delay)));
#if 0 
        int d;
        if (isSigInt(delay, &d)) {
            return subst("$0[$1]", vecname, CS(delay));
        } else {
            return generateCacheCode(sig, subst("$0[$1]", vecname, CS(delay)));
        }
#endif
    } else {
        int         N   = pow2limit(mxd + 1);
        std::string idx = subst("faust_wrap_sub(IOTA, $0)&$1", CS(delay), T(N - 1));
        return generateCacheCode(sig, subst("$0[$1]", vecname, generateIotaCache(idx)));
    }
#else
    // FIX: We don't compile the delayed signal anymore. This is done by the general scheduling.
    // But we make sure the delayed signal has a vector name.

    // string    code = CS(exp);  // ensure exp is compiled to have a vector name
    std::string ctype, pname;
    getTypedNames(getCertifiedSigType(sig), "Veeec", ctype, pname);
    Tree w;
    int  dc, k;
    if (isSigInt(delay, &dc) && foldedProjection(exp, w, k)) {
        // P@dc with P = w@k : w@(k + dc), in the ring of w (foldedProjection)
        string wname = ensureVectorNameProperty(pname, w);
        int    N     = pow2limit(fOccMarkup->retrieve(w)->getMaxDelay() + 1);
        const string wiota = iotaOf(w);
        string       idx   = subst("faust_wrap_sub($2, $0)&$1", T(k + dc), T(N - 1), wiota);
        return generateCacheCode(sig, subst("$0[$1]", wname, generateIotaCache(idx, true)));
    }
    string    vecname = ensureVectorNameProperty(pname, exp);
    int       mxd     = fOccMarkup->retrieve(exp)->getMaxDelay();
    DelayType dt      = analyzeDelayType(exp);
#ifdef TRACE
    std::cerr << "\nDELAYED: We expect this delayed signal to be compiled elsewhere at step "
              << fScheduleOrder[exp] << " -- " << exp << " :: " << ppsig(exp, 10) << std::endl;
#endif
    std::string result;
    switch (dt) {
        case DelayType::kNotADelay:
            faustexception("Try to compile has a delay something that is not a delay");
            result = "";
            break;

        case DelayType::kZeroDelay:
            // nobody reads this signal's history, so no vector is ever
            // declared for it : a read at delay 0 is the signal itself,
            // whatever code its own compilation produced (a name or an
            // inline expression)
            result = CS(exp);
            break;

        case DelayType::kMonoDelay:
            // stage-3 elections are only granted when the schedule places
            // every consumer of the old-value read BEFORE the write
            // (analyzeDelayTypeAux) : the bare name is order-protected,
            // no capture is ever emitted.
            result = vecname;
            break;

        case DelayType::kSingleDelay:
        case DelayType::kCopyDelay:
        case DelayType::kDenseDelay:
            result = subst("$0[$1]", vecname, CS(delay));
            break;

        case DelayType::kMaskRingDelay:
        case DelayType::kSelectRingDelay: {
            int N  = pow2limit(mxd + 1);
            int dc = 0;
            // adjacent-pair collapse (spec PAIRE-ADJACENTE) : ring@d when
            // ring@(d-1) is also read. The value at d THIS iteration is
            // the value the d-1 read produced ONE iteration earlier --
            // same cell, same bits. Seeded from memory at the tile head,
            // refreshed at the end of every loop body.
            bool cst = isSigInt(delay, &dc);
            auto has = [&](int d) {
                auto it = fAdjDelaySets.find(exp);
                return it != fAdjDelaySets.end() && it->second.count(d) > 0;
            };
            if (cst && dc >= 1 && getConditionCode(sig).empty() && has(dc) && has(dc - 1)) {
                std::string aname = getFreshID("fAdj");
                fClass->addZone2(subst("$1 \t$0;", aname, ctype));
                fClass->addZone3(
                    subst("$0 = $1[faust_wrap_sub(IOTA, $2)&$3];", aname, vecname, T(dc), T(N - 1)));
                fAdjHighs.push_back({exp, dc, aname});
                result = aname;
                break;
            }
            // (two statements : each of the two may emit code)
            const std::string amount = CS(delay);
            const std::string iota   = iotaOf(exp);
            std::string       idx    = subst("faust_wrap_sub($2, $0)&$1", amount, T(N - 1), iota);
            bool headSafe   = getCertifiedSigType(delay)->variability() < kSamp;
            result          = subst("$0[$1]", vecname, generateIotaCache(idx, headSafe));
            if (cst && getConditionCode(sig).empty() && has(dc + 1)) {
                // the LOW of a pair : the carried scalar one delay above
                // refreshes from whatever this read compiles to -- the
                // ORACLE path (no forced cache, zero churn) ; a raw access
                // string stays valid in the post zone, its vIota body
                // local is still in scope and pre-increment
                std::string v = generateCacheCode(sig, result);
                fAdjLows.push_back({exp, dc, v});
                return v;
            }
            break;
        }
    }
    return generateCacheCode(sig, result);

#endif
}

/**
 * Generate code for the delay mechanism. The generated code depend of the
 * maximum delay attached to exp and the "less temporaries" switch
 */
string ScalarCompiler::generateDelayVec(Tree sig, const string& exp, const string& ctype,
                                        const string& vname, int mxd, int count)
{
    string s = generateDelayVecNoTemp(sig, exp, ctype, vname, mxd, count);
    if (getCertifiedSigType(sig)->variability() < kSamp) {
        return exp;
    } else {
        return s;
    }
}

/**
 * Generate code for the delay mechanism without using temporary variables
 */

/*
    DlCodeGen g(ctype, vname, gGlobal->gVecSize, mxd);
    fClass->addDeclCode(g.globalDeclare());
    fClass->addClearCode(g.globalInit());
    fClass->addZone2(g.localDeclare());
    fClass->addZone3(g.pointerSetup());
    fClass->addZone3(g.copyGlobalToLocal());
    fClass->addPostCode(Statement(ccs, g.advance()));
    fClass->addZone3Post(g.copyLocalToGlobal());
*/
string ScalarCompiler::generateDelayVecNoTemp(Tree sig, const string& exp, const string& ctype,
                                              const string& pname, int mxd, int count)
{
    faustassert(mxd > 0);

    // We make sure to use the vector name associated with signal, or we provide one
    std::string vecname = ensureVectorNameProperty(pname, sig);
    bool        mono    = isSigSimpleRec(sig);
    // bool odocc = fOccMarkup->retrieve(sig)->hasOutDelayOccurrences();
    string    ccs = getConditionCode(sig);
    DelayType dt  = analyzeDelayType(sig);
    // fClass->addDeclCode(subst("// Normal delay $0 is of type $1", vname, nameDelayType(dt)));
    string access = generateDelayLine(dt, ctype, vecname, mxd, count, mono, exp, ccs, inSpectral(sig));
    // setVectorNameProperty(sig, vname);
    return access;
#if 0
#if OLDDELAY
    if (mono) {
        return vname;
    } else if (mxd <= count * gGlobal->gMaxCopyDelay) {
        return subst("$0[0]", vname);
    } else {
        int         N   = pow2limit(mxd + 1);
        std::string idx = subst("IOTA&$0", T(N - 1));
        return subst("$0[$1]", vname, generateIotaCache(idx));
    }
#else
    switch (dt) {
        case DelayType::kZeroDelay:
            return vname;

        case DelayType::kMonoDelay:
            return vname;

        case DelayType::kSingleDelay:
        case DelayType::kCopyDelay:
        case DelayType::kDenseDelay:
            return subst("$0[0]", vname);

        case DelayType::kMaskRingDelay:
        case DelayType::kSelectRingDelay:
            int         N   = pow2limit(mxd + 1);
            std::string idx = subst("IOTA&$0", T(N - 1));
            return subst("$0[$1]", vname, generateIotaCache(idx));
    }
#endif
#endif
}

// is the compiled expression exactly a ring access, name[vIotaN] ? (the
// ring-preload form guard : such an expression reads past-tick memory
// through its index and nothing else). On success, ixname receives the
// index variable -- the caller checks it belongs to the HEAD-hoisted
// family before preloading.
static bool isPureRingAccess(const std::string& exp, std::string& ixname)
{
    std::size_t b = exp.find("[vIota");
    if (b == std::string::npos || b == 0 || exp.back() != ']') {
        return false;
    }
    for (std::size_t i = 0; i < b; i++) {
        if (!isalnum(exp[i]) && exp[i] != '_') {
            return false;
        }
    }
    for (std::size_t i = b + 6; i + 1 < exp.size(); i++) {
        if (!isdigit(exp[i])) {
            return false;
        }
    }
    ixname = exp.substr(b + 1, exp.size() - b - 2);
    return true;
}

/**
 * Generate code for the delay mechanism without using temporary variables
 */

string ScalarCompiler::generateDelayLine(DelayType dt, const string& ctype, const string& vname,
                                         int mxd, int count, bool mono, const string& exp,
                                         const string& ccs, bool inObject)
{
#if OLDDELAY
    if (mxd == 0) {
        cerr << "MXD==0 :  " << vname << " := " << exp << endl;
        // no need for a real vector
        if (ccs == "") {
            fClass->addExecCode(Statement(ccs, subst("$0 \t$1 = $2;", ctype, vname, exp)));
        } else {
            fClass->addZone2(subst("$0 \t$1 = 0;", ctype, vname));
            fClass->addExecCode(Statement(ccs, subst("\t$0 = $1;", vname, exp)));
        }

    } else if (mono || (mxd <= count * gGlobal->gMaxCopyDelay)) {
        // Generate code for short or dense delay lines
        DlCodeGen g(ctype, vname, gGlobal->gVecSize, mxd, mono);
        fClass->addDeclCode(g.globalDeclare());
        fClass->addClearCode(g.globalInit());
        fClass->addZone2(g.localDeclare());
        fClass->addZone3(g.pointerSetup());
        fClass->addZone3(g.copyGlobalToLocal());
        if (mono) {
            fClass->addExecCode(Statement(ccs, subst("$0 = $1;", vname, exp)));
        } else {
            fClass->addExecCode(Statement(ccs, subst("$0[0] = $1;", vname, exp)));
        }
        fClass->addPostCode(Statement(ccs, g.advance()));
        fClass->addZone3Post(g.copyLocalToGlobal());

    } else {
        // generate code for a long delay : we use a ring buffer of size N = 2**x > mxd
        int N = pow2limit(mxd + 1);

        // we need an iota index
        fMaxIota = 0;

        // declare and init
        fClass->addDeclCode(subst("$0 \t$1[$2];", ctype, vname, T(N)));
        fClass->addClearCode(subst("for (int i=0; i<$1; i++) $0[i] = 0;", vname, T(N)));

        // execute
        std::string idx = subst("IOTA&$0", T(N - 1));
        fClass->addExecCode(
            Statement(ccs, subst("$0[$1] = $2;", vname, generateIotaCache(idx), exp)));
    }
#else
    std::string preIx;  // ring-preload : the index name of a pure ring access
    switch (dt) {
        case DelayType::kNotADelay:
            faustexception("Try to compile has a delay something that is not a delay");
            return "";

        case DelayType::kZeroDelay:
            // cerr << "MXD==0 :  " << vname << " := " << exp << endl;
            // no need for a real vector
            if (ccs == "") {
                fClass->addExecCode(
                    Statement(ccs, subst("$0 \t$1 = $2; // Zero delay", ctype, vname, exp)));
            } else {
                fClass->addZone2(subst("$0 \t$1 = 0;", ctype, vname));
                fClass->addExecCode(Statement(ccs, subst("\t$0 = $1;", vname, exp)));
            }
            return vname;

        case DelayType::kMonoDelay:
            if (inObject) {
                // in a spectral processing, which runs once per hop and may have thousands of
                // states : a state stays in the object, read and written there, and is not copied
                // at each block. In the other regions a local variable is faster
                fClass->addDeclCode(subst("$0 \t$1; // Mono Delay, in a region", ctype, vname));
                fClass->addClearCode(subst("$0 = 0;", vname));
                fClass->addExecCode(Statement(ccs, subst("$0 = $1;", vname, exp)));
                return vname;
            }
            fClass->addDeclCode(subst("$0 \t$1State; // Mono Delay", ctype, vname));
            fClass->addClearCode(subst("$0State = 0;", vname));
            fClass->addZone2(subst("$0 \t$1;", ctype, vname));
            fClass->addZone3(subst("$0 = $0State;", vname));
            if (gGlobal->optionApplies(global::ScopedOption::kRingPreload) && ccs.empty() && isPureRingAccess(exp, preIx) &&
                fIotaHeadNames.count(preIx)) {
                // Ring-preload prototype (the freeverb family) : the ring
                // LOAD issues at the head of the loop body, where the whole
                // family batches -- the cache misses overlap instead of
                // serializing one per stage -- while the architectural
                // update of the mono scalar stays at its original slot as a
                // register move : every consumer keeps reading exactly the
                // value it read before, no one-sample shift. The guard is
                // the FORM : only an expression that is exactly
                // name[vIotaN] moves -- its only inputs are the head-hoisted
                // index and past-tick memory -- a compound expression has
                // per-sample dependencies not yet computed at the head.
                fClass->addZone2(subst("$0 \t$1Pre;", ctype, vname));
                fClass->addPreCode(Statement(ccs, subst("$0Pre = $1;", vname, exp)));
                fClass->addExecCode(Statement(ccs, subst("$0 = $0Pre;", vname)));
            } else {
                fClass->addExecCode(Statement(ccs, subst("$0 = $1;", vname, exp)));
            }
            fClass->addZone3Post(subst("$0State = $0;", vname));
            return vname;

        case DelayType::kSingleDelay:
            if (inObject) {
                // in a spectral processing : the vector stays in the object (see kMonoDelay)
                fClass->addDeclCode(subst("$0 \t$1[$2]; // Single Delay, in a region", ctype, vname, T(mxd + 1)));
                fClass->addClearCode(subst("for (int j = 0; j < $1; j++) { $0[j] = 0; }", vname, T(mxd + 1)));
                fClass->addExecCode(Statement(ccs, subst("$0[0] = $1;", vname, exp)));
                addStatePost(ccs, subst("$0[1] = $0[0];", vname));
                return subst("$0[0]", vname);
            }
            if (ccs.empty() || fZones) {
                // candidate for the schedule-verified demotion to scalar, in
                // the block of a clock region too (see the peephole at the
                // end of compileMultiSignal)
                fSingleDelayScalarCandidates.push_back(vname);
            }
            fClass->addDeclCode(subst("$0 \t$1State; // Single Delay", ctype, vname));
            fClass->addClearCode(subst("$0State = 0;", vname));
            fClass->addZone2(subst("$0 \t$1[$2];", ctype, vname, T(mxd + 1)));
            fClass->addZone3(subst("$0[1] = $0State;", vname));
            if (gGlobal->optionApplies(global::ScopedOption::kRingPreload) && ccs.empty() && isPureRingAccess(exp, preIx) &&
                fIotaHeadNames.count(preIx)) {
                // Ring-preload prototype (the freeverb family) : the ring
                // LOAD issues at the head of the loop body, where the whole
                // family batches -- the cache misses overlap instead of
                // serializing one per stage -- while the [2]-vector update
                // stays at its original slot as a register move, so every
                // consumer keeps reading exactly the value it read before.
                // The Pre scalar does not count as a touch of the vector for
                // the demotion peephole (word-boundary scan), and the write
                // keeps its "$0[0] = " shape, so the demotion still applies.
                fClass->addZone2(subst("$0 \t$1Pre;", ctype, vname));
                fClass->addPreCode(Statement("", subst("$0Pre = $1;", vname, exp)));
                fClass->addExecCode(Statement("", subst("$0[0] = $0Pre;", vname)));
            } else {
                fClass->addExecCode(Statement(ccs, subst("$0[0] = $1;", vname, exp)));
            }
            addStatePost(ccs, subst("$0[1] = $0[0];", vname));
            fClass->addZone3Post(subst("$0State = $0[1];", vname));
            return subst("$0[0]", vname);

        case DelayType::kCopyDelay:
            fClass->addDeclCode(subst("$0 \t$1State[$2]; // Copy Delay", ctype, vname, T(mxd)));
            fClass->addClearCode(
                subst("for (int j = 0; j < $0; j++) { $1State[j] = 0; }", T(mxd), vname));
            fClass->addZone2(subst("$0 \t$1[$2];", ctype, vname, T(mxd + 1)));
            for (int j = 0; j < mxd; j++) {
                fClass->addZone3(subst("$0[$1] = $0State[$2];", vname, T(j + 1), T(j)));
            }
            fClass->addExecCode(Statement(ccs, subst("$0[0] = $1;", vname, exp)));
            for (int j = 0; j < mxd; j++) {
                // warning ; line stacked in reverse order !!!
                addStatePost(ccs, subst("$0[$1] = $0[$2];", vname, T(j + 1), T(j)));
            }
            for (int j = 0; j < mxd; j++) {
                fClass->addZone3Post(subst("$0State[$1] = $0[$2];", vname, T(j), T(j + 1)));
            }
            return subst("$0[0]", vname);

        case DelayType::kDenseDelay:

            // the window is anchored at Cache + gVecSize and walks one slot
            // down per sample : only valid for count <= gVecSize, so the
            // compute skeleton must chunk (never the flat variant). After a
            // full block it rests on Cache itself, never before the array
            fClass->setBlockBound();
            fClass->addDeclCode(subst("$0 \t$1State[$2]; // Dense Delay", ctype, vname, T(mxd)));
            fClass->addClearCode(
                subst("for (int j = 0; j < $0; j++) { $1State[j] = 0; }", T(mxd), vname));
            fClass->addZone2(
                subst("$0 \t$1Cache[$2+$3+1];", ctype, vname, T(gGlobal->gVecSize), T(mxd)));
            fClass->addZone3(
                subst("$0* \t$1 = $1Cache + $2;", ctype, vname, T(gGlobal->gVecSize)));
            fClass->addZone3(
                subst("for (int j = 0; j < $0; j++) { $1[j+1] = $1State[j]; }", T(mxd), vname));
            fClass->addExecCode(Statement(ccs, subst("$0[0] = $1;", vname, exp)));
            addStatePost(ccs, subst("--$0;", vname));
            fClass->addZone3Post(
                subst("for (int j = 0; j < $0; j++) { $1State[j] = $1[j+1]; }", T(mxd), vname));
            return subst("$0[0]", vname);

        case DelayType::kMaskRingDelay:
        case DelayType::kSelectRingDelay:

            // generate code for a long delay : we use a ring buffer of size N = 2**x > mxd
            int N = pow2limit(mxd + 1);

            // we need an iota index : IOTA, or the count of instants of the clock of the line
            if (ccs.empty()) {
                fMaxIota++;
            }
            // std::cerr << "MaxIota increased" << std::endl;

            // declare and init ; a cache line after each ring : rings of a power of 2 bytes
            // declared one after the other write their cells IOTA&(N-1) at addresses equal
            // modulo 4 KB, all in the same set of the L1 cache
            fClass->addDeclCode(subst("$0 \t$1[$2]; // Ring Delay", ctype, vname, T(N)));
            fClass->addDeclCode(subst("char \t$0Pad[64];", vname));
            fClass->addClearCode(subst("for (int i = 0; i < $1; i++) { $0[i] = 0; }", vname, T(N)));

            // execute (the write index is pure IOTA : always head-safe)
            std::string idx      = subst("$1&$0", T(N - 1), iotaName(ccs));
            std::string cacheidx = generateIotaCache(idx, true);
            fClass->addExecCode(Statement(ccs, subst("$0[$1] = $2;", vname, cacheidx, exp)));
            return subst("$0[$1]", vname, cacheidx);
    }
#endif
}

/**
 * Generate code for a unique IOTA variable increased at each sample
 * and used to index delay buffers.
 */
void ScalarCompiler::ensureIotaCode()
{
    // std::cerr << "ensureIotaCode called " << fMaxIota << std::endl;
    if (fMaxIota >= 0) {
        fClass->addDeclCode("int \tIOTA;");
        fClass->addClearCode(subst("IOTA = $0;", T(fMaxIota)));
        if (fCutOn) {
            // -cut : each loop advances IOTA over the chunk, the second from the same start
            fClass->addZone3("int \tiCutIota = IOTA;");
            for (int k = 0; k < fClass->cutLoopCount(); k++) {
                cutSelect(k);
                fClass->addPostCode(Statement("", "IOTA = faust_wrap_add(IOTA, 1);"));
            }
            cutSelect(0);
            fClass->setCutIota();
        } else {
            fClass->addPostCode(Statement("", "IOTA = faust_wrap_add(IOTA, 1);"));
        }
    }
    // the count of instants of each clock region that has a ring : it advances with the clock
    for (const auto& [guard, name] : fRegionIotas) {
        fClass->addDeclCode(subst("int \t$0;", name));
        fClass->addClearCode(subst("$0 = 0;", name));
        if (fIotasAdvanced.count(name) == 0) {  // (in a loop, a case, it advances at the end of the block)
            fClass->addPostCode(Statement(guard, subst("$0 = faust_wrap_add($0, 1);", name)));
        }
    }
}

/*****************************************************************************
 WAVEFORM
 *****************************************************************************/

/**
 * Generate code for a waveform. The waveform will be declared as a static field.
 * The name of the waveform is returned in vname and its size in size.
 */
void ScalarCompiler::declareWaveform(Tree sig, string& vname, int& size)
{
    // computes C type and unique name for the waveform
    string ctype;
    getTypedNames(getCertifiedSigType(sig), "Wave", ctype, vname);

    tvec values;  // without the clock of the waveform
    isSigWaveform(sig, values);
    size = int(values.size());

    // Converts waveform into a string : "{a,b,c,...}"
    stringstream content;

    char sep = '{';
    for (int i = 0; i < size; i++) {
        content << sep << ppsig(values[i]);
        sep = ',';
    }
    content << '}';

    // Declares the Waveform
    fClass->addDeclCode(subst("static $0 \t$1[$2];", ctype, vname, T(size)));
    fClass->addDeclCode(subst("int \tidx$0;", vname));
    fClass->addInitCode(subst("idx$0 = 0;", vname));
    fClass->getTopParentKlass()->addStaticFields(
        subst("$0 \t$1::$2[$3] = ", ctype, fClass->getFullClassName(), vname, T(size)) +
        content.str() + ";");
}

string ScalarCompiler::generateWaveform(Tree sig)
{
    string vname;
    int    size;

    declareWaveform(sig, vname, size);
    addStatePost(getConditionCode(sig), subst("idx$0 = (idx$0 + 1) % $1;", vname, T(size)));
    return generateCacheCode(sig, subst("$0[idx$0]", vname));
}
