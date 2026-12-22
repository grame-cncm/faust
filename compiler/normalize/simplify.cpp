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

#include <stdio.h>
#include <cmath>
#include <climits>
#include <map>
#include <sstream>

#include "aterm.hh"
#include "compatibility.hh"
#include "exception.hh"
#include "global.hh"
#include "list.hh"
#include "mterm.hh"
#include "normalize.hh"
#include "num.hh"
#include "ppsig.hh"
#include "recursivness.hh"
#include "signals.hh"
#include "sigpattern.hh"
#include "sigtransform.hh"
#include "sigprint.hh"
#include "sigtype.hh"
#include "sigtyperules.hh"
#include "simplify.hh"
#include "xtended.hh"

using namespace std;

#undef TRACE

// declarations

static Tree simplification(Tree sig);

// The bound of x that holds for all time : its certified bound when that bound does not move
// past the analysis horizon, the limit of its nature otherwise, with a warning.
static double foreverBound(Tree x, bool upper)
{
    Type     t     = getCertifiedSigType(x);
    interval i     = t->getInterval();
    // a signal that may be NaN, or come from an undefined operation, has no bound to fold
    if (i.mayBeInvalid()) {
        std::stringstream error;
        error << "ERROR : " << (upper ? "highest" : "lowest")
              << " of a signal that may be invalid (NaN or an undefined operation) : "
              << ppsig(x, MAX_ERROR_SIZE) << std::endl;
        throw faustexception(error.str());
    }
    bool     moves = upper ? i.hiMoves() : i.loMoves();
    if (!moves) {
        return upper ? i.hi() : i.lo();
    }
    std::stringstream warning;
    warning << "WARNING : " << (upper ? "highest" : "lowest") << " of a signal whose "
            << (upper ? "upper" : "lower")
            << " bound holds over the analysis horizon only is the limit of its type ; bound it "
               "with min/max to get a useful value : "
            << ppsig(x, MAX_ERROR_SIZE) << std::endl;
    gWarningMessages.push_back(warning.str());
    if (t->nature() == kInt) {
        return upper ? double(INT_MAX) : double(INT_MIN);
    }
    return upper ? HUGE_VAL : -HUGE_VAL;
}

static Tree traced_simplification(Tree sig)
{
    faustassert(sig);
#ifdef TRACE
    cerr << ++gGlobal->TABBER << "Start simplification of : " << ppsig(sig, MAX_ERROR_SIZE) << endl;
    /*
    fprintf(stderr, "\nStart simplification of : ");
    printSignal(sig, stderr);
    fprintf(stderr, "\n");
    */
#endif
    Tree r = simplification(sig);
    faustassert(r != nullptr);
#ifdef TRACE
    cerr << --gGlobal->TABBER << "Simplification of : " << ppsig(sig, MAX_ERROR_SIZE)
         << " Returns : " << ppsig(r, MAX_ERROR_SIZE) << endl;
    /*
    fprintf(stderr, "Simplification of : ");
    printSignal(sig, stderr);
    fprintf(stderr, " -> ");
    printSignal(r, stderr);
    fprintf(stderr, "\n");
    */
#endif
    return r;
}

namespace {

// Simplify as a transformation: the driver walks the DAG (fresh variable per
// recursive group, memo local to the call), the algebra applies the rule cascade
// to every rebuilt signal node. Extended primitives fold through the primitive
// itself, on the already-simplified children.
class SimplifyAlgebra final : public TransformAlgebra {
   public:
    XSig combine(Tree orig, const std::vector<XSig>& c,
                 FixPointEvaluator<XSig>& ev) const override
    {
        XSig r = TransformAlgebra::combine(orig, c, ev);
        return o(traced_simplification(r.out));
    }

    XSig xtdApp(Tree, xtended* p, const std::vector<XSig>& c) const override
    {
        std::vector<Tree> args;
        args.reserve(c.size());
        for (const XSig& v : c) {
            args.push_back(v.out);
        }
        // to avoid negative power to further normalization
        Tree r = p->computeSigOutput(args);
        return o(p != gGlobal->gPowPrim ? r : normalizeAddTerm(r));
    }
};

}  // namespace

