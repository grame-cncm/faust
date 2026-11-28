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

#include "oppositeFirs.hh"

#include <unordered_set>
#include <vector>

#include "rewrite.hh"
#include "signals.hh"
#include "typedAttributes.hh"

namespace {

// a and b are opposite as the normal form writes them : two zeros, two numbers of one
// nature with opposite values, y and neg(y)
bool oppositeCoefficients(Tree a, Tree b)
{
    if (isZero(a) || isZero(b)) {
        return isZero(a) && isZero(b);
    }
    double x, y;
    int    i, j;
    if (isSigReal(a, &x)) {
        return isSigReal(b, &y) && x == -y;
    }
    if (isSigInt(a, &i)) {
        return isSigInt(b, &j) && int64_t(i) == -int64_t(j);
    }
    Tree u;
    if (isSigNeg(a, u) && u == b) {
        return true;
    }
    return isSigNeg(b, u) && u == a;
}

bool oppositeFirs(const tvec& v, const tvec& w)
{
    if (v.size() != w.size() || v[0] != w[0]) {
        return false;
    }
    for (size_t k = 1; k < v.size(); k++) {
        if (!oppositeCoefficients(v[k], w[k])) {
            return false;
        }
    }
    return true;
}

// the first coefficient that is not 0 is a negative number or a negation
bool leadsNegative(const tvec& v)
{
    for (size_t k = 1; k < v.size(); k++) {
        Tree   c = v[k];
        double x;
        int    i;
        Tree   u;
        if (isZero(c)) {
            continue;
        }
        if (isSigReal(c, &x)) {
            return x < 0;
        }
        if (isSigInt(c, &i)) {
            return i < 0;
        }
        return isSigNeg(c, u);
    }
    return false;
}

// the FIRs of L written as the negation of their opposite, in the order of a depth-first
// walk (the recursive groups through their bodies)
std::unordered_set<Tree> negatedOfPairs(Tree L)
{
    std::unordered_set<Tree>                     seen;
    std::vector<Tree>                            work{L};
    std::vector<Tree>                            firs;
    std::unordered_map<Tree, std::vector<Tree>>  bySource;
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        Tree var, body;
        tvec v;
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                work.push_back(body);
            }
            continue;
        }
        if (isSigFIR(t, v)) {
            bySource[v[0]].push_back(t);
            firs.push_back(t);
        }
        for (int i = 0; i < t->arity(); i++) {
            work.push_back(t->branch(i));
        }
    }
    std::unordered_set<Tree> negated;
    for (Tree f : firs) {
        tvec v;
        isSigFIR(f, v);
        if (!leadsNegative(v)) {
            continue;
        }
        for (Tree g : bySource[v[0]]) {
            tvec w;
            isSigFIR(g, w);
            // two FIRs of one source and of opposite coefficients are one computation
            // when they count on the same clock
            if (g != f && sigClock(g) == sigClock(f) && oppositeFirs(v, w)) {
                negated.insert(f);
                break;
            }
        }
    }
    return negated;
}

// FIR(x; -c0, -c1, ...), v = [x, c0, c1, ...] : the opposite as the normal form writes it,
// on the clock of the FIR
Tree opposite(Tree clk, const tvec& v)
{
    tvec w{v[0]};
    for (size_t k = 1; k < v.size(); k++) {
        Tree c = v[k];
        Tree y;
        if (isZero(c)) {
            w.push_back(c);
        } else if (isNum(c)) {
            Tree n = minusNum(c);
            w.push_back(n);
        } else if (isSigNeg(c, y)) {
            w.push_back(y);
        } else {
            Tree n = sigNeg(c);
            w.push_back(n);
        }
    }
    return sigFIR(clk, w);
}

}  // namespace

Tree shareOppositeFirs(Tree L, std::unordered_map<Tree, Tree>* image)
{
    // a rewrite rebuilds the recursions with fresh variables : none without a pair
    const std::unordered_set<Tree> negated = negatedOfPairs(L);
    if (negated.empty()) {
        if (image != nullptr) {
            image->clear();
        }
        return L;
    }
    std::unordered_map<Tree, Tree> memo;
    auto                           rule = [&](Tree orig, Tree rebuilt) -> Tree {
        tvec v;
        if (!negated.count(orig) || !isSigFIR(rebuilt, v)) {
            return rebuilt;
        }
        // the clock of the FIR, taken from the rebuilt side
        Tree clk = sigClock(rebuilt);
        Tree f   = opposite(clk, v);
        return sigNeg(f);
    };
    Tree r = treeRewritePaired(L, rule, memo);
    completeTypes(r, memo);
    if (image != nullptr) {
        *image = memo;
    }
    return r;
}
