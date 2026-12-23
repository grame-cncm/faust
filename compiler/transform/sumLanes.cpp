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

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "rewrite.hh"
#include "decisionCone.hh"
#include "exception.hh"
#include "global.hh"
#include "typedAttributes.hh"
#include "sigtype.hh"
#include "sumLanes.hh"
#include "property.hh"

namespace {

const int kLanes = 4;  ///< the partial sums : the floats of a 128-bit vector

/// whether a term is subtracted by the sum that reads it (emitSum) : a negation or a
/// negative number
bool isSubtracted(Tree t)
{
    double v;
    int    i;
    Tree   x;
    return isSigNeg(t, x) || (isSigReal(t, &v) && v < 0) || (isSigInt(t, &i) && i < 0);
}

/// the opposite of a term : a number negated, neg(x) is x, x is neg(x), the same value
/// negated bit for bit
Tree opposite(Tree t)
{
    double v;
    int    i;
    Tree   x;
    if (isSigReal(t, &v)) {
        return sigReal(-v);
    }
    if (isSigInt(t, &i)) {
        return sigInt(-i);
    }
    if (isSigNeg(t, x)) {
        return x;
    }
    return sigNeg(t);
}

/// a term c * x : its real coefficient and its other factor, through the negations ; a
/// product of a real number and one other signal, or x alone (1 * x)
void coefficientOf(Tree t, double& c, Tree& x)
{
    double sign = 1;
    Tree   u, a, b;
    while (isSigNeg(t, u)) {
        sign = -sign;
        t    = u;
    }
    tvec   fs;
    double v, w;
    if (isSigProd(t, fs) && fs.size() == 2) {
        a = fs[0];
        b = fs[1];
    } else if (!isSigMul(t, a, b)) {
        a = b = nullptr;
    }
    if (a != nullptr && isSigReal(a, &v) && !isSigReal(b, &w)) {
        c = sign * v;
        x = b;
    } else if (a != nullptr && isSigReal(b, &v) && !isSigReal(a, &w)) {
        c = sign * v;
        x = a;
    } else {
        c = sign;
        x = t;
    }
}

/// the term c * x as the normal form writes it : the coefficient positive, the sign
/// carried by a negation ; x for 1, nullptr for 0
Tree scaledTerm(double c, Tree x)
{
    if (c == 0) {
        return nullptr;
    }
    Tree m = (std::fabs(c) == 1) ? x : sigProd({sigReal(std::fabs(c)), x});
    return (c < 0) ? sigNeg(m) : m;
}

/// a part of the balanced tree, with its sign : the value is sign * sum
struct Part {
    int  sign;
    Tree sum;
};

/// the sum of a lane : a lane whose terms are all subtracted is the opposite of the sum of
/// their opposites, so that no negation is computed (emitSum subtracts a negated term ; a
/// sum of negated terms only would be computed as a negation)
Part lanePart(const tvec& lane)
{
    bool all = !lane.empty();
    for (Tree t : lane) {
        all = all && isSubtracted(t);
    }
    if (!all) {
        return {1, (lane.size() == 1) ? lane[0] : sigSum(lane)};
    }
    tvec op;
    for (Tree t : lane) {
        op.push_back(opposite(t));
    }
    return {-1, (op.size() == 1) ? op[0] : sigSum(op)};
}

/// the parts added pairwise, level by level : ((p0 + p1) + (p2 + p3)), a negative part
/// subtracted : a - b, the same value bit for bit as a + (-b) or -(b - a)
Part balancedSum(std::vector<Part> parts)
{
    while (parts.size() > 1) {
        std::vector<Part> next;
        for (size_t k = 0; k + 1 < parts.size(); k += 2) {
            const Part& a = parts[k];
            const Part& b = parts[k + 1];
            if (a.sign > 0 && b.sign > 0) {
                next.push_back({1, sigSum({a.sum, b.sum})});
            } else if (a.sign > 0) {
                next.push_back({1, sigSum({a.sum, sigNeg(b.sum)})});
            } else if (b.sign > 0) {
                next.push_back({1, sigSum({b.sum, sigNeg(a.sum)})});
            } else {
                next.push_back({-1, sigSum({a.sum, b.sum})});
            }
        }
        if (parts.size() % 2) {
            next.push_back(parts.back());
        }
        parts = next;
    }
    return parts[0];
}

const size_t kChunk = 4;  ///< the terms of a lane added in a chain

/// the sum of a lane : chains of 4 consecutive terms, which a C++ compiler contracts into
/// fused multiply-adds, added as a balanced tree, the depth of a long lane in log2 of its
/// terms (StiffString, 100 terms in 4 lanes of 25 : g++ 1.65 -> 0.98 against master-dev
/// under -ffast-math). The lanes of a sum have the same shape, one vector per level for
/// the C++ compiler ; a lane of 4 terms or fewer stays one chain (a tree of 4 products costs
/// one operation more : karplus32 on an M1, 1.02 -> 1.07)
Part laneTree(const tvec& lane)
{
    if (lane.size() <= kChunk) {
        return lanePart(lane);
    }
    std::vector<Part> parts;
    for (size_t k = 0; k < lane.size(); k += kChunk) {
        tvec chunk(lane.begin() + k, lane.begin() + std::min(lane.size(), k + kChunk));
        parts.push_back(lanePart(chunk));
    }
    return balancedSum(parts);
}

/// the sample-rate terms rt[s..] in 4 partial sums added as a balanced tree, after the
/// slower terms rt[0..s) : interleaved, Sum(t0, t4, ...), Sum(t1, t5, ...), ..., or
/// contiguous, Sum(t0, ..., t(k-1)), Sum(tk, ...), ..., each a balanced tree
Tree laneSum(const tvec& rt, size_t s, LaneOrder order)
{
    std::vector<Part> parts;
    const size_t      n = rt.size() - s;
    for (size_t j = 0; j < size_t(kLanes); j++) {
        tvec lane;
        if (order == LaneOrder::kInterleaved) {
            for (size_t k = s + j; k < rt.size(); k += kLanes) {
                lane.push_back(rt[k]);
            }
        } else {
            // lane j : the terms n * j / 4 to n * (j + 1) / 4, at least 2 of them
            for (size_t k = s + n * j / kLanes; k < s + n * (j + 1) / kLanes; k++) {
                lane.push_back(rt[k]);
            }
        }
        parts.push_back(laneTree(lane));
    }
    Part fast = balancedSum(parts);
    Tree f    = (fast.sign > 0) ? fast.sum : sigNeg(fast.sum);
    if (s == 0) {
        return f;
    }
    tvec outer(rt.begin(), rt.begin() + s);
    outer.push_back(f);
    return sigSum(outer);
}

/// the depth in additions of n sample-rate terms in 4 partial sums : each lane of
/// ceil(n / 4) terms in chains of 4 added as a balanced tree, then two levels
int laneDepth(size_t n)
{
    size_t m = (n + kLanes - 1) / kLanes;
    if (m <= kChunk) {
        return int(m) - 1 + 2;
    }
    size_t chunks = (m + kChunk - 1) / kChunk;
    int    d      = 0;
    while ((size_t(1) << d) < chunks) {
        d++;
    }
    return int(kChunk) - 1 + d + 2;
}

/// the number of reads of every signal, one per branch that holds it ; nodes receives the
/// signals in the order of a depth-first walk
std::unordered_map<Tree, int> readCounts(Tree L, std::vector<Tree>& nodes)
{
    std::unordered_map<Tree, int> reads;
    std::unordered_set<Tree>      seen;
    std::vector<Tree>             work{L};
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
                reads[body]++;
                work.push_back(body);
            }
            continue;
        }
        for (int i = 0; i < t->arity(); i++) {
            reads[t->branch(i)]++;
            work.push_back(t->branch(i));
        }
    }
    return reads;
}

