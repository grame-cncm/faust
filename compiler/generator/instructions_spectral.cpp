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

/**
 * spectral(N, R, d, P) in the FIR : the engine that -lang ocpp prints as a template of C++
 * (spectral_code.hh), written for the backends of the FIR.
 *
 * The circuit P is a region : it runs once per hop, on the bins of the frame that ended dp instants
 * before. Around it, in the block of its parent clock, the work of the transforms is done at the ends
 * of the grains, by the schedule of -lang ocpp (spectral_schedule.hh) :
 *  - each input has a ring of a grain of samples and the buffers of its frames in flight. Once the
 *    last input of the processing is stored, at the end of a grain, the grain is copied windowed in
 *    the frames, and each frame runs its units ;
 *  - each output has the buffers of its frames in flight, where P writes its bins, and a ring of a
 *    grain of samples. Before the first output of the processing is read, at the end of a grain, each
 *    frame runs its units and adds its samples of the next grain, windowed, to the ring.
 * time is (t + 1) modulo the span of the frames. The schedule depends on the numbers of inputs and
 * outputs : the code of the grains is written at the end of the compilation.
 */

#include <cmath>

#include "Text.hh"
#include "exception.hh"
#include "fir_fft.hh"
#include "fir_to_fir.hh"
#include "floats.hh"
#include "global.hh"
#include "instructions_compiler.hh"
#include "ppsig.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "spectral_schedule.hh"

using namespace std;

/// A processing, a clock of the frames
struct InstructionsCompiler::Spectral {
    int            N = 0, R = 0, D = 0;
    SpectralLayout fLayout;
    string         fName;        ///< the suffix of its variables
    vector<Tree>   fInputs;      ///< the keys of its inputs
    vector<Tree>   fOutputs;     ///< its outputs
    int            fStored = 0;  ///< the inputs whose sample is stored
    string         fInFrame, fOutFrame;  ///< the places of the frames of P, variables of its region
    BlockInst*     fInWork  = nullptr;   ///< the work at the end of a grain, for the inputs, for the outputs
    BlockInst*     fOutWork = nullptr;
    FirExp         fInTime = 0, fOutTime = 0;

    int M() const { return N / 2; }
    int stride() const { return N / 2 + 1 + 64; }  ///< a frame, and a gap of a cache line
    int inSize() const { return fLayout.inFrames * stride(); }
    int outSize() const { return fLayout.outFrames * stride(); }

    int input(Tree key) const { return rank(fInputs, key); }
    int output(Tree out) const { return rank(fOutputs, out); }

    static int rank(const vector<Tree>& v, Tree t)
    {
        const auto i = find(v.begin(), v.end(), t);
        faustassert(i != v.end());
        return int(i - v.begin());
    }

    FirArray array(const char* prefix, FirExp base) const { return FirArray(prefix + fName, Address::kStruct, base); }

    /// the place of the bin k in a frame
    int place(int k) const
    {
        int p = (k == M()) ? M() : 0;
        for (int b = 1, q = M() / 2; b < M(); b *= 2, q /= 2) {
            p |= (k & b) && k < M() ? q : 0;
        }
        return p;
    }
};

/// The code of one bin, collected while it is compiled
struct InstructionsCompiler::SpectralBin {
    FirExp                  fPlace;  ///< the place of the bin, the index of the loop
    BlockInst*              fCode  = IB::genBlockInst();
    BlockInst*              fPost  = IB::genBlockInst();  ///< the shift of its delay lines
    BlockInst*              fClear = IB::genBlockInst();
    vector<DeclareVarInst*> fState;  ///< its variables of the object

    explicit SpectralBin(FirExp place) : fPlace(place) {}
};