Tree simplify(Tree sig)
{
    SimplifyAlgebra A;
    return signalTransform(sig, A, gGlobal->gSimplifiedMemo);
}

namespace {

// a product, a quotient, or a power of an integer exponent : a monomial
static bool isMonomial(Tree t)
{
    int  op, n;
    Tree x, y;
    tvec fs;
    if (isSigBinOp(t, &op, x, y)) {
        return op == kMul || op == kDiv;
    }
    if (isSigProd(t, fs)) {
        return true;
    }
    return sigXtendedData(t) == gGlobal->gPowPrim && isSigInt(t->branch(1), &n);
}

// t, a product, holds a division at its multiplicative level
static bool holdsDivision(Tree t)
{
    int  op;
    Tree x, y;
    tvec fs;
    if (isSigBinOp(t, &op, x, y) && op == kDiv) {
        return true;
    }
    if (isSigBinOp(t, &op, x, y) && op == kMul) {
        return holdsDivision(x) || holdsDivision(y);
    }
    if (isSigProd(t, fs)) {
        for (Tree f : fs) {
            if (holdsDivision(f)) return true;
        }
        return false;
    }
    return isSigNeg(t, x) && holdsDivision(x);
}

// The monomial of t, when the multiplicative algebra changes it : a factor cancels (x/x is
// 1, (n*4)/(n*2) is 2), or a division disappears into an integer coefficient (n*4/2 is
// 2*n). Otherwise t is left as it is, to the normal form. The monomial is written
// coefficient first, then factor by factor :
// a real coefficient makes the whole product real, and no product of integer factors is
// created that the program did not write ((k*r)*(k*r) is not k^2 * r^2, an integer square
// that would wrap). A real coefficient 1.0 keeps the nature of its literal : (n*1.0)/n is
// 1.0.
static Tree monomialForm(Tree t)
{
    mterm m(t);
    bool  cancelled = false, negative = false;
    for (const auto& p : m.factors()) {
        // a constant factor that is not a number yet (float(2), a sum of numbers) is folded
        // by the normal form, which writes it into the coefficient
        if (p.second != 0 && sigs::sigOrder(p.first) == 0) {
            return t;
        }
        cancelled = cancelled || p.second == 0;
        negative  = negative || p.second < 0;
    }
    // a division that disappears into an integer coefficient changes the nature (n*4/2 is
    // 2*n, an integer) ; into a real one (x/180 is 0.0056*x) it changes nothing
    Tree k = m.coefficient();
    int  integer;
    if (!cancelled && (negative || !isSigInt(k, &integer) || !holdsDivision(t))) {
        return t;
    }
    if (isZero(k)) {
        return k;
    }
    std::vector<Tree> num, den;
    for (const auto& p : m.factors()) {
        const int q = std::abs(p.second);
        auto&     v = (p.second > 0) ? num : den;
        if (q > 8) {
            v.push_back(sigPow(p.first, sigInt(q)));
        } else {
            for (int i = 0; i < q; i++) v.push_back(p.first);
        }
    }
    int  one;
    Tree r = (isSigInt(k, &one) && one == 1 && !num.empty()) ? nullptr : k;
    for (Tree f : num) {
        r = r ? sigBinOp(kMul, r, f) : f;
    }
    if (!den.empty()) {
        Tree d = den[0];
        for (size_t i = 1; i < den.size(); i++) d = sigBinOp(kMul, d, den[i]);
        r = sigBinOp(kDiv, r, d);
    }
    return r;
}

// The multiplicative algebra, before the natures : a monomial is simplified in exact
// algebra where that changes its nature (x/x is 1, (n*4)/(n*2) is 2), its result typed by
// its form. A sum is an opaque factor : no distributivity here. The conversions the
// natures then make explicit are frontiers the identities of the next phases do not cross
// (float(e) keeps an integer expression, which wraps, out of the real algebra).
class MultiplicativeAlgebra final : public TransformAlgebra {
   public:
    XSig combine(Tree orig, const std::vector<XSig>& c,
                 FixPointEvaluator<XSig>& ev) const override
    {
        XSig r = TransformAlgebra::combine(orig, c, ev);
        return isMonomial(r.out) ? o(monomialForm(r.out)) : r;
    }

