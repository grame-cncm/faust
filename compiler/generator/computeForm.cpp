/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2003-2026 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published by
    the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.
 ************************************************************************
 ************************************************************************/

#include "computeForm.hh"
#include "sigclockrules.hh"
#include "zones.hh"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <unordered_set>

#include <cmath>
#include <functional>

#include "code_container.hh"
#include "approxRound.hh"
#include "computeSignals.hh"
#include "convolve_schedule.hh"
#include "decisionCone.hh"
#include "kernelWorkVec.hh"
#include "global.hh"
#include "xtended.hh"
#include "definitionIndex.hh"
#include "irmErrorForm.hh"
#include "irm_weight.hh"
#include "mixForm.hh"
#include "oppositeFirs.hh"
#include "ppsig.hh"
#include "property.hh"
#include "sigtransform.hh"
#include "exactWeights.hh"
#include "factorSums.hh"
#include "families.hh"
#include "reciprocals.hh"
#include "rewrite.hh"
#include "shareSums.hh"
#include "slowPrefixes.hh"
#include "lowerComposites.hh"
#include "narrowIntegers.hh"
#include "sigtyperules.hh"
#include "timing.hh"
#include "typedAttributes.hh"

namespace {

/// e = k * phase(x, p) with k an integer literal >= 2, x and p integers, p >= 1, and every
/// |k * r|, r = x % p, below the bound B where the program's reals and the int32 are exact
static bool integerPhaseDecision(Tree e, int& k, Tree& x, Tree& p)
{
    Tree a, b;
    tvec f;
    if (isSigProd(e, f) && f.size() == 2) {
        a = f[0];
        b = f[1];
    } else if (!isSigMul(e, a, b)) {
        return false;
    }
    if (!isSigPhase(b, x, p)) {
        std::swap(a, b);
        if (!isSigPhase(b, x, p)) return false;
    }
    int    ki;
    double kr;
    if (isSigInt(a, &ki)) {
        k = ki;
    } else if (isSigReal(a, &kr) && kr == std::floor(kr) && std::fabs(kr) <= 1048576.0) {
        k = int(kr);
    } else {
        return false;
    }
    if (std::abs(k) < 2 || (gGlobal->gFloatSize != 1 && gGlobal->gFloatSize != 2)) return false;
    const Type tx = getCertifiedSigType(x);
    const Type tp = getCertifiedSigType(p);
    if (tx->nature() != kInt || tp->nature() != kInt) return false;
    const itv::interval ix = tx->getInterval();
    const itv::interval ip = tp->getInterval();
    if (!ix.isValid() || ix.moves() || !ip.isValid() || ip.moves() || ip.lo() < 1) return false;
    const double B = std::min((gGlobal->gFloatSize == 1) ? 16777216.0 : 9007199254740992.0, 2147483647.0);
    return std::fabs(double(k)) * (ip.hi() - 1) <= B;
}

/// a node built by the exact quotient, typed : the nature, the interval, the rate of the operands
static Tree typedNode(Tree t, int nature, const itv::interval& i, const tvec& operands)
{
    int v = 0, c = 0, vec = 0;
    for (Tree o : operands) {
        Type to = getCertifiedSigType(o);
        v |= to->variability();
        c |= to->computability();
        vec |= to->vectorability();
    }
    setSigType(t, makeSimpleType(nature, v, c, vec, kNum, i));
    return t;
}

/**
 * int(k * phase(x, p)), the integer decision on a phase (integerPhaseDecision), computed
 * exactly. Its value is the integer quotient of k * r by p, r = x % p, truncated toward 0. A
 * phase computed first, n * fl(1/p) or a division rounded, then times k, can fall just below
 * an integer where k * r is a multiple of p, and the conversion then truncates to the integer
 * before (int(5 * ba.period(5*P) / (5*P)) at 48 kHz, x * fl(1/x) below 1 for x = 49). With
 * m = k * r - (k * r) % p, a multiple of p within the exact range, the real m / p is that
 * quotient exactly, and so is its conversion. The integer operations are exact ; the division,
 * in the cone of the decision, is never written with a reciprocal (reciprocals.hh).
 */
static Tree exactPhaseQuotient(int k, Tree x, Tree p, Tree xo, Tree po)
{
    const itv::interval ip = getCertifiedSigType(po)->getInterval();
    const double        n  = std::fabs(double(k)) * (ip.hi() - 1);
    Tree r  = typedNode(sigBinOp(kRem, x, p), kInt, itv::interval(-(ip.hi() - 1), ip.hi() - 1), {xo, po});
    Tree kv = sigInt(k);
    Tree kr = typedNode(sigBinOp(kMul, kv, r), kInt, itv::interval(-n, n), {xo, po});
    Tree rr = typedNode(sigBinOp(kRem, kr, p), kInt, itv::interval(-(ip.hi() - 1), ip.hi() - 1), {xo, po});
    Tree m  = typedNode(sigBinOp(kSub, kr, rr), kInt, itv::interval(-n, n), {xo, po});
    Tree fm = typedNode(sigFloatCast(m), kReal, itv::interval(-n, n), {xo, po});
    Tree fp = typedNode(sigFloatCast(p), kReal, ip, {po});
    Tree q  = typedNode(sigBinOp(kDiv, fm, fp), kReal, itv::interval(-std::abs(k), std::abs(k)), {xo, po});
    return sigIntCast(q);
}

/**
 * fmod and remainder under -mapp : the bound Q of |x / y|, when the approximation applies. It
 * applies to a real result, in single and double precision, when the certified intervals of x
 * and y are fixed, y keeps away from 0 and Q stays below 2^30, so that the conversion of the
 * quotient to an integer is exact. The cone of the decisions is checked by the caller.
 */
static bool approxRemainderBound(Tree sig, Tree x, Tree y, double& Q)
{
    if (!gGlobal->gMathApprox || (gGlobal->gFloatSize != 1 && gGlobal->gFloatSize != 2)) return false;
    if (getCertifiedSigType(sig)->nature() != kReal) return false;
    const itv::interval ix = getCertifiedSigType(x)->getInterval();
    const itv::interval iy = getCertifiedSigType(y)->getInterval();
    if (!ix.isValid() || ix.moves() || !iy.isValid() || iy.moves()) return false;
    if (iy.lo() <= 0 && iy.hi() >= 0) return false;
    const double X = std::max(std::fabs(ix.lo()), std::fabs(ix.hi()));
    const double Y = std::min(std::fabs(iy.lo()), std::fabs(iy.hi()));
    Q              = X / Y;
    return Q < 1073741824.0;
}

/**
 * The approximation of fmod (round = false) or remainder (round = true) that -mapp writes :
 *
 *     fmod(x, y)      = x - y * T(int(x / y))
 *     remainder(x, y) = x - y * T(int(rint(x / y)))
 *
 * The conversion truncates toward 0 : the quotient of fmod ; for remainder, rint gives the
 * nearest integer with the ties to even, as the exact function, and the conversion keeps it.
 * The quotient is a division rounded once, and the conversion moves the result by a whole y
 * when that rounding crosses an integer (a tie for remainder) : an approximation, written
 * only outside the cone of the decisions, where a value an ulp off is an error of an ulp. In the cone, fmod and remainder stay the exact functions.
 */
static Tree approxRemainder(bool round, double Q, Tree x, Tree y, Tree xo, Tree yo)
{
    const itv::interval ix = getCertifiedSigType(xo)->getInterval();
    const itv::interval iy = getCertifiedSigType(yo)->getInterval();
    const double        Y  = std::max(std::fabs(iy.lo()), std::fabs(iy.hi()));
    const double        N  = std::ceil(Q) + 1;
    Tree                q  = typedNode(sigBinOp(kDiv, x, y), kReal, itv::interval(-Q, Q), {xo, yo});
    if (round) {
        q = typedNode(tree(gGlobal->gRintPrim->symbol(), q), kReal, itv::interval(-N, N), {xo, yo});
    }
    Tree n  = typedNode(sigIntCast(q), kInt, itv::interval(-N, N), {xo, yo});
    Tree fn = typedNode(sigFloatCast(n), kReal, itv::interval(-N, N), {xo, yo});
    Tree yn = typedNode(sigBinOp(kMul, y, fn), kReal, itv::interval(-Y * N, Y * N), {xo, yo});
    return typedNode(sigBinOp(kSub, x, yn), kReal, itv::interval(ix.lo() - Y * N, ix.hi() + Y * N), {xo, yo});
}

//------------------------- The powers of integers as their products -------------------------
// pow(x, k) of two integers is the product of k factors wrapping on 32 bits, as the folding
// of a constant power (powprim.hh, computeSigOutput) and the signal interpreter
// (PowPrim::compute) compute it (issue #1421) : every backend computes it by integer products,
// none by the real power of the libm converted to int, which saturates (wasm, Rust, Java) or
// is undefined beyond the integers. The normal form keeps the power, whose interval is exact
// (numericiPow) : the analysis of a delay 2^n reads it. The computation writes its products
// by squaring, a constant k multiplying the squares of x for the bits it sets, a variable k
// selecting them by its bits. The power keeps its certified type ; each product, square, bit
// and selection built is typed with a bound computed exactly on 64-bit integers, so that a
// product wraps in the code (binOpWraps) only where its value may leave the 32-bit integers.

/// m^e, saturated above INT32_MAX : the largest magnitude of x^e when |x| <= m
static int64_t powerBound(int64_t m, int64_t e)
{
    if (e == 0) {
        return 1;
    }
    if (m <= 1) {
        return m;
    }
    int64_t r = 1;
    for (int64_t i = 0; i < e; i++) {
        r *= m;
        if (r > INT32_MAX) {
            return int64_t(INT32_MAX) + 1;
        }
    }
    return r;
}

/// the interval of x^e for an exponent e or less, |x| <= m (x >= 0 when positive) : every
/// 32-bit integer when the bound leaves them (the product then wraps)
static itv::interval powerInterval(int64_t m, bool positive, int64_t e)
{
    const int64_t b = powerBound(m, e);
    if (b > INT32_MAX) {
        return itv::interval(double(INT32_MIN), double(INT32_MAX), 0);
    }
    // 1 when e = 0 ; a selection between exponents also covers x^0 = 1
    const double hi = double(std::max<int64_t>(b, 1));
    return itv::interval(positive ? 0.0 : -hi, hi, 0);
}

/// the integer constant v, typed : a constant the translation creates is read by the code
/// generator like any other node, and the same constant elsewhere already holds its type
static Tree typedInt(int v)
{
    Tree c = sigInt(v);
    if (!getSigType(c)) {
        setSigType(c, makeSimpleType(kInt, kKonst, kComp, kVect, kNum, itv::interval(v, v)));
    }
    return c;
}

/// the product of two integers wrapped on 32 bits, folded when both are constants ; a
/// product built typed with the interval i
static Tree wrappedProduct(Tree a, Tree b, const itv::interval& i, const tvec& operands)
{
    int x, y;
    if (isSigInt(a, &x) && isSigInt(b, &y)) {
        return typedInt(int(int32_t(uint32_t(x) * uint32_t(y))));
    }
    if (isSigInt(a, &x) && x == 1) {
        return b;
    }
    if (isSigInt(b, &y) && y == 1) {
        return a;
    }
    Tree p = sigBinOp(kMul, a, b);
    return typedNode(p, kInt, i, operands);
}

/// pow(x, k), x and k integers, k >= 0 when constant, written as its products by squaring :
/// xo and ko are the operands of the power, x and k their translations
static Tree integerPower(Tree x, Tree k, Tree xo, Tree ko)
{
    const itv::interval ix = getCertifiedSigType(xo)->getInterval();
    const itv::interval ik = getCertifiedSigType(ko)->getInterval();
    const tvec          ops{xo, ko};
    // the magnitude of x, every 32-bit integer when its interval says nothing
    int64_t m        = int64_t(INT32_MAX) + 1;
    bool    positive = false;
    if (ix.isValid() && ix.lo() >= double(INT32_MIN) && ix.hi() <= double(INT32_MAX)) {
        m        = std::max<int64_t>(std::llabs(int64_t(ix.lo())), std::llabs(int64_t(ix.hi())));
        positive = ix.lo() >= 0;
    }
    int c;
    if (isSigInt(k, &c)) {
        faustassert(c >= 0);
        Tree    p  = typedInt(1);
        Tree    s  = x;
        int64_t ep = 0, es = 1;  // the exponents of p and s
        for (unsigned int e = unsigned(c); e != 0; e >>= 1) {
            if (e & 1) {
                ep += es;
                p = wrappedProduct(p, s, powerInterval(m, positive, ep), ops);
            }
            if (e > 1) {
                // a square : an even power, positive while it does not wrap
                es *= 2;
                s = wrappedProduct(s, s, powerInterval(m, true, es), ops);
            }
        }
        return p;
    }
    // the bits of k : as many as its interval needs when it is valid and does not move,
    // the 31 low ones otherwise
    int     bits = 31;
    int64_t hk   = int64_t(INT32_MAX);
    if (ik.isValid() && !ik.hiMoves() && ik.hi() >= 0 && ik.hi() < 2147483648.0) {
        hk   = int64_t(ik.hi());
        bits = 0;
        for (int64_t h = hk; h != 0; h >>= 1) {
            bits++;
        }
    }
    const double klo = (ik.isValid() && ik.lo() >= double(INT32_MIN)) ? ik.lo() : double(INT32_MIN);
    const double khi = (ik.isValid() && ik.hi() <= double(INT32_MAX)) ? ik.hi() : double(INT32_MAX);
    Tree         one = typedInt(1);
    Tree         p   = one;
    Tree         s   = x;
    for (int b = 0; b < bits; b++) {
        // the bit b of k, in [0, 1]
        Tree shifted = k;
        if (b > 0) {
            Tree   count = typedInt(b);
            Tree   sh    = sigBinOp(kARsh, k, count);
            double d     = std::ldexp(1.0, b);
            shifted      = typedNode(sh, kInt, itv::interval(std::floor(klo / d), std::floor(khi / d), 0), ops);
        }
        Tree bt  = sigBinOp(kAND, shifted, one);
        Tree bit = typedNode(bt, kInt, itv::interval(0, 1, 0), ops);
        // the product is computed whatever the bit : its exponent may reach 2^(b+1) - 1 ;
        // the selection holds x^(k mod 2^(b+1)), whose exponent is at most k
        const int64_t full = (int64_t(1) << (b + 1)) - 1;
        Tree          q    = wrappedProduct(p, s, powerInterval(m, positive, full), ops);
        Tree          sel  = sigSelect2(bit, p, q);
        p                  = typedNode(sel, kInt, powerInterval(m, positive, std::min(full, hk)), ops);
        if (b < bits - 1) {
            s = wrappedProduct(s, s, powerInterval(m, true, int64_t(1) << (b + 1)), ops);
        }
    }
    return p;
}

/**
 * a * (-r + m), an affine sum the normal form writes around its exact root
 * (LA-RACINE-DES-SOMMES-AFFINES) : its coefficient a, its root r and its monomial m
 */
static bool rootProduct(Tree sig, double& a, double& r, Tree& m)
{
    tvec fs;
    Tree k, s, x, y;
    int  op;
    if (isSigProd(sig, fs) && fs.size() == 2) {
        k = fs[0];
        s = fs[1];
    } else if (isSigBinOp(sig, &op, x, y) && op == kMul) {
        k = x;
        s = y;
    } else {
        return false;
    }
    tvec   ts;
    double n;
    if (!isSigReal(k, &a) || !isSigSum(s, ts) || ts.size() != 2 || !isSigReal(ts[0], &n) || isNum(ts[1])) {
        return false;
    }
    r = -n;
    m = ts[1];
    return true;
}

/// the real constant v, typed, as typedInt
static Tree typedReal(double v)
{
    Tree c = sigReal(v);
    if (!getSigType(c)) {
        setSigType(c, makeSimpleType(kReal, kKonst, kComp, kVect, kNum, itv::interval(v, v)));
    }
    return c;
}

/// The translation : the operations whose code the certification decides, with their
/// decision ; every other one rebuilt as it is
class Translation : public TransformAlgebra {
    Tree                              fProgram;  ///< for the cone of the decisions
    mutable std::unordered_set<Tree>  fCone;
    mutable bool                      fConeBuilt = false;
    mutable std::unordered_set<Tree>  fDomainCone;
    mutable bool                      fDomainConeBuilt = false;