/// the gathering of the sums (step 3f.1) : which nested sums a sum takes in, decided on the
/// program before the rewrite
struct Gathering {
    const TypedAttributes&               exact;
    const std::unordered_set<Tree>&      cone;
    const std::unordered_map<Tree, int>& reads;
    std::unordered_set<Tree>             absorbed;  ///< spliced into the sum that reads them
    std::unordered_set<Tree>             roots;     ///< a sum that takes in nested sums
    std::unordered_map<Tree, size_t>     count;     ///< the sample-rate terms, gathered
    std::unordered_map<Tree, int>        depth;     ///< the depth in additions, as it is

    Gathering(const TypedAttributes& e, const std::unordered_set<Tree>& c,
              const std::unordered_map<Tree, int>& r)
        : exact(e), cone(c), reads(r)
    {
    }

    int readsOf(Tree t) const
    {
        auto it = reads.find(t);
        return (it == reads.end()) ? 0 : it->second;
    }

    /// a real sum outside the cone : its association may change
    bool open(Tree t) const
    {
        return isSigSum(t) && exact.nature(t) == kReal && cone.count(t) == 0;
    }

    /// the nested sum of a term u of an open sum, or nullptr : u, or u = neg(x), is a real
    /// sum at the sample rate, outside the cone, that the sum alone reads
    Tree nested(Tree u, bool& negated) const
    {
        Tree x;
        negated = isSigNeg(u, x) && readsOf(u) == 1;
        Tree t  = negated ? x : u;
        if (open(t) && exact.variability(t) == kSamp && readsOf(t) == 1) {
            return t;
        }
        negated = false;
        return nullptr;
    }