    XSig xtdApp(Tree orig, xtended* p, const std::vector<XSig>& c) const override
    {
        XSig r = TransformAlgebra::xtdApp(orig, p, c);
        return isMonomial(r.out) ? o(monomialForm(r.out)) : r;
    }
};

}  // namespace

Tree multiplicativeForm(Tree sig)
{
    MultiplicativeAlgebra A;
    return signalTransform(sig, A);
}

Tree simplifyExpression(Tree sig)
{
    return traced_simplification(sig);
}

// the value of a numeric literal
static bool literal(Tree t, double& d)
{
    int i;
    if (isInt(t->node(), &i)) {
        d = i;
        return true;
    }
    return isDouble(t->node(), &d);
}

Tree simplifyCompound(Tree sig)
{
    Tree   x, c, a, b;
    double d, e, f;
    // frac, cfrac and tpt fold on literals, as their definitions did
    if (isSigFrac(sig, x) || isSigCfrac(sig, x)) {
        return literal(x, d) ? tree(d - (isSigFrac(sig, x) ? std::floor(d) : std::rint(d))) : sig;
    }
    if (isSigTpt(sig, x)) {
        return literal(x, d) ? tree(d / (d + 1.0)) : sig;
    }
    if (isSigPhase(sig, x, c)) {
        return (literal(x, d) && literal(c, e) && e != 0) ? tree(std::fmod(d, e) / e) : sig;
    }
    // a product of numbers folds ; a product of one factor is that factor
    if (tvec fs; isSigProd(sig, fs)) {
        if (fs.size() == 1) return fs[0];
        bool numbers = true;
        for (Tree t : fs) numbers = numbers && isNum(t);
        if (!numbers) return sig;
        Tree acc = tree(1);
        for (Tree t : fs) acc = mulNums(acc, t);
        return acc;
    }
    // a sum of numbers folds ; a sum of one term is that term
    if (tvec terms; isSigSum(sig, terms)) {
        if (terms.size() == 1) return terms[0];
        bool numbers = true;
        for (Tree t : terms) numbers = numbers && isNum(t);
        if (numbers) {
            Tree acc = tree(0);
            for (Tree t : terms) acc = addNums(acc, t);
            return acc;
        }
        // a zero among other terms (a term the constant propagation cut to its value,
        // float(R) for a recursion that stays 0) is not a term of the normal form : it hides
        // the other terms from the passes that read the form (y + 0.0 is no FIR, and not
        // the opposite of -y). Adding -0 is exact ; adding +0 only turns a -0 sum into +0,
        // and the lowering of the sums already leaves every zero out. The terms of a sum
        // have the nature of the sum, the zero included, so the sum keeps its nature.
        tvec kept;
        for (Tree t : terms) {
            if (!isZero(t)) kept.push_back(t);
        }
        if (kept.size() == terms.size()) return sig;
        return (kept.size() == 1) ? kept[0] : sigSum(kept);
    }
    // an IIR whose last coefficients are 0 (coefficients the constant propagation cut) is
    // the IIR of the others : its delay line is sized by the last nonzero coefficient.
    // With none left, y = x.
    if (tvec cs; isSigIIR(sig, cs)) {
        size_t n = cs.size();
        while (n > 1 && isZero(cs[n - 1])) n--;
        if (n == cs.size()) return sig;
        if (n == 1) return cs[0];
        return sigIIR(sigClock(sig), tvec(cs.begin(), cs.begin() + n));
    }
    // neg folds on a number, and -(-y) is y
    if (isSigNeg(sig, x)) {
        Tree y;
        if (isNum(x)) return minusNum(x);
        if (isSigNeg(x, y)) return y;
        return sig;
    }
    // mix(c, a, b) = (1 - c) * a + c * b : the neutral and absorbing elements of its
    // products and sum
    if (isSigMix(sig, c, a, b)) {
        if (literal(c, d) && literal(a, e) && literal(b, f)) {
            return tree((1.0 - d) * e + d * f);
        }
        if (literal(c, d) && d == 0) {
            return a;
        }
        if (literal(c, d) && d == 1) {
            return b;
        }
        if (a == b) {
            return a;
        }
        if (literal(a, e) && e == 0) {
            return sigBinOp(kMul, c, b);
        }
        if (literal(b, f) && f == 0) {
            // 1 - c as the normal form writes it
            Tree one = sigReal(1.0);
            Tree nc  = sigNeg(c);
            Tree w   = sigSum({one, nc});
            return sigBinOp(kMul, w, a);
        }
    }
    return sig;
}