    /// sig may reach a decision (decisionCone.hh, with the discontinuities)
    bool reachesDecision(Tree sig) const
    {
        if (!fConeBuilt) {
            fCone      = decisionCone(fProgram, /*discontinuities*/ true);
            fConeBuilt = true;
        }
        return fCone.count(sig) > 0;
    }

    /// sig may reach a decision or a bound of a domain (decisionCone.hh, with the
    /// discontinuities and the domains)
    bool reachesDomain(Tree sig) const
    {
        if (!fDomainConeBuilt) {
            fDomainCone      = decisionCone(fProgram, /*discontinuities*/ true, /*domains*/ true);
            fDomainConeBuilt = true;
        }
        return fDomainCone.count(sig) > 0;
    }

    /// mix(c, a, b) : from the weight when c is written 1 - t (mixForm.hh), from b when c
    /// may be near 1, from a otherwise
    static MixForm mixForm(Tree c, Tree a, Tree b)
    {
        const itv::interval ic = getCertifiedSigType(c)->getInterval();
        if (Tree t; mixFromWeight(c, a, b, [](Tree x) { return getCertifiedSigType(x)->getInterval(); }, t)) {
            return MixForm::kFromWeight;
        }
        return itv::mixFromB(ic) ? MixForm::kFromB : MixForm::kFromA;
    }