    /// the sample-rate terms of the sum S, its nested sums gathered
    size_t gatheredCount(Tree S)
    {
        auto it = count.find(S);
        if (it != count.end()) {
            return it->second;
        }
        tvec ts;
        isSigSum(S, ts);
        size_t n = 0;
        for (Tree u : ts) {
            bool neg;
            if (Tree t = nested(u, neg)) {
                n += gatheredCount(t);
            } else if (exact.variability(u) == kSamp) {
                n++;
            }
        }
        count[S] = n;
        return n;
    }

    /// the depth in additions of the sum S as the code computes it without the gathering :
    /// the chain of its sample-rate terms, a nested sum computed before it is added, or 4
    /// partial sums when it has at least 8 sample-rate terms, its slower terms first ; the
    /// slower terms are computed at their rate, a sum read elsewhere once, both ready
    int depthAsIs(Tree S)
    {
        auto it = depth.find(S);
        if (it != depth.end()) {
            return it->second;
        }
        tvec ts;
        isSigSum(S, ts);
        int    acc = -1, deepest = 0;
        size_t n = 0, s = 0;
        bool   slowFirst = true;
        for (Tree u : ts) {
            if (exact.variability(u) < kSamp) {
                slowFirst = slowFirst && n == 0;
                s++;
                continue;
            }
            n++;
            bool neg;
            Tree t = nested(u, neg);
            int  d = (t != nullptr) ? depthAsIs(t) : 0;
            deepest = std::max(deepest, d);
            acc     = (acc < 0) ? d : std::max(acc, d) + 1;
        }
        int r = std::max(acc, 0);
        if (slowFirst && n >= size_t(2 * kLanes)) {
            r = std::max(laneDepth(n), deepest + 3);
        }
        depth[S] = r;
        return r;
    }

    /// the sum R, read as a whole : it takes in its nested sums when the gathered sum has
    /// at least 8 sample-rate terms and its partial sums are less deep than the sum as it
    /// is ; otherwise each nested sum decides for itself (a staircase of nested sums,
    /// computed one after the other, is gathered ; a balanced tree of nested sums, or a
    /// short chain beside a nested sum, is not)
    void decide(Tree R)
    {
        tvec ts;
        isSigSum(R, ts);
        bool hasNested = false;
        for (Tree u : ts) {
            bool neg;
            hasNested = hasNested || nested(u, neg) != nullptr;
        }
        const size_t n = hasNested ? gatheredCount(R) : 0;
        if (hasNested && n >= size_t(2 * kLanes) && laneDepth(n) < depthAsIs(R)) {
            roots.insert(R);
            absorb(R);
            return;
        }
        for (Tree u : ts) {
            bool neg;
            if (Tree t = nested(u, neg)) {
                decide(t);
            }
        }
    }

    void absorb(Tree S)
    {
        tvec ts;
        isSigSum(S, ts);
        for (Tree u : ts) {
            bool neg;
            if (Tree t = nested(u, neg)) {
                absorbed.insert(t);
                absorb(t);
            }
        }
    }

