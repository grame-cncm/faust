/************************************************************************
 ************************************************************************
 FAUST compiler
 Copyright (C) 2023 INRIA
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

#include <cmath>
#include <map>
#include <vector>

#include "global.hh"
#include "normalize.hh"
#include "sigNewConstantPropagation.hh"
#include "signals.hh"
#include "sigtransform.hh"
#include "sigtyperules.hh"
#include "simplify.hh"

namespace {

// Constant propagation as a transformation. The main rule is the algebra's TOP-DOWN
// guard: a certified interval reduced to a single number decides the whole subtree
// (the judgment lives on the SOURCE node and would not survive reconstruction), and
// its children are never visited. The bottom-up side is the generic numeric frame on
// binary operators, applied to every rebuilt node.
class ConstantPropagationAlgebra final : public TransformAlgebra {
   public:
    Tree cut(Tree orig) const override
    {
        Type     tt = getCertifiedSigType(orig);
        interval I  = tt->getInterval();
        // a value constant over the analysis horizon that moves past it is not a constant
        if (!I.isconst() || I.moves()) {
            return nullptr;
        }
        // Cutting replaces the whole subtree by its value: only licit when
        // the value is all the subtree contributes. A subtree carrying a
        // side effect (attach, bargraph) contributes an observable action
        // too -- attach(0, vumeter) must keep its vumeter.
        if (hasSideEffect(orig)) {
            return nullptr;
        }
        // A value proven zero whose sign is not known is +0 : [-0, +0] holds both zeros
        // (min(sqrt(x), 0) is -0 for x = -0 and +0 for x > 0), and its lower bound would make
        // every one of them -0. A zero of known sign keeps it : min(-0, +0) is -0
        // (LES-NAN-DU-MAX-ET-DU-MIN, « Le pliage des zéros »)
        const double v   = (std::signbit(I.lo()) != std::signbit(I.hi())) ? 0.0 : I.lo();
        Tree         res = (tt->nature() == kInt) ? sigInt(int(v)) : sigReal(v);
        Tree exp;
        // We want to keep the sigGen indication, we don't want
        // sigGen(2) to be replaced by 2
        if (isSigGen(orig, exp)) {
            res = sigGen(res);
        }
        return res;
    }

    XSig combine(Tree orig, const std::vector<XSig>& c,
                 FixPointEvaluator<XSig>& ev) const override
    {
        XSig r = TransformAlgebra::combine(orig, c, ev);
        // A delay amount (or a delayed signal) that just became a constant
        // is back in the normal form's reach -- (x@0) -> x, (x@n)@m -> x@(n+m).
        // The backends expect no nested delay and no x@0.
        Tree x, d;
        if (r.out != orig && isSigDelay(r.out, x, d)) {
            // the delay counts on its clock, taken from the rebuilt side
            Tree clk = sigClock(r.out);
            return o(normalizeDelayTerm(clk, x, d));
        }
        if (Tree b = selectedBranch(r.out)) return o(b);
        return o(numericFrame(r.out));
    }

    // The selector of a selection of n circuits, min(n-1, max(0, x)), is x when x is proved in
    // [0, n-1]. The clocks of the circuits keep the cadences written with the saturated one.
    XSig OneOf(const XSig& sel, const std::vector<Clock<XSig>>& clks, const std::vector<XSig>& ys) const override
    {
        const int last = int(ys.size()) - 1;
        Tree      x    = unsaturated(sel.orig, last);
        Tree      out  = unsaturated(sel.out, last);
        if (x != sel.orig && out != sel.out && !gGlobal->gNoCert) {
            const interval I = getCertifiedSigType(x)->getInterval();
            if (I.isValid() && !I.moves() && I.lo() >= 0 && I.hi() <= last) {
                return TransformAlgebra::OneOf(o(out), clks, ys);
            }
        }
        return TransformAlgebra::OneOf(sel, clks, ys);
    }

   private:
    // x, for min(last, max(0, x)) or a part of it ; the signal itself otherwise
    static Tree unsaturated(Tree sig, int last)
    {
        for (bool found = true; found;) {
            found = false;
            const void* p = sigXtendedData(sig);
            if (p != nullptr && (p == gGlobal->gMinPrim || p == gGlobal->gMaxPrim)) {
                for (int k = 0; k < 2 && !found; k++) {
                    int bound;
                    if (isSigInt(sig->branch(k), &bound) && bound == ((p == gGlobal->gMinPrim) ? last : 0)) {
                        sig   = sig->branch(1 - k);
                        found = true;
                    }
                }
            }
        }
        return sig;
    }

    // Memoized "this subtree contains an observable side effect" predicate.
    // The provisional-false insertion before descending cuts the cycles of
    // recursive trees (conservative fixpoint, standard for rec groups).
    mutable std::map<Tree, bool, treeorder> fSideEffect;

    bool hasSideEffect(Tree t) const
    {
        auto it = fSideEffect.find(t);
        if (it != fSideEffect.end()) {
            return it->second;
        }
        fSideEffect[t] = false;
        Tree x, y, z, label;
        bool se = isSigAttach(t, x, y) || isSigVBargraph(t, label, x, y, z) ||
                  isSigHBargraph(t, label, x, y, z);
        for (int i = 0; !se && i < t->arity(); i++) {
            se = hasSideEffect(t->branch(i));
        }
        fSideEffect[t] = se;
        return se;
    }

    // A select2 whose selector is a literal (a cut condition) is its branch : the
    // program converts the selector to an integer. The other branch is dropped only
    // when it carries no observable effect, since both branches are computed.
    Tree selectedBranch(Tree sig) const
    {
        Tree   sel, s0, s1;
        int    i;
        double d;
        if (!isSigSelect2(sig, sel, s0, s1)) return nullptr;
        bool first;
        if (isInt(sel->node(), &i)) {
            first = (i == 0);
        } else if (isDouble(sel->node(), &d)) {
            first = (std::trunc(d) == 0);
        } else {
            return nullptr;
        }
        if (hasSideEffect(first ? s1 : s0)) return nullptr;
        return first ? s0 : s1;
    }

    // The generic frame: rules valid FOR ALL binary operators, driven by the op
    // tables (constant folding, neutral and absorbing elements, x op x).
    static Tree numericFrame(Tree sig)
    {
        int  opnum;
        Tree t1, t2;

        if (!isSigBinOp(sig, &opnum, t1, t2)) {
            // the compound operations have the rules of their definitions
            return simplifyCompound(sig);
        }

        BinOp* op = gBinOpTable[opnum];
        Node   n1 = t1->node();
        Node   n2 = t2->node();

        if (isNum(n1) && isNum(n2)) {
            return tree(op->compute(n1, n2));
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
        }
        return sig;
    }
};

}  // namespace

Tree newConstantPropagation(Tree sig)
{
    ConstantPropagationAlgebra A;
    return signalTransform(sig, A);
}