    /// IRM(x; p) : in single precision, a slow smoother written by its error, which reaches
    /// its target, even where the node reaches a decision (irmErrorForm.hh) ; the weighted
    /// sum when the source wrote the pole, and for a pole written 1 - w with a slow target
    /// and pole unless the node reaches a decision ; otherwise the interpolation from x when
    /// p may be below 1/2, from the state when not
    IrmForm irmForm(Tree sig, Tree x, Tree p) const
    {
        Tree       w    = irmInputWeight(p);
        const int  vr   = std::max(getCertifiedSigType(x)->variability(), getCertifiedSigType(p)->variability());
        const bool real = getCertifiedSigType(sig)->nature() == kReal;
        if (irmErrorFormApplies(sig, x, p)) {
            return IrmForm::kError;
        }
        if (real && (!w || (vr != kSamp && !reachesDecision(sig)))) {
            return IrmForm::kWeighted;
        }
        if (!w && !itv::mixFromB(getCertifiedSigType(p)->getInterval())) {
            return IrmForm::kFromX;
        }
        return IrmForm::kFromState;
    }

    /**
     * a * (-r + m) written a * m + fl(-a * r), at the rate of the samples only : a computation
     * at the rate of the blocks or of the instance costs nothing in the loop, and keeps the
     * precise writing. The product and the sum may be contracted into one fused multiply-add ;
     * the absolute error is about an ulp of a * r, and at the root the sum is that error
     * rather than 0. The rewriting is therefore left out of the cone of the decisions and of
     * the bounds of the domains (decisionCone.hh, with the discontinuities and the domains) :
     * there, a value moved by an ulp may move a step, or leave the domain of a sqrt or a log.
     * The sum keeps the certified type of a * (m - r), as every rewriting that changes only a
     * rounding ; in the cone, the writing stays the one the certification bounded. nullptr
     * when the rule does not apply.
     */
    Tree redistributedRoot(Tree sig, const std::vector<XSig>& c) const
    {
        double a, r;
        Tree   m;
        if ((gGlobal->gFloatSize != 1 && gGlobal->gFloatSize != 2) || !rootProduct(sig, a, r, m) || c.size() != 2) {
            return nullptr;
        }
        if (getCertifiedSigType(sig)->nature() != kReal || getCertifiedSigType(sig)->variability() != kSamp) {
            return nullptr;
        }
        const itv::interval im = getCertifiedSigType(m)->getInterval();
        if (!im.isValid() || reachesDomain(sig)) {
            return nullptr;
        }
        // m as the translation wrote it : the second term of the translated sum
        tvec ts;
        if (!isSigSum(c[1].out, ts) || ts.size() != 2) {
            return nullptr;
        }
        // -a * r rounded once to the program's precision : a and r are numbers of it, their
        // product of floats is exact in double
        double ar = -(a * r);
        if (gGlobal->gFloatSize == 1) {
            ar = double(static_cast<float>(ar));
        }
        Tree         b  = typedReal(ar);
        const double l  = a * im.lo();
        const double h  = a * im.hi();
        Tree         am = sigProd({c[0].out, ts[1]});
        typedNode(am, kReal, itv::interval(std::min(l, h), std::max(l, h)), {m});
        Tree sum = sigSum({b, am});
        setSigType(sum, getCertifiedSigType(sig));
        return sum;
    }

   public:
    explicit Translation(Tree program) : fProgram(program) {}

    XSig combine(Tree sig, const std::vector<XSig>& c, FixPointEvaluator<XSig>& ev) const override
    {
        Tree x, p, w, a, b, e;
        if (int k; isSigIntCast(sig, e) && integerPhaseDecision(e, k, x, p)) {
            return o(exactPhaseQuotient(k, ev.eval(x).out, ev.eval(p).out, x, p));
        }
        if (isSigPhase(sig, x, p)) {
            return o(cfPhase(c[0].out, c[1].out, phaseByReciprocal(p)));
        }
        if (isSigMix(sig, w, a, b)) {
            return o(cfMix(c[0].out, c[1].out, c[2].out, mixForm(w, a, b)));
        }
        if (Tree clk; isSigIRM(sig, clk, x, p)) {
            // branch 0 is the clock : the transformed clock, then the input and the pole
            Tree clk2 = clkTree(outOf(clockOf(clk, ev)));
            return o(cfIrm(clk2, c[1].out, c[2].out, irmForm(sig, x, p)));
        }
        if (isSigFrac(sig, x)) {
            return o(cfFrac(c[0].out, approxRoundApplies(getCertifiedSigType(x))));
        }
        if (Tree r = redistributedRoot(sig, c)) {
            return o(r);
        }
        return TransformAlgebra::combine(sig, c, ev);
    }