    /// the terms of the sum S gathered hold a signal twice, or two numbers : 3f.3 merges them
    bool holdsLikeTerms(Tree S, std::unordered_set<Tree>& seen, int& numbers) const
    {
        tvec ts;
        isSigSum(S, ts);
        for (Tree u : ts) {
            bool neg;
            if (Tree t = nested(u, neg)) {
                if (holdsLikeTerms(t, seen, numbers)) {
                    return true;
                }
                continue;
            }
            double c, v;
            Tree   x;
            coefficientOf(u, c, x);
            if (isSigReal(x, &v)) {
                if (++numbers >= 2) {
                    return true;
                }
            } else if (!seen.insert(x).second) {
                return true;
            }
        }
        return false;
    }

    /// the sum R and its nested sums left as they are
    void release(Tree R)
    {
        roots.erase(R);
        absorbed.erase(R);
        tvec ts;
        isSigSum(R, ts);
        for (Tree u : ts) {
            bool neg;
            if (Tree t = nested(u, neg)) {
                release(t);
            }
        }
    }
};

/// the like terms c1 * x + c2 * x + ... of a gathered sum into one, (c1 + c2 + ...) * x, at
/// the place of the first (3f.3) : the nested sums held the shares of a same signal apart
std::vector<std::pair<Tree, int>> mergeLikeTerms(const std::vector<std::pair<Tree, int>>& terms)
{
    std::unordered_map<Tree, size_t>     first;  // x -> its index in like
    std::vector<std::pair<double, Tree>> like;
    std::vector<int>                     uses;
    std::vector<size_t>                  at(terms.size());
    for (size_t k = 0; k < terms.size(); k++) {
        double c, v;
        Tree   x;
        coefficientOf(terms[k].first, c, x);
        if (isSigReal(x, &v)) {
            at[k] = SIZE_MAX;
            continue;
        }
        auto it = first.find(x);
        if (it == first.end()) {
            first[x] = like.size();
            at[k]    = like.size();
            like.push_back({c, x});
            uses.push_back(1);
        } else {
            at[k] = it->second;
            like[it->second].first += c;
            uses[it->second]++;
        }
    }
    std::vector<std::pair<Tree, int>> merged;
    std::vector<bool>                 placed(like.size(), false);
    for (size_t k = 0; k < terms.size(); k++) {
        const size_t i = at[k];
        if (i == SIZE_MAX || uses[i] == 1) {
            merged.push_back(terms[k]);
        } else if (!placed[i]) {
            placed[i] = true;
            if (Tree t = scaledTerm(like[i].first, like[i].second)) {
                merged.push_back({t, terms[k].second});
            }
        }
    }
    return merged;
}

/// the terms of a gathered sum in the order of the normal form : the numbers added into one,
/// first, then the slower terms by rate, then the sample-rate terms ; s receives the number
/// of terms before the sample-rate ones
tvec orderedTerms(const std::vector<std::pair<Tree, int>>& terms, size_t& s)
{
    double sum  = 0;
    int    nums = 0;
    std::vector<std::pair<Tree, int>> rest;
    for (const auto& tv : terms) {
        double v;
        if (isSigReal(tv.first, &v)) {
            sum += v;
            nums++;
        } else {
            rest.push_back(tv);
        }
    }
    std::stable_sort(rest.begin(), rest.end(),
                     [](const auto& a, const auto& b) { return a.second < b.second; });
    tvec ts;
    if (nums > 0 && sum != 0) {
        ts.push_back(sigReal(sum));
    }
    s = ts.size();
    for (const auto& tv : rest) {
        ts.push_back(tv.first);
        if (tv.second < kSamp) {
            s++;
        }
    }
    return ts;
}

/// a gathered sum laid out : at least 8 sample-rate terms in partial sums, fewer in a
/// balanced tree, after the slower terms ts[0..s)
Tree layOut(const tvec& ts, size_t s, LaneOrder order)
{
    if (ts.size() - s >= size_t(2 * kLanes)) {
        return laneSum(ts, s, order);
    }
    std::vector<Part> parts;
    for (size_t k = s; k < ts.size(); k++) {
        parts.push_back(lanePart({ts[k]}));
    }
    if (parts.empty()) {
        return (ts.size() == 1) ? ts[0] : sigSum(ts.empty() ? tvec{sigReal(0.0)} : ts);
    }
    Part fast = balancedSum(parts);
    Tree f    = (fast.sign > 0) ? fast.sum : sigNeg(fast.sum);
    if (s == 0) {
        return f;
    }
    tvec outer(ts.begin(), ts.begin() + s);
    outer.push_back(f);
    return sigSum(outer);
}

