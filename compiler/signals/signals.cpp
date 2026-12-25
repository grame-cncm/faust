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
    22/01/05 : added int cast in select2 and select3 selection signal
*****************************************************************************/

/*
 * THE FACADE: sigXXX / isSigXXX are the exposed signal API, reimplemented over
 * the algebra. Every constructor delegates to the session's initial algebra
 * (sigs::algebra(), a TreeAlgebra) and every destructor to the pattern algebra
 * (sigpattern.hh) -- the depth-1 fragment of which is exactly this idiom. The
 * algebra is the single source of truth for tree shapes; the facade only adds
 * the API's own semantics: the folding casts (sigIntCast/sigFloatCast), the
 * zero-divisor diagnostic of sigRem, and the normalizing constructors of the
 * extended primitives (which fold through the primitive itself).
 */

#include <float.h>
#include <vector>

#include "sigs-state.hh"
#include "ppsig.hh"
#include "signals.hh"
#include "sigpattern.hh"
#include "computeSignals.hh"
#include "sigtreealgebra.hh"
#include "xtended.hh"

using namespace std;

/// The session's initial algebra (rebuilt by initSignalSymbols()).
static const TreeAlgebra& A()
{
    return sigs::algebra();
}

SIGS_API Tree sigWriteReadTable(Tree size, Tree init, Tree widx, Tree wsig, Tree ridx)
{
    /*
     rwtable are parsed as boxPrim5, so do not have a special treatment in eval/propagate. So we do
     here:
     - the size argument is supposed to be known at compile time, it will be simplified in
     'simplify'
     - rwtable is using a fully filled sigWRTbl signal
     */
    // written on the clock of the samples, until the propagation gives its current clock
    Tree clk = clkSamples();
    Tree gen = sigGen(init);
    Tree tbl = sigWRTbl(clk, size, gen, widx, wsig);
    return sigRDTbl(tbl, ridx);
}

SIGS_API Tree sigReadOnlyTable(Tree size, Tree init, Tree ridx)
{
    /*
     rtable are parsed as boxPrim3, so do not have a special treatment in eval/propagate. So we do
     here:
     - the size argument is supposed to be known at compile time, it will be simplified in
     'simplify'
     - rdtable is using a 'degenerated' sigWRTbl signal with NIL 'wi' and 'ws' parameters
     */
    return sigRDTbl(sigWRTbl(size, sigGen(init)), ridx);
}

////////////////////////////////////////////////////////////////////////
/**
 * Signals
 */
///////////////////////////////////////////////////////////////////////

SIGS_API Tree sigRem(Tree x, Tree y)
{
    // API semantics, not construction: a constant zero divisor is diagnosed here
    if (isZero(y)) {
        stringstream error;
        error << "ERROR : % by 0 in " << ppsig(x, MAX_ERROR_SIZE) << " % "
              << ppsig(y, MAX_ERROR_SIZE) << endl;
        tlib::error(error.str());
    }
    return sigBinOp(kRem, x, y);
}

SIGS_API Tree sigInt(int i)
{
    return A().IntNum(i);
}
SIGS_API bool isSigInt(Tree t, int* i)
{
    return isInt(t->node(), i);
}

Tree sigInt64(int64_t i)
{
    return A().Int64Num(i);
}
bool isSigInt64(Tree t, int64_t* i)
{
    return isInt64(t->node(), i);
}

SIGS_API Tree sigReal(double r)
{
    return A().FloatNum(r);
}
SIGS_API bool isSigReal(Tree t, double* r)
{
    return isDouble(t->node(), r);
}

SIGS_API Tree sigInput(int i)
{
    return A().Input(sigInt(i));
}

SIGS_API bool isSigInput(Tree t, int* i)
{
    Tree x = nullptr;
    return pat::Input(pat::var(x)).match(t) && isInt(x->node(), i);
}

Tree sigOutput(int i, Tree t0)
{
    return A().Output(sigInt(i), t0);
}
SIGS_API bool isSigOutput(Tree t, int* i, Tree& t0)
{
    Tree x = nullptr;
    return pat::Output(pat::var(x), pat::var(t0)).match(t) && isInt(x->node(), i);
}

Tree sigDelay0(Tree clk, Tree t0)
{
    Tree zero = sigInt(0);
    return sigDelay(clk, t0, zero);
}

SIGS_API Tree sigDelay1(Tree clk, Tree t0)
{
    return A().Mem(clkOf(clk), t0);
}
SIGS_API bool isSigDelay1(Tree t, Tree& t0)
{
    return pat::Mem(pat::var(t0)).match(t);
}
SIGS_API bool isSigDelay1(Tree t, Tree& clk, Tree& t0)
{
    return pat::Mem(pat::var(clk), pat::var(t0)).match(t);
}

SIGS_API Tree sigDelay(Tree clk, Tree t0, Tree t1)
{
    return A().Delay(clkOf(clk), t0, t1);
}
SIGS_API bool isSigDelay(Tree t, Tree& t0, Tree& t1)
{
    return pat::Delay(pat::var(t0), pat::var(t1)).match(t);
}
SIGS_API bool isSigDelay(Tree t, Tree& clk, Tree& t0, Tree& t1)
{
    return pat::Delay(pat::var(clk), pat::var(t0), pat::var(t1)).match(t);
}

SIGS_API Tree sigUp(Tree clk, Tree y)
{
    if (isClkRoot(clk)) {
        tlib::error("ERROR : the exit of a clock region carries the root clock\n");
    }
    return A().Up(clkOf(clk), y);
}

SIGS_API Tree sigUnbraid(Tree clk, Tree phase, Tree x, int j, int k)
{
    if (isClkRoot(clk) || j < 0 || j >= k) {
        tlib::error("ERROR : the entry of an interleaved circuit has no clock, or no sample of that number\n");
    }
    return A().Unbraid(clkOf(clk), phase, x, j, k);
}

SIGS_API bool isSigUnbraid(Tree s)
{
    return s->node() == Node(sigs::g.SIGUNBRAID);
}

SIGS_API bool isSigUnbraid(Tree s, Tree& clk, Tree& phase, Tree& x, int& j, int& k)
{
    if (!isSigUnbraid(s)) {
        return false;
    }
    clk   = s->branch(0);
    phase = s->branch(1);
    x     = s->branch(2);
    j     = tree2int(s->branch(3));
    k     = tree2int(s->branch(4));
    return true;
}

