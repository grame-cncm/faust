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
#include <cmath>
#include <set>
#include <unordered_set>
#include <vector>
#include <map>

#include "aterm.hh"
#include "double_double.hh"
#include "valueOrder.hh"
#include "global.hh"
#include "sigs-state.hh"
#include "ppsig.hh"
#include "xtended.hh"
#include "sigtype.hh"
#include "exception.hh"

using namespace std;

typedef map<Tree, mterm, treeorder> SM;

aterm::aterm()
{
}

/**
 * Create a aterm from a tree expression
 */
aterm::aterm(Tree t)
{
#ifdef TRACE
    cerr << "aterm::aterm (" << ppsig(t) << ")" << endl;
#endif
    *this += t;
#ifdef TRACE
    cerr << "aterm::aterm (" << ppsig(t) << ") : -> " << *this << endl;
#endif
}

/**
 * Add two terms trying to simplify the result
 */
Tree simplifyingAdd(Tree t1, Tree t2)
{
    faustassert(t1);
    faustassert(t2);

    if (isNum(t1) && isNum(t2)) {
        return addNums(t1, t2);

    } else if (isZero(t1)) {
        return t2;

    } else if (isZero(t2)) {
        return t1;

    } else if (t1->serial() <= t2->serial()) {
        return sigAdd(t1, t2);

    } else {
        return sigAdd(t2, t1);
    }
}

/**
 * The taps c[k] * x@k of FIR[x, c0, c1, ...], the null coefficients left out : what the
 * normal form reads of a FIR, which it writes again from them
 */
static std::vector<Tree> firTaps(Tree clk, const tvec& fir)
{
    std::vector<Tree> taps;
    Tree              x = fir[0];
    for (size_t k = 1; k < fir.size(); k++) {
        if (isZero(fir[k])) {
            continue;
        }
        int  i;
        Tree g;
        if (k == 1 && !isProj(x, &i, g)) {
            Tree t = sigMul(fir[k], x);
            taps.push_back(t);
        } else {
            // x@k, a recursive projection read at delay 0 written x@0 as the normal form does
            Tree amt = sigInt(int(k) - 1);
            Tree d   = sigDelay(clk, x, amt);
            Tree t = sigMul(fir[k], d);
            taps.push_back(t);
        }
    }
    return taps;
}

/**
 * The FIRs of a sum : the terms c * x@k of a same source x, and the terms k * FIR[x, ...]
 * (k a number, a scaled FIR read as its taps k * c[j] * x@j), are written as one
 * FIR[x, c0, c1, ...] when there are two of them or more : the source then appears once
 * (a factorization that kept a number out of a FIR left x in two terms). The coefficient
 * of a delay is the sum of its contributions, the missing delays a null coefficient.
 * The terms gathered count on the same clock, which becomes the clock of the FIR : the
 * first one met for the source ; a term of another clock is left as it is.
 * Records in taken the key of each term that a FIR takes ; the other written terms are
 * returned in written.
 */
static std::vector<Tree> writeFirs(const std::map<Tree, mterm, NormalFormTreeLess>& terms,
                                   std::set<Tree>& taken, std::vector<Tree>& written)
{
    // the contributions of each source, in the order of the terms (the sources in the
    // order of their first contribution)
    std::vector<Tree>                                        sources;
    std::map<Tree, std::map<int, aterm>, NormalFormTreeLess> coefs;
    std::map<Tree, std::vector<Tree>, NormalFormTreeLess>    keys;
    std::map<Tree, Tree, NormalFormTreeLess>                 clocks;
    // nullptr for a term of another clock than the one of its source
    auto contribution = [&](Tree clk, Tree x, Tree key) -> std::map<int, aterm>* {
        auto ck = clocks.find(x);
        if (clk != nullptr && ck != clocks.end() && ck->second != nullptr && ck->second != clk) {
            return nullptr;
        }
        if (coefs.find(x) == coefs.end()) {
            sources.push_back(x);
        }
        if (ck == clocks.end() || ck->second == nullptr) {
            clocks[x] = clk;
        }
        keys[x].push_back(key);
        return &coefs[x];
    };
    for (const auto& p : terms) {
        Tree  clk, x, k, f;
        int   d;
        mterm c;
        tvec  fir;
        if (p.second.isScaledFactor(k, f) && isSigFIR(f, clk, fir)) {
            auto* cx = contribution(clk, fir[0], p.first);
            if (cx == nullptr) {
                continue;
            }
            for (size_t j = 1; j < fir.size(); j++) {
                if (isZero(fir[j])) {
                    continue;
                }
                Tree t = sigMul(k, fir[j]);
                (*cx)[int(j) - 1] += t;
            }
        } else if (p.second.tapOf(clk, x, d, c)) {
            auto* cx = contribution(clk, x, p.first);
            if (cx != nullptr) {
                (*cx)[d] += c;
            }
        }
    }
    std::vector<Tree> firs;
    for (Tree x : sources) {
        if (keys[x].size() < 2 || clocks[x] == nullptr) {
            continue;  // a single tap, or a single scaled FIR : nothing to gather
        }
        taken.insert(keys[x].begin(), keys[x].end());
        // the coefficients, the trailing null ones left out
        std::map<int, Tree> cs;
        for (const auto& q : coefs[x]) {
            Tree c = q.second.normalizedTree();
            if (!isZero(c)) {
                cs[q.first] = c;
            }
        }
        if (cs.empty()) {
            continue;
        }
        if (cs.size() == 1) {
            // one tap left : the term c * x@d
            int  d  = cs.begin()->first;
            Tree c  = cs.begin()->second;
            Tree xd = x;
            if (d != 0) {
                Tree amt = sigInt(d);
                xd       = sigDelay(clocks[x], x, amt);
            }
            Tree t  = sigMul(c, xd);
            written.push_back(t);
            continue;
        }
        const int n = cs.rbegin()->first;
        tvec      fir{x};
        for (int d = 0; d <= n; d++) {
            auto it = cs.find(d);
            fir.push_back(it == cs.end() ? tree(0) : it->second);
        }
        firs.push_back(sigFIR(clocks[x], fir));
    }
    return firs;
}

Tree aterm::normalizedTree() const
{
    // a real affine sum of one monomial, of an exact root : a * (m - r)
    if (Tree t = rootWriting()) {
        return t;
    }
    // Sum(t0, ..., tn) is the chain ((t0 + t1) + ...) + tn : the order of its terms is its
    // association, for the intervals as for the code. The number first, then the terms by
    // increasing order, the positive ones before the negative ones neg(t) within an order :
    // the terms slower than the sum form a prefix of the chain, computed at their rate.
    // The audio-recursive terms (order 4) come last, negative then positive, the
    // late state-join. Within an order and a sign, the canonical order of the normal form.
    // A sum whose terms are all negative is the negation of the sum of their opposites.
    std::vector<Tree> P[5], N[5];
    Tree              number = tree(0);
    // the FIRs first : a FIR is a positive term of the order of its source
    std::set<Tree>    taken;
    std::vector<Tree> single;  // a gathering left with one tap
    for (Tree f : writeFirs(fSig2MTerms, taken, single)) {
        P[sigs::sigOrder(f)].push_back(f);
    }
    auto place = [&](const mterm& m) {
        if (m.isNegative()) {
            Tree t = m.normalizedTree(false, true);  // its opposite, a positive writing
            if (isNum(t)) {
                number = subNums(number, t);
            } else {
                N[sigs::sigOrder(t)].push_back(t);
            }
        } else {
            Tree t = m.normalizedTree();
            if (isNum(t)) {
                number = addNums(number, t);
            } else {
                P[sigs::sigOrder(t)].push_back(t);
            }
        }
    };
    for (const auto& p : fSig2MTerms) {
        if (!taken.count(p.first)) {
            place(p.second);
        }
    }
    for (Tree t : single) {
        place(mterm(t));
    }
    const bool hasNumber = !isZero(number);
    bool       positive  = hasNumber && !isNegative(number->node());
    for (int order = 0; order < 5; order++) {
        positive = positive || !P[order].empty();
    }
    // the terms, or their opposites when every term is negative
    const bool        opposite = !positive;
    std::vector<Tree> terms;
    auto              negative = [&](Tree t) {
        if (opposite) {
            terms.push_back(t);
        } else {
            Tree n = sigNeg(t);
            terms.push_back(n);
        }
    };
    if (hasNumber) {
        terms.push_back(opposite ? minusNum(number) : number);
    }
    for (int order = 0; order < 4; order++) {
        terms.insert(terms.end(), P[order].begin(), P[order].end());
        for (Tree t : N[order]) negative(t);
    }
    for (Tree t : N[4]) negative(t);
    terms.insert(terms.end(), P[4].begin(), P[4].end());

    if (terms.empty()) {
        return tree(0);
    }
    if (terms.size() == 1 && isNum(terms[0])) {
        return opposite ? minusNum(terms[0]) : terms[0];  // a number stays a number
    }
    Tree sum = (terms.size() == 1) ? terms[0] : sigSum(terms);
    return opposite ? sigNeg(sum) : sum;
}