/// The processings of the program, with their inputs and their outputs in the order of the zones
void InstructionsCompiler::findSpectrals(const vector<Tree>& order)
{
    auto processing = [this](Tree clk, int n, int r, int d) -> Spectral& {
        auto& sp = fSpectrals[clk];
        if (!sp) {
            sp          = make_shared<Spectral>();
            sp->N       = n;
            sp->R       = r;
            sp->D       = d;
            sp->fLayout = spectralLayout(n, r, d);
            sp->fName   = gGlobal->getFreshID("Spec");
        }
        return *sp;
    };
    for (Tree node : order) {
        Tree clk, time, x;
        int  n, r, d;
        if (tvec ys; Zones::isSpecInKey(node, clk, time, x, n, r, d)) {
            processing(clk, n, r, d).fInputs.push_back(node);
        } else if (isSigSpecOut(node, clk, time, n, r, d, ys)) {
            processing(clk, n, r, d).fOutputs.push_back(node);
        }
    }
}

/// The windows of a frame of N samples : those of the analysis on the even and on the odd samples, then
/// those of the synthesis, divided by N. sin(pi n / N) sqrt(2 / R), or 1 when the frames do not overlap
static void fillWindows(FirBlock& c, const FirArray& window, int N, int R)
{
    c.loop(0, N, [&](FirBlock& c, FirExp n) {
        FirExp cosine(0), sine(0);
        if (R == 1) {
            sine = firReal(1);
        } else {
            firCosSin(c, n, 2 * N, cosine, sine);
            sine = sine * firReal(sqrt(2.0 / R));
        }
        const FirExp w = c.letReal("fWindow", sine);
        const FirExp p = c.let("iPlace", (n >> 1) + (n & 1) * (N / 2));
        c.store(window, p, w);
        c.store(window, p + N, w * firReal(1.0 / N));
    });
}

FirArray InstructionsCompiler::spectralWindows(int N, int R)
{
    const FirArray window(subst("ftblWindow$0_$1$2", to_string(N), to_string(R), fContainer->getClassName()),
                          Address::kStaticStruct);
    if (fWindows.insert({N, R}).second) {
        pushGlobalDeclare(IB::genDecStaticStructVar(window.fName, IB::genArrayTyped(itfloat(), 2 * N)));
        BlockInst* code = IB::genBlockInst();
        FirBlock   block(code);
        fillWindows(block, window, N, R);
        for (StatementInst* st : code->fCode) {
            pushStaticInitMethod(st);
        }
    }
    return window;
}

//============================= the signals ==============================

/// A sample of an input is stored ; after the last one, the end of a grain
void InstructionsCompiler::generateSpecIn(Tree key)
{
    if (fExitNames.count(key)) {
        return;
    }
    Tree       clk, time, x;
    int        n, r, d;
    const bool input = Zones::isSpecInKey(key, clk, time, x, n, r, d);
    faustassert(input);
    Spectral& sp    = *fSpectrals.at(clk);
    fExitNames[key] = sp.fName;
    ZoneScope    scope(this, fZones->zoneOf(key));
    const FirExp t     = CS(time);
    ValueInst*   value = realValue(x);
    const int    G     = sp.fLayout.grain;
    BlockInst*   code  = IB::genBlockInst();
    FirBlock     c(code);
    c.store(sp.array("fSpecRing", sp.input(key) * G), (t - 1) & (G - 1), value);
    if (++sp.fStored == int(sp.fInputs.size())) {
        sp.fInTime = t;
        sp.fInWork = IB::genBlockInst();
        c.push(IB::genIfInst(((t & (G - 1)) == 0).fValue, sp.fInWork));
    }
    for (StatementInst* st : code->fCode) {
        pushComputeDSPMethod(st);
    }
}