    /// floor and ceil : their approximated primitive under -mapp, where the certified x lies
    /// in the int32 range (approxRound.hh) ; fmod and remainder : their approximation under
    /// -mapp, outside the cone of the decisions (approxRemainder)
    XSig xtdApp(Tree orig, xtended* prim, const std::vector<XSig>& c) const override
    {
        if (int v; prim == gGlobal->gPowPrim && c.size() == 2 &&
                   getCertifiedSigType(orig->branch(0))->nature() == kInt &&
                   getCertifiedSigType(orig->branch(1))->nature() == kInt && (!isSigInt(c[1].out, &v) || v >= 0)) {
            // the power keeps its certified type, the exact interval the analysis read
            Tree r = integerPower(c[0].out, c[1].out, orig->branch(0), orig->branch(1));
            if (!isNum(r) && r != c[0].out) {
                setSigType(r, getCertifiedSigType(orig));
            }
            return o(r);
        }
        if (double Q; (prim == gGlobal->gFmodPrim || prim == gGlobal->gRemainderPrim) &&
                      approxRemainderBound(orig, orig->branch(0), orig->branch(1), Q) && !reachesDecision(orig)) {
            return o(approxRemainder(prim == gGlobal->gRemainderPrim, Q, c[0].out, c[1].out, orig->branch(0),
                                     orig->branch(1)));
        }
        xtended* approx = (prim == gGlobal->gFloorPrim) ? gGlobal->gFloorApproxPrim
                          : (prim == gGlobal->gCeilPrim) ? gGlobal->gCeilApproxPrim
                                                         : nullptr;
        if (approx != nullptr && approxRoundApplies(getCertifiedSigType(orig->branch(0)))) {
            return o(tree(approx->symbol(), c[0].out));
        }
        return TransformAlgebra::xtdApp(orig, prim, c);
    }
};

}  // namespace

namespace {

/// t is a number, of value v
bool numberValue(Tree t, double& v)
{
    int i;
    if (isSigReal(t, &v)) {
        return true;
    }
    if (isSigInt(t, &i)) {
        v = i;
        return true;
    }
    return false;
}

/// x is pow(t, k), k an integer in [2, 8], an int or a real holding one, as the promotion
/// writes it
bool isSmallIntegerPower(Tree x, Tree& t, int& k)
{
    double e;
    if (sigXtendedData(x) != static_cast<void*>(gGlobal->gPowPrim) || x->arity() != 2 ||
        !numberValue(x->branch(1), e) || e != std::floor(e) || e < 2 || e > 8) {
        return false;
    }
    t = x->branch(0);
    k = int(e);
    return true;
}

/// t is x delayed by a constant
bool isConstantTap(Tree t, Tree& x)
{
    Tree d;
    int  n;
    return isSigDelay1(t, x) || (isSigDelay(t, x, d) && isSigInt(d, &n) && n >= 0);
}

/// the factors of a product, binary or n-ary
bool productFactors(Tree t, tvec& fs)
{
    Tree a, b;
    if (isSigProd(t, fs)) {
        return true;
    }
    if (isSigMul(t, a, b)) {
        fs = {a, b};
        return true;
    }
    return false;
}

/// c = 2^(j * k), j a non zero integer
bool powerOfTwoOfPower(double c, int k, int& j)
{
    int e;
    if (!(c > 0) || std::frexp(c, &e) != 0.5) {
        return false;
    }
    e -= 1;
    if (e == 0 || e % k != 0) {
        return false;
    }
    j = e / k;
    return true;
}

/// a term of a sum takes the factor s on its number : a number, a product with a number
/// factor, or the negation of one ; a term of coefficient 1 becomes s * m
Tree scaledTerm(Tree u, double s)
{
    double v;
    Tree   w;
    tvec   fs;
    if (numberValue(u, v)) {
        return sigReal(s * v);
    }
    if (isSigNeg(u, w)) {
        Tree sw = scaledTerm(w, s);
        return sigNeg(sw);
    }
    if (productFactors(u, fs)) {
        for (size_t i = 0; i < fs.size(); i++) {
            if (numberValue(fs[i], v)) {
                fs[i] = sigReal(s * v);
                return sigProd(fs);
            }
        }
    }
    Tree n = sigReal(s);
    return sigProd({n, u});
}

/// t is a sum, binary or n-ary, or a difference
bool isSum(Tree t)
{
    Tree a, b;
    return isSigSum(t) || isSigAdd(t, a, b) || isSigSub(t, a, b);
}

/// a sum t written 2^j * t, term by term : nullptr when t is not a sum
Tree scaledSum(Tree t, double s)
{
    tvec ts;
    Tree a, b;
    if (isSigSum(t, ts)) {
        tvec r;
        for (Tree u : ts) {
            r.push_back(scaledTerm(u, s));
        }
        return sigSum(r);
    }
    if (isSigAdd(t, a, b)) {
        Tree sa = scaledTerm(a, s);
        Tree sb = scaledTerm(b, s);
        return sigAdd(sa, sb);
    }
    if (isSigSub(t, a, b)) {
        Tree sa = scaledTerm(a, s);
        Tree sb = scaledTerm(b, s);
        return sigSub(sa, sb);
    }
    return nullptr;
}

/// the type of a node scaled by s > 0 : the type of the source, its interval times s
void setScaledType(Tree t, Tree src, double s)
{
    Type                ts = getCertifiedSigType(src);
    const itv::interval i  = ts->getInterval();
    const int           e  = int(std::lround(std::log2(s)));
    const itv::interval si = i.isEmpty() ? i : itv::interval(s * i.lo(), s * i.hi(), i.lsb() + e, i.mayBeInvalid());
    setSigType(t, makeSimpleType(ts->nature(), ts->variability(), ts->computability(),
                                 ts->vectorability(), ts->boolean(), si));
}

/**
 * The rule Échelle (LA-RACINE-DES-SOMMES-AFFINES) : x = pow(t, k), t a real sum at the
 * sample rate, out of the cone of the decisions with the discontinuities, every reading of x, direct
 * or through a constant delay, a factor of a product whose number is the same c = 2^(j * k)
 * and which reads one tap of x : x becomes X = pow(2^j * t, k), written term by term, and
 * each product c * x@d * u becomes X@d * u. A product by a power of two is exact while the
 * result stays normal, and the rounding commutes with it : the code computes the numbers of
 * the normal form, but for the subnormals, where X keeps a value of the sign of c * x that a
 * flush to zero would have lost. X and its taps keep the type of c * x.
 */
Tree scaleInPower(Tree L, std::unordered_map<Tree, Tree>* image)
{
    // the cone of the decisions, with the discontinuities : a value moved by a subnormal
    // keeps its sign, and crosses no bound of a domain
    const std::unordered_set<Tree> cone = decisionCone(L, /*discontinuities*/ true);

    // every node, and the parents of each
    std::unordered_map<Tree, tvec> parents;
    std::vector<Tree>              nodes;
    {
        std::unordered_set<Tree> seen;
        std::vector<Tree>        work{L};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) {
                continue;
            }
            nodes.push_back(t);
            Tree var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    parents[body].push_back(t);
                    work.push_back(body);
                }
                continue;
            }
            for (int i = 0; i < t->arity(); i++) {
                parents[t->branch(i)].push_back(t);
                work.push_back(t->branch(i));
            }
        }
    }

    // a product P reads one tap of x and has the number c, its only number ; s = 2^j
    auto productReading = [&](Tree P, Tree x, double& c) -> bool {
        tvec fs;
        if (!productFactors(P, fs)) {
            return false;
        }
        int    taps = 0, numbers = 0;
        double v;
        for (Tree f : fs) {
            Tree b;
            if (f == x || (isConstantTap(f, b) && b == x)) {
                taps++;
            } else if (numberValue(f, v)) {
                numbers++;
                c = v;
            }
        }
        return taps == 1 && numbers == 1;
    };

    std::unordered_map<Tree, double> scale;  // x -> 2^j
    std::unordered_set<Tree>         readers;
    for (Tree x : nodes) {
        Tree t;
        int  k, j;
        if (!isSmallIntegerPower(x, t, k) || cone.count(x) > 0 ||
            getCertifiedSigType(x)->nature() != kReal || getCertifiedSigType(x)->variability() != kSamp ||
            getCertifiedSigType(t)->nature() != kReal || !isSum(t)) {
            continue;
        }
        double                   c = 0, common = 0;
        bool                     ok = true;
        std::vector<Tree>        products;
        std::function<bool(Tree)> readBy = [&](Tree y) -> bool {
            for (Tree P : parents[y]) {
                Tree b;
                if (y == x && isConstantTap(P, b) && b == x) {
                    if (!readBy(P)) {
                        return false;
                    }
                } else if (productReading(P, x, c) && (common == 0 || c == common)) {
                    common = c;
                    products.push_back(P);
                } else {
                    return false;
                }
            }
            return true;
        };
        ok = readBy(x) && !products.empty() && powerOfTwoOfPower(common, k, j);
        if (ok) {
            scale[x] = std::ldexp(1.0, j);
            for (Tree P : products) {
                readers.insert(P);
            }
        }
    }
    // a rewrite rebuilds the recursions with fresh variables : none when nothing changes
    if (scale.empty()) {
        if (image != nullptr) {
            image->clear();
        }
        return L;
    }

    std::unordered_map<Tree, Tree> memo;
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree b;
        if (auto it = scale.find(orig); it != scale.end()) {
            const double s = it->second;
            Tree         T = scaledSum(rebuilt->branch(0), s);
            Tree         X = tree(gGlobal->gPowPrim->symbol(), T, rebuilt->branch(1));
            setScaledType(X, orig, s);
            return X;
        }
        if (isConstantTap(orig, b) && scale.count(b) > 0) {
            setScaledType(rebuilt, orig, scale[b]);
            return rebuilt;
        }
        if (readers.count(orig) > 0) {
            tvec   fs, kept;
            double v;
            productFactors(rebuilt, fs);
            for (Tree f : fs) {
                if (!numberValue(f, v)) {
                    kept.push_back(f);
                }
            }
            return (kept.size() == 1) ? kept[0] : sigProd(kept);
        }
        return rebuilt;
    };
    Tree r = treeRewritePaired(L, rule, memo);
    completeTypes(r, memo);
    if (image != nullptr) {
        *image = memo;
    }
    return r;
}

}  // namespace

