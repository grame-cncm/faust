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
 * convolve("label", N, M) in the FIR : the engine of LA-CONVOLUTION-PARTITIONNEE, that -lang ocpp prints
 * as a template of C++ (compile_convolve.cpp, convolve_code.hh), written for the backends of the FIR.
 *
 * The partition, the schedule and the format of the prepared responses are those of -lang ocpp :
 * a head of the first coefficients in direct form, by grains of outputs, and segments of parts of one
 * size, each one an overlap-add convolution whose work is spread over the ends of the grains.
 *
 * The channels of an element that have the same clock are a group : one code, a loop over the
 * channels, does their work at the end of a grain. A channel computes nothing else at an instant than
 * the products of its new input by the head.
 *
 * Every count is kept modulo its period : the instant modulo the largest size of the segments, the
 * number of the frame of a segment modulo the frames that are kept. The state being zero at the
 * start, the frames before the first one are frames of silence, and need no test.
 */

#include <algorithm>
#include <sstream>

#include "Text.hh"
#include "convolve_schedule.hh"
#include "exception.hh"
#include "fir_fft.hh"
#include "floats.hh"
#include "global.hh"
#include "instructions_compiler.hh"
#include "ppsig.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "tree.hh"

using namespace std;

/// What the code of a convolution of m coefficients has to know of it
struct InstructionsCompiler::ConvolveKind {
    ConvolveSchedule    fSchedule;
    int                 fRing = 16;  ///< the ring of the inputs of the head, a power of 2
    std::vector<int>    fOffsets;    ///< the places of the spectra of the segments in the data of a channel, in numbers
    int                 fNumbers = 0;  ///< the numbers of the data of a channel
    std::vector<string> fTables;     ///< the schedules of the segments
};

/// The channels of an element that have the same clock
struct InstructionsCompiler::ConvolveGroup {
    string      fZone;
    int         fN = 0, fM = 0;
    string      fName;               ///< the suffix of its variables
    vector<int> fChannels;           ///< the channel of each slot
    BlockInst*  fWork = nullptr;     ///< the work at the end of a grain
    FirExp      fPlace = 0, fHead = 0, fCount = 0, fNumber = 0;  ///< the place in the grain, in the ring, the
                                                                 ///< responses given, the current one
    FirArray    fData;
};

// the numbers of the bins of a segment, aligned as those of -lang ocpp
static int binsOf(int L)
{
    return L + 1 + 64;
}

// a part of the data of a channel begins on 64 bytes
static int up64(int numbers)
{
    const int k = (gGlobal->gFloatSize == 1) ? 16 : 8;
    return (numbers + k - 1) / k * k;
}

/// An array of the state of a group
static FirArray stateArray(const string& prefix, const string& name)
{
    return FirArray(prefix + name, Address::kStruct);
}

FirFFT InstructionsCompiler::fftOfSize(int M)
{
    const string name = subst("ftblFFT$0$1", to_string(M), fContainer->getClassName());
    FirFFT       fft(M, FirArray(name, Address::kStaticStruct));
    if (fFFTSizes.insert(M).second) {
        if (fFFTSizes.size() == 1) {
            firDeclareCosSin([this](StatementInst* st) { pushExtGlobalDeclare(st); });
        }
        pushGlobalDeclare(IB::genDecStaticStructVar(name, IB::genArrayTyped(itfloat(), FirFFT::tableSize(M))));
        BlockInst* code = IB::genBlockInst();
        FirBlock   block(code);
        fft.fill(block);
        for (StatementInst* st : code->fCode) {
            pushStaticInitMethod(st);
        }
    }
    return fft;
}

/// A constant table of integers, of the class
FirArray InstructionsCompiler::constantTable(const string& name, const vector<int>& values)
{
    const FirArray table(subst("i$0$1", fContainer->getClassName(), name), Address::kStaticStruct);
    auto*          numbers = dynamic_cast<Int32ArrayNumInst*>(IB::genArrayNumInst(Typed::kInt32, int(values.size())));
    faustassert(numbers);
    for (size_t i = 0; i < values.size(); i++) {
        numbers->setValue(int(i), values[i]);
    }
    Typed* type = IB::genArrayTyped(Typed::kInt32, int(values.size()));
    if (gGlobal->gWaveformInDSP) {
        pushStaticInitMethod(IB::genDecStaticStructVar(table.fName, type, numbers));  // (as a waveform)
    } else {
        pushGlobalDeclare(IB::genDecConstStaticStructVar(table.fName, type, numbers));
    }
    return table;
}