/// The places of the frames that P reads and writes, computed at the start of its region
void InstructionsCompiler::spectralFrames(Spectral& sp, Tree time)
{
    if (!sp.fInFrame.empty()) {
        return;
    }
    faustassert(!sp.fOutputs.empty());
    ZoneScope    scope(this, fZones->zoneOf(Zones::exitKey(sp.fOutputs[0])));
    const FirExp t = CS(time);
    const SpectralLayout& l     = sp.fLayout;
    auto                  frame = [&](const char* prefix, FirExp since, int frames) {
        const string name = gGlobal->getFreshID(prefix);
        const FirExp f    = ((since & (l.span - 1)) / l.hop) & (frames - 1);
        pushComputeDSPMethod(IB::genDecStackVar(name, IB::genInt32Typed(), (f * sp.stride()).fValue));
        return name;
    };
    sp.fInFrame  = frame("iSpecIn", t - (l.dp + sp.N), l.inFrames);
    sp.fOutFrame = frame("iSpecOut", t - l.dp, l.outFrames);
}

/// A part of a bin of the frame that P reads
ValueInst* InstructionsCompiler::generateSpecBin(Tree sig)
{
    Tree       clk, time, x;
    int        n, r, d, b;
    const bool bin = isSigSpecBin(sig, clk, time, x, n, r, d, b);
    faustassert(bin);
    Tree      key = Zones::specInKey(sig);
    generateSpecIn(key);
    Spectral& sp = *fSpectrals.at(clk);
    spectralFrames(sp, time);
    const FirArray frame = sp.array((b & 1) ? "fSpecInI" : "fSpecInR", sp.input(key) * sp.inSize());
    const FirExp   place = fBinCode ? fBinCode->fPlace : FirExp(sp.place(b / 2));
    return generateCacheCode(sig, frame[FirExp(IB::genLoadStackVar(sp.fInFrame)) + place].fValue);
}

/// A control that P reads : its value at the end of the frame
string InstructionsCompiler::generateSpecHoldKey(Tree key)
{
    auto v = fExitNames.find(key);
    if (v != fExitNames.end()) {
        return v->second;
    }
    Tree       hold, clk, time, x;
    int        n, r, d;
    const bool held = Zones::isSpecHoldKey(key, hold) && isSigSpecHold(hold, clk, time, x, n, r, d);
    faustassert(held);
    ZoneScope    scope(this, fZones->zoneOf(key));
    const string vname = zoneVariable(x, "SpecHold");
    fExitNames[key]    = vname;
    const FirExp t     = CS(time);
    ValueInst*   value = CS(x);
    BlockInst*   store = IB::genBlockInst();
    store->pushBackInst(IB::genStoreStructVar(vname, value));
    pushComputeDSPMethod(IB::genIfInst(((t & (n / r - 1)) == 0).fValue, store));
    return vname;
}

/// The exit of a processing : P writes the bins of a frame of an output
void InstructionsCompiler::generateSpecExit(Tree out)
{
    if (fExitNames.count(Zones::exitKey(out))) {
        return;
    }
    Tree       clk, time;
    int        n, r, d;
    tvec       ys;
    const bool exits = isSigSpecOut(out, clk, time, n, r, d, ys);
    faustassert(exits);
    ZoneScope scope(this, fZones->zoneOf(Zones::exitKey(out)));
    Spectral& sp                      = *fSpectrals.at(clk);
    fExitNames[Zones::exitKey(out)] = sp.fName;
    spectralFrames(sp, time);
    const FirExp frame = IB::genLoadStackVar(sp.fOutFrame);
    const auto   loop  = fSpectralLoops.find(out);
    for (int b = 0; b < n + 2; b++) {
        if (loop != fSpectralLoops.end() && b >= 2 && b < n) {
            continue;  // the bins 1 .. N/2 - 1, computed by the loop
        }
        ValueInst*     value = realValue(ys[b]);
        const FirArray bins  = sp.array((b & 1) ? "fSpecOutI" : "fSpecOutR", sp.output(out) * sp.outSize());
        pushComputeDSPMethod(IB::genStoreArrayStructVar(bins.fName, (bins.fBase + frame + sp.place(b / 2)).fValue, value));
    }
    if (loop != fSpectralLoops.end()) {
        generateSpectralLoop(loop->second, sp);
    }
}

