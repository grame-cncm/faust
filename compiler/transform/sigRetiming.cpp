/************************************************************************
 ************************************************************************
    FAUST compiler / Retiming transformation
    Copyright (C) 2024-2024 INRIA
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

#include <stdlib.h>
#include <cstdlib>
#include <sstream>
#include <vector>

#include "floats.hh"
#include "global.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "sigPromotion.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "xtended.hh"

/**
 * @brief Helper class that implements the Retiming transformation. It is used by sigRetiming to
 * retime a list of signals. The transformation(lsig) method does the actual work.
 *
 */
class SignalRetimer final : public SignalIdentity {
    std::unordered_map<Tree, int>  fTiming;
    std::unordered_map<Tree, Tree> fRecVar;

   public:
    SignalRetimer() {}

   protected:
    Tree transformation(Tree sig);
    int  tmaxList(Tree l);
};

// --------------------------------------------------------------------------------------------
//                                          API
// --------------------------------------------------------------------------------------------

/**
 * @brief add registers to a list of signal to balance timing
 *
 * @param lsig a list of signals without registers
 * @param trace optional trace flag
 * @return Tree a list of signals with registers
 */
Tree sigRetiming(Tree lsig, bool trace)
{
    SignalRetimer SR;
    if (trace) {
        SR.trace(true, "Retiming");
    }
    return SR.mapself(lsig);
}

// --------------------------------------------------------------------------------------------
//                                      Implementation
// --------------------------------------------------------------------------------------------

/**
 * @brief add n registers to a signal, group them if possible
 *
 * @param sig
 * @param n number of registers to add
 * @return Tree
 */

static Tree addRegisters(Tree sig, int n)
{
    int i;

    if (n == 0) {
        // no registers to add
        return sig;
    }
    if (Tree x; isSigRegister(sig, &i, x)) {
        // we combine with existing registers
        return addRegisters(x, i + n);
    }
    // simple case, we add n registers
    return sigRegister(n, sig);
}

/**
 * @brief max timing of a list of signals
 *
 * @param l
 * @return int
 */

int SignalRetimer::tmaxList(Tree l)
{
    int tmax = 0;
    while (!isNil(l)) {
        tmax = std::max(tmax, fTiming[hd(l)]);
        l    = tl(l);
    }
    return tmax;
}

/**
 * @brief Add the needed registers to a signals and its subsignals
 *
 * @param sig a signal without registers
 * @return Tree the transformed signal with registers
 */