/**
 * Print an aterm in a human readable format
 */
ostream& aterm::print(ostream& dst) const
{
    if (fSig2MTerms.empty()) {
        dst << "AZERO";
    } else {
        const char* sep = "";
        for (const auto& p : fSig2MTerms) {
            dst << sep << p.second;
            sep = " + ";
        }
    }

    return dst;
}

/**
 * m is k * s, k a number other than 1 and 0, s a sum (of power 1), its only factor : gives
 * s. With symbols beside the sum (k * g * (x - y)), k stays the coefficient of the product :
 * moving it into the sum would remove no duplication, and would split a weight k * g.
 */
static bool numberOverSum(const mterm& m, Tree& sum)
{
    Tree k = m.coefficient();
    if (isOne(k) || isZero(k) || !isNum(k) || m.factors().size() != 1) {
        return false;
    }
    const auto& p = *m.factors().begin();
    int         op;
    Tree        x, y;
    if (p.second == 1 && (isSigSum(p.first) || (isSigBinOp(p.first, &op, x, y) && (op == kAdd || op == kSub)))) {
        sum = p.first;
        return true;
    }
    return false;
}

/**
 * The rule of the root (LA-RACINE-DES-SOMMES-AFFINES). A real affine sum a*m + b of one
 * monomial m, a not 0, 1 or -1 and b not 0, whose root r = -b/a is exact and a number of the
 * program's precision, is written a*(m - r) : at m = r the code computes m - r = 0 exactly,
 * whatever the contraction of its operations, and the interval of m - r has the bound 0
 * there. Reading still distributes a number over a sum, so that like terms gather ; the root
 * is decided where the distribution happens, on the coefficients of the sum before their
 * products are rounded, and again on the gathered sum when it is written.
 */

// the precisions where the rule applies : single and double
static bool rootPrecision()
{
    return gGlobal->gFloatSize == 1 || gGlobal->gFloatSize == 2;
}

// x, finite, is a number of the program's precision
static bool inProgramPrecision(double x)
{
    if (!std::isfinite(x)) {
        return false;
    }
    return gGlobal->gFloatSize == 2 || double(static_cast<float>(x)) == x;
}

// the value of a number node, an int or a double ; real tells which
static bool coefValue(Tree n, double& v, bool& real)
{
    const Node& x = n->node();
    if (x.type() == kDoubleNode) {
        v    = x.getDouble();
        real = true;
        return true;
    }
    if (x.type() == kIntNode) {
        v    = double(x.getInt());
        real = false;
        return true;
    }
    return false;
}

// q = num / den exactly, a double
static bool exactQuotient(double num, double den, double& q)
{
    if (den == 0.0 || !std::isfinite(num) || !std::isfinite(den)) {
        return false;
    }
    q = num / den;
    if (!std::isfinite(q)) {
        return false;
    }
    const itv::DoubleDouble back = itv::ddMul({q, 0.0}, {den, 0.0});
    return back.hi == num && back.lo == 0.0;
}

// s = x + y exactly, a double
static bool exactSum(double x, double y, double& s)
{
    const itv::DoubleDouble r = itv::ddAdd({x, 0.0}, {y, 0.0});
    s                         = r.hi;
    return std::isfinite(r.hi) && r.lo == 0.0;
}

/**
 * The sum is a * m + b : one term a with factors, and at most one number b (nullptr when
 * there is none) ; msig is the signature of the monomial m
 */
bool aterm::affineTerms(const mterm*& a, const mterm*& b, Tree& msig) const
{
    a = nullptr;
    b = nullptr;
    for (const auto& p : fSig2MTerms) {
        if (!p.second.isNotZero()) {
            continue;
        }
        if (p.second.factors().empty()) {
            if (b) return false;
            b = &p.second;
        } else {
            if (a) return false;
            a    = &p.second;
            msig = p.first;
        }
    }
    return a != nullptr;
}

/**
 * The root r = -b/a of the sum a * m + b, b not 0, decided exactly on coefficients that are
 * numbers as the program wrote them (no error term) : r is then a number of the program's
 * precision exactly when the rule writes it
 */
bool aterm::exactRoot(Tree& msig, double& r) const
{
    const mterm *a, *b;
    if (!rootPrecision() || !affineTerms(a, b, msig) || !b) {
        return false;
    }
    double av, bv;
    bool   ar, br;
    if (!coefValue(a->coefficient(), av, ar) || !coefValue(b->coefficient(), bv, br)) {
        return false;
    }
    if (a->coefLo() != 0.0 || b->coefLo() != 0.0 || av == 0.0 || bv == 0.0) {
        return false;
    }
    return exactQuotient(-bv, av, r) && inProgramPrecision(r);
}

/**
 * m, added to or subtracted from the sum, changes the roots : a number changes the number of
 * every affine sum, a term of a monomial changes the coefficient of that monomial
 */
void aterm::forgetRoots(const mterm& m)
{
    if (fRoots.empty() || !m.isNotZero()) {
        return;
    }
    if (m.factors().empty()) {
        fRoots.clear();
    } else {
        Tree sig = m.signatureTree();
        fRoots.erase(sig);
    }
}

/**
 * The writing a * (m - r) of the sum a * m + b when it is a real affine sum of one monomial
 * whose root r is exact, nullptr otherwise. The root is the one decided at the distribution,
 * when the products of the sum still give it (within the error of their double-double
 * computation), or the one of the gathered sum, decided exactly on its coefficients. The
 * coefficient a is rounded once, as every written coefficient ; r is a number of the
 * program's precision. The inner sum is written as every sum, its number first : (-r + m).
 */