/// A sample of an output ; before the first output that is read, the end of a grain
ValueInst* InstructionsCompiler::generateSpecOut(Tree sig)
{
    Tree       clk, time;
    int        n, r, d;
    tvec       ys;
    const bool exits = isSigSpecOut(sig, clk, time, n, r, d, ys);
    faustassert(exits);
    generateSpecExit(sig);
    Spectral&    sp = *fSpectrals.at(clk);
    const int    G  = sp.fLayout.grain;
    const FirExp t  = CS(time);
    if (!sp.fOutWork) {
        sp.fOutTime = t;
        sp.fOutWork = IB::genBlockInst();
        pushComputeDSPMethod(IB::genIfInst(((t & (G - 1)) == 0).fValue, sp.fOutWork));
    }
    // the instant t + i, i in [0, G), has time = i modulo G
    BlockInst*     code = IB::genBlockInst();
    FirBlock       c(code);
    const FirArray sums = sp.array("fSpecAcc", sp.output(sig) * G);
    const FirExp   k    = c.let("iSpecAt", t & (G - 1));
    const FirExp   y    = c.letReal("fSpecY", sums[k]);
    c.store(sums, k, firReal(0));
    for (StatementInst* st : code->fCode) {
        pushComputeDSPMethod(st);
    }
    return (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) ? generateCacheCode(sig, y.fValue) : y.fValue;
}

//============================= the loop over the bins ==============================

StatementInst* InstructionsCompiler::pushBinMethod(BinPart part, StatementInst* inst)
{
    if (part == kBinState) {
        DeclareVarInst* dec = dynamic_cast<DeclareVarInst*>(inst);
        faustassert(dec);
        fBinCode->fState.push_back(dec);
    } else {
        (part == kBinCode ? fBinCode->fCode : part == kBinPost ? fBinCode->fPost : fBinCode->fClear)->pushBackInst(inst);
    }
    return inst;
}

/// The code of the bin of the place c of a loop : each variable of the object of the template is an array,
/// the cell j of the bin c at the place j P + c, so that the loop reads its cells in a row
struct BinCloner : public BasicCloneVisitor {
    map<string, int> fSizes;  ///< the variables of the template, with their sizes
    int              fBins;   ///< P
    FirExp           fPlace;

    BinCloner(int bins, FirExp place) : fBins(bins), fPlace(place) {}

    static string arrayName(const string& name) { return name + "Bins"; }

    Address* cell(Address* address, FirExp j) const
    {
        return IB::genIndexedAddress(IB::genNamedAddress(arrayName(address->getName()), Address::kStruct),
                                     (j * fBins + fPlace).fValue);
    }

    using BasicCloneVisitor::visit;

    Address* visit(NamedAddress* address) override
    {
        return fSizes.count(address->getName()) ? cell(address, 0) : BasicCloneVisitor::visit(address);
    }
    Address* visit(IndexedAddress* address) override
    {
        return fSizes.count(address->getName()) ? cell(address, address->getIndex()->clone(this))
                                                : BasicCloneVisitor::visit(address);
    }
    StatementInst* visit(ShiftArrayVarInst* inst) override
    {
        if (!fSizes.count(inst->fAddress->getName())) {
            return BasicCloneVisitor::visit(inst);
        }
        BlockInst* shift = IB::genBlockInst();
        FirBlock(shift).loopDown(inst->fDelay - 1, [&](FirBlock& c, FirExp j) {
            c.push(IB::genStoreVarInst(cell(inst->fAddress, j + 1), IB::genLoadVarInst(cell(inst->fAddress, j))));
        });
        return shift;
    }
};