SIGS_API Tree sigBraid(Tree clk, Tree phase, const tvec& ys)
{
    if (isClkRoot(clk) || ys.empty()) {
        tlib::error("ERROR : the exit of an interleaved circuit has no clock, or no result\n");
    }
    return A().Braid(clkOf(clk), phase, ys);
}

SIGS_API bool isSigBraid(Tree s)
{
    return s->node() == Node(sigs::g.SIGBRAID);
}

SIGS_API bool isSigBraid(Tree s, Tree& clk, Tree& phase, tvec& ys)
{
    if (!isSigBraid(s)) {
        return false;
    }
    clk   = s->branch(0);
    phase = s->branch(1);
    ys.assign(s->branches().begin() + 2, s->branches().end());
    return true;
}

SIGS_API Tree sigOneOf(Tree sel, const tvec& clks, const tvec& ys)
{
    if (clks.size() < 2 || clks.size() != ys.size()) {
        tlib::error("ERROR : a selection of circuits has less than two circuits, or a circuit without a clock\n");
    }
    std::vector<Clock<Tree>> cs;
    cs.reserve(clks.size());
    for (Tree clk : clks) {
        if (isClkRoot(clk)) {
            tlib::error("ERROR : a circuit of a selection carries the root clock\n");
        }
        cs.push_back(clkOf(clk));
    }
    return A().OneOf(sel, cs, ys);
}

SIGS_API bool isSigOneOf(Tree s)
{
    return s->node() == Node(sigs::g.SIGONEOF);
}

SIGS_API bool isSigOneOf(Tree s, Tree& sel, tvec& clks, tvec& ys)
{
    if (!isSigOneOf(s)) {
        return false;
    }
    sel = s->branch(0);
    clks.clear();
    ys.clear();
    for (int k = 1; k < s->arity(); k += 2) {
        clks.push_back(s->branch(k));
        ys.push_back(s->branch(k + 1));
    }
    return true;
}

SIGS_API Tree sigSpecBin(Tree clk, Tree time, Tree x, int n, int r, int d, int b)
{
    if (isClkRoot(clk) || b < 0 || b >= n + 2) {
        tlib::error("ERROR : the entry of a spectral processing has no clock, or no bin of that number\n");
    }
    return A().SpecBin(clkOf(clk), time, x, n, r, d, b);
}

SIGS_API bool isSigSpecBin(Tree s)
{
    return s->node() == Node(sigs::g.SIGSPECBIN);
}

SIGS_API bool isSigSpecBin(Tree s, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d, int& b)
{
    if (!isSigSpecBin(s)) {
        return false;
    }
    clk  = s->branch(0);
    time = s->branch(1);
    x    = s->branch(2);
    n    = tree2int(s->branch(3));
    r    = tree2int(s->branch(4));
    d    = tree2int(s->branch(5));
    b    = tree2int(s->branch(6));
    return true;
}

SIGS_API Tree sigSpecOut(Tree clk, Tree time, int n, int r, int d, const tvec& ys)
{
    if (isClkRoot(clk) || int(ys.size()) != n + 2) {
        tlib::error("ERROR : the exit of a spectral processing has no clock, or not n + 2 bins\n");
    }
    return A().SpecOut(clkOf(clk), time, n, r, d, ys);
}

SIGS_API bool isSigSpecOut(Tree s)
{
    return s->node() == Node(sigs::g.SIGSPECOUT);
}

SIGS_API bool isSigSpecOut(Tree s, Tree& clk, Tree& time, int& n, int& r, int& d, tvec& ys)
{
    if (!isSigSpecOut(s)) {
        return false;
    }
    clk  = s->branch(0);
    time = s->branch(1);
    n    = tree2int(s->branch(2));
    r    = tree2int(s->branch(3));
    d    = tree2int(s->branch(4));
    ys.assign(s->branches().begin() + 5, s->branches().end());
    return true;
}

SIGS_API Tree sigSpecHold(Tree clk, Tree time, Tree x, int n, int r, int d)
{
    if (isClkRoot(clk)) {
        tlib::error("ERROR : a control held by a spectral processing has no clock\n");
    }
    return A().SpecHold(clkOf(clk), time, x, n, r, d);
}

SIGS_API bool isSigSpecHold(Tree s)
{
    return s->node() == Node(sigs::g.SIGSPECHOLD);
}

SIGS_API bool isSigSpecHold(Tree s, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d)
{
    if (!isSigSpecHold(s)) {
        return false;
    }
    clk  = s->branch(0);
    time = s->branch(1);
    x    = s->branch(2);
    n    = tree2int(s->branch(3));
    r    = tree2int(s->branch(4));
    d    = tree2int(s->branch(5));
    return true;
}

SIGS_API Tree sigConvolve(Tree clk, Tree path, int c, int n, int m, double ratio, Tree x)
{
    return A().Convolve(clkOf(clk), path, c, n, m, ratio, x);
}

SIGS_API bool isSigConvolve(Tree s)
{
    return s->node() == Node(sigs::g.SIGCONVOLVE);
}

SIGS_API double sigConvolveRatio(Tree s)
{
    return tree2double(s->branch(6));
}

SIGS_API bool isSigConvolve(Tree s, Tree& path, int& c, int& n, int& m, Tree& x)
{
    Tree clk;
    return isSigConvolve(s, clk, path, c, n, m, x);
}

SIGS_API bool isSigConvolve(Tree s, Tree& clk, Tree& path, int& c, int& n, int& m, Tree& x)
{
    if (!isSigConvolve(s)) {
        return false;
    }
    clk  = s->branch(0);
    path = s->branch(1);
    c    = tree2int(s->branch(2));
    n    = tree2int(s->branch(3));
    m    = tree2int(s->branch(4));
    x    = s->branch(5);
    return true;
}

SIGS_API SpectralLayout spectralLayout(int n, int r, int d)
{
    auto pow2 = [](int v) {
        int p = 1;
        while (p < v) {
            p <<= 1;
        }
        return p;
    };
    SpectralLayout l;
    l.hop       = n / r;
    l.grain     = l.hop < 64 ? l.hop : 64;
    l.dp        = (d / 2) / l.grain * l.grain;
    l.dp        = l.dp < l.hop - l.grain ? l.dp : l.hop - l.grain;
    // an input frame holds its bins until the loop of P ends, h - g instants after P : the frame
    // f + inFrames, which overwrites its buffer from its first sample, starts inFrames h instants
    // after f, so inFrames h >= N + dp + h - g
    l.inFrames  = pow2((n + l.dp + l.hop - l.grain + l.hop - 1) / l.hop);
    l.outFrames = pow2((d - l.dp + n - 1) / l.hop + 1);
    const int f = l.inFrames > l.outFrames ? l.inFrames : l.outFrames;
    l.span      = pow2(f * l.hop);
    return l;
}