/// Under FAUST_OPT=FAUST_CLOCK_STAGES the clock rules are checked after each pass of the
/// computation form, on a program that has a clock region : the first pass that does not keep
/// an operation on the clock of its region is named.
static void clockStage(Tree L, const char* pass)
{
    static const bool on = global::isOpt("FAUST_CLOCK_STAGES");
    if (on && hasClockRegion(L)) {
        checkViews(L, std::string("after the pass ") + pass + " of the computation form");
    }
}

ComputeForm::ComputeForm(Tree L, bool lower, LaneOrder order, bool families, bool columns) : fSource(L)
{
    fProgram = translate(L);
    {
        // a FIR and its opposite, two writings the normal form keeps, computed once : the
        // second is the negation of the first (oppositeFirs.hh)
        std::unordered_map<Tree, Tree> memo;
        startTiming("shareOppositeFirs");
        fProgram = shareOppositeFirs(fProgram, &memo);
        composeImage(fImage, memo);
        endTiming("shareOppositeFirs");
    }
    if (lower && gGlobal->gFloatSize != 4) {
        this->lower(order, families, columns);
    } else {
        if (gGlobal->gFloatSize != 4) {
            lowerCompounds();
        }
        cutSlowPrefixes();
    }
}

void ComputeForm::lowerCompounds()
{
    // the compound operations written as the operations their code computes : the emission
    // then translates the form as it is (lowerComposites.hh)
    std::unordered_map<Tree, Tree> memo;
    startTiming("lowerComposites");
    fProgram = lowerComposites(fProgram, &memo);
    clockStage(fProgram, "lowerComposites");
    composeImage(fImage, memo);
    endTiming("lowerComposites");
    if (gGlobal->gIntNarrowing) {
        // the conversions to int of reals computed from integers, written in integers : the
        // same values (narrowIntegers.hh, -noin)
        memo.clear();
        startTiming("narrowIntegers");
        fProgram = narrowIntegers(fProgram, &memo);
        clockStage(fProgram, "narrowIntegers");
        composeImage(fImage, memo);
        endTiming("narrowIntegers");
    }
}

void ComputeForm::cutSlowPrefixes()
{
    // the prefixes of the chains computed at their own rate, nodes of their own : the
    // emission then translates the form as it is (slowPrefixes.hh)
    std::unordered_map<Tree, Tree> memo;
    startTiming("slowPrefixes");
    fProgram = slowPrefixes(fProgram, &memo);
    clockStage(fProgram, "slowPrefixes");
    composeImage(fImage, memo);
    endTiming("slowPrefixes");
}

/// one of the nodes is t, or holds it
static bool holds(const TreeSet& nodes, Tree t)
{
    std::vector<Tree>        work(nodes.begin(), nodes.end());
    std::unordered_set<Tree> seen;
    while (!work.empty()) {
        Tree u = work.back();
        work.pop_back();
        if (u == t) {
            return true;
        }
        Tree id, body;
        if (!seen.insert(u).second) {
            continue;
        }
        if (isRec(u, id, body)) {
            if (body != nullptr) {
                work.push_back(body);
            }
            continue;
        }
        for (int k = 0; k < u->arity(); k++) {
            work.push_back(u->branch(k));
        }
    }
    return false;
}

static Tree fftFirKey()
{
    static const PropertyKey key("FFTFIR", false);
    return key();
}

bool isFFTFir(Tree t)
{
    Tree v;
    return getProperty(t, fftFirKey(), v);
}

bool fftFirResponse(Tree t, std::vector<double>& h, int& d)
{
    tvec coefs;
    if (!kernelWorkVec(t, coefs) || coefs.size() < 2 || t->getType() == nullptr || getSigType(t)->nature() != kReal) {
        return false;
    }
    std::vector<double> c;
    int                 nnz = 0, first = -1, last = -1;
    for (size_t k = 1; k < coefs.size(); k++) {
        int    i;
        double r;
        if (isSigInt(coefs[k], &i)) {
            r = double(i);
        } else if (!isSigReal(coefs[k], &r)) {
            return false;
        }
        if (gGlobal->gFloatSize == 1) {
            r = double(float(r));
        }
        if (!std::isfinite(r)) {
            return false;
        }
        if (r != 0) {
            nnz++;
            if (first < 0) {
                first = int(k - 1);
            }
            last = int(k - 1);
        }
        c.push_back(r);
    }
    if (nnz == 0 || nnz < gGlobal->gFFTFir) {
        return false;
    }
    // a response the head holds whole is computed in direct form by the construction too
    const int m = last - first + 1;
    if (m <= convolveHeadLength()) {
        return false;
    }
    if (!global::isOpt("FAUST_FFTFIR_NOMODEL") && convolveModelCost(m) >= convolveDirectCost(nnz)) {
        return false;
    }
    h.assign(c.begin() + first, c.begin() + last + 1);
    d = first;
    return true;
}