const InstructionsCompiler::ConvolveKind& InstructionsCompiler::convolveKind(int m)
{
    auto it = fConvolveKinds.find(m);
    if (it != fConvolveKinds.end()) {
        return *it->second;
    }
    if (gGlobal->gFloatSize != 1 && gGlobal->gFloatSize != 2) {
        throw faustexception("ERROR : convolve(label, N, M) is compiled in single or double precision only\n");
    }
    auto kind       = make_shared<ConvolveKind>();
    kind->fSchedule = convolveSchedule(m, global::isOpt("FAUST_CONV_ONE_BLOCK"));
    const ConvolveSchedule& sch = kind->fSchedule;
    while (kind->fRing < sch.head) {
        kind->fRing *= 2;
    }
    int off = up64(sch.head + 2 * sch.grain);
    for (size_t s = 0; s < sch.segs.size(); s++) {
        const ConvolveSegment& sg = sch.segs[s];
        kind->fOffsets.push_back(off);
        off += up64(2 * sg.P * binsOf(sg.L));
        // the starts of the slots of a frame, then the entries (stage, b0, b1, k0, k1) ; b0 is the
        // part of a product
        vector<int> tab;
        for (int start : sg.start) {
            tab.push_back(int(sg.start.size()) + 5 * start);
        }
        for (size_t e = 0; e < sg.entStage.size(); e++) {
            const int  st   = sg.entStage[e];
            const bool prod = sg.stageKind[st] == ConvolveSegment::kProd;
            for (int v : {prod ? -1 : st, prod ? sg.stagePart[st] : sg.entB0[e], sg.entB1[e], sg.entK0[e], sg.entK1[e]}) {
                tab.push_back(v);
            }
        }
        const string name = constantTable("Conv" + to_string(m) + "_" + to_string(s), tab).fName;
        kind->fTables.push_back(name);
        fftOfSize(sg.L);
    }
    kind->fNumbers = off;
    fConvolveKinds[m] = kind;
    return *kind;
}

/// The bytes of a prepared response of N channels of m coefficients
int64_t InstructionsCompiler::convolveDataBytes(int n, int m)
{
    return int64_t(n) * convolveKind(m).fNumbers * (gGlobal->gFloatSize == 1 ? 4 : 8);
}

static int fftStage(int kind)
{
    switch (kind) {
        case ConvolveSegment::kFwd4:
            return FirFFT::kFwd4;
        case ConvolveSegment::kFwd4Q1:
            return FirFFT::kFwd4Q1;
        case ConvolveSegment::kR2F:
        case ConvolveSegment::kR2I:
            return FirFFT::kR2;
        case ConvolveSegment::kSplit:
            return FirFFT::kSplit;
        case ConvolveSegment::kMerge:
            return FirFFT::kMerge;
        case ConvolveSegment::kInv4:
            return FirFFT::kInv4;
        default:
            faustassert(kind == ConvolveSegment::kInv4Q1);
            return FirFFT::kInv4Q1;
    }
}

//============================= the element of user interface ==============================

/// The element of a convolution, once per path : its zone, its widget, the preparation of its responses
string InstructionsCompiler::generateConvolveZone(Tree sig, Tree path, int n, int m)
{
    const double ratio = sigConvolveRatio(sig);
    auto         z     = fConvolveZones.find(path);
    if (z != fConvolveZones.end()) {
        const ConvolveZone& zone = z->second;
        stringstream        error;
        if (zone.fN != n || zone.fM != m) {
            error << "ERROR : two convolve elements have the same label and path, " << tree2str(hd(path))
                  << ", with different numbers of channels or lengths (" << zone.fN << ", " << zone.fM << " and " << n
                  << ", " << m << ")\n";
            throw faustexception(error.str());
        }
        if (zone.fRatio != ratio) {
            error << "ERROR : two convolve elements have the same label and path, " << tree2str(hd(path))
                  << ", in regions of different sampling rates (" << zone.fRatio << " and " << ratio
                  << " times the rate of the host) : their coefficients cannot be the same\n";
            throw faustexception(error.str());
        }
        return zone.fName;
    }
    const string name    = gGlobal->getFreshID("fConvolve");
    fConvolveZones[path] = ConvolveZone{name, n, m, ratio};

    // the trees are created in separate statements, left to right
    Tree uipath   = reverse(tl(path));
    Tree uiname   = tree(name);
    Tree uiwidget = uiWidget(hd(path), uiname, sig);
    fUITree.addUIWidget(uipath, uiwidget);
    pushDeclare(IB::genDecStructVar(name, Typed::kConvolve));
    fContainer->pushConvolvePreparation(name, generateConvolvePreparation(n, m));
    return name;
}