SIGS_API bool isSigUp(Tree s)
{
    Tree clk, y;
    return isSigUp(s, clk, y);
}

SIGS_API bool isSigUp(Tree s, Tree& clk, Tree& y)
{
    return isTree(s, sigs::g.SIGUP, clk, y);
}

SIGS_API Tree primDelay1(Tree t)
{
    return sigDelay1(clkSamples(), t);
}

SIGS_API Tree primDelay(Tree t0, Tree t1)
{
    return sigDelay(clkSamples(), t0, t1);
}

SIGS_API Tree primPrefix(Tree t0, Tree t1)
{
    return sigPrefix(clkSamples(), t0, t1);
}

SIGS_API Tree sigClock(Tree t)
{
    Tree clk, x, y;
    if (isSigBraid(t) || isSigUnbraid(t) || isSigConvolve(t)) {
        return t->branch(0);
    }
    if (isSigDelay1(t, clk, x) || isSigDelay(t, clk, x, y) || isSigPrefix(t, clk, x, y) || isSigUp(t, clk, x)) {
        return clk;
    }
    IrmForm form;
    if (isSigIRM(t, clk, x, y) || isCfIrm(t, clk, x, y, form)) {
        return clk;
    }
    if (tvec v; isSigFIR(t, clk, v) || isSigIIR(t, clk, v) || isSigWaveform(t, clk, v)) {
        return clk;
    }
    if (Tree size, gen; isSigWRTbl(t, clk, size, gen, x, y)) {
        return clk;  // nullptr for a read-only table
    }
    return nullptr;
}

Tree sigPrefix(Tree clk, Tree t0, Tree t1)
{
    return A().Prefix(clkOf(clk), t0, t1);
}
SIGS_API bool isSigPrefix(Tree t, Tree& clk, Tree& t0, Tree& t1)
{
    return pat::Prefix(pat::var(clk), pat::var(t0), pat::var(t1)).match(t);
}
SIGS_API bool isSigPrefix(Tree t, Tree& t0, Tree& t1)
{
    return pat::Prefix(pat::var(t0), pat::var(t1)).match(t);
}

// Read only and read write tables

Tree sigRDTbl(Tree tbl, Tree ri)
{
    return A().RDTbl(tbl, ri);
}
SIGS_API bool isSigRDTbl(Tree s, Tree& tbl, Tree& ri)
{
    return pat::RDTbl(pat::var(tbl), pat::var(ri)).match(s);
}

Tree sigWRTbl(Tree size, Tree gen)
{
    return A().Table(size, gen);
}
Tree sigWRTbl(Tree clk, Tree size, Tree gen, Tree wi, Tree ws)
{
    return (wi == ::nil()) ? A().Table(size, gen) : A().WRTbl(clkOf(clk), size, gen, wi, ws);
}
SIGS_API bool isSigWRTbl(Tree u, Tree& clk, Tree& size, Tree& gen, Tree& wi, Tree& ws)
{
    if (pat::WRTbl(pat::var(clk), pat::var(size), pat::var(gen), pat::var(wi), pat::var(ws)).match(u)) {
        return true;
    }
    clk = nullptr;
    return pat::WRTbl(pat::var(size), pat::var(gen), pat::var(wi), pat::var(ws)).match(u);
}
SIGS_API bool isSigWRTbl(Tree u, Tree& size, Tree& gen, Tree& wi, Tree& ws)
{
    Tree clk;
    return isSigWRTbl(u, clk, size, gen, wi, ws);
}

SIGS_API bool isSigWRTbl(Tree u, Tree& size, Tree& gen)
{
    Tree wi = nullptr, ws = nullptr;
    return pat::WRTbl(pat::var(size), pat::var(gen), pat::var(wi), pat::var(ws)).match(u) &&
           (wi == ::nil());
}

// Signal used to generate the initial content of a table

Tree sigGen(Tree s)
{
    return A().Gen(s);
}
SIGS_API bool isSigGen(Tree t, Tree& x)
{
    return pat::Gen(pat::var(x)).match(t);
}
bool isSigGen(Tree t)
{
    return pat::headOnly(Node(sigs::g.SIGGEN)).match(t);
}

// Documentator Tables : special version of tables only for documentation purposes

Tree sigDocConstantTbl(Tree n, Tree sig)
{
    return A().DocConstantTbl(n, sig);
}
SIGS_API bool isSigDocConstantTbl(Tree t, Tree& n, Tree& sig)
{
    return pat::DocConstantTbl(pat::var(n), pat::var(sig)).match(t);
}

Tree sigDocWriteTbl(Tree n, Tree sig, Tree widx, Tree wsig)
{
    return A().DocWriteTbl(n, sig, widx, wsig);
}
SIGS_API bool isSigDocWriteTbl(Tree t, Tree& n, Tree& sig, Tree& widx, Tree& wsig)
{
    return pat::DocWriteTbl(pat::var(n), pat::var(sig), pat::var(widx), pat::var(wsig)).match(t);
}

Tree sigDocAccessTbl(Tree tbl, Tree ridx)
{
    return A().DocAccessTbl(tbl, ridx);
}
SIGS_API bool isSigDocAccessTbl(Tree t, Tree& tbl, Tree& ridx)
{
    return pat::DocAccessTbl(pat::var(tbl), pat::var(ridx)).match(t);
}

// Select on signal among severals

SIGS_API Tree sigSelect2(Tree selector, Tree s1, Tree s2)
{
    return A().Select2(selector, s1, s2);
}
SIGS_API bool isSigSelect2(Tree t, Tree& selector, Tree& s1, Tree& s2)
{
    return pat::Select2(pat::var(selector), pat::var(s1), pat::var(s2)).match(t);
}

// "select3" expressed with "select2"
SIGS_API Tree sigSelect3(Tree selector, Tree s1, Tree s2, Tree s3)
{
    Tree isel = sigIntCast(selector);
    Tree is0  = sigBinOp(kEQ, isel, sigInt(0));
    Tree is1  = sigBinOp(kEQ, isel, sigInt(1));
    Tree rest = sigSelect2(is1, s3, s2);
    return sigSelect2(is0, rest, s1);
}

