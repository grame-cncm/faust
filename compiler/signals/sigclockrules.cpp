/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    SPDX-License-Identifier: LGPL-2.1-or-later
 ************************************************************************
 ************************************************************************/

#include "sigclockrules.hh"

#include <string>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ppsig.hh"
#include "sigclock.hh"
#include "signals.hh"
#include "tlib-error.hh"

namespace {

/// the stage at which the rules are checked, for the message
std::string gWhen;

[[noreturn]] void fail(const std::string& what, Tree sig)
{
    // (the signal is printed apart : ppsig stops where the stream it writes to is long enough)
    std::stringstream text;
    text << ppsig(sig, 120);
    std::stringstream error;
    error << "ERROR : clock rules" << (gWhen.empty() ? "" : " (" + gWhen + ")") << ", " << what << " : "
          << text.str() << std::endl;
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

/// The judgement ⊢ s : c.
///
/// The clock of a recursive group is the deepest of the clocks of its definitions, which
/// read the group itself : (proj) checks them under the hypothesis (hyp) that the group has
/// that clock. The hypotheses are found by iteration. Every group starts on the root clock,
/// which hides nothing ; a pass computes the clock of every signal under the current
/// hypotheses, and gives to each group the deepest of the clocks of its definitions ; the
/// passes go on until no hypothesis changes. A clock only gets deeper from a pass to the
/// next, and a signal seen from too high is visible from more places, not from fewer : a
/// rule that fails during a pass fails in the last one. The last pass, where no hypothesis
/// changes, is the derivation : each signal is judged once in it, under the hypotheses that
/// its group satisfies.
class ClockRules {
    std::unordered_map<Tree, Tree> fGroupClocks;  ///< the hypotheses : the clock of each recursive group
    std::unordered_map<Tree, Tree> fClocks;       ///< the judgements of the current pass
    std::unordered_set<Tree>       fOpen;         ///< the groups whose definitions are being judged
    std::unordered_set<Tree>       fJudged;       ///< the groups whose definitions are judged, in this pass
    std::unordered_set<Tree>       fChecked;      ///< ⊢ c ok, in this pass
    bool                           fChanged = false;

    /// ⊢ c ok : the cadence of each clock, up to the root clock, is visible from its parent
    void wellFormed(Tree c, Tree at)
    {
        Tree p, r;
        if (!isClkDerive(c, p, r) || fChecked.count(c)) {
            return;
        }
        fChecked.insert(c);  // a cadence may depend on its own region, through a delay
        int one;
        if (isSigInt(r, &one) && one == 1) {
            // p · 1 is p : a transformation that makes a cadence 1 writes the parent
            fail("a clock is written with the cadence 1, it is its parent", at);
        }
        wellFormed(p, at);
        Tree a = clockOf(r);
        if (!clkLeq(p, a)) {
            const std::string cn = clockName(c);
            const std::string an = clockName(a);
            fail("the cadence of the clock " + cn + " is on the clock " + an + ", not visible from its parent", at);
        }
    }

    void visible(Tree from, Tree arg, Tree at)
    {
        Tree a = clockOf(arg);
        if (!clkLeq(from, a)) {
            const std::string fn = clockName(from);
            const std::string an = clockName(a);
            fail("an operation of the clock " + fn + " reads a signal of the clock " + an + ", not visible from it",
                 at);
        }
    }

    /// (hyp) : the clock that the current hypotheses give to a group
    Tree hypothesis(Tree group) const
    {
        auto h = fGroupClocks.find(group);
        return (h != fGroupClocks.end()) ? h->second : clkRoot();
    }

    /// (proj) : the definitions of a group are judged once in a pass, under the hypotheses ;
    /// the group takes the deepest of their clocks
    Tree groupClock(Tree group, Tree body)
    {
        if (fOpen.count(group) || fJudged.count(group)) {
            return hypothesis(group);
        }
        fOpen.insert(group);
        Tree c = clkRoot();
        for (Tree l = body; isList(l); l = tl(l)) {
            Tree d = deepest(c, clockOf(hd(l)));
            if (d == nullptr) {
                fail("the definitions of a recursive group are on incompatible clocks", hd(l));
            }
            c = d;
        }
        fOpen.erase(group);
        fJudged.insert(group);
        if (c != hypothesis(group)) {
            fGroupClocks[group] = c;
            fChanged            = true;
        }
        return c;
    }

    Tree clockOf(Tree sig)
    {
        if (auto k = fClocks.find(sig); k != fClocks.end()) {
            return k->second;
        }
        Tree c       = rule(sig);
        fClocks[sig] = c;
        return c;
    }

    Tree rule(Tree sig)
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
            return groupClock(group, body);
        }
        if (isSigGen(sig, x)) {
            // the content of a table : computed on the clock of the samples, outside every
            // region ; the table itself is a signal of the root clock
            Tree a = clockOf(x);
            if (!clkLeq(clkSamples(), a)) {
                fail("the content of a table is on the clock " + clockName(a) +
                         ", it must be computed outside every region",
                     sig);
            }
            return clkRoot();
        }
        if (isSigUnbraid(sig)) {  // (mem), the input and the phase being read by the parent
            Tree phase;
            int  j, k;
            isSigUnbraid(sig, clk, phase, x, j, k);
            wellFormed(clk, sig);
            visible(clkParent(clk), x, sig);
            visible(clkParent(clk), phase, sig);
            return clk;
        }
        if (isSigBraid(sig)) {  // (up), for each result of a frame ; the phase is read by the parent
            Tree phase;
            tvec ys;
            isSigBraid(sig, clk, phase, ys);
            wellFormed(clk, sig);
            for (Tree r : ys) {
                visible(clk, r, sig);
            }
            visible(clkParent(clk), phase, sig);
            return clkParent(clk);
        }
        if (isSigOneOf(sig)) {  // (up), for each circuit ; the selector is read by the parent
            Tree sel;
            tvec clks, ys;
            isSigOneOf(sig, sel, clks, ys);
            Tree p = clkParent(clks[0]);
            for (size_t k = 0; k < ys.size(); k++) {
                wellFormed(clks[k], sig);
                if (clkParent(clks[k]) != p) {
                    fail("the circuits of a selection are on clocks of different parents", sig);
                }
                visible(clks[k], ys[k], sig);
            }
            visible(p, sel, sig);
            return p;
        }
        if (isSigSpecBin(sig)) {  // (mem), the input and the time being read by the parent
            Tree time;
            int  n, r, d, b;
            isSigSpecBin(sig, clk, time, x, n, r, d, b);
            wellFormed(clk, sig);
            visible(clkParent(clk), x, sig);
            visible(clkParent(clk), time, sig);
            return clk;
        }
        if (isSigSpecHold(sig)) {  // (mem), the control and the time being read by the parent
            Tree time;
            int  n, r, d;
            isSigSpecHold(sig, clk, time, x, n, r, d);
            wellFormed(clk, sig);
            visible(clkParent(clk), x, sig);
            visible(clkParent(clk), time, sig);
            return clk;
        }
        if (isSigSpecOut(sig)) {  // (up), for each bin of a frame ; the time is read by the parent
            Tree time;
            int  n, r, d;
            tvec ys;
            isSigSpecOut(sig, clk, time, n, r, d, ys);
            wellFormed(clk, sig);
            for (Tree v : ys) {
                visible(clk, v, sig);
            }
            visible(clkParent(clk), time, sig);
            return clkParent(clk);
        }
        if (isSigUp(sig, clk, y)) {  // (up)
            wellFormed(clk, sig);
            visible(clk, y, sig);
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
                visible(clk, s, sig);
            }
            return clk;
        }
        // (constant), (slider), (op) : the deepest of the clocks of the arguments, the
        // root clock when there is none
        Tree c = clkRoot();
        for (Tree s : subs) {
            Tree a = clockOf(s);
            Tree d = deepest(c, a);
            if (d == nullptr) {
                const std::string cn = clockName(c);
                const std::string an = clockName(a);
                fail("an operation reads signals of incompatible clocks, " + cn + " and " + an, sig);
            }
            c = d;
        }
        return c;
    }

   public:
    /// Judges the signals of L, passes after passes until the hypotheses are stable ; gives
    /// their clocks, in the order of L
    std::vector<Tree> judge(Tree L)
    {
        std::vector<Tree> clocks;
        // a pass that changes a hypothesis makes the clock of a group deeper : there are
        // at most as many of them as there are groups times the depth of the clocks
        for (int pass = 0;; pass++) {
            if (pass > 10000) {
                fail("the clocks of the recursive groups are not found", L);
            }
            fChanged = false;
            fClocks.clear();
            fJudged.clear();
            fChecked.clear();
            clocks.clear();
            for (Tree l = L; isList(l); l = tl(l)) {
                clocks.push_back(clockOf(hd(l)));
            }
            if (!fChanged) {
                return clocks;
            }
        }
    }

    /// The judgements of the last pass : the clock of every signal that was judged
    const std::unordered_map<Tree, Tree>& judgements() const { return fClocks; }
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
    return rules.judge(cons(sig, nil()))[0];
}

/// Judges L, and checks that each of its signals is visible from the clock of the samples
static void judgeOutputs(ClockRules& rules, Tree L)
{
    const std::vector<Tree> clocks = rules.judge(L);
    size_t                  k      = 0;
    for (Tree l = L; isList(l); l = tl(l), k++) {
        Tree c = clocks[k];
        if (!clkLeq(clkSamples(), c)) {
            fail("an output of the program is on the clock " + clockName(c) +
                     ", not visible from the clock of the samples",
                 hd(l));
        }
    }
}

SIGS_API void checkClockRules(Tree L, const std::string& when)
{
    ClockRules rules;
    gWhen = when;
    judgeOutputs(rules, L);
    gWhen.clear();
}

SIGS_API std::unordered_map<Tree, Tree> sigClocks(Tree L, const std::string& when)
{
    // (the signals of L are judged, on whatever clock they are : the code generator also
    // gives the signals that a display reads in a region)
    ClockRules rules;
    gWhen = when;
    rules.judge(L);
    gWhen.clear();
    return rules.judgements();
}