/// The method prepare for an element : a response, N channels of M coefficients, becomes the N blocks of
/// numbers that the convolution reads. It writes finite numbers only, in place : a block that is played may
/// be written again.
BlockInst* InstructionsCompiler::generateConvolvePreparation(int n, int m)
{
    const ConvolveKind&     kind = convolveKind(m);
    const ConvolveSchedule& sch  = kind.fSchedule;
    BlockInst*              res  = IB::genBlockInst();
    FirBlock                code(res);
    // the arguments of prepare (the container declares them) : their types are asked for by their names
    IB::genNamedTyped("coefficients", Typed::kDouble_ptr);
    IB::genNamedTyped("data", Typed::getPtrFromType(itfloat()));
    for (const ConvolveSegment& sg : sch.segs) {
        fftOfSize(sg.L).fillOnce(code);  // it may run before classInit
    }
    const FirArray block = convolveBlock(n, m);
    code.loop(0, n, [&](FirBlock& c, FirExp channel) {
        const FirArray data = block.at(c.let("iBase", channel * kind.fNumbers));
        const FirExp   coefs = c.let("iCoefs", channel * m);
        c.loop(0, up64(sch.head + 2 * sch.grain), [&](FirBlock& c, FirExp j) { c.store(data, j, firReal(0)); });
        c.loop(0, min(sch.head, m),
               [&](FirBlock& c, FirExp j) { c.store(data, j + sch.grain, convolveCoefficient((coefs + j).fValue)); });
        for (size_t s = 0; s < sch.segs.size(); s++) {
            const ConvolveSegment& sg = sch.segs[s];
            const int              W  = binsOf(sg.L);
            const FirFFT           fft = fftOfSize(sg.L);
            c.loop(0, sg.P, [&](FirBlock& c, FirExp part) {
                const FirArray R = data.at(c.let("iPart", part * (2 * W) + kind.fOffsets[s]));
                const FirArray Re(block.fName, block.fAccess, c.let("iRe", R.fBase));
                const FirArray Im(block.fName, block.fAccess, c.let("iIm", R.fBase + W));
                c.loop(0, 2 * W, [&](FirBlock& c, FirExp i) { c.store(Re, i, firReal(0)); });
                // the coefficients of the part, two by two, those after the last one being zeros
                const FirExp first = c.let("iFirst", part * sg.L + sg.o);
                const FirExp size =
                    c.let("iSize", firSelect(first + sg.L < m, sg.L, firSelect(first < m, FirExp(m) - first, 0)));
                c.loop(0, size, [&](FirBlock& c, FirExp j) {
                    const FirExp h = c.letReal("fCoef", convolveCoefficient((coefs + first + j).fValue));
                    c.when((j & 1) == 0, [&](FirBlock& c) { c.store(Re, j >> 1, h); },
                           [&](FirBlock& c) { c.store(Im, j >> 1, h); });
                });
                for (int st = 0; st < sg.nfwd; st++) {
                    const int kd = sg.stageKind[st], Q = sg.stageQ[st];
                    const int blocks = kd == ConvolveSegment::kFwd4     ? sg.L / (4 * Q)
                                       : kd == ConvolveSegment::kFwd4Q1 ? sg.L / 4
                                                                        : sg.L / 2;
                    if (kd == ConvolveSegment::kSplit) {
                        fft.unit(c, FirFFT::kSplit, Q, Re, Im, 0, 1, 0, sg.L / 2 + 1);
                    } else {
                        fft.unit(c, fftStage(kd), Q, Re, Im, 0, blocks, 0, kd == ConvolveSegment::kFwd4 ? Q : 1);
                    }
                }
                c.loop(0, 2 * W, [&](FirBlock& c, FirExp i) { c.store(Re, i, Re[i] * firReal(1.0 / (2.0 * sg.L))); });
            });
        }
    });
    return res;
}

/// The coefficient of number i given to prepare, as a number of the program
ValueInst* InstructionsCompiler::convolveCoefficient(ValueInst* i)
{
    ValueInst* c = IB::genLoadArrayFunArgsVar("coefficients", i);
    return (itfloat() == Typed::kDouble) ? c : IB::genCastRealInst(c);
}

/// The block that prepare writes
FirArray InstructionsCompiler::convolveBlock(int n, int m)
{
    return FirArray("data", Address::kFunArgs);
}

/// The number written by the architecture
ValueInst* InstructionsCompiler::convolveCurrent(const string& zone)
{
    return IB::genLoadArrayStructVar(zone, IB::genInt32NumInst(Typed::kConvolveCurrent));
}