/// The loops of the bins that the code of a template can compute : a node that needs more than its
/// state, a table, a widget or a region, is computed bin by bin
void InstructionsCompiler::planSpectralLoops(Tree L)
{
    if (global::isOpt("FAUST_SPECTRAL_NO_LOOP") || gGlobal->gUseMemmove) {
        return;
    }
    for (const SpectralLoop& loop : findSpectralLoops(L, *fZones, [](Tree) {})) {
        if (!loop.params.empty() || !loop.apart.empty()) {
            traceSpectralLoop(loop.n, "refused : a bin has numbers or a form of its own");
            continue;
        }
        bool plain = true;
        for (Tree t : loop.priv) {
            Tree path, x, y, z, u, tb;
            plain = plain && !isSigWRTbl(t, x, y, z, u, tb) && !isSigRDTbl(t, tb, x) && !isSigGen(t, x) &&
                    !isSigWaveform(t) && !isSigConvolve(t) && !isSigSoundfile(t, path) &&
                    !isSigHBargraph(t, path, x, y, z) && !isSigVBargraph(t, path, x, y, z) && !isSigButton(t) &&
                    !isSigCheckbox(t) && !isSigHSlider(t) && !isSigVSlider(t) && !isSigNumEntry(t) && !isSigUp(t) &&
                    !isSigBraid(t) && !isSigUnbraid(t) && !isSigOneOf(t) && !isSigSpecOut(t) && !isSigSpecHold(t);
        }
        if (!plain) {
            traceSpectralLoop(loop.n, "refused : a bin has a table, a widget or a region of its own");
            continue;
        }
        traceSpectralLoop(loop.n, to_string(loop.n / 2 - 1) + " bins, " + to_string(loop.priv.size()) +
                                      " nodes per bin, " + to_string(loop.commons.size()) + " commons");
        fSpectralLoops[loop.out] = loop;
        fSpectralMembers.insert(loop.members.begin(), loop.members.end());
    }
}

/// The bins 1 .. N/2 - 1 of an output of P, in one loop over their places
void InstructionsCompiler::generateSpectralLoop(const SpectralLoop& loop, Spectral& sp)
{
    // what the bins share is computed before the loop
    function<void(Tree)> shared = [&](Tree t) {
        for (int k = 0; k < t->arity(); k++) {
            Tree x = t->branch(k);
            if (isList(x)) {
                shared(x);
            } else if (loop.commons.count(x) && fZones->hasZone(x)) {
                CS(x);
            }
        }
    };
    // an output of P may be such a value itself, a control for example
    for (Tree x : {loop.re, loop.im}) {
        if (!loop.priv.count(x) && !loop.bins.count(x) && fZones->hasZone(x)) {
            CS(x);
        }
    }
    for (Tree t : loop.priv) {
        Tree var, body;
        if (isRec(t, var, body) && body) {
            shared(cons(body, gGlobal->nil));
        } else if (!isList(t)) {
            shared(t);
        }
    }

    BlockInst*  code = IB::genBlockInst();
    FirBlock    block(code);
    const int   P = sp.M() + 1;
    SpectralBin bin(0);
    block.loop(1, sp.M(), [&](FirBlock& c, FirExp place) {
        bin.fPlace = place;
        fBinCode   = &bin;
        // a bin that is read elsewhere too has another value there, and another delay line
        vector<pair<ValueInst*, string>> elsewhere;
        for (Tree b : loop.bins) {
            ValueInst* value = nullptr;
            string     line;
            fCompileProperty.get(b, value);
            fVectorProperty.get(b, line);
            elsewhere.push_back({value, line});
            fCompileProperty.clear(b);
            fVectorProperty.clear(b);
        }
        for (Tree node : fZoneOrder) {
            if (loop.priv.count(node) || loop.bins.count(node)) {
                CS(node);
            }
        }
        const FirExp re = realValue(loop.re), im = realValue(loop.im);
        size_t       k  = 0;
        for (Tree b : loop.bins) {
            const auto& former = elsewhere[k++];
            fCompileProperty.clear(b);
            fVectorProperty.clear(b);
            if (former.first) {
                fCompileProperty.set(b, former.first);
            }
            if (!former.second.empty()) {
                fVectorProperty.set(b, former.second);
            }
        }
        fBinCode = nullptr;

        BinCloner cloner(P, place);
        for (DeclareVarInst* dec : bin.fState) {
            ArrayTyped* array = dynamic_cast<ArrayTyped*>(dec->fType);
            Typed*      type  = array ? array->fType : dec->fType;
            const int   size  = array ? array->fSize : 1;
            cloner.fSizes[dec->getName()] = size;
            pushDeclare(IB::genDecStructVar(BinCloner::arrayName(dec->getName()), IB::genArrayTyped(type, size * P)));
        }
        for (StatementInst* st : bin.fCode->fCode) {
            c.push(st->clone(&cloner));
        }
        const FirExp frame = IB::genLoadStackVar(sp.fOutFrame);
        const FirExp base  = sp.output(loop.out) * sp.outSize();
        c.store(sp.array("fSpecOutR", base), frame + place, re.fValue->clone(&cloner));
        c.store(sp.array("fSpecOutI", base), frame + place, im.fValue->clone(&cloner));
        for (StatementInst* st : bin.fPost->fCode) {
            c.push(st->clone(&cloner));
        }
    });
    for (StatementInst* st : code->fCode) {
        pushComputeDSPMethod(st);
    }
    // the state of all the bins
    if (!bin.fClear->fCode.empty()) {
        BlockInst* clear = IB::genBlockInst();
        FirBlock(clear).loop(0, P, [&](FirBlock& c, FirExp place) {
            BinCloner cloner(P, place);
            for (DeclareVarInst* dec : bin.fState) {
                cloner.fSizes[dec->getName()] = 1;
            }
            for (StatementInst* st : bin.fClear->fCode) {
                c.push(st->clone(&cloner));
            }
        });
        for (StatementInst* st : clear->fCode) {
            pushClearMethod(st);
        }
    }
}

