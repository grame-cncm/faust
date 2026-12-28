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

#include "spectral_loops.hh"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>

#include "computeSignals.hh"
#include "exception.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "xtended.hh"

namespace {

std::string printed(Tree t)
{
    std::ostringstream s;
    s << ppsig(t, 200);
    return s.str();
}

int specReverse(int k, int m)
{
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

template <typename F>
void spectralChildren(Tree t, F f)
{
    Tree id, body;
    if (isRec(t, id, body) && body) {
        f(body);
        return;
    }
    for (int k = 0; k < t->arity(); k++) {
        f(t->branch(k));
    }
}

/// two numbers of the same nature
bool sameNumbers(Tree a, Tree b)
{
    int    ia, ib;
    double ra, rb;
    return (isSigInt(a, &ia) && isSigInt(b, &ib)) || (isSigReal(a, &ra) && isSigReal(b, &rb));
}

/// a node whose value depends on the past
bool holdsState(Tree t)
{
    int  i;
    Tree x, y, g;
    tvec v;
    return isProj(t, &i, g) || isSigDelay(t, x, y) || isSigIIR(t, v) || (isSigFIR(t, v) && v.size() > 2) || isIrmNode(t);
}

/// a node of the template aligned with the node of a bin : its image, a node of the bin
struct SpecAlign {
    int                              kT = 0, kB = 0;  // the bins of the template and of the member
    std::unordered_map<Tree, Tree>   image;
    std::string                      why;
    bool                             aligned = false;  // the member is computed as the template

    bool walk(Tree a, Tree b)
    {
        if (auto it = image.find(a); it != image.end()) {
            if (it->second != b) {
                why = "a node of the template read at two positions of different images";
            }
            return it->second == b;
        }
        image[a] = b;
        if (a == b || sameNumbers(a, b)) {
            return true;
        }
        Tree ca, ta, xa, cb, tb, xb;
        int  na, ra, da, ba, nb, rb, db, bb;
        if (isSigSpecBin(a, ca, ta, xa, na, ra, da, ba)) {
            const bool ok = isSigSpecBin(b, cb, tb, xb, nb, rb, db, bb) && ca == cb && ta == tb && xa == xb &&
                            na == nb && ra == rb && da == db && (ba & 1) == (bb & 1) && ba / 2 == kT && bb / 2 == kB;
            if (!ok) {
                why = "a bin read that is not the bin of the member";
            }
            return ok;
        }
        int  ia, ib;
        Tree ga, gb;
        if (isProj(a, &ia, ga)) {
            if (!(isProj(b, &ib, gb) && ia == ib)) {
                why = "a projection aligned with another node";
                return false;
            }
            return walk(ga, gb);
        }
        Tree va, bodyA, vb, bodyB;
        if (isRec(a, va, bodyA) && bodyA) {
            if (!(isRec(b, vb, bodyB) && bodyB)) {
                why = "a recursive group aligned with another node";
                return false;
            }
            return walk(bodyA, bodyB);
        }
        if (!(a->node() == b->node()) || a->arity() != b->arity()) {
            // each operand printed apart, left to right : printing may create trees
            const std::string pa = printed(a);
            const std::string pb = printed(b);
            why                  = "two nodes of different operators : " + pa + " and " + pb;
            return false;
        }
        // a number that gives the form of the node, and not a value : the length of a delay, the data of a
        // node of the computation form, a foreign function
        Tree       xs, ds, ff = nullptr, largs;
        int        length;
        const bool last = (isSigDelay(a, xs, ds) && isSigInt(ds, &length)) || isComputeSignal(a);
        isSigFFun(a, ff, largs);
        for (int k = 0; k < a->arity(); k++) {
            if ((last && k == a->arity() - 1) || (ff != nullptr && a->branch(k) == ff)) {
                if (a->branch(k) != b->branch(k)) {
                    why = "two nodes of different forms : " + printed(a);
                    return false;
                }
                continue;
            }
            if (!walk(a->branch(k), b->branch(k))) {
                return false;
            }
        }
        return true;
    }
};

/// The nodes of the template that a member does not reach below a node that it shares with the template
std::vector<Tree> templateNodes(const std::vector<SpecAlign>& al)
{
    std::unordered_set<Tree> seen;
    std::vector<Tree>        nodes;
    for (const SpecAlign& a : al) {
        if (!a.aligned) {
            continue;
        }
        for (const auto& kv : a.image) {
            if (seen.insert(kv.first).second) {
                nodes.push_back(kv.first);
            }
        }
    }
    std::sort(nodes.begin(), nodes.end(), [](Tree a, Tree b) { return a->serial() < b->serial(); });
    return nodes;
}

/// Sets apart the members in which a number of the template has two values : the walk of a member stops
/// at a node that it shares with the template, whose numbers have there the values of the template
void checkSharedNumbers(std::vector<SpecAlign>& al)
{
    // the numbers that differ in a member, by member
    const int                      m = int(al.size());
    std::vector<std::vector<Tree>> moved(m);
    bool                           any = false;
    for (int c = 1; c < m; c++) {
        for (const auto& kv : al[c].image) {
            if (al[c].aligned && kv.first != kv.second && sameNumbers(kv.first, kv.second)) {
                moved[c].push_back(kv.first);
                any = true;
            }
        }
    }
    if (!any) {
        return;
    }
    // the numbers below a node of the template
    auto numbers = [](Tree t) {
        std::unordered_set<Tree> seen, found;
        std::vector<Tree>        st{t};
        while (!st.empty()) {
            Tree x = st.back();
            st.pop_back();
            if (!seen.insert(x).second || isSigSpecBin(x)) {
                continue;
            }
            if (sameNumbers(x, x)) {
                found.insert(x);
            } else {
                spectralChildren(x, [&](Tree y) { st.push_back(y); });
            }
        }
        return found;
    };
    for (Tree a : templateNodes(al)) {
        if (sameNumbers(a, a) || isSigSpecBin(a)) {
            continue;
        }
        bool             own = false;  // a node that the loop computes
        std::vector<int> sharing;      // the members that share it with the template
        for (int c = 1; c < m; c++) {
            if (!al[c].aligned) {
                continue;
            }
            if (auto it = al[c].image.find(a); it != al[c].image.end()) {
                if (it->second != a) {
                    own = true;
                } else if (!moved[c].empty()) {
                    sharing.push_back(c);
                }
            }
        }
        if (!own || sharing.empty()) {
            continue;
        }
        const std::unordered_set<Tree> below = numbers(a);
        for (int c : sharing) {
            for (Tree x : moved[c]) {
                if (below.count(x)) {
                    al[c].aligned = false;
                    al[c].why     = "a number of the template that has two values in a member";
                }
            }
        }
    }
}

/// Whether a number of the template that has another value in a member is 0, 1 or -1
bool neutralParameter(const std::vector<SpecAlign>& al)
{
    for (const SpecAlign& a : al) {
        if (!a.aligned) {
            continue;
        }
        for (const auto& kv : a.image) {
            int    i;
            double r;
            if (kv.first != kv.second && ((isSigInt(kv.first, &i) && std::abs(i) <= 1) ||
                                          (isSigReal(kv.first, &r) && (float(r) == 0 || std::fabs(float(r)) == 1)))) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

void traceSpectralLoop(int n, const std::string& what)
{
    static const bool trace = getenv("FAUST_SPECTRAL_LOOP_TRACE") != nullptr;
    if (trace) {
        std::cerr << "spectral loop : N = " << n << ", " << what << std::endl;
    }
}

std::vector<SpectralLoop> findSpectralLoops(Tree L, Zones& zones, const std::function<void(Tree)>& inZone,
                                            bool plainNumbers)
{
    std::vector<SpectralLoop> loops;
    // the nodes of the program and their parents, the outputs of the spectral processings
    std::unordered_map<Tree, std::vector<Tree>> parents;
    std::unordered_set<Tree>                    seen;
    std::vector<Tree>                           outs, st;
    for (Tree l = L; isList(l); l = tl(l)) {
        st.push_back(hd(l));
    }
    while (!st.empty()) {
        Tree t = st.back();
        st.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        if (isSigSpecOut(t)) {
            outs.push_back(t);
        }
        spectralChildren(t, [&](Tree c) {
            parents[c].push_back(t);
            st.push_back(c);
        });
    }
    for (Tree out : outs) {
        Tree       clk, time;
        int        n, r, d;
        tvec       ys;
        const bool exits = isSigSpecOut(out, clk, time, n, r, d, ys);
        faustassert(exits);
        const int m = n / 2;
        if (m < 4) {
            continue;
        }
        auto refuse = [&](const std::string& why) { traceSpectralLoop(n, "refused : " + why); };
        // the members by place : the place c holds the bin rev c
        std::vector<int>  bin(m, 0);
        for (int c = 1; c < m; c++) {
            bin[c] = specReverse(c, m);
        }
        SpectralLoop sl;
        sl.out = out;
        sl.n   = n;
        // the template : the bin of the place 1, or the one of a few others that leaves the fewest bins
        // apart
        std::vector<SpecAlign> al;
        std::string            why;
        int                    fewest = m;
        std::vector<int>       candidates{1, m - 1, m / 2 + 1, m / 3 + 1};
        if (plainNumbers && m >= 16) {
            candidates.insert(candidates.end(), {m - 2, m - 3, m / 2 + 3, m / 3 + 2});
        }
        for (int candidate : candidates) {
            const int              kT = bin[candidate];
            std::vector<SpecAlign> trial(m);
            for (int c = 1; c < m; c++) {
                trial[c].kT      = kT;
                trial[c].kB      = bin[c];
                trial[c].aligned = c == candidate || (trial[c].walk(ys[2 * kT], ys[2 * bin[c]]) &&
                                                      trial[c].walk(ys[2 * kT + 1], ys[2 * bin[c] + 1]));
            }
            checkSharedNumbers(trial);
            if (plainNumbers && neutralParameter(trial)) {
                if (why.empty()) {
                    why = "a number of a bin is 0, 1 or -1";
                }
                continue;
            }
            int apart = 0;
            for (int c = 1; c < m; c++) {
                if (!trial[c].aligned) {
                    if (why.empty()) {
                        why = trial[c].why;
                    }
                    apart++;
                }
            }
            if (apart < fewest) {
                fewest = apart;
                sl.re  = ys[2 * kT];
                sl.im  = ys[2 * kT + 1];
                al     = std::move(trial);
            }
            if (fewest == 0) {
                break;
            }
        }
        if (2 * fewest >= m) {  // the loop computes one half of the bins at least
            refuse(why);
            continue;
        }
        for (int c = 1; c < m; c++) {
            if (!al[c].aligned) {
                sl.apart.push_back({c, bin[c]});
            }
        }
        bool ok = true;
        // the nodes of the template : common when every member has it, a number of the bin, a bin read,
        // or its own
        const std::vector<Tree> nodes = templateNodes(al);
        for (Tree a : nodes) {
            // the walk of a member stops at the nodes that it shares with the template
            bool every = true;
            for (int c = 1; c < m; c++) {
                if (auto it = al[c].image.find(a); al[c].aligned && it != al[c].image.end()) {
                    every = every && it->second == a;
                }
            }
            if (every) {
                sl.commons.insert(a);
            } else if (isSigSpecBin(a)) {
                sl.bins.insert(a);
            } else if (sameNumbers(a, a)) {
                std::vector<Tree>& values = sl.params[a];
                values.assign(m, a);
                for (int c = 1; c < m; c++) {
                    if (auto it = al[c].image.find(a); al[c].aligned && it != al[c].image.end()) {
                        values[c] = it->second;
                    }
                }
            } else {
                sl.priv.insert(a);
            }
        }
        // the nodes of the members : read by the nodes of the members or by the output alone. Two members
        // with the same numbers may share a node, that the loop computes for each of them
        Tree block = zones.zoneOf(Zones::exitKey(out));
        inZone(block);
        std::unordered_set<Tree>       owned;
        std::vector<std::vector<Tree>> own(m);
        for (int c = 1; c < m; c++) {
            if (!al[c].aligned) {
                continue;
            }
            for (Tree a : nodes) {
                if (sl.commons.count(a) || sl.params.count(a)) {
                    continue;
                }
                // a member that shares a node with the template shares the nodes below it
                auto it = al[c].image.find(a);
                Tree x  = (it == al[c].image.end()) ? a : it->second;
                if (owned.insert(x).second) {
                    own[c].push_back(x);
                }
                if (!sl.params.empty() && !isSigSpecBin(a)) {
                    sl.images[a].push_back(x);
                }
            }
        }
        // the nodes read outside the members too : the scalar code computes them for itself, with what
        // they read, and the loop again for its bins. Not a state nor a function of a bin, which would
        // be the work of the bins done twice
        std::unordered_set<Tree> both;
        std::vector<Tree>        outside;
        for (int c = 1; c < m; c++) {
            for (Tree x : own[c]) {
                for (Tree q : parents[x]) {
                    if (q != out && !owned.count(q) && both.insert(x).second) {
                        outside.push_back(x);
                    }
                }
            }
        }
        while (!outside.empty() && ok) {
            Tree x = outside.back();
            outside.pop_back();
            if (isSigSpecBin(x)) {
                continue;
            }
            spectralChildren(x, [&](Tree y) {
                if (isSigSpecBin(y) || holdsState(y)) {
                    ok = ok && !owned.count(y);
                }
                if (owned.count(y) && both.insert(y).second) {
                    outside.push_back(y);
                }
            });
            if (holdsState(x) || !ok) {
                ok  = false;
                why = "a node of a member read outside its member : " + printed(x);
            }
        }
        for (int c = 1; c < m && ok; c++) {
            for (Tree x : own[c]) {
                Tree rid, rbody;
                const bool signal = !isList(x) && !isNil(x) && !(isRec(x, rid, rbody) && rbody);
                if (signal && getSigType(x) && getSigType(x)->variability() < kSamp) {
                    // a constant or a control of the bin, a function of its numbers : the code outside
                    // the loop computes it on demand, for a reader of its own
                    continue;
                }
                if (signal) {
                    inZone(zones.zoneOf(x));
                }
                if (signal && zones.zoneOf(x) != block) {
                    ok  = false;
                    why = "a node of a member outside the block of the output : " + printed(x);
                    break;
                }
                if (!both.count(x)) {
                    sl.members.push_back(x);  // a bin read elsewhere too is also computed by the scalar code
                }
            }
        }
        if (!ok) {
            refuse(why);
            continue;
        }
        loops.push_back(sl);
    }
    return loops;
}

// the operations of a sine or a cosine written without a call (printInlineMath, xtendedCodegen.cpp)
static const int kInlineCallOperations = 14;

// the exponent of a power that powprim.hh writes as products : an integer constant from 0 to 8,
// integer or real
static bool smallPower(Tree e, int& k)
{
    double r;
    if (isSigReal(e, &r) && r >= 0 && r <= 8 && r == int(r)) {
        k = int(r);
        return true;
    }
    return isSigInt(e, &k) && k >= 0 && k <= 8;
}

UnitWeights::PlaceOps spectralPlaceOps(const SpectralLoop& loop, int accesses, const std::function<bool(Tree)>& inlined,
                                       std::string& names)
{
    UnitWeights::PlaceOps      ops;
    std::map<std::string, int> calls;  // the functions called -> the number of calls
    ops.access = 2 + accesses;
    for (Tree t : loop.priv) {
        if (!isList(t) && t->getType() != nullptr && getCertifiedSigType(t)->variability() == kKonst) {
            continue;  // computed when the sampling rate is known
        }
        int    op, ne = 0;
        double base2 = 0;
        Tree   x, y, ff, largs;
        tvec   V;
        if (isSigBinOp(t, &op, x, y) && (op == kDiv || op == kRem)) {
            if (op == kRem && getCertifiedSigType(t)->nature() == kReal) {
                calls["fmod"]++;
            } else {
                ops.div++;
            }
        } else if (xtended* f = (xtended*)getUserData(t)) {
            const std::string name = f->name();
            if (inlined(t)) {
                ops.arith += kInlineCallOperations;
            } else if (name == "sqrt") {
                ops.sqrt++;
            } else if (name == "min" || name == "max" || name == "abs") {
                ops.arith++;
            } else if (name == "pow" && smallPower(t->branch(1), ne)) {
                ops.arith += std::max(1, ne - 1);  // x^k, k from 0 to 8 : products (powprim.hh)
            } else if (name == "pow" && (isSigInt(t->branch(0), &ne) || isSigReal(t->branch(0), &base2)) &&
                       (ne == 2 || base2 == 2.0)) {
                calls["exp"]++;  // 2^x : exp2 (powprim.hh), at the weight of exp
            } else {
                calls[name]++;
            }
        } else if (isSigFFun(t, ff, largs)) {
            calls[ffname(ff)]++;
        } else if (isSigFIR(t, V) || isSigIIR(t, V)) {
            ops.arith += 2 * int(V.size());
        } else if (isIrmNode(t)) {
            ops.arith += 3;
        } else {
            ops.arith++;
        }
    }
    std::ostringstream printed;
    for (const auto& f : calls) {
        ops.calls += f.second * UnitWeights::function(f.first);
        printed << (printed.tellp() > 0 ? "," : "") << f.first << ":" << f.second;
    }
    names = printed.str();
    return ops;
}