/// The number of responses given by the architecture, 0 without data
ValueInst* InstructionsCompiler::convolveCount(const string& zone)
{
    ValueInst* data  = IB::genLoadArrayStructVar(zone, IB::genInt32NumInst(Typed::kConvolveData));
    ValueInst* given = IB::genNotEqual(IB::genCastInst(data, IB::genBasicTyped(Typed::kUint_ptr)),
                                       IB::genTypedZero(Typed::kConvolve_ptr));
    ValueInst* count = IB::genLoadArrayStructVar(zone, IB::genInt32NumInst(Typed::kConvolveCount));
    return IB::genSelect2Inst(given, count, IB::genInt32NumInst(0));
}

/// Where to read the responses given by the architecture
FirArray InstructionsCompiler::convolveData(FirBlock& c, const string& zone)
{
    const string name = gGlobal->getFreshID("fConvData");
    Typed*       type = IB::genArrayTyped(itfloat(), 0);
    c.push(IB::genDecStackVar(
        name, type, IB::genCastInst(IB::genLoadArrayStructVar(zone, IB::genInt32NumInst(Typed::kConvolveData)), type)));
    return FirArray(name, Address::kStack);
}

//============================= the channels ==============================

/// The group of the channels of an element that have the clock compiled now
InstructionsCompiler::ConvolveGroup& InstructionsCompiler::convolveGroup(const string& zone, int n, int m)
{
    for (auto& g : fConvolveGroups) {
        if (g.first == fEmitZone && g.second->fZone == zone) {
            return *g.second;
        }
    }
    auto group = make_shared<ConvolveGroup>();
    fConvolveGroups.push_back({fEmitZone, group});
    ConvolveGroup&          g   = *group;
    const ConvolveSchedule& sch = convolveKind(m).fSchedule;
    g.fZone                     = zone;
    g.fN                        = n;
    g.fM                        = m;
    g.fName                     = gGlobal->getFreshID("Conv");

    // the start of an instant : what the channels share
    BlockInst*     start = IB::genBlockInst();
    FirBlock       c(start);
    const FirArray numbers = stateArray("iNumbers", g.fName);
    const FirExp   now = IB::genLoadStructVar("iNow" + g.fName), period = IB::genLoadStructVar("iPeriod" + g.fName);
    g.fPlace = c.let("iConvPlace", now & (sch.grain - 1));
    g.fHead  = c.let("iConvHead", IB::genLoadStructVar("iHead" + g.fName));
    g.fCount = c.let("iConvCount", convolveCount(zone));
    // the number of the response of the inputs of a period is frozen at its start
    c.when(now == 0, [&](FirBlock& c) {
        const FirExp cur  = c.let("iConvCur", convolveCurrent(zone));
        const FirExp high = c.let("iConvCur", firSelect(cur >= g.fCount, g.fCount - 1, cur));
        c.store(numbers, period, firSelect(g.fCount <= 0, -1, firSelect(cur < 0, 0, high)));
    });
    g.fNumber = c.let("iConvNumber", numbers[period]);
    g.fData   = convolveData(c, zone);
    for (StatementInst* st : start->fCode) {
        pushComputeDSPMethod(st);
    }

    // its end : the work of a grain, written once the channels are known
    g.fWork       = IB::genBlockInst();
    BlockInst* end = IB::genBlockInst();
    FirBlock   e(end);
    e.push(IB::genIfInst((g.fPlace == sch.grain - 1).fValue, g.fWork));
    e.push(IB::genStoreStructVar("iHead" + g.fName, ((g.fHead + 1) & (convolveKind(m).fRing - 1)).fValue));
    e.push(IB::genStoreStructVar("iNow" + g.fName, ((now + 1) & (sch.lmax - 1)).fValue));
    e.when(now == 0, [&](FirBlock& c) { c.push(IB::genStoreStructVar("iPeriod" + g.fName, ((period + 1) % sch.nr).fValue)); });
    for (StatementInst* st : end->fCode) {
        pushPostComputeDSPMethod(st);
    }
    return g;
}

/// The response of number rn is one of those given now
static FirExp isGiven(FirExp rn, FirExp count)
{
    return (rn >= 0) & (rn < count);
}

/// The value of a signal as a real number of the program
ValueInst* InstructionsCompiler::realValue(Tree sig)
{
    ValueInst* value = CS(sig);
    return (getCertifiedSigType(sig)->nature() == kInt) ? IB::genCastRealInst(value) : value;
}