Tree aterm::rootWriting() const
{
    const mterm *a, *b;
    Tree         msig;
    if (!rootPrecision() || !affineTerms(a, b, msig) || !b) {
        return nullptr;
    }
    double av, bv;
    bool   ar, br;
    if (!coefValue(a->coefficient(), av, ar) || !coefValue(b->coefficient(), bv, br)) {
        return nullptr;
    }
    // a real coefficient : an integer product a * m wraps, a * (m - r) would not
    if (!ar || bv == 0.0 || av == 0.0 || ((av == 1.0 || av == -1.0) && a->coefLo() == 0.0)) {
        return nullptr;
    }
    double r     = 0.0;
    bool   found = false;
    if (auto it = fRoots.find(msig); it != fRoots.end()) {
        // the products a and b of the distribution, each within an error of about 2^-104 of
        // its value : a * r + b is then within about 2^-102 of b
        const itv::DoubleDouble ad{av, a->coefLo()}, bd{bv, b->coefLo()};
        const itv::DoubleDouble e = itv::ddAdd(itv::ddMul(ad, {it->second, 0.0}), bd);
        if (std::fabs(e.hi) <= std::ldexp(std::fabs(bv), -96)) {
            r     = it->second;
            found = true;
        }
    }
    if (!found) {
        Tree sig;
        found = exactRoot(sig, r);
    }
    if (!found) {
        return nullptr;
    }
    // the inner sum -r + m : the monomial with the coefficient 1, and the number -r
    aterm inner;
    mterm minusR(-r);
    inner += minusR;
    mterm unit = a->symbols();
    inner += unit;
    Tree s = inner.normalizedTree();
    // a * (-r + m)
    mterm product = a->coefficientTerm();
    product *= s;
    return product.normalizedTree();
}

/**
 * The comparison a * m + b op c, c a number, read as m op' t, t = (c - b) / a, when t is
 * exactly a number of the program's precision : op' is op when a > 0 (negative false), its
 * mirror when a < 0 (negative true). The comparison of the real values, which no longer
 * depends on the rounding of a * m + b. A sum written a * (m - r) gives t = r + c / a. Not
 * for an integer sum (a and b integers), whose computation wraps.
 */
bool aterm::comparisonThreshold(Tree c, Tree& m, Tree& t, bool& negative) const
{
    const mterm *a, *b;
    Tree         msig;
    if (!rootPrecision() || !affineTerms(a, b, msig)) {
        return false;
    }
    double av, bv = 0.0, cv;
    bool   ar, br = false, cr;
    if (!coefValue(a->coefficient(), av, ar) || !coefValue(c, cv, cr)) {
        return false;
    }
    if (b && !coefValue(b->coefficient(), bv, br)) {
        return false;
    }
    if (!(ar || br) || av == 0.0 || !std::isfinite(cv)) {
        return false;
    }
    if (av == 1.0 && a->coefLo() == 0.0 && !b) {
        return false;  // already m op c
    }
    double tv;
    bool   found = false;
    if (auto it = fRoots.find(msig); it != fRoots.end() && b) {
        // the sum a * (m - r) : t = r + c / a
        const double            r = it->second;
        const itv::DoubleDouble ad{av, a->coefLo()}, bd{bv, b->coefLo()};
        const itv::DoubleDouble e = itv::ddAdd(itv::ddMul(ad, {r, 0.0}), bd);
        if (std::fabs(e.hi) <= std::ldexp(std::fabs(bv), -96)) {
            double q;
            if (cv == 0.0) {
                tv    = r;
                found = true;
            } else if (a->coefLo() == 0.0 && exactQuotient(cv, av, q) && exactSum(r, q, tv)) {
                found = true;
            }
        }
    }
    if (!found) {
        if (a->coefLo() != 0.0 || (b && b->coefLo() != 0.0)) {
            return false;
        }
        double num;
        if (!exactSum(cv, -bv, num) || !exactQuotient(num, av, tv)) {
            return false;
        }
    }
    if (!inProgramPrecision(tv)) {
        return false;
    }
    negative   = av < 0.0;
    mterm unit = a->symbols();
    m          = unit.normalizedTree();
    t          = tree(tv);
    return true;
}

/**
 * Add in place an additive expression tree. Go down recursively looking
 * for additions and substractions
 */
const aterm& aterm::operator+=(Tree t)
{
    int  op;
    Tree x, y;

    faustassert(t);

    if (isSigBinOp(t, &op, x, y) && (op == kAdd)) {
        *this += x;
        *this += y;

    } else if (isSigBinOp(t, &op, x, y) && (op == kSub)) {
        *this += x;
        *this -= y;

    } else if (isSigNeg(t, x)) {
        *this -= x;

    } else if (tvec subs; isSigSum(t, subs)) {
        for (Tree u : subs) *this += u;

    } else if (tvec fir; isSigFIR(t, fir)) {
        for (Tree u : firTaps(sigClock(t), fir)) *this += u;

    } else {
        mterm m(t);
        *this += m;
    }
    return *this;
}

/**
 * Substract in place an additive expression tree. Go down to recursively looking
 * for additions and substractions
 */
const aterm& aterm::operator-=(Tree t)
{
    int  op;
    Tree x, y;

    faustassert(t);

    if (isSigBinOp(t, &op, x, y) && (op == kAdd)) {
        *this -= x;
        *this -= y;

    } else if (isSigBinOp(t, &op, x, y) && (op == kSub)) {
        *this -= x;
        *this += y;

    } else if (tvec subs; isSigSum(t, subs)) {
        for (Tree u : subs) *this -= u;

    } else if (tvec fir; isSigFIR(t, fir)) {
        for (Tree u : firTaps(sigClock(t), fir)) *this -= u;

    } else if (isSigNeg(t, x)) {
        *this += x;

    } else {
        mterm m(t);
        *this -= m;
    }
    return *this;
}

/**
 * Add in place an mterm
 */
const aterm& aterm::operator+=(const mterm& m)
{
#ifdef TRACE
    cerr << *this << " aterm::+= " << m << endl;
#endif
    Tree sum;
    if (numberOverSum(m, sum)) {
        // a number times a sum : the number is distributed, it duplicates no symbol. When
        // the sum is affine, of an exact root r, its products keep that root : it is noted
        // for the writing (rootWriting), unless the monomial was already there with another
        // root, or without one
        Tree   k = m.coefficient();
        aterm  inner(sum);
        Tree   msig;
        double r;
        bool   root = inner.exactRoot(msig, r);
        if (root) {
            auto it  = fSig2MTerms.find(msig);
            bool had = (it != fSig2MTerms.end()) && it->second.isNotZero();
            if (had) {
                auto rt = fRoots.find(msig);
                root    = (rt != fRoots.end()) && rt->second == r;
            }
        }
        bool real = true;
        for (const auto& q : inner.fSig2MTerms) {
            mterm kq = q.second;
            kq *= k;
            real = real && (!kq.isNotZero() || kq.coefficient()->node().type() == kDoubleNode);
            *this += kq;
        }
        if (root && real) {
            fRoots[msig] = r;
        } else if (root) {
            fRoots.erase(msig);
        }
        return *this;
    }
    forgetRoots(m);
    Tree signature = m.signatureTree();
#ifdef TRACE
    cerr << "signature " << *signature << endl;
#endif
    SM::const_iterator p = fSig2MTerms.find(signature);
    if (p == fSig2MTerms.end()) {
        // its a new mterm
        fSig2MTerms.insert(make_pair(signature, m));
    } else {
        // we already have a mterm of same signature, we add them together
        fSig2MTerms[signature] += m;
    }
    return *this;
}

/**
 * Substract in place an mterm
 */
const aterm& aterm::operator-=(const mterm& m)
{
    // cerr << *this << " aterm::-= " << m << endl;
    if (Tree sum; numberOverSum(m, sum)) {
        return *this += m * mterm(-1);  // the distribution of operator+=
    }
    forgetRoots(m);
    Tree sig = m.signatureTree();
    // cerr << "signature " << *sig << endl;
    SM::const_iterator p = fSig2MTerms.find(sig);
    if (p == fSig2MTerms.end()) {
        // its a new mterm
        fSig2MTerms.insert(make_pair(sig, m * mterm(-1)));
    } else {
        fSig2MTerms[sig] -= m;
    }
    return *this;
}