Tree SignalRetimer::transformation(Tree sig)
{
    int     i;
    int64_t i64;
    double  r;
    Tree    c, sel, w, x, y, z, var, le, label, ff, largs, type, name, file, sf;

    if (sigXtendedData(sig)) {
        std::vector<Tree> nb1, nb2;
        int               tmax = 0;
        for (Tree b : sig->branches()) {
            Tree b2 = self(b);
            tmax    = std::max(tmax, fTiming[b2]);
            nb1.push_back(self(b));
        }
        for (Tree c : nb1) {
            nb2.push_back(addRegisters(c, tmax - fTiming[c]));
        }
        Tree res     = sigRegister(1, tree(sig->node(), nb2));
        fTiming[res] = tmax + 1;
        return res;

    } else if (isSigInt(sig, &i)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigInt64(sig, &i64)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigReal(sig, &r)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigWaveform(sig)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigInput(sig, &i)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigOutput(sig, &i, x)) {
        Tree x2      = self(x);
        Tree res     = sigOutput(i, x2);
        fTiming[res] = fTiming[x2];  // no register here
        return res;
    } else if (isSigDelay1(sig, x)) {
        Tree v       = self(x);
        Tree res     = sigRegister(1, sigDelay1(sigClock(sig), v));
        fTiming[res] = fTiming[v] + 1;
        return res;
    } else if (isSigDelay(sig, x, y)) {
        Tree v   = self(x);
        Tree w   = self(y);
        int  tm  = std::max(fTiming[v], fTiming[w]);
        Tree rv  = addRegisters(v, tm - fTiming[v]);
        Tree rw  = addRegisters(w, tm - fTiming[w]);
        Tree res = sigRegister(1, sigDelay(sigClock(sig), rv, rw));
        fTiming[res] = tm + 1;
        return res;
    } else if (isSigPrefix(sig, x, y)) {
        Tree x2  = self(x);
        Tree y2  = self(y);
        int  tm  = std::max(fTiming[x2], fTiming[y2]);
        Tree rx  = addRegisters(x2, tm - fTiming[x2]);
        Tree ry  = addRegisters(y2, tm - fTiming[y2]);
        Tree res = sigRegister(1, sigPrefix(sigClock(sig), rx, ry));
        fTiming[res] = tm + 1;
        return res;
    } else if (isSigBinOp(sig, &i, x, y)) {
        Tree x2  = self(x);
        Tree y2  = self(y);
        int  tm  = std::max(fTiming[x2], fTiming[y2]);
        Tree rx  = addRegisters(x2, tm - fTiming[x2]);
        Tree ry  = addRegisters(y2, tm - fTiming[y2]);
        Tree res = sigRegister(1, sigBinOp(i, rx, ry));
        fTiming[res] = tm + 1;
        return res;
    }

    // the compound operations : one operation stage, like a binary operation
    else if (isSigFrac(sig, x) || isSigCfrac(sig, x) || isSigTpt(sig, x) || isSigNeg(sig, x)) {
        Tree x2  = self(x);
        Tree op  = isSigFrac(sig, x)    ? sigFrac(x2)
                   : isSigCfrac(sig, x) ? sigCfrac(x2)
                   : isSigTpt(sig, x)   ? sigTpt(x2)
                                        : sigNeg(x2);
        Tree res = sigRegister(1, op);
        fTiming[res] = fTiming[x2] + 1;
        return res;
    } else if (isSigPhase(sig, x, y)) {
        Tree x2  = self(x);
        Tree y2  = self(y);
        int  tm  = std::max(fTiming[x2], fTiming[y2]);
        Tree rx  = addRegisters(x2, tm - fTiming[x2]);
        Tree ry  = addRegisters(y2, tm - fTiming[y2]);
        Tree res = sigRegister(1, sigPhase(rx, ry));
        fTiming[res] = tm + 1;
        return res;
    } else if (isSigMix(sig, x, y, z)) {
        Tree x2  = self(x);
        Tree y2  = self(y);
        Tree z2  = self(z);
        int  tm  = std::max({fTiming[x2], fTiming[y2], fTiming[z2]});
        Tree rx  = addRegisters(x2, tm - fTiming[x2]);
        Tree ry  = addRegisters(y2, tm - fTiming[y2]);
        Tree rz  = addRegisters(z2, tm - fTiming[z2]);
        Tree res = sigRegister(1, sigMix(rx, ry, rz));
        fTiming[res] = tm + 1;
        return res;
    } else if (isSigBpf(sig)) {
        // x, the thresholds and the regions aligned on the latest one
        tvec t2;
        int  tm = 0;
        for (Tree t : sig->branches()) {
            Tree u = self(t);
            t2.push_back(u);
            tm = std::max(tm, fTiming[u]);
        }
        tvec rt;
        for (Tree u : t2) {
            Tree r = addRegisters(u, tm - fTiming[u]);
            rt.push_back(r);
        }
        tvec t, r;
        isSigBpf(sig, x, t, r);
        const size_t n   = t.size();
        Tree         b   = sigBpf(rt[0], tvec(rt.begin() + 1, rt.begin() + 1 + n), tvec(rt.begin() + 1 + n, rt.end()));
        Tree         res = sigRegister(1, b);
        fTiming[res]     = tm + 1;
        return res;
    } else if (isSigIRM(sig, x, y)) {
        // the input and the pole aligned on the latest one, as for an IIR
        Tree x2  = self(x);
        Tree y2  = self(y);
        int  tm  = std::max(fTiming[x2], fTiming[y2]);
        Tree rx  = addRegisters(x2, tm - fTiming[x2]);
        Tree ry  = addRegisters(y2, tm - fTiming[y2]);
        Tree res = sigRegister(1, sigIRM(sigClock(sig), rx, ry));
        fTiming[res] = tm + 1;
        return res;
    } else if (tvec terms; isSigSum(sig, terms) || isSigProd(sig, terms)) {
        // the operands aligned on the latest one, as for a binary operation
        const bool sum = isSigSum(sig);
        tvec t2;
        int  tm = 0;
        for (Tree t : terms) {
            Tree u = self(t);
            t2.push_back(u);
            tm = std::max(tm, fTiming[u]);
        }
        tvec rt;
        for (Tree u : t2) {
            Tree r = addRegisters(u, tm - fTiming[u]);
            rt.push_back(r);
        }
        Tree res     = sigRegister(1, sum ? sigSum(rt) : sigProd(rt));
        fTiming[res] = tm + 1;
        return res;
    } else if (tvec fir; isSigFIR(sig, fir) || isSigIIR(sig, fir)) {
        // the source (the input) and the coefficients aligned on the latest one
        const bool isFir = isSigFIR(sig);
        tvec t2;
        int  tm = 0;
        for (Tree t : fir) {
            Tree u = self(t);
            t2.push_back(u);
            tm = std::max(tm, fTiming[u]);
        }
        tvec rt;
        for (Tree u : t2) {
            Tree r = addRegisters(u, tm - fTiming[u]);
            rt.push_back(r);
        }
        Tree res     = sigRegister(1, isFir ? sigFIR(sigClock(sig), rt) : sigIIR(sigClock(sig), rt));
        fTiming[res] = tm + 1;
        return res;
    }

    // Foreign functions
    else if (isSigFFun(sig, ff, largs)) {
        Tree largs2  = mapself(largs);
        int  tmax    = tmaxList(largs2);
        Tree res     = sigRegister(1, sigFFun(ff, mapself(largs)));
        fTiming[res] = tmax + 1;
        return res;
    } else if (isSigFConst(sig, type, name, file)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigFVar(sig, type, name, file)) {
        fTiming[sig] = 0;
        return sig;
    }

    // Tables
    else if (isSigWRTbl(sig, w, x, y, z)) {
        if (y == gGlobal->nil) {
            // rdtable
            Tree w2      = self(w);
            Tree x2      = self(x);
            int  tmax    = std::max(fTiming[w2], fTiming[x2]);
            Tree rw      = addRegisters(w2, tmax - fTiming[w2]);
            Tree rx      = addRegisters(x2, tmax - fTiming[x2]);
            Tree res     = sigRegister(1, sigWRTbl(rw, rx));
            fTiming[res] = tmax + 1;
            return res;
        } else {
            // rwtable
            Tree w2 = self(w);
            Tree x2 = self(x);
            Tree y2 = self(y);
            Tree z2 = self(z);
            int  tmax =
                std::max(fTiming[w2], std::max(fTiming[x2], std::max(fTiming[y2], fTiming[z2])));
            Tree rw      = addRegisters(w2, tmax - fTiming[w2]);
            Tree rx      = addRegisters(x2, tmax - fTiming[x2]);
            Tree ry      = addRegisters(y2, tmax - fTiming[y2]);
            Tree rz      = addRegisters(z2, tmax - fTiming[z2]);
            Tree res     = sigRegister(1, sigWRTbl(sigClock(sig), rw, rx, ry, rz));
            fTiming[res] = tmax + 1;
            return res;
        }
    } else if (isSigRDTbl(sig, x, y)) {
        Tree x2      = self(x);
        Tree y2      = self(y);
        int  tmax    = std::max(fTiming[x2], fTiming[y2]);
        Tree rx      = addRegisters(x2, tmax - fTiming[x2]);
        Tree ry      = addRegisters(y2, tmax - fTiming[y2]);
        Tree res     = sigRegister(1, sigRDTbl(rx, ry));
        fTiming[res] = tmax + 1;
        return res;
    }
#if 0
    // Doc
    else if (isSigDocConstantTbl(sig, x, y)) {
        return sigDocConstantTbl(self(x), self(y));
    } else if (isSigDocWriteTbl(sig, x, y, u, v)) {
        return sigDocWriteTbl(self(x), self(y), self(u), self(v));
    } else if (isSigDocAccessTbl(sig, x, y)) {
        return sigDocAccessTbl(self(x), self(y));
    }
#endif

    // Select2 and Select3
    else if (isSigSelect2(sig, sel, x, y)) {
        Tree sel2    = self(sel);
        Tree x2      = self(x);
        Tree y2      = self(y);
        int  tmax    = std::max(fTiming[sel2], std::max(fTiming[x2], fTiming[y2]));
        Tree rsel    = addRegisters(sel2, tmax - fTiming[sel2]);
        Tree rx      = addRegisters(x2, tmax - fTiming[x2]);
        Tree ry      = addRegisters(y2, tmax - fTiming[y2]);
        Tree res     = sigRegister(1, sigSelect2(rsel, rx, ry));
        fTiming[res] = tmax + 1;
        return res;
    }

    // Table sigGen
    else if (isSigGen(sig, x)) {
        if (fVisitGen) {
            Tree res     = sigGen(self(x));
            fTiming[res] = 0;
            return res;
        } else {
            fTiming[sig] = 0;
            return sig;
        }
    }

    // recursive signals
    else if (isProj(sig, &i, x)) {
        Tree res     = sigProj(i, self(x));
        fTiming[res] = 0;
        return res;
    } else if (isRec(sig, var, le)) {
        if (fRecVar.count(sig)) {
            // we have/are already visiting this recursive group
            Tree res = fRecVar[sig];
            return res;
        } else {
            // first visit
            Tree var2    = tree(Node(unique("RT")));  // New name for the transformed rec group
            fRecVar[sig] = rec(var2, gGlobal->nil);   // temporary result to avoid infinite loops
            Tree le2     = mapself(le);
            Tree res     = rec(var2, le2);
            fRecVar[sig] = res;  // not needed, but for clarity
            return res;
        }
    }

    // Int and Float Cast
    else if (isSigIntCast(sig, x)) {
        Tree x2      = self(x);
        Tree res     = sigRegister(1, sigIntCast(x2));
        fTiming[res] = fTiming[x2] + 1;
        return res;
    } else if (isSigBitCast(sig, x)) {
        Tree x2      = self(x);
        Tree res     = sigRegister(1, sigBitCast(x2));
        fTiming[res] = fTiming[x2] + 1;
        return res;
    } else if (isSigFloatCast(sig, x)) {
        Tree x2      = self(x);
        Tree res     = sigRegister(1, sigFloatCast(x2));
        fTiming[res] = fTiming[x2] + 1;
        return res;
    }

    // UI
    else if (isSigButton(sig, label)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigCheckbox(sig, label)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigVSlider(sig, label, c, x, y, z)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigHSlider(sig, label, c, x, y, z)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigNumEntry(sig, label, c, x, y, z)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigVBargraph(sig, label, x, y, z)) {
        Tree z2      = self(z);
        Tree res     = sigRegister(1, sigVBargraph(label, x, y, z2));
        fTiming[res] = fTiming[z2] + 1;
        return res;
    } else if (isSigHBargraph(sig, label, x, y, z)) {
        Tree z2      = self(z);
        Tree res     = sigRegister(1, sigHBargraph(label, x, y, z2));
        fTiming[res] = fTiming[z2] + 1;
        return res;
    }

    // Soundfile length, rate, buffer
    else if (isSigSoundfile(sig, label)) {
        return sig;
    } else if (isSigSoundfileLength(sig, sf, x)) {
        return sigSoundfileLength(self(sf), self(x));
    } else if (isSigSoundfileRate(sig, sf, x)) {
        return sigSoundfileRate(self(sf), self(x));
    } else if (isSigSoundfileBuffer(sig, sf, x, y, z)) {
        return sigSoundfileBuffer(self(sf), self(x), self(y), self(z));
    }

    // Attach, Enable, Control
    else if (isSigAttach(sig, x, y)) {
        Tree x2      = self(x);
        Tree y2      = self(y);
        Tree res     = sigRegister(1, sigAttach(x2, y2));
        fTiming[res] = std::max(fTiming[x2], fTiming[y2]) + 1;
        return res;
    } else if (isSigEnable(sig, x, y)) {
        Tree x2      = self(x);
        Tree y2      = self(y);
        Tree res     = sigRegister(1, sigEnable(x2, y2));
        fTiming[res] = std::max(fTiming[x2], fTiming[y2]) + 1;
        return res;
    } else if (isSigControl(sig, x, y)) {
        Tree x2      = self(x);
        Tree y2      = self(y);
        Tree res     = sigRegister(1, sigControl(x2, y2));
        fTiming[res] = std::max(fTiming[x2], fTiming[y2]) + 1;
        return res;
    }

    // Signal interval annotation
    /*else if (isSigAssertBounds(sig, x, y, z)) {
        return sigAssertBounds(self(x), self(y), self(z));
    }*/
    else if (isSigLowest(sig, x)) {
        fTiming[sig] = 0;
        return sig;
    } else if (isSigHighest(sig, x)) {
        fTiming[sig] = 0;
        return sig;
    }

    else if (isSigRegister(sig, &i, x)) {
        std::cerr << "ASSERT : already retimed : " << *sig << std::endl;
        faustassert(false);
    }

    else {
        std::cerr << "ASSERT : unrecognized signal : " << *sig << std::endl;
        faustassert(false);
    }
    return 0;
}