/// The channel c of a convolution : its input, the products of the input by the head, its output
ValueInst* InstructionsCompiler::generateConvolve(Tree sig)
{
    Tree       path, x;
    int        channel, n, m;
    const bool conv = isSigConvolve(sig, path, channel, n, m, x);
    faustassert(conv);
    ValueInst*              value = realValue(x);
    const string            zone  = generateConvolveZone(sig, path, n, m);
    const ConvolveKind&     kind  = convolveKind(m);
    const ConvolveSchedule& sch   = kind.fSchedule;
    ConvolveGroup&          g     = convolveGroup(zone, n, m);
    const int               slot  = int(g.fChannels.size());
    g.fChannels.push_back(channel);

    BlockInst*     code = IB::genBlockInst();
    FirBlock       c(code);
    const FirArray past    = stateArray("fPast", g.fName).at(2 * kind.fRing * slot);
    const FirArray inputs  = stateArray("fIn", g.fName).at(sch.grain * slot);
    const FirArray outputs = stateArray("fOut", g.fName).at(sch.grain * slot);
    const FirExp   in      = c.letReal("fConvIn", value);
    c.store(past, g.fHead, in);  // the ring is written twice : its last inputs are always in a row
    c.store(past, g.fHead + kind.fRing, in);
    c.store(inputs, g.fPlace, in);
    c.when(isGiven(g.fNumber, g.fCount), [&](FirBlock& c) {
        const FirExp h = c.let("iConvCoefs", (g.fNumber * n + channel) * kind.fNumbers + sch.grain - g.fPlace);
        c.loop(g.fPlace, sch.grain, [&](FirBlock& c, FirExp i) { c.store(outputs, i, outputs[i] + in * g.fData[h + i]); });
    });
    const FirExp y = c.letReal("fConvOut", outputs[g.fPlace]);
    for (StatementInst* st : code->fCode) {
        pushComputeDSPMethod(st);
    }
    return generateCacheCode(sig, y.fValue);
}

/**
 * The work of a group at the end of a grain, whose last instant is now : for each channel, the inputs
 * of the grain, the units of the frames in flight, and the outputs of the next grain, in that order.
 */
struct InstructionsCompiler::ConvolveWork {
    InstructionsCompiler*   fComp;
    const ConvolveGroup&    g;
    const ConvolveKind&     fKind;
    const ConvolveSchedule& fSchedule;
    const int               GR;
    // the counts of the group, then what depends on the slot of the channel
    FirExp fNow = 0, fPeriod = 0;
    FirExp fSlot = 0, fBase = 0;
    FirArray fInputs, fOutputs;

    /// The arrays of a segment, and its stages that are not a product
    struct Segment {
        const ConvolveSegment& sg;
        string                 id;
        int                    L, W;
        int                    fOffset;  ///< its spectra in the data of a channel
        FirArray               fTable;
        FirFFT                 fFFT;
        vector<int>            fStages;

        FirArray array(const char* name, FirExp base) const { return FirArray(name + id, Address::kStruct, base); }
        FirExp   count(const char* name) const { return IB::genLoadStructVar(name + id); }
    };

    /// A frame in flight : its places, and the spectra of the response of its first instant
    struct Frame {
        FirExp   fAccus;       ///< the accumulators of the channel
        FirExp   fNumber;      ///< its own one
        FirArray fre, fim;     ///< its transform
        FirArray are, aim;     ///< its accumulator
        FirExp   fGiven;       ///< 1 when it has a response
        FirExp   fSpectra;
    };

    ConvolveWork(InstructionsCompiler* comp, const ConvolveGroup& group)
        : fComp(comp), g(group), fKind(comp->convolveKind(group.fM)), fSchedule(fKind.fSchedule), GR(fSchedule.grain)
    {
    }

    Segment segment(size_t s) const
    {
        const ConvolveSegment& sg = fSchedule.segs[s];
        vector<int>            stages;
        for (int st = 0; st < int(sg.stageKind.size()); st++) {
            if (sg.stageKind[st] != ConvolveSegment::kProd) {
                stages.push_back(st);
            }
        }
        return Segment{sg,
                       to_string(s) + "_" + g.fName,
                       sg.L,
                       binsOf(sg.L),
                       fKind.fOffsets[s],
                       FirArray(fKind.fTables[s], Address::kStaticStruct),
                       fComp->fftOfSize(sg.L),
                       stages};
    }

    /// The places between the same coefficients of two responses
    int stride() const { return g.fN * fKind.fNumbers; }

    /// The number of the response of the inputs that came b periods ago
    FirExp numberOf(FirBlock& c, FirExp b) const
    {
        const FirArray numbers = stateArray("iNumbers", g.fName);
        return c.let("iConvNum", numbers[(fPeriod - b + fSchedule.nr) % fSchedule.nr]);
    }

