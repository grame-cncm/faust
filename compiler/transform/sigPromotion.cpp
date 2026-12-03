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

#include <stdlib.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "description.hh"
#include "floats.hh"
#include "global.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "fixpoint.hh"
#include "sigPromotion.hh"
#include "signalAlgebra.hh"
#include "simplify.hh"
#include "sigtransform.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "xtended.hh"

using namespace std;

SignalTypePrinter::SignalTypePrinter(Tree L)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(L);
    visitRoot(L);
}

string SignalTypePrinter::print()
{
    /*
     HACK: since the signal tree shape is still not deterministic,
     we sort the list to be sure it stays the same.
     To be removed if the tree shape becomes deterministic.
     */
    stringstream out;
    sort(fPrinted.begin(), fPrinted.end());
    out << "Size = " << fPrinted.size() << std::endl;
    for (const auto& it : fPrinted) {
        out << it;
    }
    return out.str();
}

void SignalTypePrinter::visit(Tree sig)
{
    stringstream type;
    type << "Type = " << getCertifiedSigType(sig) << endl;
    fPrinted.push_back(type.str());

    // Default case and recursion
    SignalVisitor::visit(sig);
}

void SignalChecker::isRange(Tree sig, Tree init_aux, Tree min_aux, Tree max_aux)
{
    std::stringstream error;
    double            init = tree2double(init_aux);
    double            min  = tree2double(min_aux);
    double            max  = tree2double(max_aux);
    if (min > max) {
        error << "ERROR : min = " << min << " should be less than max = " << max << " in '"
              << ppsig(sig) << "'\n";
        throw faustexception(error.str());
    } else if (init < min || init > max) {
        error << "ERROR : init = " << init << " outside of [" << min << " " << max << "] range in '"
              << ppsig(sig) << "'\n";
        throw faustexception(error.str());
    }
}

// Warns about a [scale:...] metadata that a slider or a nentry cannot follow over its range.
// To be called after isRange, so that min <= max.
void SignalChecker::checkScale(Tree sig, Tree path, Tree min_aux, Tree max_aux)
{
    std::string                                  label;
    std::map<std::string, std::set<std::string>> metadata;
    // The label of the widget is the head of its path
    Tree widget = isList(path) ? hd(path) : path;
    extractMetadata(tree2str(widget), label, metadata);
    auto it = metadata.find("scale");
    if (it == metadata.end()) {
        return;
    }
    double min = tree2double(min_aux);
    double max = tree2double(max_aux);
    for (const std::string& scale : it->second) {
        std::stringstream warning;
        if (scale == "log") {
            if (min > 0) {
                continue;
            } else if (min == 0 && max > 0) {
                // ValueConverter.h maps the bound 0 with a floor 60 dB under max
                warning << "WARNING : [scale:log] with min = 0 in '" << ppsig(sig, MAX_ERROR_SIZE)
                        << "': log(0) is not defined, the C++ architectures use a floor 60 dB "
                           "under max\n";
            } else {
                warning << "WARNING : [scale:log] needs positive values, but the range is [" << min
                        << ", " << max << "] in '" << ppsig(sig, MAX_ERROR_SIZE)
                        << "': the scale has no meaning here, the C++ architectures use a "
                           "linear scale (a range in dB, for instance, is already "
                           "logarithmic)\n";
            }
        } else if (scale == "exp") {
            // exp(value) is linear in the position of the slider: the lower half of the range
            // takes 1/(1+exp((max-min)/2)) of the travel, less than 0.1% above a width of 13.8
            if (max - min <= 2 * std::log(999.)) {
                continue;
            }
            warning << "WARNING : [scale:exp] over a range of width " << (max - min) << " in '"
                    << ppsig(sig, MAX_ERROR_SIZE)
                    << "': the lower half of the range takes less than 0.1% of the travel of "
                       "the slider\n";
        } else if (scale != "lin") {
            warning << "WARNING : unknown [scale:" << scale << "] in '"
                    << ppsig(sig, MAX_ERROR_SIZE) << "': lin, log or exp expected\n";
        } else {
            continue;
        }
        gWarningMessages.push_back(warning.str());
    }
}