Tree sigAssertBounds(Tree s1, Tree s2, Tree s3)
{
    return A().AssertBounds(s1, s2, s3);
}

SIGS_API bool isSigAssertBounds(Tree t, Tree& s1, Tree& s2, Tree& s3)
{
    return pat::AssertBounds(pat::var(s1), pat::var(s2), pat::var(s3)).match(t);
}

Tree sigHighest(Tree s)
{
    return A().Highest(s);
}

SIGS_API bool isSigHighest(Tree t, Tree& s)
{
    return pat::Highest(pat::var(s)).match(t);
}

Tree sigLowest(Tree s)
{
    return A().Lowest(s);
}

SIGS_API bool isSigLowest(Tree t, Tree& s)
{
    return pat::Lowest(pat::var(s)).match(t);
}

// Arithmetical operations

SIGS_API Tree sigBinOp(SOperator op, Tree x, Tree y)
{
    return sigBinOp(int(op), x, y);
}

SIGS_API Tree sigBinOp(int op, Tree x, Tree y)
{
    // the algebra is the authority on the shape, one named operation per opcode
    switch (op) {
        case kAdd:
            return A().Add(x, y);
        case kSub:
            return A().Sub(x, y);
        case kMul:
            return A().Mul(x, y);
        case kDiv:
            return A().Div(x, y);
        case kRem:
            return A().Mod(x, y);
        case kLsh:
            return A().Lsh(x, y);
        case kARsh:
            return A().ARsh(x, y);
        case kLRsh:
            return A().LRsh(x, y);
        case kGT:
            return A().Gt(x, y);
        case kLT:
            return A().Lt(x, y);
        case kGE:
            return A().Ge(x, y);
        case kLE:
            return A().Le(x, y);
        case kEQ:
            return A().Eq(x, y);
        case kNE:
            return A().Ne(x, y);
        case kAND:
            return A().And(x, y);
        case kOR:
            return A().Or(x, y);
        case kXOR:
            return A().Xor(x, y);
        default:
            tlib::error("ASSERT : sigBinOp -- unknown operator code\n");
            return nullptr;
    }
}

SIGS_API bool isSigBinOp(Tree s, int* op, Tree& x, Tree& y)
{
    Tree t = nullptr;
    return pat::BinOp(pat::var(t), pat::var(x), pat::var(y)).match(s) && isInt(t->node(), op);
}

// Foreign Functions

Tree sigFFun(Tree ff, Tree largs)
{
    // structural through the transformation driver too (see TransformAlgebra::ffApp)
    return tree(sigs::g.SIGFFUN, ff, largs);
}
SIGS_API bool isSigFFun(Tree s, Tree& ff, Tree& largs)
{
    return pat::FFun(pat::var(ff), pat::var(largs)).match(s);
}

SIGS_API Tree sigFConst(Tree type, Tree name, Tree file)
{
    return A().ForeignConst(tree2int(type), name, file);
}
bool isSigFConst(Tree s)
{
    return pat::FConst(pat::any(), pat::any(), pat::any()).match(s);
}
SIGS_API bool isSigFConst(Tree s, Tree& type, Tree& name, Tree& file)
{
    return pat::FConst(pat::var(type), pat::var(name), pat::var(file)).match(s);
}

SIGS_API Tree sigFVar(Tree type, Tree name, Tree file)
{
    return A().ForeignVar(tree2int(type), name, file);
}
bool isSigFVar(Tree s)
{
    return pat::FVar(pat::any(), pat::any(), pat::any()).match(s);
}
SIGS_API bool isSigFVar(Tree s, Tree& type, Tree& name, Tree& file)
{
    return pat::FVar(pat::var(type), pat::var(name), pat::var(file)).match(s);
}

// Projection is now a tlib primitive (proj/isProj, see tree.hh) : it is intrinsic to
// n-ary recursion and belongs with rec/ref. These keep the signal-facing names and the
// int* signature so the dozens of call sites are untouched ; they just forward to tlib.
// (The int& overload picked below is tlib's -- the int* one is this very function.)

Tree sigProj(int i, Tree rgroup)
{
    return proj(i, rgroup);
}
SIGS_API bool isProj(Tree t, int* i, Tree& rgroup)
{
    return isProj(t, *i, rgroup);
}

// Int, Bitcast and Float casting

SIGS_API Tree sigIntCast(Tree t)
{
    // API semantics: this constructor FOLDS numeric arguments (the initial
    // algebra's IntCast, by contrast, builds exactly what is asked)
    Node   n = t->node();
    int    i;
    double x;

    if (isInt(n, &i)) {
        return t;
    }
    if (isDouble(n, &x)) {
        return sigInt(int(x));
    }

    return A().IntCast(t);
}

Tree sigBitCast(Tree t)
{
    return A().BitCast(t);
}

SIGS_API Tree sigFloatCast(Tree t)
{
    // API semantics: folding constructor (see sigIntCast)
    Node   n = t->node();
    int    i;
    double x;

    if (isInt(n, &i)) {
        return sigReal(double(i));
    }
    if (isDouble(n, &x)) {
        return t;
    }

    return A().FloatCast(t);
}

bool isSigIntCast(Tree t)
{
    return pat::IntCast(pat::any()).match(t);
}
SIGS_API bool isSigIntCast(Tree t, Tree& x)
{
    return pat::IntCast(pat::var(x)).match(t);
}

bool isSigBitCast(Tree t)
{
    return pat::BitCast(pat::any()).match(t);
}
bool isSigBitCast(Tree t, Tree& x)
{
    return pat::BitCast(pat::var(x)).match(t);
}

bool isSigFloatCast(Tree t)
{
    return pat::FloatCast(pat::any()).match(t);
}
SIGS_API bool isSigFloatCast(Tree t, Tree& x)
{
    return pat::FloatCast(pat::var(x)).match(t);
}

// Emulation of all fonctions

SIGS_API Tree sigAdd(Tree x, Tree y)
{
    return sigBinOp(kAdd, x, y);
}
SIGS_API Tree sigSub(Tree x, Tree y)
{
    return sigBinOp(kSub, x, y);
}
SIGS_API Tree sigMul(Tree x, Tree y)
{
    return sigBinOp(kMul, x, y);
}
SIGS_API Tree sigDiv(Tree x, Tree y)
{
    return sigBinOp(kDiv, x, y);
}

