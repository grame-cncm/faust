/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    SPDX-License-Identifier: LGPL-2.1-or-later
 ************************************************************************
 ************************************************************************/

#include "sigclock.hh"

#include <set>
#include <vector>

#include "signals.hh"
#include "sigs-state.hh"
#include "sigtype.hh"

namespace sigs {

Signature clockSignature()
{
    return signature("Faust.Clock");
}

void initClockSymbols()
{
    const Signature clock_signature = clockSignature();
    g.CLKROOT   = clock_signature.add("ClkRoot");
    g.CLKDERIVE = clock_signature.add("ClkDerive");
}

}  // namespace sigs

SIGS_API Tree clkRoot()
{
    return tree(sigs::g.CLKROOT);
}

SIGS_API bool isClkRoot(Tree c)
{
    return isTree(c, sigs::g.CLKROOT);
}

SIGS_API Tree clkDerive(Tree p, Tree r, int occurrence)
{
    int i;
    if (isSigInt(r, &i) && i == 1) {
        return p;  // the cadence 1 is neutral
    }
    Tree o = tree(occurrence);
    return tree(sigs::g.CLKDERIVE, p, r, o);
}

SIGS_API bool isClkDerive(Tree c, Tree& p, Tree& r)
{
    Tree o;
    return isTree(c, sigs::g.CLKDERIVE, p, r, o);
}

SIGS_API int clkOccurrence(Tree c)
{
    Tree p, r, o;
    return isTree(c, sigs::g.CLKDERIVE, p, r, o) ? tree2int(o) : 0;
}

SIGS_API bool isClock(Tree c)
{
    Tree p, r;
    return isClkRoot(c) || isClkDerive(c, p, r);
}

SIGS_API Tree clkParent(Tree c)
{
    Tree p, r;
    return isClkDerive(c, p, r) ? p : c;
}

SIGS_API Tree clkCadence(Tree c)
{
    Tree p, r;
    return isClkDerive(c, p, r) ? r : sigInt(1);
}

SIGS_API std::vector<Tree> clkAncestors(Tree c)
{
    std::vector<Tree> chain;
    Tree              p, r;
    chain.push_back(c);
    while (isClkDerive(c, p, r)) {
        c = p;
        chain.push_back(c);
    }
    return chain;
}

SIGS_API bool clkLeq(Tree c, Tree a)
{
    Tree p, r;
    while (c != a) {
        if (!isClkDerive(c, p, r)) {
            return false;
        }
        c = p;
    }
    return true;
}

SIGS_API bool clkCompatible(Tree c1, Tree c2)
{
    return clkLeq(c1, c2) || clkLeq(c2, c1);
}

SIGS_API Tree sigCount()
{
    Tree type = tree(int(kInt));
    Tree name = tree("count");
    Tree file = tree("<math.h>");
    return sigFVar(type, name, file);
}

SIGS_API bool isSigCount(Tree s)
{
    return s == sigCount();
}

SIGS_API Tree clkSamples()
{
    Tree root  = clkRoot();
    Tree count = sigCount();
    return clkDerive(root, count);
}

SIGS_API Clock<Tree> clkOf(Tree c)
{
    std::vector<Tree> cadences;
    std::vector<int>  occurrences;
    Tree              p, r;
    while (isClkDerive(c, p, r)) {
        cadences.push_back(r);
        occurrences.push_back(clkOccurrence(c));
        c = p;
    }
    return Clock<Tree>(std::move(cadences), std::move(occurrences));
}

SIGS_API Tree clkTree(const Clock<Tree>& clk)
{
    Tree                     c = clkRoot();
    const std::vector<Tree>& r = clk.cadences();
    const std::vector<int>&  o = clk.occurrences();
    for (size_t i = r.size(); i-- > 0;) {
        c = clkDerive(c, r[i], o[i]);
    }
    return c;
}

SIGS_API Tree clkPending()
{
    return clkSamples();
}

SIGS_API bool hasClockRegion(Tree L)
{
    std::set<Tree>    seen;
    std::vector<Tree> work{L};
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        if (isSigUp(t) || isSigBraid(t) || isSigOneOf(t) || isSigSpecOut(t)) {
            return true;
        }
        Tree var, body;
        if (isRec(t, var, body)) {
            if (body != nullptr) {
                work.push_back(body);
            }
            continue;
        }
        for (int k = 0; k < t->arity(); k++) {
            work.push_back(t->branch(k));
        }
    }
    return false;
}
