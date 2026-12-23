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

#include "columnFir.hh"

#include <sstream>

#include "decisionCone.hh"
#include "global.hh"
#include "rewrite.hh"
#include "sigclock.hh"
#include "sigtyperules.hh"
#include "typedAttributes.hh"

namespace {

/// the nodes of each family, computed in one loop : a sum accumulated in the loop of an
/// automaton is computed with it
std::vector<std::vector<Tree>> familyNodes(const std::vector<FamilyPlan>& families)
{
    std::vector<std::vector<Tree>> sets;
    for (const FamilyPlan& f : families) {
        std::vector<Tree> s(f.members.begin(), f.members.end());
        s.insert(s.end(), f.priv.begin(), f.priv.end());
        s.insert(s.end(), f.hosts.begin(), f.hosts.end());
        if (f.group != nullptr) {
            s.push_back(f.group);
        }
        if (f.automaton >= 0 && families[f.automaton].group != nullptr) {
            s.push_back(families[f.automaton].group);
        }
        sets.push_back(s);
    }
    return sets;
}

/// the line of x is dense : the rule of ScalarCompiler::analyzeDelayType
bool denseLine(const DelaysRead& d)
{
    return d.longest > gGlobal->gMaxCopyDelay && d.longest <= gGlobal->gMaxDenseDelay &&
           (100 * d.count) / d.longest >= gGlobal->gMinDensity;
}

std::string describe(const FirFound& f)
{
    std::ostringstream s;
    s << "FIR of " << f.nonZero << " coefficients over " << f.coefs.size() << " samples";
    return s.str();
}

}  // namespace

ColumnFir chooseColumnFir(Tree L, const std::vector<FamilyPlan>& families)
{
    ColumnFir r;
    if (hasClockRegion(L)) {
        r.report = "none, the program has a clock region";
        return r;
    }
    if (gGlobal->gVecSize % 16 != 0) {
        r.report = "none, the slice (-vs) is not a multiple of 16";
        return r;
    }
    const std::vector<FirFound> firs = findFirs(L);
    if (firs.empty()) {
        r.report = "none, no FIR at the sample rate";
        return r;
    }
    if (firs[0].nonZero < kColumnFirCoefs) {
        std::ostringstream s;
        s << "none, the longest FIR has " << firs[0].nonZero << " coefficients, fewer than " << kColumnFirCoefs;
        r.report = s.str();
        return r;
    }

    // the longest filter that satisfies every condition ; otherwise, what refuses the longest
    const std::unordered_set<Tree>       cone     = decisionCone(L, /*discontinuities*/ false);
    const std::vector<std::vector<Tree>> together = familyNodes(families);
    std::ostringstream                   refusal;
    for (const FirFound& f : firs) {
        if (f.nonZero < kColumnFirCoefs) {
            break;
        }
        std::ostringstream why;
        if (!f.real) {
            why << "computed in integers";
        } else if (getCertifiedSigType(f.x)->nature() == kInt) {
            why << "its input is computed in integers";
        } else if (!f.constant) {
            why << "a coefficient is not a number";
        } else if (cone.count(f.fir) > 0) {
            why << "its value reaches a delay, an index or an integer conversion";
        } else if (DelaysRead d = delaysRead(L, f.x); !denseLine(d)) {
            why << "the line of its input is not dense, " << d.count << " delays read, the longest " << d.longest;
        } else {
            FirPartition p = partitionAround(L, f, together);
            if (p.possible) {
                std::ostringstream s;
                s << describe(f) << ", " << p.nBefore << " nodes before, " << p.nAfter << " after, "
                  << p.buffers.size() << (p.buffers.size() == 1 ? " buffer" : " buffers");
                r.fir       = f;
                r.partition = p;
                r.report    = s.str();
                return r;
            }
            why << "its input depends on its output, or one piece of the loop is on both sides";
        }
        if (refusal.str().empty()) {
            refusal << "none, " << describe(f) << " : " << why.str();
        }
    }
    r.report = refusal.str();
    return r;
}

Tree setAsideFir(Tree L, const FirFound& f, std::unordered_map<Tree, Tree>& image)
{
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        if (orig != f.fir) {
            return rebuilt;
        }
        Tree x = image.at(f.x);
        Tree r = tree(symbol("ColumnFir"), x);
        setSigType(r, getSigType(f.fir));
        return r;
    };
    image.clear();
    Tree r = treeRewritePaired(L, rule, image);
    completeTypes(r, image);
    return r;
}

Tree putBackFir(Tree L, const FirFound& f, Tree& fir, std::unordered_map<Tree, Tree>& image)
{
    const Node aside(symbol("ColumnFir"));
    auto       rule = [&](Tree orig, Tree rebuilt) -> Tree {
        if (orig->node() != aside || orig->arity() != 1) {
            return rebuilt;
        }
        // (without a clock region, every filter is on the clock of the samples)
        Tree clk;
        tvec V;
        faustassert(isSigFIR(f.fir, clk, V));
        V.assign(1, rebuilt->branch(0));
        V.insert(V.end(), f.coefs.begin(), f.coefs.end());
        fir = sigFIR(clk, V);
        setSigType(fir, getSigType(orig));
        return fir;
    };
    fir = nullptr;
    image.clear();
    Tree r = treeRewritePaired(L, rule, image);
    completeTypes(r, image);
    return r;
}