SIGS_API Tree sigAND(Tree x, Tree y)
{
    return sigBinOp(kAND, x, y);
}
SIGS_API Tree sigOR(Tree x, Tree y)
{
    return sigBinOp(kOR, x, y);
}
SIGS_API Tree sigXOR(Tree x, Tree y)
{
    return sigBinOp(kXOR, x, y);
}

SIGS_API Tree sigLeftShift(Tree x, Tree y)
{
    return sigBinOp(kLsh, x, y);
}
SIGS_API Tree sigARightShift(Tree x, Tree y)
{
    return sigBinOp(kARsh, x, y);
}
SIGS_API Tree sigLRightShift(Tree x, Tree y)
{
    return sigBinOp(kLRsh, x, y);
}

SIGS_API Tree sigGT(Tree x, Tree y)
{
    return sigBinOp(kGT, x, y);
}
SIGS_API Tree sigLT(Tree x, Tree y)
{
    return sigBinOp(kLT, x, y);
}
SIGS_API Tree sigGE(Tree x, Tree y)
{
    return sigBinOp(kGE, x, y);
}
SIGS_API Tree sigLE(Tree x, Tree y)
{
    return sigBinOp(kLE, x, y);
}
SIGS_API Tree sigEQ(Tree x, Tree y)
{
    return sigBinOp(kEQ, x, y);
}
SIGS_API Tree sigNE(Tree x, Tree y)
{
    return sigBinOp(kNE, x, y);
}

/*****************************************************************************
                             User Interface Elements
*****************************************************************************/

SIGS_API Tree sigButton(Tree lbl)
{
    return A().Button(lbl);
}
bool isSigButton(Tree s)
{
    return pat::Button(pat::any()).match(s);
}
SIGS_API bool isSigButton(Tree s, Tree& lbl)
{
    return pat::Button(pat::var(lbl)).match(s);
}

SIGS_API Tree sigCheckbox(Tree lbl)
{
    return A().Checkbox(lbl);
}
bool isSigCheckbox(Tree s)
{
    return pat::Checkbox(pat::any()).match(s);
}
SIGS_API bool isSigCheckbox(Tree s, Tree& lbl)
{
    return pat::Checkbox(pat::var(lbl)).match(s);
}

SIGS_API Tree sigWaveform(Tree clk, const tvec& wf)
{
    return A().Waveform(clkOf(clk), std::vector<Tree>(wf.begin(), wf.end()));
}
SIGS_API bool isSigWaveform(Tree s, tvec& values)
{
    Tree clk;
    return isSigWaveform(s, clk, values);
}
SIGS_API bool isSigWaveform(Tree s, Tree& clk, tvec& values)
{
    if (!isSigWaveform(s)) {
        return false;
    }
    const tvec& b = s->branches();
    clk           = b[0];
    values.assign(b.begin() + 1, b.end());
    return true;
}
SIGS_API bool isSigWaveform(Tree s)
{
    return pat::Waveform().match(s);
}

SIGS_API Tree sigHSlider(Tree lbl, Tree init, Tree min, Tree max, Tree step)
{
    return A().HSlider(lbl, init, min, max, step);
}
bool isSigHSlider(Tree s)
{
    return pat::HSlider(pat::any(), pat::any(), pat::any(), pat::any(), pat::any()).match(s);
}

SIGS_API bool isSigHSlider(Tree s, Tree& lbl, Tree& init, Tree& min, Tree& max, Tree& step)
{
    return pat::HSlider(pat::var(lbl), pat::var(init), pat::var(min), pat::var(max),
                        pat::var(step))
        .match(s);
}

SIGS_API Tree sigVSlider(Tree lbl, Tree init, Tree min, Tree max, Tree step)
{
    return A().VSlider(lbl, init, min, max, step);
}
bool isSigVSlider(Tree s)
{
    return pat::VSlider(pat::any(), pat::any(), pat::any(), pat::any(), pat::any()).match(s);
}

SIGS_API bool isSigVSlider(Tree s, Tree& lbl, Tree& init, Tree& min, Tree& max, Tree& step)
{
    return pat::VSlider(pat::var(lbl), pat::var(init), pat::var(min), pat::var(max),
                        pat::var(step))
        .match(s);
}

SIGS_API Tree sigNumEntry(Tree lbl, Tree init, Tree min, Tree max, Tree step)
{
    return A().NumEntry(lbl, init, min, max, step);
}
bool isSigNumEntry(Tree s)
{
    return pat::NumEntry(pat::any(), pat::any(), pat::any(), pat::any(), pat::any()).match(s);
}

SIGS_API bool isSigNumEntry(Tree s, Tree& lbl, Tree& init, Tree& min, Tree& max, Tree& step)
{
    return pat::NumEntry(pat::var(lbl), pat::var(init), pat::var(min), pat::var(max),
                         pat::var(step))
        .match(s);
}

// Output elements

SIGS_API Tree sigHBargraph(Tree lbl, Tree min, Tree max, Tree x)
{
    return A().HBargraph(lbl, min, max, x);
}
bool isSigHBargraph(Tree s)
{
    return pat::HBargraph(pat::any(), pat::any(), pat::any(), pat::any()).match(s);
}
SIGS_API bool isSigHBargraph(Tree s, Tree& lbl, Tree& min, Tree& max, Tree& x)
{
    return pat::HBargraph(pat::var(lbl), pat::var(min), pat::var(max), pat::var(x)).match(s);
}

SIGS_API Tree sigVBargraph(Tree lbl, Tree min, Tree max, Tree x)
{
    return A().VBargraph(lbl, min, max, x);
}
bool isSigVBargraph(Tree s)
{
    return pat::VBargraph(pat::any(), pat::any(), pat::any(), pat::any()).match(s);
}
SIGS_API bool isSigVBargraph(Tree s, Tree& lbl, Tree& min, Tree& max, Tree& x)
{
    return pat::VBargraph(pat::var(lbl), pat::var(min), pat::var(max), pat::var(x)).match(s);
}

bool isUIInputItem(Tree sig)
{
    Tree label, c, x, y, z;
    if (isSigButton(sig, label)) {
        return true;
    }
    if (isSigCheckbox(sig, label)) {
        return true;
    }
    if (isSigVSlider(sig, label, c, x, y, z)) {
        return true;
    }
    if (isSigHSlider(sig, label, c, x, y, z)) {
        return true;
    }
    if (isSigNumEntry(sig, label, c, x, y, z)) {
        return true;
    }
    if (isSigSoundfile(sig, label)) {
        return true;
    }
    return false;
}