/**
 * A term k * S^n * R, S a sum and n a small positive power, is developed when one of
 * its developed terms cancels a non constant term of the sum :
 * (f + 4c)^2 - 16c^2 -> f^2 + 8fc. The cancelled value appeared twice, in S and in the
 * other term, and the interval of the difference lost that the two occurrences cancel.
 * Otherwise the term is kept : developing a product by a sum repeats the factors of the
 * product, and a cancelled number is no gain (1 - (1 - x)^2 is better than 2x - x^2).
 * The trial creates no tree : the order of the normal form follows the creation of the
 * trees, a tree created by a trial that is not adopted would reorder other sums.
 */
namespace {
struct Monomial {
    num                                     coef;
    std::map<Tree, int, NormalFormTreeLess> factors;
};

Monomial monomialOf(const mterm& m)
{
    Monomial r;
    isNum(m.coefficient(), r.coef);
    r.factors = m.factors();
    return r;
}

Monomial product(const Monomial& a, const Monomial& b)
{
    Monomial r{a.coef * b.coef, a.factors};
    for (const auto& f : b.factors) {
        if ((r.factors[f.first] += f.second) == 0) {
            r.factors.erase(f.first);
        }
    }
    return r;
}
}  // namespace

static bool developmentCancels(const std::map<Tree, mterm, NormalFormTreeLess>& terms, Tree key,
                               const mterm& m, Tree s, int n)
{
    const size_t maxTerms = 64;
    tvec         subs;
    isSigSum(s, subs);
    std::vector<Monomial> sum;
    for (Tree u : subs) {
        sum.push_back(monomialOf(mterm(u)));
    }
    Monomial rest = monomialOf(m);
    rest.factors.erase(s);
    std::vector<Monomial> dev{rest};
    for (int i = 0; i < n; i++) {
        if (dev.size() * sum.size() > maxTerms) {
            return false;
        }
        std::vector<Monomial> next;
        for (const Monomial& a : dev) {
            for (const Monomial& b : sum) {
                Monomial c = product(a, b);
                auto     it = std::find_if(next.begin(), next.end(), [&](const Monomial& x) {
                    return x.factors == c.factors;
                });
                if (it == next.end()) {
                    next.push_back(c);
                } else {
                    it->coef = it->coef + c.coef;
                }
            }
        }
        dev = next;
    }
    for (const Monomial& d : dev) {
        if (double(d.coef) == 0 || d.factors.empty()) {
            continue;  // a number is not a value that repeats : its cancellation is no gain
        }
        for (const auto& t : terms) {
            if (t.first != key && t.second.isNotZero() && t.second.factors() == d.factors) {
                num c;
                isNum(t.second.coefficient(), c);
                if (double(c + d.coef) == 0) {
                    return true;
                }
            }
        }
    }
    return false;
}

void aterm::expandCancellations()
{
    const int maxPower = 3;
    for (int budget = 16, changed = 1; changed && budget > 0; budget--) {
        changed = 0;
        for (const auto& p : fSig2MTerms) {
            if (!p.second.isNotZero()) {
                continue;
            }
            for (const auto& q : p.second.factors()) {
                if (q.second < 1 || q.second > maxPower || !isSigSum(q.first) ||
                    !developmentCancels(fSig2MTerms, p.first, p.second, q.first, q.second)) {
                    continue;
                }
                // the development : (k * R) * S * ... * S, added to the other terms, the
                // terms of S read as the trial reads them
                tvec subs;
                isSigSum(q.first, subs);
                std::vector<mterm> dev{p.second.withoutFactorsOf(mterm(q.first))};
                for (int i = 0; i < q.second; i++) {
                    std::vector<mterm> next;
                    for (const mterm& a : dev) {
                        for (Tree u : subs) {
                            next.push_back(a * mterm(u));
                        }
                    }
                    dev = next;
                }
                aterm r(*this);
                r.fSig2MTerms.erase(p.first);
                for (const mterm& m : dev) {
                    r += m;
                }
                *this   = r;
                changed = 1;
                break;
            }
            if (changed) {
                break;
            }
        }
    }
}

/**
 * The conditions : a comparison, or the & and | of two conditions. Their value is 0 or 1.
 */
static bool isCondition(Tree t)
{
    int  op;
    Tree x, y;
    if (!isSigBinOp(t, &op, x, y)) {
        return false;
    }
    if (op == kGT || op == kLT || op == kGE || op == kLE || op == kEQ || op == kNE) {
        return true;
    }
    return (op == kAND || op == kOR) && isCondition(x) && isCondition(y);
}

/**
 * The signals whose values are integers : the integer numbers, the conditions, the
 * buttons and checkboxes (0 or 1), the conversions to an integer, and the conversion to a
 * float of an integer signal
 */
static bool isIntegerValued(Tree t)
{
    int  i;
    Tree x;
    return isSigInt(t, &i) || isCondition(t) || isSigButton(t) || isSigCheckbox(t) ||
           isSigIntCast(t) || (isSigFloatCast(t, x) && isIntegerValued(x));
}

static bool numberValue(Tree t, double& v)
{
    int i;
    if (isSigInt(t, &i)) {
        v = i;
        return true;
    }
    return isSigReal(t, &v);
}

/**
 * A condition on an integer signal x read as a half line of integers : x >= m (upper
 * false) or x <= m (upper true). A condition c is itself c >= 1.
 */
static bool integerHalfLine(Tree t, Tree& x, double& m, bool& upper)
{
    int    op;
    Tree   a, b;
    double k;
    if (isSigBinOp(t, &op, a, b) && op != kAND && op != kOR && op != kEQ && op != kNE) {
        if (numberValue(b, k) && isIntegerValued(a)) {
            x = a;
        } else if (numberValue(a, k) && isIntegerValued(b)) {
            x = b;
            // k op x is x op' k, the comparison mirrored
            op = (op == kGT) ? kLT : (op == kLT) ? kGT : (op == kGE) ? kLE : kGE;
        } else {
            return false;
        }
        switch (op) {
            case kGT: m = std::floor(k) + 1, upper = false; return true;
            case kGE: m = std::ceil(k), upper = false; return true;
            case kLT: m = std::ceil(k) - 1, upper = true; return true;
            default: m = std::floor(k), upper = true; return true;  // kLE
        }
    }
    if (isCondition(t)) {
        x = t, m = 1, upper = false;
        return true;
    }
    return false;
}

/**
 * Whether b is the negation of the condition a, decided on the trees as they are (no
 * tree is created) : a comparison and its negation, the same half line of integers on
 * both sides of a bound (a button is 0 or 1 : trig > 0 and trig < 1), and De Morgan.
 * The negation of a comparison is exact for the values that are not NaN.
 */
static bool isNegation(Tree a, Tree b)
{
    int  opa, opb;
    Tree xa, ya, xb, yb;
    if (isSigBinOp(a, &opa, xa, ya) && isSigBinOp(b, &opb, xb, yb)) {
        auto negated = [](int op) -> int {
            switch (op) {
                case kGT: return kLE;
                case kLT: return kGE;
                case kGE: return kLT;
                case kLE: return kGT;
                case kEQ: return kNE;
                case kNE: return kEQ;
                default: return -1;
            }
        };
        auto mirrored = [](int op) -> int {
            switch (op) {
                case kGT: return kLT;
                case kLT: return kGT;
                case kGE: return kLE;
                case kLE: return kGE;
                default: return op;
            }
        };
        if (negated(opa) >= 0) {
            if (opb == negated(opa) && xa == xb && ya == yb) {
                return true;
            }
            if (opb == negated(mirrored(opa)) && xa == yb && ya == xb) {
                return true;
            }
        }
        // De Morgan : not (p & q) = (not p) | (not q), and the converse
        if ((opa == kAND && opb == kOR) || (opa == kOR && opb == kAND)) {
            if (isCondition(a) && isCondition(b) &&
                ((isNegation(xa, xb) && isNegation(ya, yb)) ||
                 (isNegation(xa, yb) && isNegation(ya, xb)))) {
                return true;
            }
        }
    }
    Tree   x1, x2;
    double m1, m2;
    bool   u1, u2;
    if (integerHalfLine(a, x1, m1, u1) && integerHalfLine(b, x2, m2, u2) && x1 == x2 && u1 != u2) {
        // x >= m and x <= m - 1 share no integer and leave none out
        return u1 ? (m1 == m2 - 1) : (m2 == m1 - 1);
    }
    return false;
}