Tree gatheredKey()
{
    static const PropertyKey key("GATHEREDSUM", false);
    return key();
}

/// the gathering of the sums (3f.1, 3f.3), then, given an order, their layout : without
/// one, a gathered sum stays one flat sum, marked for the layout to come
Tree gatherAndLay(Tree L, const LaneOrder* order, std::unordered_map<Tree, Tree>* image);

}  // namespace

Tree gatherSums(Tree L, std::unordered_map<Tree, Tree>* image)
{
    return gatherAndLay(L, nullptr, image);
}

Tree sumLanes(Tree L, LaneOrder order, std::unordered_map<Tree, Tree>* image)
{
    return gatherAndLay(L, &order, image);
}

namespace {

Tree gatherAndLay(Tree L, const LaneOrder* order, std::unordered_map<Tree, Tree>* image)
{
    const TypedAttributes                exact;
    const std::unordered_set<Tree>       cone  = decisionCone(L, /*discontinuities*/ false);
    std::vector<Tree>                    nodes;
    const std::unordered_map<Tree, int>  reads = readCounts(L, nodes);
    Gathering                            G(exact, cone, reads);
    {
        // the open sums that no open sum takes in are read as a whole
        std::unordered_set<Tree> inner;
        std::vector<Tree>        sums;
        for (Tree t : nodes) {
            if (G.open(t)) {
                sums.push_back(t);
                tvec ts;
                isSigSum(t, ts);
                for (Tree u : ts) {
                    bool neg;
                    if (Tree x = G.nested(u, neg)) {
                        inner.insert(x);
                    }
                }
            }
        }
        for (Tree t : sums) {
            if (inner.count(t) == 0) {
                G.decide(t);
            }
        }
        if (order == nullptr) {
            // before the sharing, only the sums whose gathering merges like terms : the
            // others keep the association the sharing and the layout give them
            for (Tree t : sums) {
                std::unordered_set<Tree> seen;
                int                      numbers = 0;
                if (G.roots.count(t) && !G.holdsLikeTerms(t, seen, numbers)) {
                    G.release(t);
                }
            }
        }
    }
    // the FIRs an IIR reads as its input : the emission may fuse them into it (markLateTaps),
    // unless enough of their taps are beyond the order of the IIR to make partial sums
    std::unordered_set<Tree> iirInputs;
    for (Tree t : nodes) {
        tvec V, F;
        if (isSigIIR(t, V) && isSigFIR(V[0], F)) {
            int beyond = 0;
            for (size_t k = V.size() + 1; k < F.size(); k++) {
                beyond += isZero(F[k]) ? 0 : 1;
            }
            if (!gGlobal->gLateTaps || beyond < 2 * kLanes) {
                iirInputs.insert(V[0]);
            }
        }
    }
    // a gathered sum -> its terms with their rates
    std::unordered_map<Tree, std::vector<std::pair<Tree, int>>> gathered;
    std::unordered_map<Tree, Tree>                              memo;
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        tvec ot, rt;
        tvec of, rf;
        if (order != nullptr && isSigFIR(orig, of) && isSigFIR(rebuilt, rf) && exact.nature(orig) == kReal &&
            exact.variability(orig) == kSamp && cone.count(orig) == 0 && iirInputs.count(orig) == 0) {
            // a long FIR, FIR(x; c0, ..., cn) : the sum of its taps c_k * x@k, in partial sums
            tvec taps;
            for (size_t k = 1; k < rf.size(); k++) {
                if (isZero(rf[k])) {
                    continue;
                }
                Tree d = rf[0];
                if (k > 1) {
                    Tree amount = sigInt(int(k - 1));
                    Tree clk    = sigClock(rebuilt);
                    d           = sigDelay(clk, rf[0], amount);
                }
                taps.push_back(sigMul(rf[k], d));
            }
            if (taps.size() >= size_t(2 * kLanes)) {
                return laneSum(taps, 0, *order);
            }
            return rebuilt;
        }
        if (!isSigSum(orig, ot) || !isSigSum(rebuilt, rt) || ot.size() != rt.size() ||
            exact.nature(orig) != kReal || cone.count(orig) != 0) {
            return rebuilt;
        }
        if (G.absorbed.count(orig) || G.roots.count(orig)) {
            // the terms, each nested sum replaced by its terms, at its place
            std::vector<std::pair<Tree, int>> terms;
            for (size_t k = 0; k < ot.size(); k++) {
                Tree x, rx;
                bool neg = isSigNeg(ot[k], x) && G.absorbed.count(x);
                if (neg || G.absorbed.count(ot[k])) {
                    Tree r = rt[k];
                    if (neg) {
                        faustassert(isSigNeg(rt[k], rx));
                        r = rx;
                    }
                    auto it = gathered.find(r);
                    faustassert(it != gathered.end());
                    for (const auto& [t, v] : it->second) {
                        terms.push_back({neg ? opposite(t) : t, v});
                    }
                } else {
                    terms.push_back({rt[k], exact.variability(ot[k])});
                }
            }
            if (G.absorbed.count(orig)) {
                tvec ts;
                for (const auto& tv : terms) {
                    ts.push_back(tv.first);
                }
                Tree g = sigSum(ts);
                gathered[g] = terms;
                return g;
            }
            // the root : its like terms merged, its terms in the order of the normal form
            size_t     s  = 0;
            const tvec ts = orderedTerms(mergeLikeTerms(terms), s);
            if (order != nullptr) {
                return layOut(ts, s, *order);
            }
            if (ts.size() == 1) {
                return ts[0];
            }
            Tree g = sigSum(ts.empty() ? tvec{sigReal(0.0)} : ts);
            g->setProperty(gatheredKey(), gatheredKey());
            return g;
        }
        if (order == nullptr) {
            return rebuilt;
        }
        // the slower terms first, then only sample-rate terms (the order of the normal form)
        size_t s = 0;
        while (s < ot.size() && exact.variability(ot[s]) < kSamp) {
            s++;
        }
        for (size_t k = s; k < ot.size(); k++) {
            if (exact.variability(ot[k]) < kSamp) {
                return rebuilt;
            }
        }
        if (orig->getProperty(gatheredKey()) != nullptr) {
            // a sum gathered before the sharing of the sums, which left it as it was
            return layOut(rt, s, *order);
        }
        if (ot.size() - s < size_t(2 * kLanes)) {
            return rebuilt;
        }
        return laneSum(rt, s, *order);
    };
    Tree r = treeRewritePaired(L, rule, memo);
    completeTypes(r, memo);
    if (image != nullptr) {
        *image = memo;
    }
    return r;
}

}  // namespace