bool isUIOutputItem(Tree sig)
{
    Tree label, x, y, z;
    if (isSigVBargraph(sig, label, x, y, z)) {
        return true;
    }
    if (isSigHBargraph(sig, label, x, y, z)) {
        return true;
    }
    return false;
}

Tree sigAttach(Tree t0, Tree t1)
{
    return A().Attach(t0, t1);
}
SIGS_API bool isSigAttach(Tree t, Tree& t0, Tree& t1)
{
    return pat::Attach(pat::var(t0), pat::var(t1)).match(t);
}

Tree sigEnable(Tree t0, Tree t1)
{
    return A().Enable(t0, t1);
}
SIGS_API bool isSigEnable(Tree t, Tree& t0, Tree& t1)
{
    return pat::Enable(pat::var(t0), pat::var(t1)).match(t);
}

Tree sigControl(Tree t0, Tree t1)
{
    return A().Control(t0, t1);
}
SIGS_API bool isSigControl(Tree t, Tree& t0, Tree& t1)
{
    return pat::Control(pat::var(t0), pat::var(t1)).match(t);
}

// Extended math functions : NORMALIZING constructors, folding through the
// primitive itself (computeSigOutput). This is API semantics -- the initial
// algebra's per-operation methods build the raw nodes instead.

static Tree sigExtended1(Tree sig, Tree x)
{
    tvec args;
    args.push_back(x);
    return ((xtended*)getUserData(sig))->computeSigOutput(args);
}

static Tree sigExtended2(Tree sig, Tree x, Tree y)
{
    tvec args;
    args.push_back(x);
    args.push_back(y);
    return ((xtended*)getUserData(sig))->computeSigOutput(args);
}

SIGS_API Tree sigAbs(Tree x)
{
    return sigExtended1(sigs::g.gAbsPrim->box(), x);
}

SIGS_API Tree sigAcos(Tree x)
{
    return sigExtended1(sigs::g.gAcosPrim->box(), x);
}

SIGS_API Tree sigTan(Tree x)
{
    return sigExtended1(sigs::g.gTanPrim->box(), x);
}

SIGS_API Tree sigSqrt(Tree x)
{
    return sigExtended1(sigs::g.gSqrtPrim->box(), x);
}

SIGS_API Tree sigSin(Tree x)
{
    return sigExtended1(sigs::g.gSinPrim->box(), x);
}

SIGS_API Tree sigRint(Tree x)
{
    return sigExtended1(sigs::g.gRintPrim->box(), x);
}

SIGS_API Tree sigRemainder(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gRemainderPrim->box(), x, y);
}

SIGS_API Tree sigPow(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gPowPrim->box(), x, y);
}

SIGS_API Tree sigMin(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gMinPrim->box(), x, y);
}

SIGS_API Tree sigMax(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gMaxPrim->box(), x, y);
}

SIGS_API Tree sigLog(Tree x)
{
    return sigExtended1(sigs::g.gLogPrim->box(), x);
}

SIGS_API Tree sigLog10(Tree x)
{
    return sigExtended1(sigs::g.gLog10Prim->box(), x);
}

SIGS_API Tree sigFmod(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gFmodPrim->box(), x, y);
}

SIGS_API Tree sigFloor(Tree x)
{
    return sigExtended1(sigs::g.gFloorPrim->box(), x);
}

SIGS_API Tree sigExp(Tree x)
{
    return sigExtended1(sigs::g.gExpPrim->box(), x);
}

SIGS_API Tree sigExp10(Tree x)
{
    return sigExtended1(sigs::g.gExp10Prim->box(), x);
}

SIGS_API Tree sigCos(Tree x)
{
    return sigExtended1(sigs::g.gCosPrim->box(), x);
}

SIGS_API Tree sigCeil(Tree x)
{
    return sigExtended1(sigs::g.gCeilPrim->box(), x);
}

SIGS_API Tree sigAtan(Tree x)
{
    return sigExtended1(sigs::g.gAtanPrim->box(), x);
}

SIGS_API Tree sigAtan2(Tree x, Tree y)
{
    return sigExtended2(sigs::g.gAtan2Prim->box(), x, y);
}

SIGS_API Tree sigAsin(Tree x)
{
    return sigExtended1(sigs::g.gAsinPrim->box(), x);
}

bool sameMagnitude(Tree a, Tree b)
{
    return sameMagnitude(a->node(), b->node());
}

Tree addNums(Tree a, Tree b)
{
    Tree r = tree(addNode(a->node(), b->node()));
    // cerr.flags(ios::showpoint); cerr << "addNums " << *a << "+" << *b << " -> " << *r << endl;
    return r;
}

Tree subNums(Tree a, Tree b)
{
    Tree r = tree(subNode(a->node(), b->node()));
    // cerr.flags(ios::showpoint); cerr << "subNums " << *a << "-" << *b << " -> " << *r << endl;
    return r;
}

Tree mulNums(Tree a, Tree b)
{
    Tree r = tree(mulNode(a->node(), b->node()));
    // cerr.flags(ios::showpoint); cerr << "mulNums " << *a << "*" << *b << " -> " << *r << endl;
    return r;
}

// Tree divNums(Tree a, Tree b)
//{
//	Tree r = tree(divNode(a->node(),b->node()));
//	//cerr.flags(ios::showpoint); cerr << "divNums " << *a << "/" << *b << " -> " << *r << endl;
//	return r;
//}

Tree divExtendedNums(Tree a, Tree b)
{
    // cerr.flags(ios::showpoint); cerr << "divExtendeNums " << *a << "/" << *b << " -> " << endl;
    Tree r = tree(divExtendedNode(a->node(), b->node()));
    // cerr.flags(ios::showpoint); cerr << "divExtendeNums " << *a << "/" << *b << " -> " << *r <<
    // endl;
    return r;
}

Tree minusNum(Tree a)
{
    Tree r = tree(minusNode(a->node()));
    // cerr.flags(ios::showpoint); cerr << "minusNum " << *a << " -> " << *r << endl;
    return r;
}

Tree inverseNum(Tree a)
{
    Tree r = tree(inverseNode(a->node()));
    // cerr.flags(ios::showpoint); cerr << "inverseNum " << *a << " -> " << *r << endl;
    return r;
}