void SignalChecker::visit(Tree sig)
{
    int  opnum;
    Tree size, gen, wi, ri, x, y, sel, sf, ff, largs, chan, part, tb, ws, label, init, min, max,
        step, t0;

    // Extended
    xtended* p = (xtended*)sigXtendedData(sig);
    if (p) {
        // The node's stored type IS the primitive's result type (the annotation just
        // computed it): no need to re-infer it from the argument types.
        Type tx = getCertifiedSigType(sig);
        for (Tree b : sig->branches()) {
            if (tx->nature() != getCertifiedSigType(b)->nature()) {
                cerr << "ASSERT : xtended with args of incorrect types : "
                     << ppsig(sig, MAX_ERROR_SIZE) << endl;
                faustassert(false);
            }
        }

        // Binary operations
    } else if (isSigBinOp(sig, &opnum, x, y)) {
        Type tx = getCertifiedSigType(x);
        Type ty = getCertifiedSigType(y);
        if (tx->nature() != ty->nature()) {
            cerr << "ASSERT : isSigBinOp of args with different types : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

        // Foreign functions
    } else if (isSigFFun(sig, ff, largs)) {
        int len = ffarity(ff) - 1;
        for (int i = 0; i < ffarity(ff); i++) {
            int type = ffargtype(ff, len - i);
            if (getCertifiedSigType(nth(largs, i))->nature() != type && type != kAny) {
                cerr << "ASSERT : isSigFFun of args with incoherent types : "
                     << ppsig(sig, MAX_ERROR_SIZE) << endl;
                faustassert(false);
            }
        }
        if (ffrestype(ff) != getCertifiedSigType(sig)->nature()) {
            cerr << "ASSERT : isSigFFun of res with incoherent type : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

        // Select2 (and Select3 expressed with Select2)
    } else if (isSigSelect2(sig, sel, x, y)) {
        if (getCertifiedSigType(sel)->nature() != kInt) {
            cerr << "ASSERT : isSigSelect2 with wrong typed selector : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

        // Delay
    } else if (isSigDelay(sig, x, y)) {
        if (getCertifiedSigType(y)->nature() != kInt) {
            cerr << "ASSERT : isSigDelay with a wrong typed delay : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

        // Int, Bit and Float Cast
    } else if (isSigIntCast(sig, x)) {
        if (getCertifiedSigType(x)->nature() == kInt) {
            cerr << "ASSERT : isSigIntCast of a kInt signal : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

    } else if (isSigBitCast(sig, x)) {
        if (getCertifiedSigType(x)->nature() == kInt) {
            cerr << "ASSERT : isSigBitCast of a kInt signal : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

    } else if (isSigFloatCast(sig, x)) {
        if (getCertifiedSigType(x)->nature() == kReal) {
            cerr << "ASSERT : isSigFloatCast of a kReal signal : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

        // Tables
    } else if (isSigRDTbl(sig, tb, ri)) {
        if (getCertifiedSigType(ri)->nature() != kInt) {
            cerr << "ASSERT : isSigRDTbl with a wrong typed rdx : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

    } else if (isSigWRTbl(sig, size, gen, wi, ws)) {
        if ((wi != gGlobal->nil) && getCertifiedSigType(wi)->nature() != kInt) {
            cerr << "ASSERT : isSigWRTbl with a wrong typed wdx : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }
        if ((wi != gGlobal->nil) &&
            getCertifiedSigType(gen)->nature() != getCertifiedSigType(ws)->nature()) {
            cerr << "ASSERT : isSigWRTbl with non matching gen and ws types : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

        // Soundfiles
    } else if (isSigSoundfileLength(sig, sf, part)) {
        if (getCertifiedSigType(part)->nature() != kInt) {
            cerr << "ASSERT : isSigSoundfileLength with a wrong typed part : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

    } else if (isSigSoundfileRate(sig, sf, part)) {
        if (getCertifiedSigType(part)->nature() != kInt) {
            cerr << "ASSERT : isSigSoundfileRate with a wrong typed part : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

    } else if (isSigSoundfileBuffer(sig, sf, chan, part, ri)) {
        if (getCertifiedSigType(part)->nature() != kInt) {
            cerr << "ASSERT : isSigSoundfileBuffer with a wrong typed part : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }
        if (getCertifiedSigType(ri)->nature() != kInt) {
            cerr << "ASSERT : isSigSoundfileBuffer with a wrong typed ri : "
                 << ppsig(sig, MAX_ERROR_SIZE) << endl;
            faustassert(false);
        }

        // Sliders and nentry
    } else if (isSigVSlider(sig, label, init, min, max, step) ||
               isSigHSlider(sig, label, init, min, max, step) ||
               isSigNumEntry(sig, label, init, min, max, step)) {
        isRange(sig, init, min, max);
        checkScale(sig, label, min, max);

        // Bargraph
    } else if (isSigHBargraph(sig, label, min, max, t0)) {
        if (getCertifiedSigType(t0)->nature() == kInt) {
            cerr << "ASSERT : isSigHBargraph of a kInt signal : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

    } else if (isSigVBargraph(sig, label, min, max, t0)) {
        if (getCertifiedSigType(t0)->nature() == kInt) {
            cerr << "ASSERT : isSigVBargraph of a kInt signal : " << ppsig(sig, MAX_ERROR_SIZE)
                 << endl;
            faustassert(false);
        }

        // Waveform
    } else if (isSigWaveform(sig)) {
        int ty = getCertifiedSigType(sig->branch(0))->nature();
        for (int i = 1; i < sig->arity(); i++) {
            if (ty != getCertifiedSigType(sig->branch(i))->nature()) {
                cerr << "ASSERT : isSigWaveform with mixed kInt and kReal values : "
                     << ppsig(sig, MAX_ERROR_SIZE) << endl;
                faustassert(false);
            }
        }

        // Signal bounds
    } else if (isSigLowest(sig, x) || isSigHighest(sig, x)) {
        cerr << "ASSERT : annotations should have been deleted in simplification process" << endl;
        faustassert(false);

        // enable/control
    } else if (isSigControl(sig, x, y) && gGlobal->gVectorSwitch) {
        throw faustexception("ERROR : 'control/enable' can only be used in scalar mode\n");
    }

    // Default case and recursion
    SignalVisitor::visit(sig);
}

// Public API
//-------------------------SignalPromotionAlgebra------------------------
// The cast-promotion pass expressed as a TransformAlgebra: adds explicit int or
// float casts where the stored types require them, prior to any optimisation.
// Type questions are asked of the ORIGINAL children (the XSig carrier); recursion,
// memoization and structure belong to the driver -- and every recursive group gets a
// fresh variable, so this pass never redefines a definition.
//------------------------------------------------------------------------

class SignalPromotionAlgebra : public TransformAlgebra {
   public:
    //--- extended primitives: promote every argument to the node's own nature --------
    XSig xtdApp(Tree orig, xtended*, const std::vector<XSig>& c) const override
    {
        Type tr = getCertifiedSigType(orig);
        tvec br;
        br.reserve(c.size());
        for (const XSig& b : c) {
            br.push_back(smartCast(tr, typeOf(b), b.out));
        }
        return o(tree(orig->node(), br));
    }

    //--- the delay amount is an int ---------------------------------------------------
    XSig Delay(const XSig& x, const XSig& n) const override
    {
        return o(fBuild.Delay(x.out, smartIntCast(typeOf(n), n.out)));
    }

    //--- binary operators, by family --------------------------------------------------
    XSig Add(const XSig& x, const XSig& y) const override { return sameNature(kAdd, x, y); }
    XSig Sub(const XSig& x, const XSig& y) const override { return sameNature(kSub, x, y); }
    XSig Mul(const XSig& x, const XSig& y) const override { return sameNature(kMul, x, y); }

    //--- a FIR : one real operand makes the source and every coefficient real ------------
    XSig Fir(const XSig& x, const std::vector<XSig>& coefs) const override
    {
        bool real = typeOf(x)->nature() == kReal;
        for (const XSig& c : coefs) real = real || typeOf(c)->nature() == kReal;
        tvec out;
        out.reserve(coefs.size() + 1);
        out.push_back(real ? smartFloatCast(typeOf(x), x.out) : x.out);
        for (const XSig& c : coefs) out.push_back(real ? smartFloatCast(typeOf(c), c.out) : c.out);
        return o(fBuild.Fir(out[0], tvec(out.begin() + 1, out.end())));
    }

    //--- an IIR : one real operand makes the input and every coefficient real ------------
    XSig Iir(const XSig& x, const std::vector<XSig>& coefs) const override
    {
        bool real = typeOf(x)->nature() == kReal;
        for (const XSig& c : coefs) real = real || typeOf(c)->nature() == kReal;
        tvec out;
        out.reserve(coefs.size() + 1);
        out.push_back(real ? smartFloatCast(typeOf(x), x.out) : x.out);
        for (const XSig& c : coefs) out.push_back(real ? smartFloatCast(typeOf(c), c.out) : c.out);
        return o(fBuild.Iir(out[0], tvec(out.begin() + 1, out.end())));
    }

    //--- an n-ary product : one real factor makes every factor real ------------------------
    XSig Prod(const std::vector<XSig>& factors) const override
    {
        bool real = false;
        for (const XSig& f : factors) real = real || typeOf(f)->nature() == kReal;
        tvec out;
        out.reserve(factors.size());
        for (const XSig& f : factors) out.push_back(real ? smartFloatCast(typeOf(f), f.out) : f.out);
        return o(fBuild.Prod(out));
    }

    //--- an n-ary sum : one real term makes every term real ------------------------------
    XSig Sum(const std::vector<XSig>& terms) const override
    {
        bool real = false;
        for (const XSig& t : terms) real = real || typeOf(t)->nature() == kReal;
        tvec out;
        out.reserve(terms.size());
        for (const XSig& t : terms) out.push_back(real ? smartFloatCast(typeOf(t), t.out) : t.out);
        return o(fBuild.Sum(out));
    }
    XSig Gt(const XSig& x, const XSig& y) const override { return sameNature(kGT, x, y); }
    XSig Lt(const XSig& x, const XSig& y) const override { return sameNature(kLT, x, y); }
    XSig Ge(const XSig& x, const XSig& y) const override { return sameNature(kGE, x, y); }
    XSig Le(const XSig& x, const XSig& y) const override { return sameNature(kLE, x, y); }
    XSig Eq(const XSig& x, const XSig& y) const override { return sameNature(kEQ, x, y); }
    XSig Ne(const XSig& x, const XSig& y) const override { return sameNature(kNE, x, y); }

    XSig Mod(const XSig& x, const XSig& y) const override
    {
        Type tx = typeOf(x);
        Type ty = typeOf(y);
        if (tx->nature() == kInt && ty->nature() == kInt) {
            return o(fBuild.Mod(x.out, y.out));
        }
        // float promotion needed, rem (%) replaced by fmod
        std::vector<Tree> lsig = {smartFloatCast(tx, x.out), smartFloatCast(ty, y.out)};
        return o(gGlobal->gFmodPrim->computeSigOutput(lsig));
    }

    XSig Div(const XSig& x, const XSig& y) const override
    {
        Type     tx = typeOf(x);
        Type     ty = typeOf(y);
        if (gGlobal->gMathExceptions) {
            // the intervals are computed on demand : only for the warning
            interval i1 = sigInterval(x.orig);
            interval j1 = sigInterval(y.orig);
            if (i1.isValid() && j1.isValid() && j1.hasZero()) {
                stringstream error;
                error << "WARNING : potential division by zero (" << i1 << "/" << j1 << ")"
                      << endl;
                gWarningMessages.push_back(error.str());
            }
        }
        // the result of a division is always a float
        Tree fx = smartFloatCast(tx, x.out);
        Tree fy = smartFloatCast(ty, y.out);
        return o(fBuild.Div(fx, fy));
    }

    //--- the compound operations compute in floating point ----------------------------
    XSig Frac(const XSig& x) const override { return o(fBuild.Frac(smartFloatCast(typeOf(x), x.out))); }
    XSig Cfrac(const XSig& x) const override { return o(fBuild.Cfrac(smartFloatCast(typeOf(x), x.out))); }
    XSig Tpt(const XSig& x) const override { return o(fBuild.Tpt(smartFloatCast(typeOf(x), x.out))); }
    // phase(x, p) = (x % p) / p : the remainder of two integers stays an integer remainder
    // (the division is real anyway), a real operand makes both real (fmod), as for Mod
    XSig Phase(const XSig& x, const XSig& p) const override
    {
        Type tx = typeOf(x);
        Type tp = typeOf(p);
        if (tx->nature() == kInt && tp->nature() == kInt) {
            return o(fBuild.Phase(x.out, p.out));
        }
        Tree fx = smartFloatCast(tx, x.out);
        Tree fp = smartFloatCast(tp, p.out);
        return o(fBuild.Phase(fx, fp));
    }
    XSig Mix(const XSig& c, const XSig& a, const XSig& b) const override
    {
        Tree fc = smartFloatCast(typeOf(c), c.out);
        Tree fa = smartFloatCast(typeOf(a), a.out);
        Tree fb = smartFloatCast(typeOf(b), b.out);
        return o(fBuild.Mix(fc, fa, fb));
    }
    //--- a break-point function : x compared with its thresholds in one nature, its regions
    // in the nature of the result, as for select2 ----------------------------------------
    XSig Bpf(const XSig& x, const std::vector<XSig>& t, const std::vector<XSig>& r) const override
    {
        bool realCmp = typeOf(x)->nature() == kReal, realRes = false;
        for (const XSig& ti : t) realCmp = realCmp || typeOf(ti)->nature() == kReal;
        for (const XSig& ri : r) realRes = realRes || typeOf(ri)->nature() == kReal;
        Tree fx = realCmp ? smartFloatCast(typeOf(x), x.out) : x.out;
        tvec ft, fr;
        for (const XSig& ti : t) {
            Tree c = realCmp ? smartFloatCast(typeOf(ti), ti.out) : ti.out;
            ft.push_back(c);
        }
        for (const XSig& ri : r) {
            Tree c = realRes ? smartFloatCast(typeOf(ri), ri.out) : ri.out;
            fr.push_back(c);
        }
        return o(fBuild.Bpf(fx, ft, fr));
    }

    //--- the recursive mix is real : its input and its pole ------------------------------
    XSig Irm(const XSig& x, const XSig& c) const override
    {
        Tree fx = smartFloatCast(typeOf(x), x.out);
        Tree fc = smartFloatCast(typeOf(c), c.out);
        return o(fBuild.Irm(fx, fc));
    }

    XSig And(const XSig& x, const XSig& y) const override { return intArgs(kAND, x, y); }
    XSig Or(const XSig& x, const XSig& y) const override { return intArgs(kOR, x, y); }
    XSig Xor(const XSig& x, const XSig& y) const override { return intArgs(kXOR, x, y); }
    XSig Lsh(const XSig& x, const XSig& y) const override { return shift(kLsh, x, y); }
    XSig ARsh(const XSig& x, const XSig& y) const override { return shift(kARsh, x, y); }
    XSig LRsh(const XSig& x, const XSig& y) const override { return shift(kLRsh, x, y); }

    //--- ffunction: promote each argument to its declared type ------------------------
    XSig ffApp(Tree, Tree ff, const std::vector<XSig>& args) const override
    {
        siglist clargs;
        int     len = ffarity(ff) - 1;
        for (int i = 0; i < int(args.size()); i++) {
            clargs.push_back(
                smartCast(ffargtype(ff, len - i), typeOf(args[i])->nature(), args[i].out));
        }
        return o(sigFFun(ff, listConvert(clargs)));
    }

    XSig Prefix(const XSig& x, const XSig& y) const override
    {
        Type tx = typeOf(x);
        Type ty = typeOf(y);
        if (tx->nature() == ty->nature()) {
            return o(fBuild.Prefix(x.out, y.out));
        }
        Tree fx = smartFloatCast(tx, x.out);
        Tree fy = smartFloatCast(ty, y.out);
        return o(fBuild.Prefix(fx, fy));
    }

    XSig Select2(const XSig& sel, const XSig& x, const XSig& y) const override
    {
        Type ts = typeOf(sel);
        Type tx = typeOf(x);
        Type ty = typeOf(y);
        if (tx->nature() == ty->nature()) {
            return o(fBuild.Select2(smartIntCast(ts, sel.out), x.out, y.out));
        }
        Tree isel = smartIntCast(ts, sel.out);
        Tree fx   = smartFloatCast(tx, x.out);
        Tree fy   = smartFloatCast(ty, y.out);
        return o(fBuild.Select2(isel, fx, fy));
    }

    //--- casts: drop the node when the child already has the nature -------------------
    XSig IntCast(const XSig& x) const override
    {
        return o(smartIntCast(typeOf(x), x.out));
    }
    XSig FloatCast(const XSig& x) const override
    {
        return o(smartFloatCast(typeOf(x), x.out));
    }

    //--- tables and soundfiles: integer indices, write signal cast to the content -----
    XSig RDTbl(const XSig& t, const XSig& ri) const override
    {
        return o(fBuild.RDTbl(t.out, smartIntCast(typeOf(ri), ri.out)));
    }
    XSig WRTbl(const XSig& s, const XSig& g, const XSig& wi, const XSig& ws) const override
    {
        Tree iwi = smartIntCast(typeOf(wi), wi.out);
        Tree cws = smartCast(typeOf(g), typeOf(ws), ws.out);
        return o(fBuild.WRTbl(s.out, g.out, iwi, cws));
    }
    XSig SoundFileLength(const XSig& sf, const XSig& p) const override
    {
        return o(fBuild.SoundFileLength(sf.out, smartIntCast(typeOf(p), p.out)));
    }
    XSig SoundFileRate(const XSig& sf, const XSig& p) const override
    {
        return o(fBuild.SoundFileRate(sf.out, smartIntCast(typeOf(p), p.out)));
    }
    XSig SoundFileBuffer(const XSig& sf, const XSig& c, const XSig& p,
                         const XSig& ri) const override
    {
        Tree ip  = smartIntCast(typeOf(p), p.out);
        Tree iri = smartIntCast(typeOf(ri), ri.out);
        return o(fBuild.SoundFileBuffer(sf.out, c.out, ip, iri));
    }

    //--- bargraphs display a float ----------------------------------------------------
    XSig HBargraph(const XSig& n, const XSig& lo, const XSig& hi,
                   const XSig& s) const override
    {
        return o(fBuild.HBargraph(n.out, lo.out, hi.out, smartFloatCast(typeOf(s), s.out)));
    }
    XSig VBargraph(const XSig& n, const XSig& lo, const XSig& hi,
                   const XSig& s) const override
    {
        return o(fBuild.VBargraph(n.out, lo.out, hi.out, smartFloatCast(typeOf(s), s.out)));
    }

    //--- waveforms: all-int stays, otherwise every value floats -----------------------
    XSig Waveform(const std::vector<XSig>& w) const override
    {
        bool iflag = true;
        for (const XSig& v : w) {
            if (!isInt(v.orig->node())) {
                iflag = false;
                break;
            }
        }
        if (iflag) {
            std::vector<Tree> ws;
            ws.reserve(w.size());
            for (const XSig& v : w) {
                ws.push_back(v.out);
            }
            return o(fBuild.Waveform(ws));
        }
        std::vector<Tree> ws;
        ws.reserve(w.size());
        for (const XSig& v : w) {
            ws.push_back(smartFloatCast(typeOf(v), v.out));
        }
        return o(fBuild.Waveform(ws));
    }

   private:
    //--- the cast policy of the pass (folding casts: this is a NORMALIZING pass) ------
    static Tree cast(int t, Tree sig)
    {
        if (t == kReal) {
            return sigFloatCast(sig);
        }
        if (t == kInt) {
            return sigIntCast(sig);
        }
        faustassert(t == kAny);
        return sig;
    }
    static Tree smartCast(int t1, int t2, Tree sig) { return (t1 != t2) ? cast(t1, sig) : sig; }
    static Tree smartCast(Type t1, Type t2, Tree sig)
    {
        return smartCast(t1->nature(), t2->nature(), sig);
    }
    static Tree smartIntCast(Type t, Tree sig)
    {
        return (t->nature() == kReal) ? sigIntCast(sig) : sig;
    }
    static Tree smartFloatCast(Type t, Tree sig)
    {
        return (t->nature() == kInt) ? sigFloatCast(sig) : sig;
    }

    XSig sameNature(int op, const XSig& x, const XSig& y) const
    {
        Type tx = typeOf(x);
        Type ty = typeOf(y);
        if (tx->nature() == ty->nature()) {
            return o(tree(sigs::g.SIGBINOP, tree(op), x.out, y.out));
        }
        Tree top = tree(op);
        Tree fx  = smartFloatCast(tx, x.out);
        Tree fy  = smartFloatCast(ty, y.out);
        return o(tree(sigs::g.SIGBINOP, top, fx, fy));
    }
    XSig intArgs(int op, const XSig& x, const XSig& y) const
    {
        Tree top = tree(op);
        Tree ix  = smartIntCast(typeOf(x), x.out);
        Tree iy  = smartIntCast(typeOf(y), y.out);
        return o(tree(sigs::g.SIGBINOP, top, ix, iy));
    }
    XSig shift(int op, const XSig& x, const XSig& y) const
    {
        if (gGlobal->gMathExceptions) {
            interval i1 = sigInterval(y.orig);
            if (i1.isValid() && i1.lo() < 0) {
                stringstream error;
                error << "WARNING : bit shift operation with negative argument (" << i1 << ")"
                      << endl;
                gWarningMessages.push_back(error.str());
            }
        }
        return intArgs(op, x, y);
    }
};

Tree signalPromote(Tree sig)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(sig);

    SignalPromotionAlgebra A;
    return signalTransform(sig, A);
}

//-------------------------Bool2IntPromotionAlgebra-----------------------
// Cast bool binary operations (comparison operations) to int.
//------------------------------------------------------------------------
class Bool2IntPromotionAlgebra final : public TransformAlgebra {
    XSig cmp(int op, const XSig& x, const XSig& y) const
    {
        return o(sigIntCast(sigBinOp(op, x.out, y.out)));
    }

   public:
    XSig Gt(const XSig& x, const XSig& y) const override { return cmp(kGT, x, y); }
    XSig Lt(const XSig& x, const XSig& y) const override { return cmp(kLT, x, y); }
    XSig Ge(const XSig& x, const XSig& y) const override { return cmp(kGE, x, y); }
    XSig Le(const XSig& x, const XSig& y) const override { return cmp(kLE, x, y); }
    XSig Eq(const XSig& x, const XSig& y) const override { return cmp(kEQ, x, y); }
    XSig Ne(const XSig& x, const XSig& y) const override { return cmp(kNE, x, y); }
};

// A memory access never trusts a bound proven on floats. The proven bounds are those of
// a program that rounds every operation apart and in the written order, which neither
// the normal form nor the C++ compiler keeps : an FMA, a sum reassociated under
// -ffast-math, the libm, can move a float past a proven bound, and int(x), floor(x) or
// a comparison turn that ulp into a whole unit of the index. So every table index keeps
// its guard, but one bounded by integer constants alone : a literal, or an integer min
// or max of literals around anything -- an integer min or max returns one of its
// operands, so max(k0, min(x, k1)) is within [k0, k1] whatever x (the clamp of
// ba.tabulate). Not a float min or max : it may let a NaN through, and int(NaN) is
// undefined.
static bool isReal(Tree t)
{
    ::Type ty = getSigType(t);
    return ty && ty->nature() == kReal;
}

// t >= bound (low) or t <= bound (!low), by its integer constants alone
static bool boundedSide(Tree t, bool low, int bound)
{
    int k;
    if (isSigInt(t, &k)) {
        return low ? k >= bound : k <= bound;
    }
    xtended* p = (xtended*)sigXtendedData(t);
    if ((p == gGlobal->gMinPrim || p == gGlobal->gMaxPrim) && t->arity() == 2 && !isReal(t)) {
        bool a = boundedSide(t->branch(0), low, bound);
        bool b = boundedSide(t->branch(1), low, bound);
        // max(a, b) >= k when one of them is, <= k when both are ; the converse for min
        return (low == (p == gGlobal->gMaxPrim)) ? (a || b) : (a && b);
    }
    return false;
}

static bool boundedBy(Tree t, int lo, int hi)
{
    return boundedSide(t, true, lo) && boundedSide(t, false, hi);
}

// The warning of an index proven out of its table
static string guardWarning(const char* what, const interval& idx_i, int size, Tree sig)
{
    stringstream error;
    error << "WARNING : " << what << " [" << idx_i.lo() << ":" << idx_i.hi()
          << "] is outside of table size (" << size << ") in " << ppsig(sig, MAX_ERROR_SIZE)
          << endl;
    return error.str();
}

//-------------------------TablePromotionAlgebra--------------------------
// Generate safe access to rdtable/rwtable (wdx/rdx in [0..size-1]). Both guards
// are decided at the read node, each one on its own index : the write guard does not
// depend on the read one (it used to be dropped with an exact read index). An index
// keeps its guard unless its integer constants bound it (boundedBy). A variable delay
// read from an indexed line is held within its proven interval the same way.
//------------------------------------------------------------------------
class TablePromotionAlgebra final : public TransformAlgebra {
   public:
    XSig RDTbl(const XSig& t, const XSig& ri) const override
    {
        Tree size0, gen0, wi0, ws0;
        isSigWRTbl(t.orig, size0, gen0, wi0, ws0);
        int size = tree2int(size0);

        Tree tblOut = t.out;
        if (wi0 != gGlobal->nil) {
            // rwtable: the write guard runs first
            if (size <= 0) {
                stringstream error;
                error << "ERROR : WRTbl size = " << size << " should be > 0 \n";
                throw faustexception(error.str());
            }
            if (!boundedBy(wi0, 0, size - 1)) {
                interval wi_i = gAllWarning ? sigInterval(wi0) : interval();
                if (gAllWarning && (wi_i.lo() < 0 || wi_i.hi() >= size)) {
                    gWarningMessages.push_back(
                        guardWarning("WRTbl write index", wi_i, size, t.orig));
                }
                Tree s2, g2, wi2, ws2;
                isSigWRTbl(t.out, s2, g2, wi2, ws2);
                Tree zero = sigInt(0);
                Tree last = sigMin(wi2, sigInt(size - 1));
                tblOut    = sigWRTbl(s2, g2, sigMax(zero, last), ws2);
            }
        }

        if (size <= 0) {
            stringstream error;
            error << "ERROR : RDTbl size = " << size << " should be > 0 \n";
            throw faustexception(error.str());
        }
        if (!boundedBy(ri.orig, 0, size - 1)) {
            interval ri_i = gAllWarning ? sigInterval(ri.orig) : interval();
            if (gAllWarning && (ri_i.lo() < 0 || ri_i.hi() >= size)) {
                gWarningMessages.push_back(
                    guardWarning("RDTbl read index", ri_i, size, fBuild.RDTbl(t.orig, ri.orig)));
            }
            Tree zero = sigInt(0);
            Tree last = sigMin(ri.out, sigInt(size - 1));
            return o(sigRDTbl(tblOut, sigMax(zero, last)));
        }
        return o(fBuild.RDTbl(tblOut, ri.out));
    }

    // A soundfile part beyond [0, MAX_SOUNDFILE_PARTS) is refused by the typing, unless
    // -nocert waives it : it is then held within that range at run time, as is a part whose
    // interval moves (it holds over the analysis horizon only)
    Tree heldPart(const XSig& p) const
    {
        const interval i = sigInterval(p.orig);
        if (!gGlobal->gNoCert && !i.moves()) return p.out;  // the typing refuses a part it does not prove
        if (i.isValid() && !i.moves() && i.lo() >= 0 && i.hi() <= MAX_SOUNDFILE_PARTS - 1) return p.out;
        Tree last = sigMin(p.out, sigInt(MAX_SOUNDFILE_PARTS - 1));
        return sigMax(sigInt(0), last);
    }
    XSig SoundFileLength(const XSig& sf, const XSig& p) const override
    {
        return o(fBuild.SoundFileLength(sf.out, heldPart(p)));
    }
    XSig SoundFileRate(const XSig& sf, const XSig& p) const override
    {
        return o(fBuild.SoundFileRate(sf.out, heldPart(p)));
    }
    XSig SoundFileBuffer(const XSig& sf, const XSig& c, const XSig& p, const XSig& ri) const override
    {
        return o(fBuild.SoundFileBuffer(sf.out, c.out, heldPart(p), ri.out));
    }

    // A variable delay read by index from a line that is not a masked ring (a copy line,
    // a dense line of ocpp, a select ring under -dlt) is held within its proven interval
    // [lo, hi] : hi sizes the line, and a float can pass it (see above). The form is
    // chosen on the largest delay of the line, never below hi : past the copy and dense
    // thresholds, the line is a masked ring, which no amount can leave.
    //
    // The guard only protects an amount whose bounds the analysis has proven within
    // [0, INT_MAX], against the rounding of the code : any other amount (possibly
    // negative, beyond INT_MAX, or of unknown bounds) is refused here, before any guard
    // could hide it. Its validity is judged by the certified typing, after the saturation
    // of the int casts.
    XSig Delay(const XSig& x, const XSig& n) const override
    {
        int k;
        if (isSigInt(n.orig, &k)) {
            return o(fBuild.Delay(x.out, n.out));
        }
        interval n_i = sigInterval(n.orig);
        if (n_i.isEmpty() || n_i.isUnbounded() || n_i.lo() < 0 || n_i.hi() > double(INT_MAX)) {
            checkDelayCausality(x.orig, n.orig, n_i);  // refuses, or waives a negative low (-nocert)
        }
        // -nocert : a lower bound below 0 waived, the amount held at 0 on every line
        const bool waived = n_i.lo() < 0;
        int        lo     = waived ? 0 : int(n_i.lo());
        int        hi     = std::max(0, int(n_i.hi()));
        int      unmasked = gGlobal->gMaxCopyDelay;
        if (gGlobal->gOutputLang == "ocpp") {
            unmasked = std::max(unmasked, gGlobal->gMaxDenseDelay);
        }
        bool indexed = hi <= unmasked || gGlobal->gMaskDelayLineThreshold < INT_MAX;
        // an interval that moves holds over the analysis horizon only : the amount is held
        // within it, which makes the size of the line and its minimal delay hold for all time
        const bool moves = n_i.moves();
        if (!waived && (boundedBy(n.orig, lo, hi) || (!indexed && !moves))) {
            return o(fBuild.Delay(x.out, n.out));
        }
        if (gAllWarning) {
            stringstream error;
            error << "WARNING : variable delay [" << lo << ":" << hi
                  << "] read from an indexed line is held within its proven interval in "
                  << ppsig(n.orig, MAX_ERROR_SIZE) << endl;
            gWarningMessages.push_back(error.str());
        }
        Tree low  = sigInt(lo);
        Tree high = sigMin(n.out, sigInt(hi));
        return o(fBuild.Delay(x.out, sigMax(low, high)));
    }
};

bool mayBeInteger(const interval& i, double v)
{
    return i.mayBeInvalid() || i.moves() || i.has(v);
}

bool isGuardedDivisor(Tree d, Tree& y)
{
    Tree guard, one, a, b, cmp;
    int  op, k, v;
    if (!isSigSelect2(d, guard, y, one) || !isSigInt(one, &k) || k != 1) {
        return false;
    }
    // -bool2int (cmajor) writes the comparison int(y == 0), of the same value 0 or 1
    if (isSigIntCast(guard, cmp)) {
        guard = cmp;
    }
    return isSigBinOp(guard, &op, a, b) && op == kEQ && a == y && isSigInt(b, &v) && v == 0;
}

bool isAbsDivisor(Tree d)
{
    return sigXtendedData(d) == gGlobal->gAbsPrim;
}

// The largest value of the program below 2^31 : INT32_MAX itself is no float (it rounds to
// 2^31, which overflows) ; -2^31 is exact in every precision. The test is against these
// bounds themselves : a value within them converts exactly, and the bounded value
// [-2^31, high] is not bounded again.
static double intCastHigh()
{
    return (gGlobal->gFloatSize == 1) ? 2147483520.0 : double(INT32_MAX);
}

// an interval that moves holds over the analysis horizon only : the saturation stays
static bool beyondIntegers(const interval& i)
{
    return i.lo() < double(INT32_MIN) || i.hi() > intCastHigh() || i.moves();
}

// an empty interval has NaN bounds, that no comparison above detects
static bool mayBeNaN(const interval& i)
{
    return i.mayBeInvalid() || i.isEmpty();
}

Tree definedIntCast(Tree x, const interval& xi, int nan)
{
    const double high = intCastHigh();
    if (mayBeNaN(xi)) {
        // NaN converts to nan, by a test false for NaN only : min and max give NaN its
        // value by the order of their operands, which differs from one backend to the
        // next, and x == x folds to 1. Within the integers, x >= -2^31 is that test ;
        // beyond them, (x >= -2^31) | (x < -2^31), then the saturation. The interval of
        // the conversion holds nan, the value of NaN.
        Tree lo = sigReal(INT32_MIN);
        Tree k  = sigReal(nan);
        if (!beyondIntegers(xi)) {
            Tree above = sigGE(x, lo);
            Tree v     = sigSelect2(above, k, x);
            return sigIntCast(v);
        }
        Tree above   = sigGE(x, lo);
        Tree below   = sigLT(x, lo);
        Tree ordered = sigOR(above, below);
        Tree v       = sigSelect2(ordered, k, x);
        Tree low     = sigMax(sigReal(INT32_MIN), v);
        return sigIntCast(sigMin(sigReal(high), low));
    }
    if (beyondIntegers(xi)) {
        Tree hi = sigReal(high);
        Tree lo = sigMax(x, sigReal(INT32_MIN));
        return sigIntCast(sigMin(hi, lo));
    }
    return sigIntCast(x);
}

//-------------------------IntCastPromotionAlgebra------------------------
// Float to integer conversion, checking the range ; integer remainder, checking the divisor.
//------------------------------------------------------------------------
class IntCastPromotionAlgebra final : public TransformAlgebra {
   public:
    // An integer remainder that may stop the execution is defined. x % y = x % -y, the sign
    // of the remainder being that of the dividend : x % abs(y) gives -2147483648 % -1 its
    // exact value, 0, which the processor does not (it computes the quotient with the
    // remainder, and 2^31 overflows), and the analysis bounds abs(y) away from -1. A
    // divisor 0 is replaced by 1 : x % 0 gives 0.
    XSig Mod(const XSig& x, const XSig& y) const override
    {
        if (typeOf(x)->nature() != kInt || typeOf(y)->nature() != kInt) {
            return o(fBuild.Mod(x.out, y.out));
        }
        const interval ix = sigInterval(x.orig);
        const interval iy = sigInterval(y.orig);
        Tree           d  = y.out;
        if (mayBeInteger(ix, double(INT32_MIN)) && mayBeInteger(iy, -1)) {
            d = sigAbs(d);
        }
        if (mayBeInteger(iy, 0)) {
            Tree zero = sigEQ(d, sigInt(0));
            Tree one  = sigInt(1);
            d         = sigSelect2(zero, d, one);
        }
        return o(fBuild.Mod(x.out, d));
    }

    XSig IntCast(const XSig& x) const override
    {
        interval x_i = sigInterval(x.orig);
        if (beyondIntegers(x_i) && gAllWarning) {
            stringstream error;
            error << "WARNING : float to integer conversion [" << x_i.lo() << ":" << x_i.hi()
                  << "] is outside of integer range in "
                  << ppsig(fBuild.IntCast(x.orig), MAX_ERROR_SIZE) << endl;
            gWarningMessages.push_back(error.str());
        }
        if (beyondIntegers(x_i) || mayBeNaN(x_i)) {
            return o(definedIntCast(x.out, x_i));
        }
        return o(fBuild.IntCast(x.out));
    }
};

//-------------------------UIPromotionAlgebra-----------------------------
// Generate safe access to UI items : sliders and nentry clamped to their range, buttons
// and checkboxes read as 0 or 1 (b > 0, a NaN read as 0), the values the typing assumes.
//------------------------------------------------------------------------
class UIPromotionAlgebra final : public TransformAlgebra {
    XSig clamp(const XSig& lo, const XSig& hi, Tree w) const
    {
        return o(sigMax(lo.out, sigMin(hi.out, w)));
    }
    XSig binary(Tree b) const
    {
        // a real, as the item it replaces : (1 - b) * x + b * y stays a selection
        Tree zero = sigReal(0.0);
        Tree on   = sigGT(b, zero);
        return o(sigFloatCast(on));
    }

   public:
    XSig Button(const XSig& n) const override { return binary(fBuild.Button(n.out)); }
    XSig Checkbox(const XSig& n) const override { return binary(fBuild.Checkbox(n.out)); }
    XSig VSlider(const XSig& n, const XSig& i, const XSig& lo, const XSig& hi,
                 const XSig& st) const override
    {
        return clamp(lo, hi, fBuild.VSlider(n.out, i.out, lo.out, hi.out, st.out));
    }
    XSig HSlider(const XSig& n, const XSig& i, const XSig& lo, const XSig& hi,
                 const XSig& st) const override
    {
        return clamp(lo, hi, fBuild.HSlider(n.out, i.out, lo.out, hi.out, st.out));
    }
    XSig NumEntry(const XSig& n, const XSig& i, const XSig& lo, const XSig& hi,
                  const XSig& st) const override
    {
        return clamp(lo, hi, fBuild.NumEntry(n.out, i.out, lo.out, hi.out, st.out));
    }
};

//-------------------------UIFreezePromotionAlgebra-----------------------
// Freeze range UI items (sliders and nentry) to their init value. Everything
// that depends on sliders and nentry will be computed at compile time.
// The program is the one written with these values : a primitive whose arguments become
// numbers is folded, as the propagation of the boxes folds it (34 - 3 is 31).
//------------------------------------------------------------------------
class UIFreezePromotionAlgebra final : public TransformAlgebra {
    static bool changed(const std::vector<XSig>& c)
    {
        for (const XSig& v : c) {
            if (v.out != v.orig) return true;
        }
        return false;
    }

    static bool numbers(Tree t)
    {
        for (Tree b : t->branches()) {
            if (!isNum(b)) return false;
        }
        return true;
    }

   public:
    XSig combine(Tree orig, const std::vector<XSig>& c,
                 FixPointEvaluator<XSig>& ev) const override
    {
        XSig r = TransformAlgebra::combine(orig, c, ev);
        int  op;
        Tree x, y;
        bool prim = isSigBinOp(r.out, &op, x, y) || isSigIntCast(r.out) || isSigFloatCast(r.out);
        return (prim && changed(c) && numbers(r.out)) ? o(simplify(r.out)) : r;
    }

    XSig xtdApp(Tree orig, xtended* p, const std::vector<XSig>& c) const override
    {
        if (!changed(c)) {
            return TransformAlgebra::xtdApp(orig, p, c);
        }
        std::vector<Tree> args;
        for (const XSig& v : c) {
            args.push_back(v.out);
        }
        return o(p->computeSigOutput(args));
    }

    XSig VSlider(const XSig&, const XSig& i, const XSig&, const XSig&,
                 const XSig&) const override
    {
        return o(i.out);
    }
    XSig HSlider(const XSig&, const XSig& i, const XSig&, const XSig&,
                 const XSig&) const override
    {
        return o(i.out);
    }
    XSig NumEntry(const XSig&, const XSig& i, const XSig&, const XSig&,
                  const XSig&) const override
    {
        return o(i.out);
    }
};

//-------------------------FTZPromotionAlgebra----------------------------
// Wrap the real-typed definitions of recursive groups with flush-to-zero code,
// through the recursive-definition seam. This option should be used only when
// FTZ is not available on the CPU.
//------------------------------------------------------------------------
class FTZPromotionAlgebra final : public TransformAlgebra {
   public:
    XSig recDef(const XSig& def) const override
    {
        if (typeOf(def)->nature() != kReal) {
            return def;
        }
        if (gGlobal->gFTZMode == 1) {
            Tree mag  = sigAbs(def.out);
            Tree eps  = sigReal(inummin());
            Tree cond = sigGT(mag, eps);
            Tree zero = sigReal(0.0);
            return o(sigSelect2(cond, zero, def.out));
        }
        if (gGlobal->gFTZMode == 2) {
            // Bitcast the recursive value and test only its IEEE-754 exponent field.
            // An all-zero exponent denotes zero or a subnormal, which is replaced by +0.0;
            // normal values, infinities, and NaNs have a nonzero exponent and are preserved.
            // The generated integer literals are printed in decimal:
            //   binary32: 0x7F800000         = 2139095040
            //   binary64: 0x7FF0000000000000 = 9218868437227405312
            if (gGlobal->gFloatSize == 1) {
                Tree bits = sigBitCast(def.out);
                Tree mask = sigInt(inummax());
                Tree cond = sigAND(bits, mask);
                Tree zero = sigReal(0.0);
                return o(sigSelect2(cond, zero, def.out));
            }
            if (gGlobal->gFloatSize == 2) {
                Tree bits = sigBitCast(def.out);
                Tree mask = sigInt64(inummax());
                Tree cond = sigAND(bits, mask);
                Tree zero = sigReal(0.0);
                return o(sigSelect2(cond, zero, def.out));
            }
        }
        return def;
    }
};

Tree signalBool2IntPromote(Tree sig)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(sig);

    Bool2IntPromotionAlgebra A;
    return signalTransform(sig, A);
}

Tree signalTablePromote(Tree sig)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(sig);

    TablePromotionAlgebra A;
    return signalTransform(sig, A);
}

Tree signalIntCastPromote(Tree sig)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(sig);

    IntCastPromotionAlgebra A;
    return signalTransform(sig, A);
}

Tree signalUIPromote(Tree sig)
{
    // a transformation of the source : it reads no type, and runs before the typing
    UIPromotionAlgebra A;
    return signalTransform(sig, A);
}

Tree signalUIFreezePromote(Tree sig)
{
    // a transformation of the source : it reads no type, and runs before the typing
    UIFreezePromotionAlgebra A;
    return signalTransform(sig, A);
}

//-------------------------The nature of a power of integers----------------------------
// pow(x, k), x and k integers, abbreviates the product x * ... * x for k >= 0, the division
// 1 / (x * ... * x) for k < 0 : it is an integer when k is proven >= 0, a real otherwise.
// The proof is the sign of k, computed on the structure, without the intervals (an
// improvement of the analysis must not change the values a program computes), once,
// after the transformations of the source and the multiplicative algebra.
//----------------------------------------------------------------------------------------

namespace {

// The sign of a signal : >= 0 and never NaN, >= 0 or NaN (-0.0 included, since -0.0 >= 0),
// unknown. The seed of a recursion is the first : its value is 0 at the start.
enum Sign : int { kPositive = 0, kPositiveOrNaN = 1, kUnknownSign = 2 };

class SignAlgebra final : public SignalAlgebra<int> {
    static int join2(int x, int y) { return std::max(x, y); }

   public:
    int  bottom(Tree) const override { return kPositive; }
    int  top(Tree) const override { return kUnknownSign; }
    bool lessEqual(const int& x, const int& y) const override { return x <= y; }
    int  project(Tree, int i, const std::vector<int>& row) const override { return row[i]; }

    int Label(const std::string&) const override { return kPositive; }
    int IntNum(int x) const override { return x >= 0 ? kPositive : kUnknownSign; }
    int Int64Num(int64_t x) const override { return x >= 0 ? kPositive : kUnknownSign; }
    int FloatNum(double x) const override { return x >= 0 ? kPositive : kUnknownSign; }
    int FixPointUpdate(const int& x, const int& y) const override { return join2(x, y); }

    int Input(const int&) const override { return kUnknownSign; }
    int Output(const int&, const int& x) const override { return x; }

    // the contract of the controls : within their declared range, buttons at 0 or 1 ; the
    // same under -rui and -norui
    int Button(const int&) const override { return kPositive; }
    int Checkbox(const int&) const override { return kPositive; }
    int VSlider(const int&, const int&, const int& lo, const int&, const int&) const override { return lo; }
    int HSlider(const int&, const int&, const int& lo, const int&, const int&) const override { return lo; }
    int NumEntry(const int&, const int&, const int& lo, const int&, const int&) const override { return lo; }
    int HBargraph(const int&, const int&, const int&, const int& s) const override { return s; }
    int VBargraph(const int&, const int&, const int&, const int& s) const override { return s; }

    // transparent constructors : the sign of their value
    int Attach(const int& x, const int&) const override { return x; }
    int Enable(const int& x, const int&) const override { return x; }
    int Control(const int& x, const int&) const override { return x; }

    // a sum or a product of integers wraps (2147483647 + 1, 46341 * 46341), abs(-2^31) is
    // -2^31, 1 / -0.0 is -inf : unknown, whatever the nature
    int Abs(const int&) const override { return kUnknownSign; }
    int Highest(const int&) const override { return kUnknownSign; }
    int Lowest(const int&) const override { return kUnknownSign; }
    int Add(const int&, const int&) const override { return kUnknownSign; }
    int Sub(const int&, const int&) const override { return kUnknownSign; }
    int Mul(const int&, const int&) const override { return kUnknownSign; }
    int Div(const int&, const int&) const override { return kUnknownSign; }
    int Inv(const int&) const override { return kUnknownSign; }
    int Neg(const int&) const override { return kUnknownSign; }
    // the remainder has the sign of the dividend ; x % 0 is 0, fmod(x, 0) is NaN
    int Mod(const int& x, const int&) const override { return x <= kPositiveOrNaN ? kPositiveOrNaN : kUnknownSign; }
    int Fmod(const int& x, const int&) const override { return x <= kPositiveOrNaN ? kPositiveOrNaN : kUnknownSign; }

    // comparisons and Not : 0 or 1 ; the other boolean operations are bitwise
    int Gt(const int&, const int&) const override { return kPositive; }
    int Lt(const int&, const int&) const override { return kPositive; }
    int Ge(const int&, const int&) const override { return kPositive; }
    int Le(const int&, const int&) const override { return kPositive; }
    int Eq(const int&, const int&) const override { return kPositive; }
    int Ne(const int&, const int&) const override { return kPositive; }
    int Not(const int&) const override { return kPositive; }
    int And(const int& x, const int& y) const override
    {
        return (x <= kPositiveOrNaN || y <= kPositiveOrNaN) ? kPositive : kUnknownSign;
    }
    int Or(const int&, const int&) const override { return kUnknownSign; }
    int Xor(const int&, const int&) const override { return kUnknownSign; }
    int Lsh(const int&, const int&) const override { return kUnknownSign; }
    int ARsh(const int& x, const int&) const override { return x <= kPositiveOrNaN ? kPositive : kUnknownSign; }
    int LRsh(const int&, const int&) const override { return kUnknownSign; }

    // the defined conversion saturates within the sign and gives 0 for NaN
    int IntCast(const int& x) const override { return x <= kPositiveOrNaN ? kPositive : kUnknownSign; }
    int BitCast(const int&) const override { return kUnknownSign; }
    int FloatCast(const int& x) const override { return x; }

    int Acos(const int&) const override { return kUnknownSign; }
    int Acosh(const int&) const override { return kUnknownSign; }
    int Asin(const int&) const override { return kUnknownSign; }
    int Asinh(const int&) const override { return kUnknownSign; }
    int Atan(const int&) const override { return kUnknownSign; }
    int Atan2(const int&, const int&) const override { return kUnknownSign; }
    int Atanh(const int&) const override { return kUnknownSign; }
    int Ceil(const int&) const override { return kUnknownSign; }
    int Cos(const int&) const override { return kUnknownSign; }
    int Cosh(const int&) const override { return kUnknownSign; }
    int Exp(const int&) const override { return kUnknownSign; }
    int Exp10(const int&) const override { return kUnknownSign; }
    int Floor(const int&) const override { return kUnknownSign; }
    int Frac(const int&) const override { return kUnknownSign; }
    int Cfrac(const int&) const override { return kUnknownSign; }
    int Mix(const int&, const int&, const int&) const override { return kUnknownSign; }
    int Phase(const int&, const int&) const override { return kUnknownSign; }
    int Tpt(const int&) const override { return kUnknownSign; }
    int Sum(const std::vector<int>&) const override { return kUnknownSign; }
    int Prod(const std::vector<int>&) const override { return kUnknownSign; }
    int Fir(const int&, const std::vector<int>&) const override { return kUnknownSign; }
    int Iir(const int&, const std::vector<int>&) const override { return kUnknownSign; }
    int Irm(const int&, const int&) const override { return kUnknownSign; }
    int Bpf(const int&, const std::vector<int>&, const std::vector<int>&) const override { return kUnknownSign; }
    int Log(const int&) const override { return kUnknownSign; }
    int Log10(const int&) const override { return kUnknownSign; }
    int Pow(const int&, const int&) const override { return kUnknownSign; }
    int Remainder(const int&, const int&) const override { return kUnknownSign; }
    int Rint(const int&) const override { return kUnknownSign; }
    int Round(const int&) const override { return kUnknownSign; }
    int Sin(const int&) const override { return kUnknownSign; }
    int Sinh(const int&) const override { return kUnknownSign; }
    int Sqrt(const int&) const override { return kPositiveOrNaN; }
    int Tan(const int&) const override { return kUnknownSign; }
    int Tanh(const int&) const override { return kUnknownSign; }
    // max(a, NaN) gives a or NaN, by the target and the order : max(-3, NaN) is -3
    int Max(const int& x, const int& y) const override
    {
        if (x == kPositive && y == kPositive) return kPositive;
        if (x == kPositive || y == kPositive) return kPositiveOrNaN;
        return (x <= kPositiveOrNaN && y <= kPositiveOrNaN) ? kPositiveOrNaN : kUnknownSign;
    }
    int Min(const int& x, const int& y) const override
    {
        return (x <= kPositiveOrNaN && y <= kPositiveOrNaN) ? join2(x, y) : kUnknownSign;
    }

    int Select2(const int&, const int& x, const int& y) const override { return join2(x, y); }

    // delays : the initial 0 is positive
    int Mem(const int& x) const override { return x; }
    int Delay(const int& x, const int&) const override { return x; }
    int Prefix(const int& x, const int& y) const override { return join2(x, y); }
    int AssertBounds(const int&, const int&, const int& x) const override { return x; }

    int Table(const int&, const int&) const override { return kUnknownSign; }
    int WRTbl(const int&, const int&, const int&, const int&) const override { return kUnknownSign; }
    int RDTbl(const int&, const int&) const override { return kUnknownSign; }
    int Gen(const int& x) const override { return x; }
    int Waveform(const std::vector<int>&) const override { return kUnknownSign; }

    int SoundFile(const int&) const override { return kUnknownSign; }
    int SoundFileRate(const int&, const int&) const override { return kUnknownSign; }
    int SoundFileLength(const int&, const int&) const override { return kUnknownSign; }
    int SoundFileBuffer(const int&, const int&, const int&, const int&) const override { return kUnknownSign; }

    int ForeignConst(int, const int&, const int&) const override { return kUnknownSign; }
    int ForeignVar(int, const int&, const int&) const override { return kUnknownSign; }
    int ForeignFunction(int, const std::vector<int>&) const override { return kUnknownSign; }

    int DocConstantTbl(const int&, const int&) const override { return kUnknownSign; }
    int DocWriteTbl(const int&, const int&, const int&, const int&) const override { return kUnknownSign; }
    int DocAccessTbl(const int&, const int&) const override { return kUnknownSign; }
    int Register(int, const int& s) const override { return s; }
};

// The real power of integers : k >= 0 gives the wrapped product converted to a real, k < 0
// the inverse of the wrapped product of |k| factors, |k| = (-1 - k) + 1 without overflow
// for k = -2^31. Both powers have an exponent >= 0 ; float(e) keeps the integer products,
// which wrap, out of the real algebra. A constant k < 0 gives its inverse directly. The
// divisor of the branch k < 0 is 1 for k >= 0 : the branch is built, and folded, whatever k,
// and a product folded to 0 (pow(0, k)) is a possible division by 0, +inf at run time, not a
// certain one.
static Tree realIntegerPower(Tree x, Tree k)
{
    Tree one = sigReal(1.0);
    int  i;
    if (isSigInt(k, &i)) {
        Tree den = (i == INT32_MIN) ? sigBinOp(kMul, sigPow(x, sigInt(INT32_MAX)), x) : sigPow(x, sigInt(-i));
        return sigBinOp(kDiv, one, sigFloatCast(den));
    }
    Tree zero = sigInt(0);
    Tree kpos = sigMax(k, zero);
    Tree pos  = sigPow(x, kpos);
    Tree real = sigFloatCast(pos);
    Tree m1   = sigInt(-1);
    Tree mk   = sigBinOp(kSub, m1, k);
    Tree mpos = sigMax(mk, zero);
    Tree part = sigPow(x, mpos);
    Tree den  = sigBinOp(kMul, part, x);
    Tree neg  = sigLT(k, zero);
    Tree sden = sigSelect2(neg, sigInt(1), den);
    Tree fden = sigFloatCast(sden);
    Tree inv  = sigBinOp(kDiv, one, fden);
    return sigSelect2(neg, real, inv);
}

class PowerNatureAlgebra final : public TransformAlgebra {
    FixPointIterator<int>& fSign;

   public:
    explicit PowerNatureAlgebra(FixPointIterator<int>& sign) : fSign(sign) {}

    XSig xtdApp(Tree orig, xtended* p, const std::vector<XSig>& c) const override
    {
        if (p == gGlobal->gPowPrim && c.size() == 2 && typeOf(c[0])->nature() == kInt) {
            if (typeOf(c[1])->nature() == kInt && fSign.value(c[1].orig) == kUnknownSign) {
                return o(realIntegerPower(c[0].out, c[1].out));
            }
            // pow(10, x) ==> exp10(x), for a real power only (powprim.hh)
            int ten;
            if (typeOf(c[1])->nature() == kReal && gGlobal->gHasExp10 && isSigInt(c[0].out, &ten) && ten == 10) {
                return o(tree(::symbol("exp10"), c[1].out));
            }
        }
        return TransformAlgebra::xtdApp(orig, p, c);
    }
};

}  // namespace

Tree signalPowerNaturePromote(Tree sig)
{
    certifySignalsTyped(sig);
    SignAlgebra           S;
    FixPointIterator<int> sign(getRecPlan(sig), S, /*lazy*/ true);
    PowerNatureAlgebra    A(sign);
    return signalTransform(sig, A);
}

//-------------------------The powers of integers as their products-------------------------
// pow(x, k) of two integers is the product of k factors wrapping on 32 bits, as the folding
// of a constant power (powprim.hh, computeSigOutput) and the signal interpreter
// (PowPrim::compute) compute it. The code computed it with helpers in C and C++, and with the
// real power of the libm converted to int elsewhere, which saturates (wasm, Rust, Java) or is
// undefined beyond the integers : pow(10, k) gave 2147483647 at k = 10 where the constant
// pow(10, 10) folds to 1410065408 (issue #1421). The power is now written, for every backend,
// after the last simplification of the normal form (which would gather the products back
// into powers), as its products by squaring : integer products, which wrap in every backend,
// and selects on the bits of the exponent. No backend computes a power of integers itself.
//----------------------------------------------------------------------------------------

namespace {

// the product of two integers wrapped on 32 bits, folded when both are constants
static Tree wrappedMul(Tree a, Tree b)
{
    int x, y;
    if (isSigInt(a, &x) && isSigInt(b, &y)) {
        return sigInt(int(int32_t(uint32_t(x) * uint32_t(y))));
    }
    if (isSigInt(a, &x) && x == 1) {
        return b;
    }
    if (isSigInt(b, &y) && y == 1) {
        return a;
    }
    return sigBinOp(kMul, a, b);
}

// x^k for k >= 0 : a constant k multiplies the squares of x for the bits it sets ; a
// variable k, proven >= 0 by its sign (signalPowerNaturePromote), selects them by its bits,
// the 31 low ones, or as many as its interval i needs when it is valid and does not move
static Tree squaringPower(Tree x, Tree k, const interval& i)
{
    int c;
    if (isSigInt(k, &c)) {
        faustassert(c >= 0);
        Tree p = sigInt(1);
        Tree s = x;
        for (unsigned int e = unsigned(c); e != 0; e >>= 1) {
            if (e & 1) {
                p = wrappedMul(p, s);
            }
            if (e > 1) {
                s = wrappedMul(s, s);
            }
        }
        return p;
    }
    int bits = 31;
    if (i.isValid() && !i.hiMoves() && i.hi() >= 0 && i.hi() < 2147483648.0) {
        bits = 0;
        for (int64_t h = int64_t(i.hi()); h != 0; h >>= 1) {
            bits++;
        }
    }
    Tree one = sigInt(1);
    Tree p   = one;
    Tree s   = x;
    for (int b = 0; b < bits; b++) {
        Tree bit = sigBinOp(kAND, (b == 0) ? k : sigBinOp(kARsh, k, sigInt(b)), one);
        p        = sigSelect2(bit, p, wrappedMul(p, s));
        if (b < bits - 1) {
            s = wrappedMul(s, s);
        }
    }
    return p;
}

class IntegerPowerAlgebra final : public TransformAlgebra {
   public:
    XSig xtdApp(Tree orig, xtended* p, const std::vector<XSig>& c) const override
    {
        int k;
        if (p == gGlobal->gPowPrim && c.size() == 2 && typeOf(c[0])->nature() == kInt &&
            typeOf(c[1])->nature() == kInt && (!isSigInt(c[1].out, &k) || k >= 0)) {
            return o(squaringPower(c[0].out, c[1].out, sigInterval(c[1].orig)));
        }
        return TransformAlgebra::xtdApp(orig, p, c);
    }
};

}  // namespace

Tree signalIntegerPowerPromote(Tree sig)
{
    certifySignalsTyped(sig);
    IntegerPowerAlgebra A;
    return signalTransform(sig, A);
}

Tree signalFTZPromote(Tree sig)
{
    // Check that the root tree is properly type annotated
    certifySignalsTyped(sig);

    FTZPromotionAlgebra A;
    return signalTransform(sig, A);
}