    void generate(FirBlock& work)
    {
        fNow    = work.let("iConvNow", IB::genLoadStructVar("iNow" + g.fName));
        fPeriod = work.let("iConvPeriod", IB::genLoadStructVar("iPeriod" + g.fName));
        work.loop(0, int(g.fChannels.size()), [&](FirBlock& c, FirExp slot) {
            fSlot    = slot;
            fBase    = c.let("iConvBase", channelOf(c) * fKind.fNumbers);
            fInputs  = stateArray("fIn", g.fName).at(c.let("iConvIn", slot * GR));
            fOutputs = stateArray("fOut", g.fName).at(fInputs.fBase);
            for (size_t s = 0; s < fSchedule.segs.size(); s++) {
                const Segment sg = segment(s);
                input(c, sg);
                frames(c, sg);
            }
            head(c);
            for (size_t s = 0; s < fSchedule.segs.size(); s++) {
                output(c, segment(s));
            }
        });
        // the next frame of the segments that have ended one
        for (size_t s = 0; s < fSchedule.segs.size(); s++) {
            const Segment sg = segment(s);
            work.when((fNow & (sg.L - 1)) == sg.L - 1, [&](FirBlock& c) {
                for (const auto& count : {make_pair("iFrame", sg.sg.nf), make_pair("iAccu", sg.sg.na)}) {
                    const FirExp next = (sg.count(count.first) + 1) % count.second;
                    c.push(IB::genStoreStructVar(count.first + sg.id, next.fValue));
                }
            });
        }
    }

    /// The channel of the element that the slot has : they are in a row, but when some are not read
    FirExp channelOf(FirBlock& c) const
    {
        bool row = true;
        for (size_t i = 0; i < g.fChannels.size(); i++) {
            row = row && g.fChannels[i] == g.fChannels[0] + int(i);
        }
        if (row) {
            return fSlot + g.fChannels[0];
        }
        FirExp channel = g.fChannels[0];
        for (size_t i = 1; i < g.fChannels.size(); i++) {
            channel = firSelect(fSlot == int(i), g.fChannels[i], channel);
        }
        return c.let("iConvChan", channel);
    }

    /// The grain in the first half of the frame, and the zeros of its second half
    void input(FirBlock& c, const Segment& sg) const
    {
        const FirArray fre = sg.array("fFre", 0), fim = sg.array("fFim", 0);
        const FirExp   at    = c.let("iConvAt", (fNow & (sg.L - 1)) - (GR - 1));
        const FirExp   place = c.let("iPlace", (fSlot * sg.sg.nf + sg.count("iFrame")) * sg.W + (at >> 1));
        c.parallel(0, GR / 2, [&](FirBlock& c, FirExp k) {
            const FirExp p = c.let("iPlace", place + k);
            c.store(fre, p, fInputs[k * 2]);
            c.store(fim, p, fInputs[k * 2 + 1]);
            c.store(fre, p + sg.L / 2, firReal(0));
            c.store(fim, p + sg.L / 2, firReal(0));
        });
    }

    /// The units of the frames in flight, the oldest first : the one that started a sizes before the last
    void frames(FirBlock& c, const Segment& sg) const
    {
        const ConvolveSegment& cs = sg.sg;
        const int              L = sg.L, W = sg.W, span = cs.spang * GR;
        const FirExp           at     = c.let("iConvAt", fNow & (L - 1));
        const FirExp           frames = c.let("iFrames", fSlot * (cs.nf * W)), accus = c.let("iAccus", fSlot * (cs.na * W));
        c.loopDown(c.let("iOldest", (FirExp(span - 1) - at) / L), [&](FirBlock& c, FirExp a) {
            const FirExp slot = c.let("iSlot", at / GR + a * (L / GR));
            const FirExp e0 = c.let("iEntry", sg.fTable[slot]), e1 = c.let("iEntry", sg.fTable[slot + 1]);
            c.when(e0 < e1, [&](FirBlock& c) {
                // a multiple of n beyond the ages of the frames keeps the numbers positive
                auto back = [&](const char* count, int n) { return (sg.count(count) - a + (span / L / n + 2) * n) % n; };
                const FirExp ac = c.let("iAc", back("iAccu", cs.na));
                const FirExp fr = c.let("iFrBase", frames + back("iFrame", cs.nf) * W);
                const FirExp ar = c.let("iAcBase", accus + ac * W);
                // the period of the first instant of the frame gives its response
                const FirExp ago   = c.let("iAgo", at + a * L - fNow);
                const FirExp rn    = numberOf(c, firSelect(ago > 0, (ago + (fSchedule.lmax - 1)) / fSchedule.lmax, 0));
                const FirExp given = c.let("iGiven", firSelect(isGiven(rn, g.fCount), 1, 0));
                const FirExp data  = c.let("iSpectra", rn * stride() + fBase + sg.fOffset);
                const Frame  frame{accus,
                                  ac,
                                  sg.array("fFre", fr),
                                  sg.array("fFim", fr),
                                  sg.array("fAre", ar),
                                  sg.array("fAim", ar),
                                  given,
                                  data};
                c.loop(e0, e1, [&](FirBlock& c, FirExp e) { unit(c, sg, frame, e); }, 5);
            });
        });
    }