bool isSigAdd(Tree a, Tree& x, Tree& y)
{
    return pat::Add(pat::var(x), pat::var(y)).match(a);
}

bool isSigMul(Tree a, Tree& x, Tree& y)
{
    return pat::Mul(pat::var(x), pat::var(y)).match(a);
}

bool isSigSub(Tree a, Tree& x, Tree& y)
{
    return pat::Sub(pat::var(x), pat::var(y)).match(a);
}

bool isSigDiv(Tree a, Tree& x, Tree& y)
{
    return pat::Div(pat::var(x), pat::var(y)).match(a);
}

/*****************************************************************************
                             Soundfiles
*****************************************************************************/
/*
 A boxSoundfile(label,c) has 2 inputs and c+3 outputs:
 0   sigSoundfileLength(label, part):  the number of frames of the soundfile part (NK)
 1   sigSoundfileRate(label, part): the sampling rate encoded in the file (NK)
 2   sigSoundfileBuffer(label, c, part, ridx): the cth channel content (RK or RS)
*/
SIGS_API Tree sigSoundfile(Tree label)
{
    return A().SoundFile(label);
}
SIGS_API Tree sigSoundfileLength(Tree sf, Tree part)
{
    return A().SoundFileLength(sf, part);
}
SIGS_API Tree sigSoundfileRate(Tree sf, Tree part)
{
    return A().SoundFileRate(sf, part);
}
SIGS_API Tree sigSoundfileBuffer(Tree sf, Tree chan, Tree part, Tree ridx)
{
    return A().SoundFileBuffer(sf, chan, part, ridx);
}

SIGS_API bool isSigSoundfile(Tree s, Tree& label)
{
    return pat::SoundFile(pat::var(label)).match(s);
}
SIGS_API bool isSigSoundfileLength(Tree s, Tree& sf, Tree& part)
{
    return pat::SoundFileLength(pat::var(sf), pat::var(part)).match(s);
}
SIGS_API bool isSigSoundfileRate(Tree s, Tree& sf, Tree& part)
{
    return pat::SoundFileRate(pat::var(sf), pat::var(part)).match(s);
}
SIGS_API bool isSigSoundfileBuffer(Tree s, Tree& sf, Tree& chan, Tree& part, Tree& ridx)
{
    return pat::SoundFileBuffer(pat::var(sf), pat::var(chan), pat::var(part), pat::var(ridx))
        .match(s);
}

// for FPGA Retiming

SIGS_API Tree sigRegister(int n, Tree s)
{
    return A().Register(n, s);
}

SIGS_API bool isSigRegister(Tree s, int* n, Tree& x)
{
    Tree y = nullptr;
    return pat::Register(pat::var(y), pat::var(x)).match(s) && isInt(y->node(), n);
}


/**
 * Test if exp is very simple that is it
 * can't be considered a real component
 * @param exp the signal we want to test
 * @return true if it a very simple signal
 */
bool verySimple(Tree exp)
{
    int    i;
    double r;
    Tree   type, name, file;

    return isSigInt(exp, &i) || isSigReal(exp, &r) || isSigInput(exp, &i) ||
           isSigFConst(exp, type, name, file);
}

/*****************************************************************************
 *                          sigList2vectInt
 *****************************************************************************/
/**
 * Convert a list of signals (representing numbers) into a vector of ints
 * the result is true if the conversion was possible.
 */
bool sigList2vecInt(Tree ls, vector<int>& v)
{
    int    i;
    double x;

    while (!isNil(ls)) {
        Tree s = hd(ls);
        ls     = tl(ls);
        if (isSigInt(s, &i)) {
            v.push_back(i);
        } else if (isSigReal(s, &x)) {
            v.push_back(int(x));
        } else {
            return false;
        }
    }
    return true;
}

/**
 * Convert an stl vector of signals into a tree list of signals
 */
Tree listConvert(const siglist& a)
{
    int  n = (int)a.size();
    Tree t = ::nil();

    while (n--) {
        t = cons(a[n], t);
    }
    return t;
}

/*
 * Convert a Tree in stl vector of signals
 */
siglist treeConvert(Tree t)
{
    siglist res;
    while (!isNil(t)) {
        res.push_back(hd(t));
        t = tl(t);
    }
    return res;
}

/*****************************************************************************
                             FIR and IIR
*****************************************************************************/

// FIR

SIGS_API Tree sigFIR(Tree clk, const tvec& sigcoefs)
{
    // Construction invariant : a FIR with real taps (delays) is audio rate
    // by its local mask whatever its source -- FIR[1, 0, 1] is 1@1. The
    // one-coefficient form FIR[x, c0] is a plain product with no mask : it
    // is only truthful when x itself is audio rate, which the reveal rules
    // guarantee and this assert makes contractual.
    if (!(sigcoefs.size() > 2 || (sigcoefs.size() == 2 && sigs::isAudioRate(sigcoefs[0])))) {
        tlib::error("ERROR : sigFIR needs a signal and at least one coefficient, and a signal "
                    "at audio rate when there is only one coefficient\n");
    }
    tvec branches{clk};
    branches.insert(branches.end(), sigcoefs.begin(), sigcoefs.end());
    return tree(sigs::g.SIGFIR, branches);
}

SIGS_API bool isSigFIR(Tree s)
{
    return isTree(s, sigs::g.SIGFIR);
}

// temp(x) : a staging barrier -- semantically the identity, compiled by
// materializing x into a named temporary (see placeTemps.cpp for the
// placement policy). Two temp(x) of the same x are the same hash-consed
// node : one variable, several reads.
SIGS_API Tree sigTemp(Tree x)
{
    return tree(sigs::g.SIGTEMP, x);
}

SIGS_API bool isSigTemp(Tree s, Tree& x)
{
    return isTree(s, sigs::g.SIGTEMP, x);
}

SIGS_API bool isSigTemp(Tree s)
{
    return isTree(s, sigs::g.SIGTEMP);
}

SIGS_API bool isSigFIR(Tree s, Tree c0)
{
    return isTree(s, sigs::g.SIGFIR) && (s->branch(1) == c0);
}

SIGS_API bool isSigFIR(Tree s, tvec& sigcoefs)
{
    Tree clk;
    return isSigFIR(s, clk, sigcoefs);
}