static Tree lateTapsKey()
{
    static const PropertyKey key("LATETAPSLAST", false);
    return key();
}

static Tree fusedFirKey()
{
    static const PropertyKey key("FUSEDFIRINPUT", false);
    return key();
}

static Tree fusedIntoKey()
{
    static const PropertyKey key("FIRFUSEDINTOIIR", false);
    return key();
}

void markLateTaps(Tree L, Tree apart)
{
    const TypedAttributes               exact;
    const std::unordered_set<Tree>      cone = decisionCone(L, /*discontinuities*/ false);
    std::vector<Tree>                   nodes;
    const std::unordered_map<Tree, int> reads = readCounts(L, nodes);
    for (Tree t : nodes) {
        if (t != apart && (isSigFIR(t) || isSigIIR(t)) && exact.nature(t) == kReal && cone.count(t) == 0) {
            t->setProperty(lateTapsKey(), lateTapsKey());
        }
    }
    for (Tree t : nodes) {
        tvec V, F;
        if (isSigIIR(t, V) && lateTapsLast(t) && isSigFIR(V[0], F) && lateTapsLast(V[0]) && !isZero(F[1])) {
            auto it = reads.find(V[0]);
            if (it != reads.end() && it->second == 1) {
                t->setProperty(fusedFirKey(), fusedFirKey());
                V[0]->setProperty(fusedIntoKey(), fusedIntoKey());
            }
        }
    }
}

bool lateTapsLast(Tree sig)
{
    return sig->getProperty(lateTapsKey()) != nullptr;
}

bool fusedFirInput(Tree iir)
{
    return iir->getProperty(fusedFirKey()) != nullptr;
}

bool firFusedIntoIIR(Tree fir)
{
    return fir->getProperty(fusedIntoKey()) != nullptr;
}