void ComputeForm::freezeFFTFirs(std::unordered_map<Tree, Tree>& memo)
{
    if (!gGlobal->optionApplies(global::ScopedOption::kFFTFir) || !isList(fProgram)) {
        return;
    }
    // the candidates, in the order of a walk of the program, outside the bodies of the groups,
    // which freezeFamilies does not enter
    auto walk = [](Tree root, const std::function<void(Tree)>& visit) {
        std::unordered_set<Tree> seen;
        std::vector<Tree>        work{root};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            Tree var, body;
            if (!seen.insert(t).second || isRec(t, var, body)) {
                continue;
            }
            visit(t);
            for (int k = t->arity() - 1; k >= 0; k--) {
                work.push_back(t->branch(k));
            }
        }
    };
    std::vector<Tree> cands;
    walk(fProgram, [&cands](Tree t) {
        std::vector<double> h;
        int                 d;
        if (isSigFIR(t) && fftFirResponse(t, h, d)) {
            cands.push_back(t);
        }
    });
    if (cands.empty()) {
        return;
    }
    // out of the cone of the decisions and of the bounds of the domains : the construction does not
    // round as the direct form, whose writing the certification bounded
    const std::unordered_set<Tree> cone = decisionCone(fProgram, /*discontinuities*/ true, /*domains*/ true);
    std::unordered_set<Tree>       chosen;
    for (Tree t : cands) {
        if (cone.count(t) == 0) {
            chosen.insert(t);
        }
    }
    // a FIR whose source reads another chosen FIR keeps the direct form : its source, lowered, would
    // hold the leaf of the other
    std::unordered_set<Tree> nested;
    for (Tree t : cands) {
        if (chosen.count(t) == 0) {
            continue;
        }
        tvec V;
        isSigFIR(t, V);
        bool reads = false;
        walk(V[0], [&](Tree u) { reads = reads || chosen.count(u) > 0; });
        if (reads) {
            nested.insert(t);
        }
    }
    TreeSet frozen;
    tvec    sources;
    for (Tree t : cands) {
        if (chosen.count(t) > 0 && nested.count(t) == 0) {
            tvec V;
            isSigFIR(t, V);
            frozen.insert(t);
            fFFTFirs.push_back(t);
            sources.push_back(V[0]);
        }
    }
    if (fFFTFirs.empty()) {
        return;
    }
    // the sources in front of the program : they are lowered as the program is. Each one follows its
    // FIR, whose leaf keeps the clock : a rewrite of the cadence of a region changes the clock of its
    // operations
    Tree L = fProgram;
    for (size_t i = sources.size(); i-- > 0;) {
        L = cons(sources[i], L);
        L = cons(fFFTFirs[i], L);
    }
    std::unordered_map<Tree, Tree> back;
    fProgram = freezeFamilies(L, frozen, back, memo, 2000000);
    std::unordered_map<Tree, Tree> leafOf;
    for (const auto& [leaf, fir] : back) {
        leafOf[fir] = leaf;
    }
    for (Tree t : fFFTFirs) {
        auto it = leafOf.find(t);
        fFFTFirLeaves.push_back(it == leafOf.end() ? nullptr : it->second);
    }
}

void ComputeForm::thawFFTFirs(std::unordered_map<Tree, Tree>& memo)
{
    if (fFFTFirs.empty()) {
        return;
    }
    // the leaves and the lowered sources, in front of the program
    tvec leaves, sources;
    Tree L = fProgram;
    for (size_t i = 0; i < fFFTFirs.size(); i++) {
        faustassert(isList(L));
        leaves.push_back(hd(L));
        L = tl(L);
        faustassert(isList(L));
        sources.push_back(hd(L));
        L = tl(L);
    }
    std::unordered_map<Tree, Tree> back;
    for (size_t i = 0; i < fFFTFirs.size(); i++) {
        if (fFFTFirLeaves[i] == nullptr) {
            continue;
        }
        tvec V;
        isSigFIR(fFFTFirs[i], V);
        V[0] = sources[i];
        // the leaf is an input, or the view of an input on the clock of a region, as the rewrites
        // left it : a sum may read the past of the input without the view, which insertViews restores
        Tree clk = sigClock(fFFTFirs[i]);
        Tree x, zero;
        if (isSigDelay(leaves[i], x, zero)) {
            clk = sigClock(leaves[i]);
        }
        Tree n = sigFIR(clk, V);
        if (n->getType() == nullptr) {
            setSigType(n, getSigType(fFFTFirs[i]));
        }
        Tree key = fftFirKey();
        setProperty(n, key, key);
        fFFTFirs[i]     = n;
        back[leaves[i]] = n;
        if (isSigDelay(leaves[i], x, zero)) {
            back[x] = n;
        }
    }
    fProgram = thawFamilies(L, back, memo);
}