/**
 * The condition held by a factor of a term : c, or float(c)
 */
static bool conditionOf(Tree f, Tree& c)
{
    Tree x;
    if (isSigFloatCast(f, x)) {
        f = x;
    }
    if (isCondition(f)) {
        c = f;
        return true;
    }
    return false;
}

/**
 * A * [c] + B * [not c], [c] the value 0 or 1 of a condition, is written select2(c, B, A) :
 * the two terms are never both non null, and the interval of the sum no longer adds the
 * two values (asympT60 of instruments.lib : 0.03 * [c] + 0.996 * [not c] stays in [0, 1]).
 * The condition and its negation are found without creating trees.
 */
void aterm::extractSelects()
{
    for (bool changed = true; changed;) {
        changed = false;
        // the first pair of terms A * [c] and B * [not c]
        Tree k1 = nullptr, k2 = nullptr, f1 = nullptr, f2 = nullptr, c1 = nullptr;
        for (const auto& p1 : fSig2MTerms) {
            if (k1 == nullptr && p1.second.isNotZero()) {
                for (Tree g1 : p1.second.unitFactors()) {
                    Tree d1;
                    if (k1 != nullptr || !conditionOf(g1, d1)) {
                        continue;
                    }
                    for (const auto& p2 : fSig2MTerms) {
                        if (k1 != nullptr || p2.first == p1.first || !p2.second.isNotZero()) {
                            continue;
                        }
                        for (Tree g2 : p2.second.unitFactors()) {
                            Tree d2;
                            if (k1 == nullptr && conditionOf(g2, d2) && isNegation(d1, d2)) {
                                k1 = p1.first, f1 = g1, c1 = d1;
                                k2 = p2.first, f2 = g2;
                            }
                        }
                    }
                }
            }
        }
        if (k1 == nullptr) {
            break;
        }
        mterm a  = fSig2MTerms[k1].withoutFactorsOf(mterm(f1));
        mterm b  = fSig2MTerms[k2].withoutFactorsOf(mterm(f2));
        Tree  ta = a.normalizedTree();
        Tree  tb = b.normalizedTree();
        Tree  s  = sigSelect2(c1, tb, ta);
        fSig2MTerms.erase(k1);
        fSig2MTerms.erase(k2);
        *this += mterm(s);
        changed = true;
    }
}

/**
 * The compound operations frac and cfrac. A sum holding k*S and -k*floor(S) (resp.
 * -k*rint(S)), every term of k*S present with its exact coefficient, is rewritten
 * with k*frac(S) (resp. k*cfrac(S)) : the operand then appears once, and its interval
 * no longer loses that S - floor(S) lies in [0, 1] (the dependency problem).
 */
void aterm::extractRemainders()
{
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& p : fSig2MTerms) {
            Tree coef, f;
            if (!p.second.isScaledFactor(coef, f) || f->arity() != 1) {
                continue;
            }
            xtended*   round   = static_cast<xtended*>(sigXtendedData(f));
            const bool isFloor = round != nullptr && round == gGlobal->gFloorPrim;
            if (!isFloor && (round == nullptr || round != gGlobal->gRintPrim)) {
                continue;
            }
            Tree  x = f->branch(0);
            mterm k(minusNum(coef));
            aterm X(x);
            bool  present = !X.fSig2MTerms.empty();
            for (const auto& q : X.fSig2MTerms) {
                auto it = fSig2MTerms.find(q.first);
                if (it == fSig2MTerms.end() || it->first == p.first) {
                    present = false;
                    break;
                }
                mterm d = it->second;
                d -= q.second * k;
                if (d.isNotZero()) {
                    present = false;
                    break;
                }
            }
            if (!present) {
                continue;
            }
            Tree key = p.first;
            for (const auto& q : X.fSig2MTerms) {
                fSig2MTerms.erase(q.first);
            }
            fSig2MTerms.erase(key);
            Tree r = isFloor ? sigFrac(x) : sigCfrac(x);
            *this += mterm(r) * k;
            changed = true;
            break;
        }
    }
}

/**
 * w is 1 - c, c not a number : a binary 1 - c, or the Sum(1, neg(t1), ..., neg(tn)) of the
 * normal form, c being t1 or the Sum(t1, ..., tn) of the same terms in the same order
 * (the writing of t1 + ... + tn by the normal form)
 */
/**
 * c = 1 - w, as the normal form writes it, not a number
 */
static bool writtenComplement(Tree w, Tree& c)
{
    aterm complement(sigReal(1.0));
    complement -= w;
    c = complement.normalizedTree();
    return !isNum(c);
}

static bool complementOf(Tree w, Tree& c)
{
    int  op;
    Tree one, x;
    tvec ws;
    if (isSigBinOp(w, &op, one, x) && op == kSub && isOne(one)) {
        c = x;
        return !isNum(c);
    }
    if (!isSigSum(w, ws) || ws.size() < 2 || !isNum(ws[0])) {
        return false;
    }
    if (isOne(ws[0])) {
        tvec ts;
        bool negs = true;
        for (size_t i = 1; i < ws.size() && negs; i++) {
            negs = isSigNeg(ws[i], x);
            ts.push_back(x);
        }
        if (negs) {
            c = (ts.size() == 1) ? ts[0] : sigSum(ts);
            return !isNum(c);
        }
    }
    // a sum with a number, the distributed writing of a complement (51 - 0.25 f for
    // 1 - (0.25 f - 50)) : c is 1 - w as the normal form writes it
    return writtenComplement(w, c);
}

/**
 * t takes the values 0 and 1 only : a condition, a button, a checkbox, a logical
 * operation of such values, or one of them converted
 */
static bool isBooleanValued(Tree t)
{
    int  op;
    Tree x, y;
    if (isSigFloatCast(t, x) || isSigIntCast(t, x)) {
        return isBooleanValued(x);
    }
    if (isCondition(t) || isSigButton(t) || isSigCheckbox(t)) {
        return true;
    }
    return isSigBinOp(t, &op, x, y) && (op == kAND || op == kOR || op == kXOR) && isBooleanValued(x) &&
           isBooleanValued(y);
}

/**
 * (1 - c) * a + c * b : an interpolation, mix(c, a, b), when the weight c is continuous ; a
 * selection, select2(c, a, b), when c is 0 or 1 (isBooleanValued). Each node is one regime
 * of computation : the selection is exact, keeps the nature of its branches and ignores
 * the branch it does not choose, the interpolation rounds and reads both operands.
 */
static Tree mixOrSelect(Tree c, Tree a, Tree b)
{
    return isBooleanValued(c) ? sigSelect2(c, a, b) : sigMix(c, a, b);
}

/**
 * g, a weight times sign, is a number outside ]0, 1[ : A + g * (B - A) is then an
 * extrapolation (the state 2 * (s + v) - s of a TPT integrator is s + 2v), not a mix
 */
static bool extrapolates(const mterm& g, int sign)
{
    if (!g.factors().empty()) {
        return false;
    }
    num k;
    isNum(g.coefficient(), k);
    return !(double(k) * sign > 0 && double(k) * sign < 1);
}