//============================= the work of the grains ==============================

/// The schedule of a processing, a constant table : the starts of the slots of a frame before P, those
/// after P, then the entries (stage, b0, b1, k0, k1)
struct InstructionsCompiler::SpectralWork {
    const Spectral&  sp;
    SpectralSchedule fSchedule;
    int              fPre, fPost;  ///< the numbers of slots
    FirFFT           fFFT;
    FirArray         fTable, fWindows;

    SpectralWork(InstructionsCompiler* comp, const Spectral& s)
        : sp(s),
          fSchedule(spectralSchedule(s.N, s.R, s.D, int(s.fInputs.size()), int(s.fOutputs.size()),
                                     global::isOpt("FAUST_SPECTRAL_ONE_BLOCK"))),
          fPre(int(fSchedule.preStart.size()) - 1),
          fPost(int(fSchedule.postStart.size()) - 1),
          fFFT(comp->fftOfSize(s.M())),
          fWindows(comp->spectralWindows(s.N, s.R))
    {
        const int   first = fPre + fPost + 2;
        vector<int> tab;
        for (const vector<int>* starts : {&fSchedule.preStart, &fSchedule.postStart}) {
            for (int e : *starts) {
                tab.push_back(first + 5 * e);
            }
        }
        for (size_t e = 0; e < fSchedule.entStage.size(); e++) {
            for (int v : {fSchedule.entStage[e], fSchedule.entB0[e], fSchedule.entB1[e], fSchedule.entK0[e],
                          fSchedule.entK1[e]}) {
                tab.push_back(v);
            }
        }
        fTable = comp->constantTable("Schedule" + s.fName, tab);
    }

