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

#include <property.hh>
#include <signals.hh>
#include "computeSignals.hh"
#include <sstream>

#include "tlib-error.hh"
#include "sigs-state.hh"

using namespace std;

/**
 * Extract the sub signals of a signal expression, that is not
 * necessarily all the subtrees.
 * @param sig the signals
 * @param vsigs a reference to the vector where the subsignals will be placed
 * @return the number of subsignals
 */
int getSubSignals(Tree sig, tvec& vsigs, bool visitgen)
{
    vsigs.clear();

    int     i;
    int64_t i64;
    double  r;
    Tree size, gen, wi, ws, tbl, ri, c, sel, x, y, z, u, v, var, le, label, ff, largs, type, name,
        file, sf;
    tvec subsBraid;
    tvec clksOneOf, subsOneOf;

    if (sigXtendedData(sig)) {
        for (int i1 = 0; i1 < sig->arity(); i1++) {
            vsigs.push_back(sig->branch(i1));
        }
        return sig->arity();
    } else if (isSigInt(sig, &i)) {
        return 0;
    } else if (isSigInt64(sig, &i64)) {
        return 0;
    } else if (isSigReal(sig, &r)) {
        return 0;
    } else if (tvec values; isSigWaveform(sig, values)) {
        vsigs = values;  // without the clock
        return int(vsigs.size());
    }

    else if (isSigInput(sig, &i)) {
        return 0;
    } else if (isSigOutput(sig, &i, x)) {
        vsigs.push_back(x);
        return 1;
    }

    else if (isSigDelay1(sig, x)) {
        vsigs.push_back(x);
        return 1;
    }

    else if (isSigDelay(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigPrefix(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigBinOp(sig, &i, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigFFun(sig, ff, largs)) {
        int n = 0;
        while (!isNil(largs)) {
            vsigs.push_back(hd(largs));
            largs = tl(largs);
            n++;
        }
        return n;
    } else if (isSigFConst(sig, type, name, file)) {
        return 0;
    } else if (isSigFVar(sig, type, name, file)) {
        return 0;
    }

    else if (isSigWRTbl(sig, size, gen, wi, ws)) {
        vsigs.push_back(size);
        vsigs.push_back(gen);
        if (wi == ::nil()) {
            // rdtable
            return 2;
        } else {
            // rwtable
            vsigs.push_back(wi);
            vsigs.push_back(ws);
            return 4;
        }
    } else if (isSigRDTbl(sig, tbl, ri)) {
        vsigs.push_back(tbl);
        vsigs.push_back(ri);
        return 2;
    }

    else if (isSigDocConstantTbl(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigDocWriteTbl(sig, x, y, u, v)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        vsigs.push_back(u);
        vsigs.push_back(v);
        return 4;
    } else if (isSigDocAccessTbl(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    }

    else if (isSigSelect2(sig, sel, x, y)) {
        vsigs.push_back(sel);
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 3;
    }

    else if (isSigUnbraid(sig)) {
        // the entry of an interleaved circuit reads its phase and its input
        vsigs.push_back(sig->branch(1));
        vsigs.push_back(sig->branch(2));
        return 2;
    }

    else if (isSigSpecBin(sig)) {
        // the entry of a spectral processing reads its time and its input
        vsigs.push_back(sig->branch(1));
        vsigs.push_back(sig->branch(2));
        return 2;
    }

    else if (isSigConvolve(sig)) {
        // a convolution reads its input only : the path names the user interface element
        vsigs.push_back(sig->branch(4));
        return 1;
    }

    else if (isSigSpecHold(sig)) {
        // a control held by a spectral processing reads its time and the control
        vsigs.push_back(sig->branch(1));
        vsigs.push_back(sig->branch(2));
        return 2;
    }

    else if (Tree sclk, stime; isSigSpecOut(sig)) {
        // the exit of a spectral processing reads the cadence of its clock, its time, then the
        // bins of a frame
        int sn, sr, sd;
        isSigSpecOut(sig, sclk, stime, sn, sr, sd, subsBraid);
        vsigs.push_back(clkCadence(sclk));
        vsigs.push_back(stime);
        for (Tree y : subsBraid) {
            vsigs.push_back(y);
        }
        return int(subsBraid.size()) + 2;
    }

    else if (Tree bclk, phase; isSigBraid(sig, bclk, phase, subsBraid)) {
        // the exit of an interleaved circuit reads the cadence of its clock, its phase, then the
        // results of a frame
        vsigs.push_back(clkCadence(bclk));
        vsigs.push_back(phase);
        for (Tree y : subsBraid) {
            vsigs.push_back(y);
        }
        return int(subsBraid.size()) + 2;
    }

    else if (Tree choice; isSigOneOf(sig, choice, clksOneOf, subsOneOf)) {
        // a selection of circuits reads its selector, from which the cadences of its clocks are
        // written, then the results of its circuits
        vsigs.push_back(choice);
        for (Tree y : subsOneOf) {
            vsigs.push_back(y);
        }
        return int(subsOneOf.size()) + 1;
    }

    else if (Tree clk; isSigUp(sig, clk, x)) {
        // the exit of a region reads the cadence of its clock, then the signal it brings out
        vsigs.push_back(clkCadence(clk));
        vsigs.push_back(x);
        return 2;
    }

    else if (isSigGen(sig, x)) {
        if (visitgen) {
            vsigs.push_back(x);
            return 1;
        } else {
            return 0;
        }
    }

    else if (isProj(sig, &i, x)) {
        vsigs.push_back(x);
        return 1;
    } else if (isRec(sig, var, le)) {
        vsigs.push_back(le);
        return 1;
    }

    else if (isSigIntCast(sig, x)) {
        vsigs.push_back(x);
        return 1;
    } else if (isSigBitCast(sig, x)) {
        vsigs.push_back(x);
        return 1;
    } else if (isSigFloatCast(sig, x)) {
        vsigs.push_back(x);
        return 1;
    }

    else if (isSigButton(sig, label)) {
        return 0;
    } else if (isSigCheckbox(sig, label)) {
        return 0;
    } else if (isSigVSlider(sig, label, c, x, y, z)) {
        return 0;
    } else if (isSigHSlider(sig, label, c, x, y, z)) {
        return 0;
    } else if (isSigNumEntry(sig, label, c, x, y, z)) {
        return 0;
    }

    else if (isSigVBargraph(sig, label, x, y, z)) {
        vsigs.push_back(z);
        return 1;
    } else if (isSigHBargraph(sig, label, x, y, z)) {
        vsigs.push_back(z);
        return 1;
    }

    else if (isSigSoundfile(sig, label)) {
        return 0;
    } else if (isSigSoundfileLength(sig, sf, x)) {
        vsigs.push_back(sf);
        vsigs.push_back(x);
        return 2;
    } else if (isSigSoundfileRate(sig, sf, x)) {
        vsigs.push_back(sf);
        vsigs.push_back(x);
        return 2;
    } else if (isSigSoundfileBuffer(sig, sf, x, y, z)) {
        vsigs.push_back(sf);
        vsigs.push_back(x);
        vsigs.push_back(y);
        vsigs.push_back(z);
        return 4;
    }

    else if (isSigAttach(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigEnable(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isSigControl(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    } else if (isList(sig)) {
        vsigs.push_back(hd(sig));
        vsigs.push_back(tl(sig));
        return 2;
    } else if (isNil(sig)) {
        return 0;

    } else if (isSigAssertBounds(sig, x, y, z)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        vsigs.push_back(z);
        return 3;
    } else if (isSigHighest(sig, x) || isSigLowest(sig, x)) {
        vsigs.push_back(x);
        return 1;
    }

    else if (isSigRegister(sig, &i, x)) {
        vsigs.push_back(x);
        return 1;
    }

    else if (isSigFIR(sig) || isSigIIR(sig) || isSigSum(sig) || isSigProd(sig) || isSigBpf(sig)) {
        // nil (the IIR's first branch) is a layout placeholder, not a
        // subsignal : generic walkers would try to type it
        for (Tree b : sig->branches()) {
            if (!isNil(b) && !isClock(b)) {  // the clock of a FIR or of an IIR is no subsignal
                vsigs.push_back(b);
            }
        }
        return int(vsigs.size());
    }

    // the compound operations : their arguments
    else if (isFracNode(sig, x) || isSigCfrac(sig, x) || isSigTpt(sig, x) || isSigNeg(sig, x)) {
        vsigs.push_back(x);
        return 1;
    } else if (isMixNode(sig, c, x, y)) {
        vsigs.push_back(c);
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 3;
    } else if (isPhaseNode(sig, x, y) || isIrmNode(sig, x, y)) {
        vsigs.push_back(x);
        vsigs.push_back(y);
        return 2;
    }

    else {
        if (Tree tx; isSigTemp(sig, tx)) {
            vsigs.push_back(tx);
            return 1;
        }
        cerr << "ASSERT : getSubSignals unrecognized signal : " << *sig << endl;
        TLIB_ASSERT(false);
    }
    return 0;
}