/**
 * the weight w varies at every sample while A and the other terms of S (B) are slower :
 * A + w * (B - A) is then read with the wrong weight. The smoother written
 * E + y' * (1 - E), a constant E and its state y', is y' + E * (1 - y'), mix(E, y', 1), not
 * mix(y', E, 1) : the rule of the complementary weights (extractMixes) reads it so.
 */
static bool fastWeightOverSlowOperands(const mterm& w, const mterm& a, const tvec& subs, Tree inS)
{
    auto audio = [](const mterm& m) {
        for (const auto& f : m.factors()) {
            if (sigs::isAudioRate(f.first)) return true;
        }
        return false;
    };
    if (!audio(w) || audio(a)) {
        return false;
    }
    for (Tree u : subs) {
        if (u != inS && sigs::isAudioRate(u)) return false;
    }
    return true;
}

/**
 * An interpolation A + g * (B - A) is written mix(g, A, B) = (1 - g) * A + g * B : A, read
 * twice (as a term and, negated, in the difference), is read once, and the mix of a
 * weight g in [0, 1] lies between A and B. A is a term of the sum, g * S another one, S a
 * sum holding the term -A exactly ; B is S without it. A product with a negative
 * coefficient whose S holds +A is the same interpolation with S and g negated :
 * B - (1 - c) * (B - A) is mix(1 - c, B, A). A weight 1 - c is then written as its
 * complement, mix(c, A, B) for mix(1 - c, B, A), so that every writing of an
 * interpolation reaches the same node. The match compares the monomials.
 */
void aterm::extractLerps()
{
    for (;;) {
        Tree ka = nullptr, kg = nullptr, s = nullptr, inS = nullptr;
        bool negated = false;
        for (const auto& pg : fSig2MTerms) {
            if (!pg.second.isNotZero() || kg != nullptr) continue;
            for (const auto& q : pg.second.factors()) {
                tvec subs;
                if (q.second != 1 || !isSigSum(q.first, subs) || subs.size() < 2 || kg != nullptr) continue;
                for (Tree u : subs) {
                    if (kg != nullptr) break;
                    mterm mu(u);
                    for (const auto& pa : fSig2MTerms) {
                        if (pa.first == pg.first || !pa.second.isNotZero()) continue;
                        if (pa.second.factors() != mu.factors()) continue;
                        num ca, cu;
                        isNum(pa.second.coefficient(), ca);
                        isNum(mu.coefficient(), cu);
                        const mterm w = pg.second.withoutFactorsOf(mterm(q.first));
                        if (fastWeightOverSlowOperands(w, pa.second, subs, u)) continue;
                        if (double(ca + cu) == 0 && !extrapolates(w, 1)) {
                            ka = pa.first, kg = pg.first, s = q.first, inS = u, negated = false;
                            break;
                        }
                        if (double(ca - cu) == 0 && pg.second.isNegative() && !extrapolates(w, -1)) {
                            ka = pa.first, kg = pg.first, s = q.first, inS = u, negated = true;
                            break;
                        }
                    }
                }
            }
        }
        if (kg == nullptr) {
            return;
        }
        // the rewrite : A, B = S without the reading of A (negated with S), g = the term
        // without S (negated with S)
        tvec subs;
        isSigSum(s, subs);
        tvec rest;
        for (Tree u : subs) {
            if (u == inS) continue;
            Tree x;
            rest.push_back(!negated ? u : (isSigNeg(u, x) ? x : sigNeg(u)));
        }
        Tree  a  = fSig2MTerms[ka].normalizedTree();
        Tree  b  = (rest.size() == 1) ? rest[0] : sigSum(rest);
        mterm g  = fSig2MTerms[kg].withoutFactorsOf(mterm(s));
        Tree  tg = g.normalizedTree(false, negated);
        Tree  c;
        Tree  m = complementOf(tg, c) ? mixOrSelect(c, b, a) : mixOrSelect(tg, a, b);
        fSig2MTerms.erase(ka);
        fSig2MTerms.erase(kg);
        *this += mterm(m);
    }
}

/**
 * x and y are the same monomial up to the sign : sign * x == y
 */
static bool sameMonomial(const mterm& x, const mterm& y, int sign)
{
    if (x.factors() != y.factors()) {
        return false;
    }
    num cx, cy;
    isNum(x.coefficient(), cx);
    isNum(y.coefficient(), cy);
    return double(cx) * sign == double(cy);
}

/**
 * A mix and its own step : mix(c, A, B) + g * (B - A) is A + (c + g) * (B - A), written
 * mix(c + g, A, B) when g is c up to a constant (the weight stays a monomial). The state
 * s' = y + g * (x - s) of a TPT one-pole filter, whose output y = s + g * (x - s) is
 * revealed as mix(g, s, x), is then the smoother mix(2g, s, x) : each operand read once,
 * the step not repeated outside the mix. A difference A - B is the step negated. A scaled
 * mix is the same step : k * mix(c, A, B) + (1 - k) * A is mix(k * c, A, B) (the state
 * 2y - s of the same filter).
 */
void aterm::extractMixSteps()
{
    for (;;) {
        Tree km = nullptr, kg = nullptr, m = nullptr, s = nullptr;
        int  sign = 0;
        for (const auto& pm : fSig2MTerms) {
            const mterm& tm = pm.second;
            Tree         c, a, b;
            if (km != nullptr || !tm.isNotZero() || tm.factors().size() != 1 ||
                tm.factors().begin()->second != 1 || !isSigMix(tm.factors().begin()->first, c, a, b)) {
                continue;
            }
            num cm;
            if (!isNum(tm.coefficient(), cm)) {
                continue;
            }
            const Tree mn = tm.factors().begin()->first;
            mterm      ma(a), mb(b), mc(c);
            if (double(cm) != 1) {
                // k * mix(c, A, B) + (1 - k) * A
                mterm rest(ma);
                rest *= mterm(1.0 - double(cm));
                mterm w(c);
                w *= mterm(tm.coefficient());
                for (const auto& pa : fSig2MTerms) {
                    if (pa.first != pm.first && pa.second.isNotZero() && sameMonomial(rest, pa.second, 1) &&
                        !extrapolates(w, 1)) {
                        km = pm.first, kg = pa.first, m = mn, s = nullptr;
                        break;
                    }
                }
                continue;
            }
            for (const auto& pg : fSig2MTerms) {
                if (pg.first == pm.first || !pg.second.isNotZero() || km != nullptr) continue;
                for (const auto& q : pg.second.factors()) {
                    tvec subs;
                    if (q.second != 1 || !isSigSum(q.first, subs) || subs.size() != 2) continue;
                    mterm u0(subs[0]), u1(subs[1]);
                    int   sg = 0;
                    if ((sameMonomial(mb, u0, 1) && sameMonomial(ma, u1, -1)) ||
                        (sameMonomial(mb, u1, 1) && sameMonomial(ma, u0, -1))) {
                        sg = 1;
                    } else if ((sameMonomial(ma, u0, 1) && sameMonomial(mb, u1, -1)) ||
                               (sameMonomial(ma, u1, 1) && sameMonomial(mb, u0, -1))) {
                        sg = -1;
                    }
                    mterm g = pg.second.withoutFactorsOf(mterm(q.first));
                    if (sg == 0 || g.factors() != mc.factors()) continue;
                    if (sg < 0) {
                        g *= mterm(-1);
                    }
                    mterm w(c);
                    w += g;
                    if (w.isNotZero() && extrapolates(w, 1)) continue;
                    km = pm.first, kg = pg.first, m = mn, s = q.first, sign = sg;
                    break;
                }
            }
        }
        if (km == nullptr) {
            return;
        }
        Tree c, a, b;
        isSigMix(m, c, a, b);
        mterm w(c);
        if (s == nullptr) {
            w *= mterm(fSig2MTerms[km].coefficient());
        } else {
            mterm g = fSig2MTerms[kg].withoutFactorsOf(mterm(s));
            if (sign < 0) {
                g *= mterm(-1);
            }
            w += g;
        }
        fSig2MTerms.erase(km);
        fSig2MTerms.erase(kg);
        if (!w.isNotZero()) {
            *this += mterm(a);
            continue;
        }
        Tree tw = w.normalizedTree();
        Tree cc;
        *this += mterm(complementOf(tw, cc) ? mixOrSelect(cc, b, a) : mixOrSelect(tw, a, b));
    }
}