void ComputeForm::lower(LaneOrder order, bool families, bool columns)
{
    std::unordered_map<Tree, Tree> memo;
    std::unordered_map<Tree, Tree> frozen;  // opaque leaf -> the node of a family it stands for
    std::vector<FamilyPlan>        plans;   // the families of the program
    // -fftfir : the FIRs computed by the construction, frozen first : the sharing of the sums and
    // the partial sums would write them as sums of delays
    freezeFFTFirs(memo);
    composeImage(fImage, memo);
    memo.clear();
    if (families) {
        // the sum families are found before the rewrites that change the rounding, and
        // frozen through them : a family split into partial sums, or sharing a sub-sum with
        // another member, would no longer be one
        startTiming("families");
        {
            std::unordered_map<Tree, Tree> flat;
            Tree                           P = flattenFamilyHosts(fProgram, plans, flat);
            if (P != fProgram) {
                fProgram = P;
                composeImage(fImage, flat);
            }
        }
        endTiming("families");
    }
    if (columns) {
        // the filters are whole here : the sharing of the sums factors their equal
        // coefficients, and gives their term at delay 0 to the sum that reads them
        startTiming("columnFir");
        fColumnFir = chooseColumnFir(fProgram, plans);
        endTiming("columnFir");
    }
    if (families) {
        startTiming("families");
        TreeSet nodes = familyFrozenSet(fProgram, plans);
        if (fColumnFir.fir.fir != nullptr && !nodes.empty() && holds(nodes, fColumnFir.fir.fir)) {
            // the families read the filter : a node they hold is left as it is, with all it
            // reads, and the filter would be there twice, with its input lowered or not
            fColumnFir.fir    = FirFound();
            fColumnFir.report = "none, a family reads the filter";
        }
        if (!nodes.empty()) {
            fProgram = freezeFamilies(fProgram, nodes, frozen, memo);
            clockStage(fProgram, "freezeFamilies");
            composeImage(fImage, memo);
        }
        endTiming("families");
    }
    if (fColumnFir.fir.fir != nullptr) {
        fProgram = setAsideFir(fProgram, fColumnFir.fir, memo);
        composeImage(fImage, memo);
    }
    if (gGlobal->gScaleInPower) {
        // a power of two multiplying a power at the sample rate written in it, exactly : the
        // code of pow(2 * p - 1, 2), not 4 * pow(p - 0.5, 2) (-nosip)
        startTiming("scaleInPower");
        fProgram = scaleInPower(fProgram, &memo);
        composeImage(fImage, memo);
        endTiming("scaleInPower");
    }
    if (gGlobal->gShareSums) {
        if (gGlobal->gSumLanes) {
            // the nested sums gathered and their like terms merged first : the sharing
            // reads flat rows (sumLanes.hh)
            startTiming("gatherSums");
            fProgram = gatherSums(fProgram, &memo);
            clockStage(fProgram, "gatherSums");
            composeImage(fImage, memo);
            endTiming("gatherSums");
        }
        // the dense sums factored by coefficient and their common sub-sums shared, then the
        // sums of products factored : a term read only by the sub-sum the sharing extracted
        // is no longer read twice (-noshs)
        startTiming("shareSums");
        fProgram = shareSums(fProgram, &memo);
        clockStage(fProgram, "shareSums");
        composeImage(fImage, memo);
        endTiming("shareSums");
        startTiming("factorSums");
        fProgram = factorSums(fProgram, &memo);
        clockStage(fProgram, "factorSums");
        composeImage(fImage, memo);
        endTiming("factorSums");
    }
    if (gGlobal->gExactWeights) {
        // (1 + w) * y written w * y + y, a small w read exactly, not through 1 + w rounded
        // (-noxw)
        startTiming("exactWeights");
        fProgram = exactWeights(fProgram, &memo);
        clockStage(fProgram, "exactWeights");
        composeImage(fImage, memo);
        endTiming("exactWeights");
    }
    if (gGlobal->gReciprocals) {
        // x / d written x * (1 / d), d slower than the division or shared (-norcp)
        startTiming("reciprocals");
        fProgram = reciprocals(fProgram, &memo);
        clockStage(fProgram, "reciprocals");
        composeImage(fImage, memo);
        endTiming("reciprocals");
    }
    if (gGlobal->gSumLanes) {
        // the long sums in partial sums, interleaved or contiguous (-nosl)
        startTiming("sumLanes");
        fProgram = sumLanes(fProgram, order, &memo);
        clockStage(fProgram, "sumLanes");
        composeImage(fImage, memo);
        endTiming("sumLanes");
    }
    if (!frozen.empty()) {
        memo.clear();
        fProgram = thawFamilies(fProgram, frozen, memo);
        clockStage(fProgram, "thawFamilies");
        composeImage(fImage, memo);
    }
    // after every rewrite of the chains, the families thawed : the compound operations
    // written out and the cuts change no rounding, and the members of a family change alike
    lowerCompounds();
    cutSlowPrefixes();
    if (fColumnFir.fir.fir != nullptr) {
        fProgram = putBackFir(fProgram, fColumnFir.fir, fColumnFirNode, memo);
        composeImage(fImage, memo);
    }
    if (!fFFTFirs.empty()) {
        memo.clear();
        thawFFTFirs(memo);
        clockStage(fProgram, "thawFFTFirs");
        // the FIR computed by columns is another node when it reads one of these FIRs
        if (auto it = memo.find(fColumnFirNode); it != memo.end()) {
            fColumnFirNode = it->second;
        }
        composeImage(fImage, memo);
    }
    if (hasClockRegion(fProgram) && hasMissingView(fProgram)) {
        // every rewrite is done : the views that the rewriting of the sums made necessary
        memo.clear();
        fProgram = insertViews(fProgram, &memo);
        completeTypes(fProgram, memo);
        for (Tree t : fFFTFirs) {
            // a FIR rebuilt on the view of its source is still computed by the construction
            if (auto it = memo.find(t); it != memo.end() && it->second != t && isFFTFir(t)) {
                Tree key = fftFirKey();
                setProperty(it->second, key, key);
            }
        }
        if (auto it = memo.find(fColumnFirNode); it != memo.end()) {
            fColumnFirNode = it->second;
        }
        composeImage(fImage, memo);
    }
    if (gGlobal->gLateTaps) {
        // the late term of a filter added last (-nolt)
        markLateTaps(fProgram, fColumnFirNode);
    }
    if (gGlobal->gCallMemo) {
        // the costly calls whose arguments settle, called again only when one changed (-nomc)
        markSettlingCalls(fProgram);
    }
    if (gGlobal->gInlineMath) {
        // the sine and the cosine of one argument, which keep their calls (-noim keeps every call)
        markPairedCalls(fProgram);
    }
}

namespace {

/// t settles : it depends only on values slower than the sample, and on smoothers of a slow target
/// and pole (an IRM), which reach their target and then stay constant
bool settles(Tree t, std::unordered_map<Tree, bool>& memo)
{
    auto it = memo.find(t);
    if (it != memo.end()) {
        return it->second;
    }
    memo[t]     = false;  // a cycle does not settle
    bool    r   = false;
    Type    ty  = t->getType() ? getCertifiedSigType(t) : nullptr;
    Tree    x, p, d;
    IrmForm f;
    int     i;
    Tree    g;
    if (ty && ty->variability() <= kBlock) {
        r = true;
    } else if (isSigIRM(t, x, p) || isCfIrm(t, x, p, f)) {
        r = getCertifiedSigType(x)->variability() <= kBlock && getCertifiedSigType(p)->variability() <= kBlock;
    } else if (isProj(t, &i, g) || isSigInput(t, &i) || isRec(t, x, p)) {
        r = false;
    } else if (tvec V; isSigIIR(t, V)) {
        r = false;  // a recursion, even of a constant input and constant coefficients
    } else if (isSigDelay(t, x, d)) {
        r = settles(x, memo) && settles(d, memo);
    } else if (t->arity() > 0 && ty) {
        r = true;
        for (Tree b : t->branches()) {
            if (isClock(b)) {
                continue;  // the clock of a kernel : not an operand
            }
            if (isSigInput(b, &i)) {
                r = false;  // an input, which may be left without a type here
                break;
            }
            if (isList(b)) {
                // the arguments of a foreign function, a list without a type : each must settle
                for (Tree l = b; r && isList(l); l = tl(l)) {
                    r = isNum(hd(l)) || settles(hd(l), memo);
                }
                if (!r) {
                    break;
                }
                continue;
            }
            if (b->getType() == nullptr && !isNum(b)) {
                continue;  // the opcode of a binary operation, a label
            }
            if (!isNum(b) && !settles(b, memo)) {
                r = false;
                break;
            }
        }
    }
    memo[t] = r;
    return r;
}

}  // namespace

static Tree settlingCallKey()
{
    static const PropertyKey key("SETTLINGCALL", false);
    return key();
}

bool isSettlingCall(Tree t)
{
    Tree v;
    return getProperty(t, settlingCallKey(), v);
}