    /// The units of a slot of a frame, whose starts are at the place start of the table. The stages up
    /// to the separation are those of the inputs
    void run(FirBlock& c, FirExp start, bool inverse, const FirArray& R, const FirArray& I) const
    {
        vector<int> stages;
        for (int s = 0; s < int(fSchedule.stageKind.size()); s++) {
            if ((fSchedule.stageKind[s] >= SpectralSchedule::kMerge ||
                 (fSchedule.stageKind[s] == SpectralSchedule::kR2 && isPost(s))) == inverse) {
                stages.push_back(s);
            }
        }
        const FirExp e0 = c.let("iEntry", fTable[start]), e1 = c.let("iEntry", fTable[start + 1]);
        c.loop(e0, e1, [&](FirBlock& c, FirExp e) {
            const FirExp stage = c.let("iStage", fTable[e]);
            const FirExp b0 = c.let("iB0", fTable[e + 1]), b1 = c.let("iB1", fTable[e + 2]);
            const FirExp k0 = c.let("iK0", fTable[e + 3]), k1 = c.let("iK1", fTable[e + 4]);
            c.choose(stage, stages, [&](FirBlock& c, int s) {
                fFFT.unit(c, fSchedule.stageKind[s], fSchedule.stageQ[s], R, I, b0, b1, k0, k1);
            });
        }, 5);
    }

    /// The radix-2 pass of the inverse comes after the merge
    bool isPost(int s) const
    {
        for (int q = 0; q < s; q++) {
            if (fSchedule.stageKind[q] == SpectralSchedule::kMerge) {
                return true;
            }
        }
        return false;
    }

    /// The inputs : the grain that ends at the instant time - 1
    void inputs(FirBlock& work) const
    {
        const SpectralLayout& l = sp.fLayout;
        const int             G = l.grain, H = l.hop, N = sp.N, mask = l.span - 1, S = sp.stride();
        const FirExp          time = sp.fInTime;
        const FirExp          base = work.let("iSpecBase", (time - G) & mask & ~(H - 1));
        work.loop(0, int(sp.fInputs.size()), [&](FirBlock& c, FirExp input) {
            const FirArray ring = sp.array("fSpecRing", c.let("iSpecRing", input * G));
            c.loop(0, l.inFrames, [&](FirBlock& c, FirExp q) {
                // the frame that starts at s, where the grain ends at the instant r
                const FirExp s = c.let("iSpecStart", (base - q * H) & mask);
                const FirExp r = c.let("iSpecAt", (time - 1 - s) & mask);
                c.when(r <= N - 1 + l.dp, [&](FirBlock& c) {
                    const FirExp frame =
                        c.let("iSpecFrame", input * sp.inSize() + ((s / H) & (l.inFrames - 1)) * S);
                    const FirArray R = sp.array("fSpecInR", frame), I = sp.array("fSpecInI", frame);
                    c.when(r < N, [&](FirBlock& c) {
                        const FirExp first = c.let("iPlace", (r - (G - 1)) >> 1);
                        c.loop(0, G / 2, [&](FirBlock& c, FirExp i) {
                            const FirExp p = c.let("iPlace", first + i);
                            c.store(R, p, ring[i * 2] * fWindows[p]);
                            c.store(I, p, ring[i * 2 + 1] * fWindows[p + N / 2]);
                        });
                    });
                    const FirExp slot = c.let("iSlot", r / G);
                    c.when(slot < fPre, [&](FirBlock& c) { run(c, slot, false, R, I); });
                });
            });
        });
    }