/**
 * The factors common to the operands q1 and q2 of a mix, with their least power, that are no
 * recursion (a projection, or its delay : the taps of a linear recursion stay where the IIR
 * reveal reads them), and no number
 */
static mterm commonOperandFactor(const mterm& q1, const mterm& q2)
{
    mterm g(1);
    for (const auto& f : q1.factors()) {
        auto it = q2.factors().find(f.first);
        if (it == q2.factors().end()) continue;
        const int p1 = f.second, p2 = it->second;
        if ((p1 > 0) != (p2 > 0)) continue;
        Tree x = f.first, y, n, gr;
        int  i;
        if (isSigDelay(x, y, n)) x = y;
        if (isProj(x, &i, gr)) continue;
        const int p = (p1 > 0) ? std::min(p1, p2) : std::max(p1, p2);
        mterm fp(f.first);
        for (int k = 1; k < std::abs(p); k++) fp *= mterm(f.first);
        if (p < 0) {
            g /= fp;
        } else {
            g *= fp;
        }
    }
    return g;
}

/**
 * The compound operation mix. A sum holding k*(1 - c)*A and k*c*B is rewritten with
 * mix(c, k*A, k*B) : the weight then appears once, and the interval of the mix no
 * longer loses that it lies between k*A and k*B (the dependency problem).
 */
void aterm::extractMixes()
{
    for (;;) {
        // find one pair (k*(1 - c)*A, k*c*B), then rewrite it outside of the iteration
        Tree  k1 = nullptr, k2 = nullptr, c = nullptr;
        mterm q1, q2;
        for (const auto& p1 : fSig2MTerms) {
            // the weights of the term : its factors, and, for a factor written around its
            // root, a * (m - r), the factor with the coefficient of the term (k * (m - r) is
            // the weight a * m + b of the distributed writing)
            struct Weight {
                Tree  w;
                mterm divisor;
                bool  scaled;
            };
            std::vector<Weight> weights;
            for (Tree f : p1.second.unitFactors()) {
                const mterm mf(f);
                weights.push_back({f, mf, false});
            }
            if (!isOne(p1.second.coefficient())) {
                for (Tree f : p1.second.unitFactors()) {
                    tvec fs;
                    if (isSigSum(f, fs) && fs.size() == 2 && isNum(fs[0])) {
                        mterm wm = p1.second.coefficientTerm();
                        wm *= f;
                        Tree wt = wm.normalizedTree();
                        weights.push_back({wt, wm, true});
                    }
                }
            }
            for (const Weight& wg : weights) {
                Tree         f  = wg.w;
                const mterm& mf = wg.divisor;
                // c : what f complements, a divisor of the other term (a product or a
                // ratio as well : the mterm of 44.1/SR is 44.1 * SR^-1)
                Tree x;
                if (!(wg.scaled ? writtenComplement(f, x) : complementOf(f, x))) {
                    continue;
                }
                const mterm mx(x);
                for (const auto& p2 : fSig2MTerms) {
                    // the other term divided by c : a ratio c = k/SR gives the target
                    // of the smoother c * (SR * d) + (1 - c) * y', which the normal form
                    // wrote 44.1 * d, back as d * SR
                    // a scaled weight divides the other term exactly : its complement, a
                    // reciprocal 1/m, would otherwise divide any term, multiplied by m
                    if (p2.first == p1.first ||
                        !(wg.scaled ? p2.second.hasDivisor(mx) : p2.second.hasDivisorUpToReciprocals(mx))) {
                        continue;
                    }
                    const mterm r1 = p1.second / mf;
                    const mterm r2 = p2.second / mx;
                    if (isZero(subNums(r1.coefficient(), r2.coefficient()))) {
                        k1 = p1.first, k2 = p2.first, c = x, q1 = r1, q2 = r2;
                        break;
                    }
                }
                if (k1) {
                    break;
                }
            }
            if (k1) {
                break;
            }
        }
        if (!k1) {
            return;
        }
        // mix is linear in its two operands : two negative operands give the negation of
        // the mix of their opposites, the sign carried by the sum (see the normal form of a
        // sum : the sign is carried by neg)
        const bool neg = q1.isNegative() && q2.isNegative();
        // a factor common to the two operands, a symbol that is no recursion, goes out of the
        // mix, which is linear : mix(c, x * A, x * B) = x * mix(c, A, B) reads x once, and a
        // sum of other multiples of x then gathers it (the factorization of normalizeAddTerm)
        mterm common = commonOperandFactor(q1, q2);
        if (common.complexity() > 0) {
            q1 = q1 / common;
            q2 = q2 / common;
        }
        Tree a = q1.normalizedTree(false, neg);
        Tree b = q2.normalizedTree(false, neg);
        fSig2MTerms.erase(k1);
        fSig2MTerms.erase(k2);
        mterm m(mixOrSelect(c, a, b));
        if (common.complexity() > 0) {
            m *= common;
        }
        if (neg) {
            *this -= m;
        } else {
            *this += m;
        }
    }
}

/**
 * The symmetric mix. x + y - x*y is mix(x, y, 1) = mix(y, x, 1) : a sum holding k*x, k*y and
 * -k*x*y, x and y symbols, is rewritten with k*mix(w, o, 1), each symbol then read once ; the
 * weight w is the first of the two by value (valueOrder.hh), the same whatever the
 * writing (the written forms (1 - x)*y + x and x*(1 - y) + y reach mix(x, y, 1) or
 * mix(y, x, 1), which the final placement brings to the same weight).
 */
void aterm::extractSymmetricMixes()
{
    for (;;) {
        Tree kxy = nullptr, kx = nullptr, ky = nullptr, x = nullptr, y = nullptr, k = nullptr;
        for (const auto& p : fSig2MTerms) {
            const mterm& m = p.second;
            if (!m.isNegative() || m.factors().size() != 2) {
                continue;
            }
            auto f1 = m.factors().begin();
            auto f2 = std::next(f1);
            if (f1->second != 1 || f2->second != 1 || isNum(f1->first) || isNum(f2->first)) {
                continue;
            }
            Tree kpos = subNums(tree(0), m.coefficient());
            auto px   = fSig2MTerms.find(mterm(f1->first).signatureTree());
            auto py   = fSig2MTerms.find(mterm(f2->first).signatureTree());
            if (px == fSig2MTerms.end() || py == fSig2MTerms.end() || px == py) {
                continue;
            }
            if (!isZero(subNums(px->second.coefficient(), kpos)) ||
                !isZero(subNums(py->second.coefficient(), kpos))) {
                continue;
            }
            kxy = p.first, kx = px->first, ky = py->first;
            x = f1->first, y = f2->first, k = kpos;
            break;
        }
        if (!kxy) {
            return;
        }
        fSig2MTerms.erase(kxy);
        fSig2MTerms.erase(kx);
        fSig2MTerms.erase(ky);
        Tree  w   = valueLess(x, y) ? x : y;
        Tree  o   = (w == x) ? y : x;
        Tree  one = sigReal(1.0);
        mterm m(mixOrSelect(w, o, one));
        m *= k;
        *this += m;
    }
}