void ComputeForm::markSettlingCalls(Tree L)
{
    // the costly calls computed at the sample rate, and those whose arguments settle, marked ;
    // FAUST_TRACE_MEMO prints their counts
    const std::unordered_set<xtended*> costly = {
        gGlobal->gPowPrim,   gGlobal->gExpPrim,   gGlobal->gExp10Prim, gGlobal->gLogPrim,  gGlobal->gLog10Prim,
        gGlobal->gSinPrim,   gGlobal->gCosPrim,   gGlobal->gTanPrim,   gGlobal->gAtanPrim, gGlobal->gAtan2Prim,
        gGlobal->gAsinPrim,  gGlobal->gAcosPrim,  gGlobal->gSinhPrim,  gGlobal->gCoshPrim, gGlobal->gTanhPrim,
        gGlobal->gAsinhPrim, gGlobal->gAcoshPrim, gGlobal->gAtanhPrim};
    std::unordered_map<Tree, bool> memo;
    std::unordered_set<Tree>       seen;
    std::vector<Tree>              work{L};
    int                            samp = 0, settling = 0;
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        Tree var, body;
        if (isRec(t, var, body)) {
            if (body != nullptr) work.push_back(body);
            continue;
        }
        for (Tree b : t->branches()) work.push_back(b);
        xtended* p = (xtended*)sigXtendedData(t);
        if (p && costly.count(p) && t->getType() && getCertifiedSigType(t)->variability() == kSamp) {
            samp++;
            bool all = true;
            for (Tree b : t->branches()) all = all && (isNum(b) || settles(b, memo));
            if (all && getCertifiedSigType(t)->nature() == kReal) {
                Tree key = settlingCallKey();
                setProperty(t, key, key);
                settling++;
            }
        }
    }
    if (getenv("FAUST_TRACE_MEMO")) {
        std::cerr << "MEMO-TRACE costly-samp " << samp << " settling " << settling << std::endl;
    }
    if (getenv("FAUST_TRACE_SETTLE")) {
        censusSettlingCone(L, costly);
    }
}

static Tree pairedCallKey()
{
    static const PropertyKey key("PAIREDCALL", false);
    return key();
}

bool isPairedCall(Tree t)
{
    Tree v;
    return getProperty(t, pairedCallKey(), v);
}

void ComputeForm::markPairedCalls(Tree L)
{
    // the sine and the cosine of each argument : a node is the only sine, or the only cosine, of its
    // argument. The tables are read by key only, and the marks do not depend on the order of the visit
    std::unordered_map<Tree, Tree> sines, cosines;  // argument -> the node
    std::unordered_set<Tree>       seen;
    std::vector<Tree>              work{L};
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        Tree var, body, content;
        if (isRec(t, var, body)) {
            if (body != nullptr) work.push_back(body);
            continue;
        }
        if (isSigGen(t, content)) {
            // the generator of a table is compiled apart, in a loop of its own, where no call of the
            // program can be joined with one of its calls : its sines and cosines make no pair
            continue;
        }
        for (Tree b : t->branches()) work.push_back(b);
        xtended* p = (xtended*)sigXtendedData(t);
        if (p == gGlobal->gSinPrim) {
            sines[t->branch(0)] = t;
        } else if (p == gGlobal->gCosPrim) {
            cosines[t->branch(0)] = t;
        }
    }
    int pairs = 0;
    Tree key  = pairedCallKey();
    for (const auto& s : sines) {
        auto c = cosines.find(s.first);
        if (c != cosines.end()) {
            setProperty(s.second, key, key);
            setProperty(c->second, key, key);
            pairs++;
        }
    }
    if (getenv("FAUST_TRACE_PAIRS")) {
        std::cerr << "PAIRS-TRACE sines " << sines.size() << " cosines " << cosines.size() << " pairs " << pairs
                  << std::endl;
    }
}

void ComputeForm::censusSettlingCone(Tree L, const std::unordered_set<xtended*>& costly)
{
    // the census of the regime where every smoother of a slow target and pole has reached it :
    // the operations computed at the sample rate, those of the cone that then stays constant
    // (settles), the smoothers, the costly calls, the frontier (the values of the cone read
    // outside it) and the delays inside the cone
    std::unordered_map<Tree, bool> memo, viaIrm;
    std::unordered_set<Tree>       seen, frontier;
    std::vector<Tree>              work{L};
    int ops = 0, cone = 0, irms = 0, costlyOps = 0, costlyCone = 0, delays = 0, coneIrm = 0, costlyIrm = 0;
    // a node of the cone reaches a smoother ; the others settle only through delays of slow values
    std::function<bool(Tree)> reachesIrm = [&](Tree t) {
        auto it = viaIrm.find(t);
        if (it != viaIrm.end()) {
            return it->second;
        }
        viaIrm[t] = false;
        Tree    x, p;
        IrmForm f;
        bool    r = isSigIRM(t, x, p) || isCfIrm(t, x, p, f);
        if (!r && t->getType() && getCertifiedSigType(t)->variability() == kSamp) {
            for (Tree b : t->branches()) {
                if (b->getType() && reachesIrm(b)) {
                    r = true;
                    break;
                }
            }
        }
        viaIrm[t] = r;
        return r;
    };
    auto isOp = [](Tree t) {
        int  i;
        Tree g;
        return t->arity() > 0 && t->getType() && getCertifiedSigType(t)->variability() == kSamp && !isProj(t, &i, g) &&
               !isSigInput(t, &i);
    };
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        Tree var, body;
        if (isRec(t, var, body)) {
            if (body != nullptr) work.push_back(body);
            continue;
        }
        for (Tree b : t->branches()) work.push_back(b);
        if (!isOp(t)) {
            continue;
        }
        Tree     x, p, d;
        IrmForm  f;
        xtended* xt   = (xtended*)sigXtendedData(t);
        bool     c    = settles(t, memo);
        bool     cost = xt && costly.count(xt);
        bool     irm  = isSigIRM(t, x, p) || isCfIrm(t, x, p, f);
        ops++;
        costlyOps += cost;
        if (c) {
            cone++;
            costlyCone += cost;
            if (std::string(getenv("FAUST_TRACE_SETTLE")) == "2") {
                std::cerr << "SETTLE-NODE " << ppsig(t, 3) << std::endl;
            }
            if (reachesIrm(t)) {
                coneIrm++;
                costlyIrm += cost;
            }
            irms += irm;
            delays += isSigDelay(t, x, d);
        } else {
            for (Tree b : t->branches()) {
                if (b->getType() && isOp(b) && settles(b, memo)) {
                    frontier.insert(b);
                }
            }
        }
    }
    std::cerr << "SETTLE-TRACE samp-ops " << ops << " cone " << cone << " irm " << irms << " costly " << costlyOps
              << " costly-cone " << costlyCone << " frontier " << frontier.size() << " cone-delays " << delays
              << " cone-irm " << coneIrm << " costly-irm " << costlyIrm << std::endl;
}

Tree ComputeForm::translate(Tree t)
{
    Tree r = signalTransform(t, Translation(fSource), fImage);
    annotate();
    return r;
}

void ComputeForm::annotate()
{
    for (const auto& [src, dst] : fImage) {
        if (dst == src) {
            continue;
        }
        // the type of the source : the same value. A node the translation rebuilds may be a
        // tree an earlier stage built, with the type of a typing that deferred its intervals
        // (typedAttributes.hh) : it takes the certified type of its source as well
        if (src->getType() != nullptr &&
            (dst->getType() == nullptr || getSigType(dst)->hasDeferredInterval())) {
            setSigType(dst, getSigType(src));
        }
    }
}

Tree ComputeForm::remap(Tree t)
{
    if (t == nullptr) {
        return t;
    }
    auto it = fImage.find(t);
    if (it != fImage.end()) {
        return it->second;
    }
    if (t->arity() == 0) {
        return t;
    }
    tvec br;
    br.reserve(t->arity());
    bool changed = false;
    for (Tree b : t->branches()) {
        br.push_back(remap(b));
        changed = changed || br.back() != b;
    }
    if (!changed) {
        return t;
    }
    Tree r = tree(t->node(), br);
    if (t->getType() != nullptr && r->getType() == nullptr) {
        setSigType(r, getSigType(t));
    }
    return r;
}