    /// The rectangle of units at the place e of the table
    void unit(FirBlock& c, const Segment& sg, const Frame& frame, FirExp e) const
    {
        const FirExp stage = c.let("iStage", sg.fTable[e]);
        const FirExp b0 = c.let("iB0", sg.fTable[e + 1]), b1 = c.let("iB1", sg.fTable[e + 2]);
        const FirExp k0 = c.let("iK0", sg.fTable[e + 3]), k1 = c.let("iK1", sg.fTable[e + 4]);
        c.when(stage < 0, [&](FirBlock& c) { product(c, sg, frame, b0, k0, k1); },
               [&](FirBlock& c) {
                   // each stage has its own code
                   c.choose(stage, sg.fStages, [&](FirBlock& c, int st) {
                       const int  kind  = sg.sg.stageKind[st];
                       const bool front = kind < ConvolveSegment::kProd;
                       sg.fFFT.unit(c, fftStage(kind), sg.sg.stageQ[st], front ? frame.fre : frame.are,
                                    front ? frame.fim : frame.aim, b0, b1, k0, k1);
                   });
               });
    }

    /// The product of the bins [k0, k1) of a frame by a part of the response goes to the accumulator of
    /// the frame that comes part sizes later. The last part comes first, and writes it ; without a
    /// response, it writes zeros
    void product(FirBlock& c, const Segment& sg, const Frame& frame, FirExp part, FirExp k0, FirExp k1) const
    {
        const FirExp   to = c.let("iTo", frame.fAccus + ((frame.fNumber + part) % sg.sg.na) * sg.W);
        const FirArray TR = sg.array("fAre", to), TI = sg.array("fAim", to);
        const FirExp   h    = c.let("iPart", frame.fSpectra + part * (2 * sg.W));
        const FirExp   last = part == sg.sg.P - 1;
        auto           bins = [&](FirBlock& c, bool first) {
            c.parallel(k0, k1, [&](FirBlock& c, FirExp p) {
                const FirExp xr = c.letReal("fX", frame.fre[p]), xi = c.letReal("fX", frame.fim[p]);
                const FirExp hr = c.letReal("fH", g.fData[h + p]), hi = c.letReal("fH", g.fData[h + p + sg.W]);
                const FirExp yr = xr * hr - xi * hi, yi = xr * hi + xi * hr;
                c.store(TR, p, first ? yr : TR[p] + yr);
                c.store(TI, p, first ? yi : TI[p] + yi);
            });
        };
        auto silence = [&](FirBlock& c) {
            c.loop(k0, k1, [&](FirBlock& c, FirExp p) {
                c.store(TR, p, firReal(0));
                c.store(TI, p, firReal(0));
            });
        };
        c.when(frame.fGiven == 1,
               [&](FirBlock& c) {
                   c.when(last, [&](FirBlock& c) { bins(c, true); }, [&](FirBlock& c) { bins(c, false); });
               },
               [&](FirBlock& c) { c.when(last, silence); });
    }

    /// The head : what the inputs already there give to the outputs of the next grain. Their ages,
    /// counted from the first of these outputs, are taken by periods, each one with its response
    void head(FirBlock& c) const
    {
        const FirArray past = stateArray("fPast", g.fName)
                                  .at(c.let("iConvPast", fSlot * (2 * fKind.fRing) + g.fHead + fKind.fRing + 1));
        const int oldest = fSchedule.head - 1, lmax = fSchedule.lmax;
        c.loop(0, GR, [&](FirBlock& c, FirExp i) { c.store(fOutputs, i, firReal(0)); });
        c.loop(0, (oldest + lmax - 1) / lmax + 1, [&](FirBlock& c, FirExp b) {
            const FirExp rn = numberOf(c, b);
            c.when(isGiven(rn, g.fCount), [&](FirBlock& c) {
                const FirExp h    = c.let("iConvCoefs", rn * stride() + fBase + GR);
                const FirExp last = c.let("iAge", fNow + 1 + b * lmax);
                const FirExp hi   = c.let("iAge", firSelect(last < oldest, last, oldest));
                const FirExp lo   = c.let("iAge", firSelect(b == 0, 1, fNow + 2 + (b - 1) * lmax));
                // four inputs at a time, then the others
                const FirExp fours = c.let("iAge", lo + (firSelect(hi >= lo, hi - lo + 1, 0) >> 2 << 2));
                c.loop(lo, fours, [&](FirBlock& c, FirExp age) { headInputs(c, past, h, age, 4); }, 4);
                c.loop(fours, hi + 1, [&](FirBlock& c, FirExp age) { headInputs(c, past, h, age, 1); });
            });
        });
    }