    /// The outputs : the grain that starts at the instant time - 1
    void outputs(FirBlock& work) const
    {
        const SpectralLayout& l = sp.fLayout;
        const int             G = l.grain, H = l.hop, N = sp.N, mask = l.span - 1, S = sp.stride();
        const FirExp          time = sp.fOutTime;
        const FirExp          base = work.let("iSpecBase", (time - l.dp) & mask & ~(H - 1));
        work.loop(0, int(sp.fOutputs.size()), [&](FirBlock& c, FirExp output) {
            const FirArray sums = sp.array("fSpecAcc", c.let("iSpecAcc", output * G));
            c.loop(0, l.outFrames, [&](FirBlock& c, FirExp q) {
                // the frame that P wrote at u, r instants before
                const FirExp u = c.let("iSpecStart", (base - q * H) & mask);
                const FirExp r = c.let("iSpecAt", (time - l.dp - u) & mask);
                c.when(r <= sp.D - l.dp + N - 1, [&](FirBlock& c) {
                    const FirExp frame =
                        c.let("iSpecFrame", output * sp.outSize() + ((u / H) & (l.outFrames - 1)) * S);
                    const FirArray R = sp.array("fSpecOutR", frame), I = sp.array("fSpecOutI", frame);
                    const FirExp   slot = c.let("iSlot", r / G);
                    c.when(slot < fPost, [&](FirBlock& c) { run(c, slot + (fPre + 1), true, R, I); });
                    // the sample j of the frame is the output of the instant o + j of the grain
                    const FirExp o  = c.let("iSpecFirst", FirExp(sp.D - l.dp) - r);
                    const FirExp i0 = c.let("iFrom", firSelect(o > 0, o, 0));
                    const FirExp i1 = c.let("iTo", firSelect(o + N < G, o + N, G));
                    c.when(i0 < i1, [&](FirBlock& c) {
                        auto odd = [&](FirBlock& c, FirExp i) {
                            const FirExp p = c.let("iPlace", (i - o) >> 1);
                            c.store(sums, i, sums[i] + I[p] * fWindows[p + (N + N / 2)]);
                        };
                        auto even = [&](FirBlock& c, FirExp i) {
                            const FirExp p = c.let("iPlace", (i - o) >> 1);
                            c.store(sums, i, sums[i] + R[p] * fWindows[p + N]);
                        };
                        // an odd sample, the pairs, an even sample
                        c.when(((i0 - o) & 1) == 1, [&](FirBlock& c) { odd(c, i0); });
                        const FirExp from  = c.let("iFrom", i0 + ((i0 - o) & 1));
                        const FirExp pairs = c.let("iPairs", (i1 - from) >> 1);
                        const FirExp first = c.let("iPlace", (from - o) >> 1);
                        c.loop(0, pairs, [&](FirBlock& c, FirExp k) {
                            const FirExp p = c.let("iPlace", first + k), i = c.let("iAt", from + k * 2);
                            c.store(sums, i, sums[i] + R[p] * fWindows[p + N]);
                            c.store(sums, i + 1, sums[i + 1] + I[p] * fWindows[p + (N + N / 2)]);
                        });
                        c.when(((i1 - from) & 1) == 1, [&](FirBlock& c) { even(c, i1 - 1); });
                    });
                });
            });
        });
    }
};

/// The work of the grains, and the state of the processings
void InstructionsCompiler::finishSpectrals()
{
    for (auto& entry : fSpectrals) {
        Spectral&  sp    = *entry.second;
        const int  k     = int(sp.fInputs.size()), l = int(sp.fOutputs.size()), G = sp.fLayout.grain;
        auto       state = [&](const char* prefix, int size) {
            if (size > 0) {
                pushClearMethod(generateInitArray(prefix + sp.fName, IB::genItFloatTyped(), size));  // (declares it too)
            }
        };
        state("fSpecRing", k * G);
        state("fSpecInR", k * sp.inSize());
        state("fSpecInI", k * sp.inSize());
        state("fSpecOutR", l * sp.outSize());
        state("fSpecOutI", l * sp.outSize());
        state("fSpecAcc", l * G);
        const SpectralWork work(this, sp);
        if (sp.fInWork) {
            FirBlock c(sp.fInWork);
            work.inputs(c);
        }
        if (sp.fOutWork) {
            FirBlock c(sp.fOutWork);
            work.outputs(c);
        }
    }
}
