/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    SPDX-License-Identifier: LGPL-2.1-or-later
 ************************************************************************
 ************************************************************************/

#include "sigclockrules.hh"

#include <map>
#include <sstream>
#include <unordered_map>

#include "ppsig.hh"
#include "sigclock.hh"
#include "signals.hh"
#include "tlib-error.hh"

namespace {

/// the stage at which the rules are checked, for the message
std::string gWhen;

[[noreturn]] void fail(const std::string& what, Tree sig)
{
    std::stringstream error;
    error << "ERROR : clock rules" << (gWhen.empty() ? "" : " (" + gWhen + ")") << ", " << what << " : "
          << ppsig(sig, 120) << std::endl;
    tlib::error(error.str());
}

/// The deepest of two clocks, nullptr when they are incompatible
Tree deepest(Tree c1, Tree c2)
{
    if (clkLeq(c1, c2)) {
        return c1;
    }
    if (clkLeq(c2, c1)) {
        return c2;
    }
    return nullptr;
}

/// The judgement ⊢ s : c. The hypotheses give a clock to the recursive groups whose
/// definitions are being checked ; a judgement made under a hypothesis is not kept.
class ClockRules {
    std::unordered_map<Tree, Tree> fClocks;       ///< the closed judgements
    std::unordered_map<Tree, Tree> fGroupClocks;  ///< the clock of each recursive group
    std::unordered_map<Tree, bool> fChecked;      ///< ⊢ c ok

    using Hyps  = std::map<Tree, Tree>;
    using Cache = std::unordered_map<Tree, Tree>;

    /// ⊢ c ok : the cadence of each clock, up to the root clock, is visible from its parent
    void wellFormed(Tree c, Tree at)
    {
        Tree p, r;
        if (!isClkDerive(c, p, r) || fChecked.count(c)) {
            return;
        }
        fChecked[c] = true;  // a cadence may depend on its own region, through a delay
        wellFormed(p, at);
        Tree a = clockOf(r, {}, fClocks);
        if (!clkLeq(p, a)) {
            fChecked.erase(c);
            fail("the cadence of the clock " + clockName(c) + " is on the clock " + clockName(a) +
                     ", not visible from its parent",
                 at);
        }
    }

    void visible(Tree from, Tree arg, const Hyps& hyps, Cache& cache, Tree at)
    {
        Tree a = clockOf(arg, hyps, cache);
        if (!clkLeq(from, a)) {
            fail("an operation of the clock " + clockName(from) + " reads a signal of the clock " +
                     clockName(a) + ", not visible from it",
                 at);
        }
    }

    Tree groupClock(Tree group, Tree var, Tree body, const Hyps& hyps)
    {
        if (auto h = hyps.find(group); h != hyps.end()) {
            return h->second;  // (hyp)
        }
        if (auto g = fGroupClocks.find(group); g != fGroupClocks.end()) {
            return g->second;
        }
        // (proj) : the definitions are checked under the hypothesis that the group has the
        // clock c, then c must be the deepest of their clocks. c is found with the
        // hypothesis of the root clock, which hides nothing : it is the deepest of what the
        // definitions read besides the group.
        auto under = [&](Tree hyp) {
            Hyps h2   = hyps;
            h2[group] = hyp;
            Cache local;
            Tree  c = clkRoot();
            for (Tree l = body; isList(l); l = tl(l)) {
                Tree d = deepest(c, clockOf(hd(l), h2, local));
                if (d == nullptr) {
                    fail("the definitions of a recursive group are on incompatible clocks", hd(l));
                }
                c = d;
            }
            return c;
        };
        Tree c = under(clkRoot());
        if (under(c) != c) {
            fail("the projections of a recursive group do not share a clock", body);
        }
        if (hyps.empty()) {
            fGroupClocks[group] = c;
        }
        (void)var;
        return c;
    }

   public:
    Tree clockOf(Tree sig, const Hyps& hyps, Cache& cache)
    {
        if (auto k = fClocks.find(sig); k != fClocks.end()) {
            return k->second;
        }
        if (auto k = cache.find(sig); k != cache.end()) {
            return k->second;
        }
        Tree c = rule(sig, hyps, cache);
        cache[sig] = c;
        return c;
    }

    Tree clockOf(Tree sig) { return clockOf(sig, {}, fClocks); }

   private:
    Tree rule(Tree sig, const Hyps& hyps, Cache& cache)
    {
        int  i;
        Tree x, y, var, body, group, clk;

        if (isSigInput(sig, &i)) {  // (input)
            return clkSamples();
        }
        if (isProj(sig, &i, group)) {
            if (!isRec(group, var, body)) {
                fail("a projection of a group that is not in symbolic form", sig);
            }
            return groupClock(group, var, body, hyps);
        }
        if (isSigGen(sig, x)) {
            // the content of a table : computed on the clock of the samples, outside every
            // region ; the table itself is a signal of the root clock
            Tree a = clockOf(x, hyps, cache);
            if (!clkLeq(clkSamples(), a)) {
                fail("the content of a table is on the clock " + clockName(a) +
                         ", it must be computed outside every region",
                     sig);
            }
            return clkRoot();
        }
        if (isSigUp(sig, clk, y)) {  // (up)
            wellFormed(clk, sig);
            visible(clk, y, hyps, cache, sig);
            return clkParent(clk);
        }
        tvec subs;
        getSubSignals(sig, subs, false);
        if ((clk = sigClock(sig)) != nullptr) {  // (mem)
            if (isClkRoot(clk)) {
                fail("an operation that counts time is written on the root clock", sig);
            }
            wellFormed(clk, sig);
            for (Tree s : subs) {
                visible(clk, s, hyps, cache, sig);
            }
            return clk;
        }
        // (constant), (slider), (op) : the deepest of the clocks of the arguments, the
        // root clock when there is none
        Tree c = clkRoot();
        for (Tree s : subs) {
            Tree d = deepest(c, clockOf(s, hyps, cache));
            if (d == nullptr) {
                fail("an operation reads signals of incompatible clocks, " + clockName(c) + " and " +
                         clockName(clockOf(s, hyps, cache)),
                     sig);
            }
            c = d;
        }
        return c;
    }
};

}  // namespace

SIGS_API std::string clockName(Tree clk)
{
    Tree p, r;
    if (clk == clkSamples()) {
        return "S";
    }
    if (isClkDerive(clk, p, r)) {
        std::stringstream cadence;
        cadence << ppsig(r, 60);
        return clockName(p) + ".(" + cadence.str() + ")";
    }
    return "ROOT";
}

SIGS_API Tree sigClockOf(Tree sig)
{
    ClockRules rules;
    return rules.clockOf(sig);
}

SIGS_API void checkClockRules(Tree L, const std::string& when)
{
    ClockRules rules;
    gWhen = when;
    for (Tree l = L; isList(l); l = tl(l)) {
        Tree c = rules.clockOf(hd(l));
        if (!clkLeq(clkSamples(), c)) {
            fail("an output of the program is on the clock " + clockName(c) +
                     ", not visible from the clock of the samples",
                 hd(l));
        }
    }
    gWhen.clear();
}