SIGS_API bool isSigFIR(Tree s, Tree& clk, tvec& sigcoefs)
{
    if (isTree(s, sigs::g.SIGFIR)) {
        const tvec& b = s->branches();
        clk           = b[0];
        sigcoefs.assign(b.begin() + 1, b.end());
        return true;
    } else {
        return false;
    }
}

// IIR

SIGS_API Tree sigIIR(Tree clk, const tvec& sigcoefs)
{
    // IIR[X, C1..Cn] : y = X + C1 y' + ... + Cn y@n
    if (sigcoefs.size() < 2) {
        tlib::error("ERROR : sigIIR needs a signal and at least one coefficient\n");
    }
    tvec branches{clk};
    branches.insert(branches.end(), sigcoefs.begin(), sigcoefs.end());
    return tree(sigs::g.SIGIIR, branches);
}

SIGS_API bool isSigIIR(Tree s)
{
    return isTree(s, sigs::g.SIGIIR);
}

SIGS_API bool isSigIIR(Tree s, Tree c0)
{
    return isTree(s, sigs::g.SIGIIR) && (s->branch(1) == c0);
}

SIGS_API bool isSigIIR(Tree s, tvec& sigcoefs)
{
    Tree clk;
    return isSigIIR(s, clk, sigcoefs);
}

SIGS_API bool isSigIIR(Tree s, Tree& clk, tvec& sigcoefs)
{
    if (isTree(s, sigs::g.SIGIIR)) {
        const tvec& b = s->branches();
        clk           = b[0];
        sigcoefs.assign(b.begin() + 1, b.end());
        return true;
    } else {
        return false;
    }
}

// SUM

SIGS_API Tree sigSum(const tvec& sigsubs)
{
    return tree(sigs::g.SIGSUM, sigsubs);
}

SIGS_API bool isSigSum(Tree s)
{
    return isTree(s, sigs::g.SIGSUM);
}

SIGS_API bool isSigSum(Tree s, tvec& sigsubs)
{
    if (isTree(s, sigs::g.SIGSUM)) {
        sigsubs = s->branches();
        return true;
    } else {
        return false;
    }
}

// PROD : ((f0 * f1) * ...) * fn

SIGS_API Tree sigProd(const tvec& sigsubs)
{
    return tree(sigs::g.SIGPROD, sigsubs);
}

SIGS_API bool isSigProd(Tree s)
{
    return isTree(s, sigs::g.SIGPROD);
}

SIGS_API bool isSigProd(Tree s, tvec& sigsubs)
{
    if (isTree(s, sigs::g.SIGPROD)) {
        sigsubs = s->branches();
        return true;
    } else {
        return false;
    }
}

// The compound operations : frac(x) = x - floor(x), cfrac(x) = x - rint(x),
// mix(c, a, b) = (1 - c) * a + c * b, tpt(x) = x / (x + 1). Each one is an operation of
// FaustAlgebra, written once so that an analysis sees its repeated operand once ; the
// node's children are its arguments.
SIGS_API Tree sigFrac(Tree x)
{
    return tree(sigs::g.SIGFRAC, x);
}

SIGS_API bool isSigFrac(Tree s, Tree& x)
{
    return isTree(s, sigs::g.SIGFRAC, x);
}

SIGS_API Tree sigCfrac(Tree x)
{
    return tree(sigs::g.SIGCFRAC, x);
}

SIGS_API bool isSigCfrac(Tree s, Tree& x)
{
    return isTree(s, sigs::g.SIGCFRAC, x);
}

SIGS_API Tree sigMix(Tree c, Tree a, Tree b)
{
    return tree(sigs::g.SIGMIX, c, a, b);
}

SIGS_API bool isSigMix(Tree s, Tree& c, Tree& a, Tree& b)
{
    return isTree(s, sigs::g.SIGMIX, c, a, b);
}

// IRM(x; c) = y, y = mix(c, x, y@1)
SIGS_API Tree sigIRM(Tree clk, Tree x, Tree c)
{
    return tree(sigs::g.SIGIRM, clk, x, c);
}

SIGS_API bool isSigIRM(Tree s)
{
    return isTree(s, sigs::g.SIGIRM);
}

SIGS_API bool isSigIRM(Tree s, Tree& x, Tree& c)
{
    Tree clk;
    return isTree(s, sigs::g.SIGIRM, clk, x, c);
}

SIGS_API bool isSigIRM(Tree s, Tree& clk, Tree& x, Tree& c)
{
    return isTree(s, sigs::g.SIGIRM, clk, x, c);
}

// Bpf(x; t; r) : the children x, t1..tn, r0..rn
SIGS_API Tree sigBpf(Tree x, const tvec& t, const tvec& r)
{
    // isSigBpf splits the children by their number : n thresholds, n + 1 regions
    if (r.size() != t.size() + 1) {
        tlib::error("ERROR : sigBpf needs one region more than thresholds (" +
                    std::to_string(t.size()) + " thresholds, " + std::to_string(r.size()) +
                    " regions)\n");
    }
    tvec b{x};
    b.insert(b.end(), t.begin(), t.end());
    b.insert(b.end(), r.begin(), r.end());
    return tree(sigs::g.SIGBPF, b);
}

SIGS_API bool isSigBpf(Tree s)
{
    return isTree(s, sigs::g.SIGBPF);
}

SIGS_API bool isSigBpf(Tree s, Tree& x, tvec& t, tvec& r)
{
    if (!isTree(s, sigs::g.SIGBPF)) return false;
    const int n = (s->arity() - 2) / 2;
    x           = s->branch(0);
    t.assign(s->branches().begin() + 1, s->branches().begin() + 1 + n);
    r.assign(s->branches().begin() + 1 + n, s->branches().end());
    return true;
}

// phase(x, p) = (x % p) / p
SIGS_API Tree sigPhase(Tree x, Tree p)
{
    return tree(sigs::g.SIGPHASE, x, p);
}

SIGS_API bool isSigPhase(Tree s, Tree& x, Tree& p)
{
    return isTree(s, sigs::g.SIGPHASE, x, p);
}

SIGS_API Tree sigNeg(Tree x)
{
    return tree(sigs::g.SIGNEG, x);
}

SIGS_API bool isSigNeg(Tree s, Tree& x)
{
    return isTree(s, sigs::g.SIGNEG, x);
}

SIGS_API Tree sigTpt(Tree x)
{
    return tree(sigs::g.SIGTPT, x);
}

SIGS_API bool isSigTpt(Tree s, Tree& x)
{
    return isTree(s, sigs::g.SIGTPT, x);
}