// Implementation

// the comparison with its operands exchanged : x op y is y mirror(op) x
static int mirrorComparison(int op)
{
    switch (op) {
        case kLT: return kGT;
        case kGT: return kLT;
        case kLE: return kGE;
        case kGE: return kLE;
        default: return op;  // kEQ, kNE
    }
}

/**
 * The rule of the threshold (LA-RACINE-DES-SOMMES-AFFINES) : a comparison of a real affine sum
 * a * m + b with a number c is decided on the monomial, m op' t with t = (c - b) / a, when t
 * is exactly a number of the program's precision. The comparison of the real values : it no
 * longer depends on the rounding of a * m + b, nor on its contraction. nullptr otherwise.
 */
static Tree thresholdComparison(int op, Tree x, Tree y)
{
    if (op != kLT && op != kLE && op != kGT && op != kGE && op != kEQ && op != kNE) {
        return nullptr;
    }
    if (isNum(x) == isNum(y)) {
        return nullptr;
    }
    if (isNum(x)) {
        std::swap(x, y);
        op = mirrorComparison(op);
    }
    // only a sum, a difference, a product or a negation can be an affine sum other than m
    int  o;
    Tree u, v;
    tvec fs;
    if (!(isSigSum(x) || isSigProd(x, fs) || isSigNeg(x, u) ||
          (isSigBinOp(x, &o, u, v) && (o == kAdd || o == kSub || o == kMul || o == kDiv)))) {
        return nullptr;
    }
    aterm A(x);
    Tree  m, t;
    bool  negative;
    if (!A.comparisonThreshold(y, m, t, negative)) {
        return nullptr;
    }
    const int cmp = negative ? mirrorComparison(op) : op;
    return sigBinOp(cmp, m, t);
}

static bool isSigBool(Tree sig)
{
    int  opnum;
    Tree t1, t2;

    if (!isSigBinOp(sig, &opnum, t1, t2)) {
        return false;
    }
    if (isBoolOpcode(opnum)) {
        return true;
    }

    return isLogicalOpcode(opnum) && isSigBool(t1) && isSigBool(t2);
}