/**
 * The compound operation tpt. A term holding g and (g + 1)^-k is rewritten with
 * tpt(g) * (g + 1)^-(k-1) : g then appears once, and the interval of g / (g + 1) no
 * longer loses that it lies in [0, 1[ for g >= 0 (the dependency problem).
 */
void aterm::extractTpts()
{
    for (;;) {
        Tree  key = nullptr, g = nullptr, d = nullptr;
        mterm m;
        for (const auto& p : fSig2MTerms) {
            if (p.second.tptFactors(g, d)) {
                key = p.first;
                m   = p.second;
                break;
            }
        }
        if (key == nullptr) {
            return;
        }
        fSig2MTerms.erase(key);
        mterm ratio(g);
        ratio /= mterm(d);
        mterm rest = m / ratio;
        mterm node(sigTpt(g));
        *this += rest * node;
    }
}

/**
 * The recursive sources a term reads otherwise than as a tap (the product of two audio
 * factors, a power) : a recursion read so is not linear, and never becomes an IIR.
 */
static std::unordered_set<Tree> nonlinearSources(const std::map<Tree, mterm, NormalFormTreeLess>& terms)
{
    std::unordered_set<Tree> sources;
    for (const auto& p : terms) {
        Tree  clk, src;
        int   d;
        mterm c;
        if (!p.second.isNotZero() || p.second.tapOf(clk, src, d, c)) {
            continue;
        }
        for (const auto& f : p.second.factors()) {
            Tree x = f.first, y, n;
            int  i;
            Tree g;
            if (isSigDelay(x, y, n)) {
                x = y;
            }
            if (isProj(x, &i, g)) {
                sources.insert(x);
            }
        }
    }
    return sources;
}

/**
 * A term c * y@k whose source y is a recursion : the feedback of a linear recursion, which
 * the normal form keeps as it is, so that the taps of a recursion gather into a FIR and the
 * recursion is revealed as an IIR (bounded by its gain, where a factor taken out of its
 * feedback would hide it). A source the sum also reads in a nonlinear term is not
 * protected : its recursion is no IIR, and the factorization reads it once
 * (y - p * w * y = y * (1 - p * w), within [0, y] for y >= 0 and p * w in [0, 1]).
 */
static bool isRecursiveTap(const mterm& m, const std::unordered_set<Tree>& nonlinear)
{
    Tree  clk, src;
    int   d;
    mterm c;
    int   i;
    Tree  g;
    return m.tapOf(clk, src, d, c) && isProj(src, &i, g) && nonlinear.count(src) == 0;
}

mterm aterm::greatestDivisor() const
{
    // The greatest common divisor of two terms, of the highest complexity, kept only for
    // its factors that leave every quotient : a factor still present in a quotient (y in
    // y + 3y^2 = y (1 + 3y)) is read as often after the factorization as before, and its
    // power, exact for an interval, would be lost. Never a number alone (complexity 0).
    // A term that cancelled (x - x, a null coefficient) divides nothing and is skipped.
    // The taps of a recursion are left out (isRecursiveTap).
    const std::unordered_set<Tree> nonlinear = nonlinearSources(fSig2MTerms);

    // the terms that may divide, in the order of the sum, decided once per term
    std::vector<const mterm*> terms;
    for (const auto& p : fSig2MTerms) {
        if (p.second.isNotZero() && !isRecursiveTap(p.second, nonlinear)) terms.push_back(&p.second);
    }

    // The common divisor of a pair, without the factors a quotient keeps : it depends on
    // the divisor alone, not on the pair (the same g + sum of g * x_i gives every pair the
    // divisor g), so it is computed once per divisor
    using Key = std::pair<Tree, std::vector<std::pair<Tree, int>>>;
    std::map<Key, mterm> kept;
    auto keep = [&](const mterm& g0) -> mterm {
        Key key(g0.coefficient(), std::vector<std::pair<Tree, int>>(g0.factors().begin(), g0.factors().end()));
        auto it = kept.find(key);
        if (it != kept.end()) return it->second;
        mterm g = g0;
        for (bool changed = true; changed && g.complexity() > 0;) {
            changed = false;
            for (const mterm* t : terms) {
                if (!t->hasDivisor(g)) continue;
                const mterm q  = *t / g;
                const mterm g2 = g.withoutFactorsOf(q);
                if (g2.complexity() < g.complexity()) {
                    g       = g2;
                    changed = true;
                    break;
                }
            }
        }
        kept.emplace(std::move(key), g);
        return g;
    };

    // A pair without a common factor has a gcd without symbols (complexity 0), which is never
    // chosen : only the pairs that share a factor are visited, in the order of the loop over
    // every pair (i, then j > i, increasing), so the divisor chosen is the same. A sum of
    // n distinct taps (a FIR) no longer costs n^2 gcds per normalization.
    // (keyed like the factors, so that a factor is found as gcd's find finds it)
    std::map<Tree, std::vector<size_t>, NormalFormTreeLess> termsOfFactor;
    for (size_t i = 0; i < terms.size(); i++) {
        for (const auto& f : terms[i]->factors()) termsOfFactor[f.first].push_back(i);
    }
    std::vector<size_t> partners;

    int   maxComplexity = 0;
    mterm maxGCD(1);
    for (size_t i = 0; i < terms.size(); i++) {
        partners.clear();
        for (const auto& f : terms[i]->factors()) {
            const std::vector<size_t>& sharing = termsOfFactor[f.first];
            partners.insert(partners.end(), std::upper_bound(sharing.begin(), sharing.end(), i), sharing.end());
        }
        std::sort(partners.begin(), partners.end());
        partners.erase(std::unique(partners.begin(), partners.end()), partners.end());
        for (size_t j : partners) {
            mterm g = gcd(*terms[i], *terms[j]);
            // only symbols are factored : a number duplicates none (its coefficient is dropped,
            // not divided out : an infinite coefficient divided by itself is NaN)
            g = g.symbols();
            if (g.complexity() > 0) g = keep(g);
            int complexity = g.complexity();
            if (complexity > maxComplexity) {
                maxComplexity = complexity;
                maxGCD        = g;
            }
        }
    }
    return maxGCD;
}

/**
 * Reorganize the aterm by factorizing d
 */
aterm aterm::factorize(const mterm& d)
{
    // cerr << "factorize : " << *this << " with " << d << endl;
    aterm A;
    aterm Q;

    // separate the multiple of m from the others
    const std::unordered_set<Tree> nonlinear = nonlinearSources(fSig2MTerms);
    for (const auto& p1 : fSig2MTerms) {
        mterm t = p1.second;
        if (t.hasDivisor(d) && !isRecursiveTap(t, nonlinear)) {
            mterm q = t / d;
            // cerr << "q = " << q << endl;
            Q += q;
            // cerr << "step Q = " << Q << endl;
        } else {
            A += t;
            // cerr << "step A = " << A << endl;
        }
    }

    // combines the two parts
    // cerr << "d.normalizedTree() " << ppsig(d.normalizedTree()) << endl;
    // cerr << "Q.normalizedTree() " << ppsig(Q.normalizedTree()) << endl;
    // Tree tt = sigMul(d.normalizedTree(), Q.normalizedTree());
    // cerr << "tt " << *tt << endl;

    // Tree ttt = sigAdd(
    Tree dn = d.normalizedTree();
    Tree qn = Q.normalizedTree();
    A += sigMul(dn, qn);
    // cerr << "Final A = " << A << endl;
    // cerr << "Final Tree " << *(A.normalizedTree()) << endl;
    return A;
}