    /// The products of n inputs, of the ages age, age + 1..., for the outputs of the next grain
    void headInputs(FirBlock& c, const FirArray& past, FirExp h, FirExp age, int n) const
    {
        vector<FirExp> x;
        for (int j = 0; j < n; j++) {
            x.push_back(c.letReal("fX", past[FirExp(0) - age - j]));
        }
        const FirExp at = c.let("iAt", h + age);
        c.parallel(0, GR, [&](FirBlock& c, FirExp i) {
            const FirExp k   = c.let("iAt", at + i);
            FirExp       sum = x[0] * g.fData[k];
            for (int j = 1; j < n; j++) {
                sum = sum + x[j] * g.fData[k + j];
            }
            c.store(fOutputs, i, fOutputs[i] + sum);
        });
    }

    /// What a segment gives to the outputs of the next grain : the second half of an accumulator plus
    /// the first half of the next one
    void output(FirBlock& c, const Segment& sg) const
    {
        const int L = sg.L, W = sg.W, na = sg.sg.na;
        const int late = (sg.sg.o + L - 1) / L;  // the sizes that hold the offset
        const FirArray are = sg.array("fAre", 0), aim = sg.array("fAim", 0);
        const FirExp at    = c.let("iConvAt", (fNow & (L - 1)) + (1 - sg.sg.o + late * L));
        const FirExp ac    = c.let("iAc", sg.count("iAccu") + at / L + ((late / na + 1) * na - late));
        const FirExp half  = c.let("iHalf", (at & (L - 1)) >> 1);
        const FirExp accus = c.let("iAccus", fSlot * (na * W));
        const FirExp p1    = c.let("iPlace", accus + (ac % na) * W + half);
        const FirExp p0    = c.let("iPlace", accus + ((ac + (na - 1)) % na) * W + half + L / 2);
        c.parallel(0, GR / 2, [&](FirBlock& c, FirExp k) {
            c.store(fOutputs, k * 2, fOutputs[k * 2] + (are[p0 + k] + are[p1 + k]));
            c.store(fOutputs, k * 2 + 1, fOutputs[k * 2 + 1] + (aim[p0 + k] + aim[p1 + k]));
        });
    }
};

/// The work of the groups, now that their channels are known, and their state
void InstructionsCompiler::finishConvolves()
{
    for (auto& entry : fConvolveGroups) {
        ConvolveGroup&          g    = *entry.second;
        const ConvolveKind&     kind = convolveKind(g.fM);
        const ConvolveSchedule& sch  = kind.fSchedule;
        const int               C    = int(g.fChannels.size());

        auto state = [&](const string& name, BasicTyped* type, int size) {
            if (size == 0) {
                pushDeclare(IB::genDecStructVar(name, type));
                pushClearMethod(IB::genStoreStructVar(name, IB::genTypedZero(type)));
            } else {
                pushClearMethod(generateInitArray(name, type, size));  // (declares it too)
            }
        };
        BasicTyped* real = IB::genItFloatTyped();
        BasicTyped* ints = IB::genInt32Typed();
        for (const char* name : {"iNow", "iPeriod", "iHead"}) {
            state(name + g.fName, ints, 0);
        }
        // no response at the start
        const string numbers = "iNumbers" + g.fName;
        pushDeclare(IB::genDecStructVar(numbers, IB::genArrayTyped(ints, sch.nr)));
        BlockInst* clear = IB::genBlockInst();
        FirBlock(clear).loop(0, sch.nr, [&](FirBlock& c, FirExp i) { c.store(FirArray(numbers, Address::kStruct), i, -1); });
        pushClearMethod(clear->fCode.front());
        state("fPast" + g.fName, real, 2 * kind.fRing * C);
        state("fIn" + g.fName, real, sch.grain * C);
        state("fOut" + g.fName, real, sch.grain * C);
        for (size_t s = 0; s < sch.segs.size(); s++) {
            const ConvolveSegment& sg = sch.segs[s];
            const string           id = to_string(s) + "_" + g.fName;
            state("iFrame" + id, ints, 0);
            state("iAccu" + id, ints, 0);
            for (const char* name : {"fFre", "fFim"}) {
                state(name + id, real, C * sg.nf * binsOf(sg.L));
            }
            for (const char* name : {"fAre", "fAim"}) {
                state(name + id, real, C * sg.na * binsOf(sg.L));
            }
        }
        FirBlock work(g.fWork);
        ConvolveWork(this, g).generate(work);
    }
}