// The rules, written in the pattern algebra (sigpattern.hh): each left-hand
// side is a term of the free algebra over the signal signature extended with
// variables; the right-hand side is ordinary construction on the bindings.
// Rule ORDER is semantics: it reproduces the historical cascade exactly.
static Tree simplification(Tree sig)
{
    faustassert(sig);
    using namespace pat;

    Tree n, m, x, y, sel;

    // extended primitives never reach this cascade: the driver routes them to
    // SimplifyAlgebra::xtdApp, which folds through the primitive itself

    int  opnum;
    Tree t1, t2;
    // a read-only table of constant content read at a constant index : the element read
    // (the break points of a waveform, piano1). A real table gives its integer elements
    // as reals, the type of what the table returns.
    if (Tree tb, ri, size, gen, content; isSigRDTbl(sig, tb, ri) && isSigWRTbl(tb, size, gen) &&
                                         isSigGen(gen, content) && isSigWaveform(content)) {
        int  k;
        tvec wv;
        isSigWaveform(content, wv);
        if (isSigInt(ri, &k) && k >= 0 && k < int(wv.size())) {
            bool real = false;
            for (size_t j = 0; j < wv.size(); j++) {
                double d;
                real = real || isSigReal(wv[j], &d);
            }
            Tree e = wv[k];
            int  i;
            return (real && isSigInt(e, &i)) ? sigReal(double(i)) : e;
        }
    }
    if (isSigBinOp(sig, &opnum, t1, t2)) {
        // the generic frame: rules valid FOR ALL operators, driven by the op tables
        ::BinOp* op = gBinOpTable[opnum];
        Node   n1 = t1->node();
        Node   n2 = t2->node();

        if (isNum(n1) && isNum(n2)) {
            return tree(op->compute(n1, n2));
        }

        // -n*(x-y) -> n*(y-x) ; -1*(x-y) -> y-x
        if (Mul(negNum(n), Sub(var(x), var(y))).match(sig)) {
            if (isMinusOne(n->node())) {
                return sigBinOp(kSub, y, x);
            }
            Tree m = tree(minusNode(n->node()));
            Tree d = sigBinOp(kSub, y, x);
            return sigBinOp(kMul, m, d);
        }

        // (x-y)*-n -> n*(y-x) ; (x-y)*-1 -> y-x
        if (Mul(Sub(var(x), var(y)), negNum(n)).match(sig)) {
            if (isMinusOne(n->node())) {
                return sigBinOp(kSub, y, x);
            }
            Tree m = tree(minusNode(n->node()));
            Tree d = sigBinOp(kSub, y, x);
            return sigBinOp(kMul, m, d);
        }

        // the same rules on the sum of the normal form : -n*s -> n*(-s) ; -1*s -> -s,
        // when the opposite of s is itself a sum with a positive term (x - y, not x + y)
        if (opnum == kMul && ((isNum(n1) && isNegative(n1) && isSigSum(t2)) ||
                              (isNum(n2) && isNegative(n2) && isSigSum(t1)))) {
            const bool left = isNum(n1) && isSigSum(t2);
            Tree       k    = left ? t1 : t2;
            Tree       s    = left ? t2 : t1;
            Tree       opp  = normalizeAddTerm(sigNeg(s));
            if (isSigSum(opp)) {
                if (isMinusOne(k->node())) {
                    return opp;
                }
                Tree m = tree(minusNode(k->node()));
                return sigBinOp(kMul, m, opp);
            }
        }

        // n*(m*x) -> (n*m)*x or x (if n*m == 1)
        if (Mul(pat::num(n), Mul(pat::num(m), var(x))).match(sig)) {
            Tree p = tree(mulNode(n->node(), m->node()));
            return isOne(p->node()) ? x : sigBinOp(kMul, p, x);
        }

        // n*(x*m) -> (n*m)*x or x (if n*m == 1)
        if (Mul(pat::num(n), Mul(var(x), pat::num(m))).match(sig)) {
            Tree p = tree(mulNode(n->node(), m->node()));
            return isOne(p->node()) ? x : sigBinOp(kMul, p, x);
        }

        // 0-x -> -1*x
        if (Sub(zero(), var(x)).match(sig)) {
            // Fold the rebuilt product locally, in particular -1*(-1*x) -> x.
            return traced_simplification(sigBinOp(kMul, sigInt(-1), x));
        }

        if (op->isLeftNeutral(n1)) {
            return t2;
        }
        if (op->isLeftAbsorbing(n1)) {
            return t1;
        }
        if (op->isRightNeutral(n2)) {
            return t1;
        }
        if (op->isRightAbsorbing(n2)) {
            return t2;
        }

        if (t1 == t2) {
            // x op x : hash-consing decides the equality
            if ((opnum == kAND) || (opnum == kOR)) {
                return t1;
            }
            if ((opnum == kGE) || (opnum == kLE) || (opnum == kEQ)) {
                return sigInt(1);
            }
            if ((opnum == kGT) || (opnum == kLT) || (opnum == kNE) || (opnum == kRem) ||
                (opnum == kXOR)) {
                return sigInt(0);
            }
        } else if ((opnum == kAND) || (opnum == kOR)) {
            if (isOne(n1) && isSigBool(t2)) {
                return opnum == kAND ? t2 : sigInt(1);
            }
            if (isOne(n2) && isSigBool(t1)) {
                return opnum == kAND ? t1 : sigInt(1);
            }
        }

        if (!global::isOpt("FAUST_SIG_NO_NORM")) {
            if (Tree c = thresholdComparison(opnum, t1, t2)) {
                return c;
            }
        }
        return (global::isOpt("FAUST_SIG_NO_NORM") ? sig : normalizeAddTerm(sig));
    }

    // delays go to their normal-form engine
    if (Tree clk; Mem(var(clk), var(x)).match(sig)) {
        return normalizeDelay1Term(clk, x);
    }
    if (Tree clk; Delay(var(clk), var(x), var(y)).match(sig)) {
        return normalizeDelayTerm(clk, x, y);
    }

    // casts fold on literals
    if (IntCast(var(x)).match(sig)) {
        int    i;
        double d;
        if (isInt(x->node(), &i)) {
            return x;
        }
        if (isDouble(x->node(), &d)) {
            return tree(int(d));
        }
        return sig;
    }
    if (BitCast(var(x)).match(sig)) {
        return sig;
    }
    if (FloatCast(var(x)).match(sig)) {
        int    i;
        double d;
        if (isInt(x->node(), &i)) {
            return tree(double(i));
        }
        if (isDouble(x->node(), &d)) {
            return x;
        }
        return sig;
    }

    // select2(0, x, y) -> x ; select2(n, x, y) -> y ; select2(c, x, x) -> x
    if (Select2(var(sel), var(x), var(y)).match(sig)) {
        if (isZero(sel->node())) {
            return x;
        }
        if (isNum(sel->node())) {
            return y;
        }
        if (x == y) {
            return x;
        }
        return sig;
    }

    // the compound operations : the rules of their definitions
    if (isSigFrac(sig, x) || isSigCfrac(sig, x) || isSigTpt(sig, x) || isSigMix(sig, x, y, sel) ||
        isSigPhase(sig, x, y)) {
        return simplifyCompound(sig);
    }
    // a FIR : the normal form of sums, which reads its taps and writes it again
    if (isSigFIR(sig)) {
        return global::isOpt("FAUST_SIG_NO_NORM") ? sig : normalizeAddTerm(sig);
    }
    // an n-ary sum or product : the normal form of sums
    if (isSigSum(sig) || isSigProd(sig)) {
        // A sum the zeros were taken out of is still a sum : it goes on to the normal form,
        // which writes its terms as FIRs and in their canonical order.
        Tree r = simplifyCompound(sig);
        if (r != sig && !isSigSum(r)) return r;
        return global::isOpt("FAUST_SIG_NO_NORM") ? r : normalizeAddTerm(r);
    }
    // a negation : folded on a number, -(-x) = x, otherwise the normal form of sums,
    // which writes a negation as neg as well
    if (isSigNeg(sig, x)) {
        Tree r = simplifyCompound(sig);
        if (r != sig) return r;
        return global::isOpt("FAUST_SIG_NO_NORM") ? sig : normalizeAddTerm(sig);
    }

    // enable/control against a constant guard
    if (Enable(var(x), var(y)).match(sig) || Control(var(x), var(y)).match(sig)) {
        if (isZero(y->node())) {
            return sigInt(0);  // a 'zero' with the correct type
        }
        if (isOne(y->node())) {
            return x;
        }
        return sig;
    }

    // lowest/highest collapse to their certified interval bound ; a bound that moves past
    // the analysis horizon holds for all time only at the limit of its nature
    if (Lowest(var(x)).match(sig)) {
        typeAnnotation(x, gGlobal->gLocalCausalityCheck);
        return sigReal(foreverBound(x, false));
    }
    if (Highest(var(x)).match(sig)) {
        typeAnnotation(x, gGlobal->gLocalCausalityCheck);
        return sigReal(foreverBound(x, true));
    }

    return sig;
}

