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

#include "sigIdentity.hh"

#include <stdlib.h>
#include <cstdlib>

#include "Text.hh"
#include "global.hh"
#include "ppsig.hh"
#include "signals.hh"

using namespace std;

//-------------------------SignalIdentity-------------------------------
// An identity transformation on signals. Can be used to test
// that everything works, and as a pattern for real transformations.
//----------------------------------------------------------------------

void SignalIdentity::traceEnter(Tree t)
{
    tab(fIndent, cerr);
    cerr << fMessage << ": " << ppsig(t, MAX_ERROR_SIZE) << endl;
}

void SignalIdentity::traceExit(Tree t, Tree r)
{
    tab(fIndent, cerr);
    cerr << fMessage << ": " << ppsig(t, MAX_ERROR_SIZE) << " => " << ppsig(r, MAX_ERROR_SIZE)
         << endl;
}

Tree SignalIdentity::selfClock(Tree clk)
{
    Tree p, r;
    if (isClkDerive(clk, p, r)) {
        Tree p2 = selfClock(p);
        Tree r2 = self(r);
        return clkDerive(p2, r2, clkOccurrence(clk));
    }
    return clk;
}

Tree SignalIdentity::transformation(Tree sig)
{
    int     i;
    int64_t i64;
    double  r;
    Tree    c, sel, w, x, y, z, u, v, var, le, label, ff, largs, type, name, file, sf;

    if (sigXtendedData(sig)) {
        vector<Tree> newBranches;
        for (Tree b : sig->branches()) {
            newBranches.push_back(self(b));
        }
        return tree(sig->node(), newBranches);
    } else if (isSigInt(sig, &i)) {
        return sig;
    } else if (isSigInt64(sig, &i64)) {
        return sig;
    } else if (isSigReal(sig, &r)) {
        return sig;
    } else if (isSigWaveform(sig)) {
        // a waveform counts the instants of its clock
        Tree wclk;
        tvec values;
        isSigWaveform(sig, wclk, values);
        Tree clk = selfClock(wclk);
        return (clk == wclk) ? sig : sigWaveform(clk, values);
    } else if (isSigInput(sig, &i)) {
        return sig;
    } else if (isSigOutput(sig, &i, x)) {
        return sigOutput(i, self(x));
    } else if (isSigDelay1(sig, x)) {
        Tree clk = selfClock(sigClock(sig));
        return sigDelay1(clk, self(x));
    } else if (isSigDelay(sig, x, y)) {
        Tree clk = selfClock(sigClock(sig));
        Tree x2  = self(x);
        return sigDelay(clk, x2, self(y));
    } else if (isSigPrefix(sig, x, y)) {
        Tree clk = selfClock(sigClock(sig));
        Tree x2  = self(x);
        return sigPrefix(clk, x2, self(y));
    } else if (isSigUnbraid(sig)) {
        // the entry of an interleaved circuit : its clock, its phase, its input
        Tree uclk, uphase, ux;
        int  uj, uk;
        isSigUnbraid(sig, uclk, uphase, ux, uj, uk);
        Tree clk2   = selfClock(uclk);
        Tree phase2 = self(uphase);
        Tree x2     = self(ux);
        return sigUnbraid(clk2, phase2, x2, uj, uk);
    } else if (isSigSpecBin(sig)) {
        // the entry of a spectral processing : its clock, its time, its input
        Tree sclk, stime, sx;
        int  sn, sr, sd, sb;
        isSigSpecBin(sig, sclk, stime, sx, sn, sr, sd, sb);
        Tree clk2  = selfClock(sclk);
        Tree time2 = self(stime);
        Tree x2    = self(sx);
        return sigSpecBin(clk2, time2, x2, sn, sr, sd, sb);
    } else if (isSigConvolve(sig)) {
        // a convolution : its clock, its input
        Tree cclk, path, x;
        int  c, n, m;
        isSigConvolve(sig, cclk, path, c, n, m, x);
        Tree clk2 = selfClock(cclk);
        Tree x2   = self(x);
        return sigConvolve(clk2, path, c, n, m, sigConvolveRatio(sig), x2);
    } else if (isSigSpecHold(sig)) {
        // a control held by a spectral processing : its clock, its time, the control
        Tree sclk, stime, sx;
        int  sn, sr, sd;
        isSigSpecHold(sig, sclk, stime, sx, sn, sr, sd);
        Tree clk2  = selfClock(sclk);
        Tree time2 = self(stime);
        Tree x2    = self(sx);
        return sigSpecHold(clk2, time2, x2, sn, sr, sd);
    } else if (isSigSpecOut(sig)) {
        // the exit of a spectral processing : its clock, its time, the bins of a frame
        Tree sclk, stime;
        int  sn, sr, sd;
        tvec ys;
        isSigSpecOut(sig, sclk, stime, sn, sr, sd, ys);
        Tree clk2  = selfClock(sclk);
        Tree time2 = self(stime);
        for (unsigned int k = 0; k < ys.size(); k++) {
            ys[k] = self(ys[k]);
        }
        return sigSpecOut(clk2, time2, sn, sr, sd, ys);
    } else if (isSigBraid(sig)) {
        // the exit of an interleaved circuit : its clock, its phase, the results of a frame
        Tree bclk, phase;
        tvec ys;
        isSigBraid(sig, bclk, phase, ys);
        Tree clk2   = selfClock(bclk);
        Tree phase2 = self(phase);
        for (unsigned int k = 0; k < ys.size(); k++) {
            ys[k] = self(ys[k]);
        }
        return sigBraid(clk2, phase2, ys);
    } else if (isSigOneOf(sig)) {
        // a selection of circuits : its selector, then the clock and the result of each circuit
        Tree choice;
        tvec clks, ys;
        isSigOneOf(sig, choice, clks, ys);
        Tree choice2 = self(choice);
        for (size_t k = 0; k < ys.size(); k++) {
            clks[k] = selfClock(clks[k]);
            ys[k]   = self(ys[k]);
        }
        return sigOneOf(choice2, clks, ys);
    } else if (Tree clk; isSigUp(sig, clk, x)) {
        // the exit of a region : its clock, with its cadence, then its signal
        Tree clk2 = selfClock(clk);
        return sigUp(clk2, self(x));
    } else if (isSigBinOp(sig, &i, x, y)) {
        return sigBinOp(i, self(x), self(y));
    }

    // Foreign functions
    else if (isSigFFun(sig, ff, largs)) {
        return sigFFun(ff, mapself(largs));
    } else if (isSigFConst(sig, type, name, file)) {
        return sig;
    } else if (isSigFVar(sig, type, name, file)) {
        return sig;
    }

    // Tables
    else if (isSigWRTbl(sig, w, x, y, z)) {
        if (y == gGlobal->nil) {
            // rdtable
            return sigWRTbl(self(w), self(x));
        } else {
            // rwtable : a memory on its clock
            Tree clk = selfClock(sigClock(sig));
            return sigWRTbl(clk, self(w), self(x), self(y), self(z));
        }
    } else if (isSigRDTbl(sig, x, y)) {
        return sigRDTbl(self(x), self(y));
    }

    // Doc
    else if (isSigDocConstantTbl(sig, x, y)) {
        return sigDocConstantTbl(self(x), self(y));
    } else if (isSigDocWriteTbl(sig, x, y, u, v)) {
        return sigDocWriteTbl(self(x), self(y), self(u), self(v));
    } else if (isSigDocAccessTbl(sig, x, y)) {
        return sigDocAccessTbl(self(x), self(y));
    }

    // Select2 and Select3
    else if (isSigSelect2(sig, sel, x, y)) {
        return sigSelect2(self(sel), self(x), self(y));
    }

    // Table sigGen
    else if (isSigGen(sig, x)) {
        if (fVisitGen) {
            return sigGen(self(x));
        } else {
            return sig;
        }
    }

    // recursive signals
    else if (isProj(sig, &i, x)) {
        return sigProj(i, self(x));
    } else if (isRec(sig, var, le)) {
        if (isNil(le)) {
            // we are already visiting this recursive group
            return sig;
        } else {
            // first visit
            rec(var, gGlobal->nil);  // to avoid infinite recursions
            return rec(var, mapselfRec(le));
        }
    }

    // Int and Float Cast
    else if (isSigIntCast(sig, x)) {
        return sigIntCast(self(x));
    } else if (isSigBitCast(sig, x)) {
        return sigBitCast(self(x));
    } else if (isSigFloatCast(sig, x)) {
        return sigFloatCast(self(x));
    }

    // UI
    else if (isSigButton(sig, label)) {
        return sig;
    } else if (isSigCheckbox(sig, label)) {
        return sig;
    } else if (isSigVSlider(sig, label, c, x, y, z)) {
        return sigVSlider(label, self(c), self(x), self(y), self(z));
    } else if (isSigHSlider(sig, label, c, x, y, z)) {
        return sigHSlider(label, self(c), self(x), self(y), self(z));
    } else if (isSigNumEntry(sig, label, c, x, y, z)) {
        return sigNumEntry(label, self(c), self(x), self(y), self(z));
    } else if (isSigVBargraph(sig, label, x, y, z)) {
        return sigVBargraph(label, self(x), self(y), self(z));
    } else if (isSigHBargraph(sig, label, x, y, z)) {
        return sigHBargraph(label, self(x), self(y), self(z));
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
        return sigAttach(self(x), self(y));
    } else if (isSigEnable(sig, x, y)) {
        return sigEnable(self(x), self(y));
    } else if (isSigControl(sig, x, y)) {
        return sigControl(self(x), self(y));
    }

    // Signal interval annotation
    else if (isSigAssertBounds(sig, x, y, z)) {
        return sigAssertBounds(self(x), self(y), self(z));
    } else if (isSigLowest(sig, x)) {
        return sigLowest(self(x));
    } else if (isSigHighest(sig, x)) {
        return sigHighest(self(x));
    }

    else if (isSigRegister(sig, &i, x)) {
        return sigRegister(i, self(x));
    }

    // FIR and IIR (port : signal-level filter kernels)
    else if (tvec c; isSigFIR(sig, c)) {
        Tree clk = selfClock(sigClock(sig));
        for (unsigned int k = 0; k < c.size(); k++) {
            c[k] = self(c[k]);
        }
        return sigFIR(clk, c);
    } else if (tvec c; isSigIIR(sig, c)) {
        // the input and the coefficients (the node reads its own past without a branch)
        Tree clk = selfClock(sigClock(sig));
        for (unsigned int k = 0; k < c.size(); k++) {
            c[k] = self(c[k]);
        }
        return sigIIR(clk, c);
    } else if (Tree tx; isSigBpf(sig)) {
        // x, the thresholds, the regions
        tvec c = sig->branches();
        for (unsigned int k = 0; k < c.size(); k++) {
            c[k] = self(c[k]);
        }
        tvec t, r;
        isSigBpf(sig, tx, t, r);
        const size_t n = t.size();
        return sigBpf(c[0], tvec(c.begin() + 1, c.begin() + 1 + n), tvec(c.begin() + 1 + n, c.end()));
    } else if (Tree tx, tc; isSigIRM(sig, tx, tc)) {
        // the input and the pole (the node reads its own past without a branch)
        Tree clk = selfClock(sigClock(sig));
        Tree x   = self(tx);
        return sigIRM(clk, x, self(tc));
    } else if (Tree tx; isSigTemp(sig, tx)) {
        return sigTemp(self(tx));
    } else if (Tree tx; isSigNeg(sig, tx)) {
        return sigNeg(self(tx));
    } else if (Tree tx; isSigFrac(sig, tx)) {
        return sigFrac(self(tx));
    } else if (Tree tx; isSigCfrac(sig, tx)) {
        return sigCfrac(self(tx));
    } else if (Tree tx; isSigTpt(sig, tx)) {
        return sigTpt(self(tx));
    } else if (Tree tx, tp; isSigPhase(sig, tx, tp)) {
        Tree x = self(tx);
        return sigPhase(x, self(tp));
    } else if (Tree tc, ta, tb; isSigMix(sig, tc, ta, tb)) {
        Tree c = self(tc);
        Tree a = self(ta);
        return sigMix(c, a, self(tb));
    } else if (isSigSum(sig)) {
        tvec c = sig->branches();
        for (unsigned int k = 0; k < c.size(); k++) {
            c[k] = self(c[k]);
        }
        return sigSum(c);
    } else if (isSigProd(sig)) {
        tvec c = sig->branches();
        for (unsigned int k = 0; k < c.size(); k++) {
            c[k] = self(c[k]);
        }
        return sigProd(c);
    }

    else {
        cerr << "ASSERT : unrecognized signal : " << *sig << endl;
        faustassert(false);
    }
    return 0;
}