/**
 * Recursively transform a graph by applying a function f, renaming the
 * recursive trees along the way.
 * map(f, foo[t1..tn]) = f(foo[map(f,t1)..map(f,tn)])
 */
static Tree sigMapRename(Tree key, Tree env, tfun f, Tree t)
{
    Tree p, id, body;

    if (getProperty(t, key, p)) {
        return (isNil(p)) ? t : p;  // trick to avoid loops

    } else if (isRec(t, id, body)) {
        faustassert(isRef(t, id));  // temporary control

        Tree id2;
        if (searchEnv(id, id2, env)) {
            // already in the process of visiting this recursion
            return ref(id2);
        } else {
            // first visit of this recursion
            id2        = tree(Node(unique("renamed")));
            Tree body2 = sigMapRename(key, pushEnv(id, id2, env), f, body);
            return rec(id2, body2);
        }

    } else {
        tvec br;
        int  n   = t->arity();
        int  arg = 0;
        if (isUIInputItem(t) || isUIOutputItem(t)) {
            // Do not handle labels to avoid simplifying them when using reserved keyword
            br.push_back(t->branch(arg));
            arg++;
        }
        for (int i = arg; i < n; i++) {
            br.push_back(sigMapRename(key, env, f, t->branch(i)));
        }

        Tree r2 = f(tree(t->node(), br));
        if (r2 == t) {
            setProperty(t, key, gGlobal->nil);
        } else {
            setProperty(t, key, r2);
        }
        return r2;
    }
}

#if 0
static void eraseProperties(Tree key, Tree t)
{
	//printf("start sigMap\n");
	Tree p,id,body;

	if (getProperty(t, key, p)) {
		// already erased, nothing to do

	} else if (isRec(t, id, body)) {
		t->clearProperties();
        Tree r = rec(id, body);
        faustassert(r==t);
		setProperty(t, key, gGlobal->nil);	// avoid infinite loop
		eraseProperties(key, body);

	} else {

		for (int i = 0; i < t->arity(); i++) {
			eraseProperties(key,t->branch(i));
		}
	}
}

static void eraseAllProperties(Tree t)
{
    cerr << "begin eraseAllProperties" << endl;
	eraseProperties(tree(Node(unique("erase_"))), t);
    cerr << "end eraseAllProperties" << endl;
}
#endif

static Tree docTableConverter(Tree sig);

/**
 * Converts regular tables into doc tables in order to
 * facilitate the mathematical documentation generation
 */
Tree docTableConvertion(Tree sig)
{
    Tree r = sigMapRename(gGlobal->DOCTABLES, gGlobal->NULLENV, docTableConverter, sig);
    return r;
}

// Implementation

static Tree docTableConverter(Tree sig)
{
    Tree gen, wi, ws, tbl, ri, size, isig;

    if (isSigRDTbl(sig, tbl, ri)) {
        // we are in a table to convert
        if (isSigWRTbl(tbl, size, gen)) {
            // rdtable
            faustassert(isSigGen(gen, isig));
            return sigDocAccessTbl(sigDocConstantTbl(size, isig), ri);
        } else {
            // rwtable
            faustassert(isSigWRTbl(tbl, size, gen, wi, ws));
            faustassert(isSigGen(gen, isig));
            return sigDocAccessTbl(sigDocWriteTbl(size, isig, wi, ws), ri);
        }

    } else {
        // nothing to convert
        return sig;
    }
}
