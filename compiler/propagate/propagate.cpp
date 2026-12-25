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

#include "boxslices.hh"
#include "propagate.hh"
#include "Text.hh"
#include "aterm.hh"
#include "exception.hh"
#include "floats.hh"
#include "global.hh"
#include "labels.hh"
#include "names.hh"
#include "ppbox.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "rewrite.hh"
#include "simplify.hh"
#include "xtended.hh"

#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>

////////////////////////////////////////////////////////////////////////
/**
 * propagate : box listOfSignal-> listOfSignal'
 *
 * Propagate a list of signals into a box expression representing a
 * signal processor
 */
///////////////////////////////////////////////////////////////////////

using namespace std;

extern bool gTimingSwitch;

// Why: the old propagation memoization used a hashconsed Tree key
// tree(PROPAGATEPROPERTY, slotenv, path, box, listConvert(lsig)). That is correct, but on large
// parallel structures (FFT512 measured avg_in ~= 684 for boxPar calls) the lookup itself builds a
// huge temporary cons-list for every call, including cache hits. The remaining propagation time was
// therefore dominated by key construction rather than by realPropagate().
//
// How: keep the same logical key, but store it as plain C++ data. Tree is CTree*, and Faust trees
// are hash-consed, so pointer identity is the canonical equality we want. The hash only distributes
// entries in the unordered_map; correctness still comes from PropagateMemoKey::operator== comparing
// every field and every input signal exactly.
// The sampling rate seen where a box is propagated, as a factor of the sampling rate of the
// host : N in an upsampling by N, 1/N in a downsampling by N. It belongs to the region, not
// to its clock : an ondemand and a downsampling may have the same clock. fSamplingFreq is
// multiplied by it, and a program reads it as fconstant(float fClockRatio, ...).
static int gRateUp   = 1;
static int gRateDown = 1;

static int rateGcd(int a, int b)
{
    while (b != 0) {
        const int r = a % b;
        a           = b;
        b           = r;
    }
    return a;
}

/// The sampling rate seen is multiplied by up/down as long as the scope lives
struct RateScope {
    const int fUp, fDown;
    RateScope(int up, int down) : fUp(gRateUp), fDown(gRateDown)
    {
        const int u = gRateUp * up, d = gRateDown * down, g = rateGcd(u, d);
        gRateUp   = u / g;
        gRateDown = d / g;
    }
    ~RateScope()
    {
        gRateUp   = fUp;
        gRateDown = fDown;
    }
};

// The spectral processing whose P is being propagated, when P computes its frames dp > 0
// instants after their ends : a user interface element read in P is then held, SpecHold, so
// that P reads its value at the end of the frame, whatever dp. The clock of the frames is in
// the key of the memo, and a P is propagated under no other scope.
using SpecHoldContext = PropagateScope::Hold;
static std::vector<SpecHoldContext> gSpecHolds;

/// The user interface elements are held by the spectral processing as long as the scope lives
struct SpecHoldScope {
    explicit SpecHoldScope(const SpecHoldContext& c) { gSpecHolds.push_back(c); }
    ~SpecHoldScope() { gSpecHolds.pop_back(); }
};

/// a user interface element, held when it is read in the P of a spectral processing
static Tree heldControl(Tree w)
{
    if (gSpecHolds.empty()) {
        return w;
    }
    const SpecHoldContext& c = gSpecHolds.back();
    return sigSpecHold(c.fClock, c.fTime, w, c.fN, c.fR, c.fD);
}

struct PropagateMemoKey {
    Tree    fClock;  // the current clock : the same box under two clocks gives two results
    int     fRateUp;    // the sampling rate seen, a factor of the rate of the run
    int     fRateDown;
    Tree    fSlotEnv;
    Tree    fPath;
    Tree    fBox;
    siglist fInputs;

    bool operator==(const PropagateMemoKey& other) const
    {
        return fClock == other.fClock && fRateUp == other.fRateUp && fRateDown == other.fRateDown &&
               fSlotEnv == other.fSlotEnv && fPath == other.fPath && fBox == other.fBox &&
               fInputs == other.fInputs;
    }
};

struct PropagateMemoKeyHash {
    static void combine(size_t& seed, size_t value)
    {
        seed ^= value + size_t(0x9e3779b97f4a7c15ULL) + (seed << 6) + (seed >> 2);
    }

    size_t operator()(const PropagateMemoKey& key) const
    {
        size_t seed = 0;
        combine(seed, std::hash<Tree>{}(key.fClock));
        combine(seed, std::hash<int>{}(key.fRateUp * 65599 + key.fRateDown));
        combine(seed, std::hash<Tree>{}(key.fSlotEnv));
        combine(seed, std::hash<Tree>{}(key.fPath));
        combine(seed, std::hash<Tree>{}(key.fBox));
        combine(seed, std::hash<size_t>{}(key.fInputs.size()));
        for (Tree input : key.fInputs) {
            combine(seed, std::hash<Tree>{}(input));
        }
        return seed;
    }
};

class PropagateMemo {
    using Map = std::unordered_map<PropagateMemoKey, siglist, PropagateMemoKeyHash>;

    Map fMap;

   public:
    bool get(const PropagateMemoKey& key, siglist& result)
    {
        auto it = fMap.find(key);
        if (it == fMap.end()) {
            return false;
        }
        result = it->second;
        return true;
    }

    void set(PropagateMemoKey&& key, const siglist& result)
    {
        fMap.emplace(std::move(key), result);
    }

    void clear()
    {
        // Why: unordered_map::clear() destroys entries but may retain a large bucket array after a
        // huge compilation. That would recreate the libfaust lifetime problem we explicitly want
        // to avoid. How: swap with a fresh map at the outer scope boundary to release buckets too.
        Map().swap(fMap);
    }
};

static PropagateMemo gPropagateMemo;

// The bodies of the regions, by the arguments of their propagation, recorded for -sst
static std::unordered_map<PropagateMemoKey, std::vector<RegionBody>, PropagateMemoKeyHash> gRegionBodies;

/// Records the bodies of a region as they are propagated
class BodyRecorder {
    std::vector<RegionBody>* fBodies = nullptr;

   public:
    BodyRecorder(Tree clk, Tree slotenv, Tree path, Tree box, const siglist& lsig)
    {
        if (gGlobal->gSVGStepSamples > 0) {
            fBodies = &gRegionBodies[PropagateMemoKey{clk, gRateUp, gRateDown, slotenv, path, box, lsig}];
            fBodies->clear();
        }
    }
    /// A body of clock clk, in the current rate and under the current holds
    void add(Tree clk, const siglist& ins, int circuit = 0)
    {
        if (fBodies) {
            PropagateScope scope;
            scope.fClock    = clk;
            scope.fRateUp   = gRateUp;
            scope.fRateDown = gRateDown;
            scope.fHolds    = gSpecHolds;
            fBodies->push_back({circuit, scope, ins});
        }
    }
};

// The memo lives as long as one compilation : its entries point to the trees of the
// compilation, deleted with it (global::destroy, libfaust compiles again in the same
// process). It is cleared when a compilation starts and when it ends (global::init,
// global::~global), never between two calls of boxPropagateSig : the evaluator calls it to
// fold a pattern argument to a number, and an argument that grows by one node at every
// level of a recursion would otherwise be propagated again in full at every level.
// The occurrences of the regions of the compilation : a region applied to its inputs,
// propagated once (the memo gives the same signals, and the same clock, to the same
// application), is numbered in the order of the propagation, which is deterministic.
static int gOccurrences = 0;

static int newOccurrence()
{
    return ++gOccurrences;
}

void clearPropagateMemo()
{
    gPropagateMemo.clear();
    gRegionBodies.clear();
    gOccurrences = 0;
}

// Why: -time showed the whole propagation phase, but not whether time was spent in useful
// propagation rules or in memoization overhead. This distinction matters for FFT-like programs
// where large boxPar inputs can make key construction dominate. How: when both -time and the
// FAUST_PROPAGATE_PROFILE environment variable are enabled, accumulate per-box-kind call counts,
// cache hits/misses, inclusive wrapper time, inclusive realPropagate time, and average input arity.
// The profile is diagnostic only and is completely off on normal compiler runs.
struct PropagateProfileEntry {
    size_t calls        = 0;
    size_t hits         = 0;
    size_t misses       = 0;
    size_t inputSignals = 0;
    double totalTime    = 0;
    double realTime     = 0;
};

enum PropagateProfileKind {
    kPropAtom,
    kPropWireCutSlot,
    kPropPrim,
    kPropUI,
    kPropGroup,
    kPropSeq,
    kPropPar,
    kPropSplit,
    kPropMerge,
    kPropRec,
    kPropRoute,
    kPropSymbolic,
    kPropExtended,
    kPropOther,
    kPropCount
};

static PropagateProfileEntry gPropagateProfile[kPropCount];

static bool propagateProfileSwitch()
{
    static bool enabled = getenv("FAUST_PROPAGATE_PROFILE") != nullptr;
    return enabled;
}

static const char* propagateProfileName(int kind)
{
    static const char* names[kPropCount] = {"atom",  "wire/cut/slot", "prim",    "ui",    "group",
                                            "seq",   "par",           "split",   "merge", "rec",
                                            "route", "symbolic",      "xtended", "other"};
    return names[kind];
}

static double profileSecond()
{
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

static int classifyPropagateBox(Tree box)
{
    int    i;
    double r;
    prim0  p0;
    prim1  p1;
    prim2  p2;
    prim3  p3;
    prim4  p4;
    prim5  p5;
    Tree   t1, t2, t3, ff, label, cur, min, max, step, type, name, file, slot, body, chan;

    if (getUserData(box)) {
        return kPropExtended;
    } else if (isBoxInt(box, &i) || isBoxReal(box, &r) || isBoxWaveform(box) ||
               isBoxFConst(box, type, name, file) || isBoxFVar(box, type, name, file) ||
               isBoxEnvironment(box)) {
        return kPropAtom;
    } else if (isBoxCut(box) || isBoxWire(box) || isBoxSlot(box)) {
        return kPropWireCutSlot;
    } else if (isBoxPrim0(box, &p0) || isBoxPrim1(box, &p1) || isBoxPrim2(box, &p2) ||
               isBoxPrim3(box, &p3) || isBoxPrim4(box, &p4) || isBoxPrim5(box, &p5) ||
               isBoxFFun(box, ff)) {
        return kPropPrim;
    } else if (isBoxButton(box, label) || isBoxCheckbox(box, label) ||
               isBoxVSlider(box, label, cur, min, max, step) ||
               isBoxHSlider(box, label, cur, min, max, step) ||
               isBoxNumEntry(box, label, cur, min, max, step) ||
               isBoxVBargraph(box, label, min, max) || isBoxHBargraph(box, label, min, max) ||
               isBoxSoundfile(box, label, chan) || isBoxConvolve(box)) {
        return kPropUI;
    } else if (isBoxVGroup(box, label, t1) || isBoxHGroup(box, label, t1) ||
               isBoxTGroup(box, label, t1)) {
        return kPropGroup;
    } else if (isBoxSeq(box, t1, t2)) {
        return kPropSeq;
    } else if (isBoxPar(box, t1, t2)) {
        return kPropPar;
    } else if (isBoxSplit(box, t1, t2)) {
        return kPropSplit;
    } else if (isBoxMerge(box, t1, t2)) {
        return kPropMerge;
    } else if (isBoxRec(box, t1, t2)) {
        return kPropRec;
    } else if (isBoxRoute(box, t1, t2, t3)) {
        return kPropRoute;
    } else if (isBoxSymbolic(box, slot, body)) {
        return kPropSymbolic;
    } else {
        return kPropOther;
    }
}

static void resetPropagateProfile()
{
    for (auto& entry : gPropagateProfile) {
        entry = PropagateProfileEntry();
    }
}

static void printPropagateProfile()
{
    size_t totalCalls = 0;
    for (const auto& entry : gPropagateProfile) {
        totalCalls += entry.calls;
    }
    if (totalCalls < 1000) {
        return;
    }

    cerr << "\npropagation profile by box kind\n";
    cerr << "kind\tcalls\thits\tmisses\ttotal_s\treal_s\toverhead_s\tavg_in\n";
    for (int i = 0; i < kPropCount; ++i) {
        const auto& entry = gPropagateProfile[i];
        if (entry.calls == 0) {
            continue;
        }
        double avgIn    = double(entry.inputSignals) / double(entry.calls);
        double overhead = entry.totalTime - entry.realTime;
        cerr << propagateProfileName(i) << '\t' << entry.calls << '\t' << entry.hits << '\t'
             << entry.misses << '\t' << entry.totalTime << '\t' << entry.realTime << '\t'
             << overhead << '\t' << avgIn << '\n';
    }
}

// Private Implementation
//------------------------

//! mix a list of signals on n bus
static siglist mix(const siglist& lsig, int nbus)
{
    int nlines = (int)lsig.size();

    siglist dst(nbus);

    for (int b = 0; b < nbus; b++) {
        Tree t = (b < nlines) ? lsig[b] : sigInt(0);
        for (int i = b + nbus; i < nlines; i += nbus) {
            t = sigAdd(t, lsig[i]);
        }
        dst[b] = t;
    }
    return dst;
}

//! split a list of signals on n bus
static siglist split(const siglist& inputs, int nbus)
{
    int nlines = (int)inputs.size();

    siglist outputs(nbus);

    for (int b = 0; b < nbus; b++) {
        outputs[b] = inputs[b % nlines];
    }
    return outputs;
}

//! build a list of n projections of a recursive group
static siglist makeSigProjList(Tree t, int n)
{
    siglist l(n);
    for (int i = 0; i < n; i++) {
        Tree clk = clkSamples();
        Tree y   = sigProj(i, t);
        l[i]     = sigDelay0(clk, y);
    }
    return l;
}

//! build a list of n mem projections of a recursive group
static siglist makeMemSigProjList(Tree clk, Tree t, int n)
{
    siglist l(n);
    for (int i = 0; i < n; i++) {
        Tree y   = sigProj(i, t);
        l[i]     = sigDelay1(clk, y);
    }
    return l;
}

/**
 * An operation applied to numbers is folded where it is propagated. An operation that
 * counts time carries its clock : in a region, folding it there would also rewrite the
 * cadence that its clock carries, in that one occurrence of the clock and in no other,
 * and the operation would no longer be on the clock of its region. It is left to the
 * normal form, that rewrites every occurrence of a clock in the same way.
 */
static bool foldsHere(Tree clk, bool timed)
{
    return !timed || (clk == clkSamples());
}

/**
 * The content of a table written in a region, computed outside every region : the clock of
 * the samples replaces the current clock wherever the signal of the generator carries it.
 * (The clock proper to a table, derived from the root clock, is not introduced yet : a
 * generator is on the clock of the samples, as it is outside a region.)
 */
static Tree outOfRegions(Tree clk, Tree init)
{
    if (clk == clkSamples()) {
        return init;
    }
    // (The content keeps the sampling rate seen in the region : the rate belongs to the
    // region, not to its clock. A program in a downsampling by N, run at N times its rate,
    // fills its tables as it does alone.)
    Tree samples = clkSamples();
    return treeRewrite(init, [clk, samples](Tree t) -> Tree { return (t == clk) ? samples : t; });
}

static inline siglist makeList(Tree t)
{
    siglist l(1);
    l[0] = t;
    return l;
}

static siglist listRange(const siglist& l, int i, int j)
{
    siglist r(j - i);
    for (int x = i; x < j; x++) {
        r[x - i] = l[x];
    }
    return r;
}

static siglist listConcat(const siglist& a, const siglist& b)
{
    int     n1 = (int)a.size();
    int     n2 = (int)b.size();
    siglist r(n1 + n2);

    for (int x = 0; x < n1; x++) {
        r[x] = a[x];
    }
    for (int x = 0; x < n2; x++) {
        r[x + n1] = b[x];
    }
    return r;
}

static siglist listLift(const siglist& l)
{
    int     n = (int)l.size();
    siglist r(n);

    for (int i = 0; i < n; i++) {
        r[i] = lift(l[i]);
    }
    return r;
}

/**
 * Propagate a list of signals into a block diagram.
 *
 * @param slotenv environment associating slots and signals
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */
static siglist realPropagate(Tree clk, Tree slotenv, Tree path, Tree box, const siglist& lsig);

// Collect the leaf numbers of tree l into vector v.
// return true if l is a number or a parallel tree of numbers.
/**
 * The primitive that a foreign function declares, or nullptr.
 *
 * The six hyperbolic functions have no word in the language : a program reaches them by
 * declaring the C function, as maths.lib does :
 *
 *     tanh = ffunction(float tanhf|tanh|tanhl (float), <math.h>, "");
 *
 * Such a declaration is the primitive, and not a function the compiler knows nothing of,
 * exactly when the call that the primitive emits is the call that the declaration asks for :
 * the name declared for the precision of the compilation is the name of the primitive with
 * the suffix of this precision (tanhf in single precision), the header is the one of the C
 * library, no library is to be linked, and the function takes one real and gives a real.
 * Any other declaration stays a foreign function.
 */
static xtended* hyperbolicPrimitive(Tree ff)
{
    if (ffarity(ff) != 1 || ffrestype(ff) != kReal || ffargtype(ff, 0) != kReal) {
        return nullptr;
    }
    const string incfile = ffincfile(ff);
    if ((incfile != "<math.h>" && incfile != "<cmath>") || string(fflibfile(ff)) != "\"\"") {
        return nullptr;
    }
    const string funname = ffname(ff);
    for (xtended* xt : {gGlobal->gSinhPrim, gGlobal->gCoshPrim, gGlobal->gTanhPrim,
                        gGlobal->gAsinhPrim, gGlobal->gAcoshPrim, gGlobal->gAtanhPrim}) {
        if (funname == xt->sname() + isuffix()) {
            return xt;
        }
    }
    return nullptr;
}

static bool isIntTree(Tree l, vector<int>& v)
{
    int    n;
    double r;
    Tree   x, y;

    if (isBoxInt(l, &n)) {
        v.push_back(n);
        return true;

    } else if (isBoxReal(l, &r)) {
        v.push_back(int(r));
        return true;

    } else if (isBoxPar(l, x, y)) {
        return isIntTree(x, v) && isIntTree(y, v);

    } else {
        stringstream error;
        error << "ERROR : file " << __FILE__ << ':' << __LINE__
              << ", not a valid list of numbers : " << boxpp(l) << endl;
        throw faustexception(error.str());
    }
}

/**
 * Propagate a list of signals into a block diagram. Actual function.
 *
 * @param slotenv environment associating slots and signals
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */
static siglist realPropagate(Tree clk, Tree slotenv, Tree path, Tree box, const siglist& lsig)
{
    int    i;
    double r;
    prim0  p0;
    prim1  p1;
    prim2  p2;
    prim3  p3;
    prim4  p4;
    prim5  p5;

    Tree t1, t2, t3, ff, label, cur, min, max, step, type, name, file, slot, body, chan;
    tvec wf;

    xtended* xt = (xtended*)getUserData(box);

    // Extended Primitives

    if (xt) {
        faustassert(lsig.size() == xt->arity());
        return makeList(xt->computeSigOutput(lsig));
    }

    // Numbers and Constants

    else if (isBoxInt(box, &i)) {
        faustassert(lsig.size() == 0);
        return makeList(sigInt(i));
    } else if (isBoxReal(box, &r)) {
        faustassert(lsig.size() == 0);
        return makeList(sigReal(r));
    }

    // A Waveform has two outputs it size and a period signal representing its content

    else if (isBoxWaveform(box)) {
        faustassert(lsig.size() == 0);
        const tvec br = box->branches();
        siglist   size    = makeList(sigInt(int(br.size())));
        siglist   content = makeList(sigWaveform(clk, br));
        return listConcat(size, content);
    }

    else if (isBoxFConst(box, type, name, file)) {
        faustassert(lsig.size() == 0);
        if (string(tree2str(name)) == "fClockRatio") {
            // The rate of the clock where the box is propagated, as a factor of the rate of the
            // host : up/down, 1 outside the upsamplings and downsamplings. A library that bounds
            // the rate of the host multiplies its bounds by this ratio, since fSamplingFreq below
            // is already the rate of the clock : the ratio is exact and known at compile time,
            // there is nothing to bound in it.
            if (gRateDown == 1 && tree2int(type) == kInt) {
                return makeList(sigInt(gRateUp));
            }
            return makeList(sigReal(double(gRateUp) / double(gRateDown)));
        }
        Tree sr = sigFConst(type, name, file);
        if ((gRateUp != 1 || gRateDown != 1) && string(tree2str(name)) == "fSamplingFreq") {
            // the sampling rate, in an upsampling or a downsampling : the rate seen there
            Tree seen = sr;
            if (gRateUp != 1) {
                Tree up = sigInt(gRateUp);
                seen    = sigMul(seen, up);
            }
            if (gRateDown != 1) {
                Tree down = sigInt(gRateDown);
                seen      = sigDiv(seen, down);
            }
            return makeList(seen);
        }
        return makeList(sr);
    }

    else if (isBoxFVar(box, type, name, file)) {
        faustassert(lsig.size() == 0);
        return makeList(sigFVar(type, name, file));
    }

    // Wire and Cut

    else if (isBoxCut(box)) {
        faustassert(lsig.size() == 1);
        return siglist();
    }

    else if (isBoxWire(box)) {
        faustassert(lsig.size() == 1);
        return lsig;
    }

    // Slots and Symbolic Boxes

    else if (isBoxSlot(box)) {
        Tree sig;
        faustassert(lsig.size() == 0);
        if (!searchEnv(box, sig, slotenv)) {
            sig = sigInput(++gGlobal->gDummyInput);
        }
        return makeList(sig);
    }

    else if (isBoxSymbolic(box, slot, body)) {
        faustassert(lsig.size() > 0);
        return propagate(clk, pushEnv(slot, lsig[0], slotenv), path, body,
                         listRange(lsig, 1, (int)lsig.size()));
    }

    // Primitives

    else if (isBoxPrim0(box, &p0)) {
        faustassert(lsig.size() == 0);
        return makeList(p0());
    }

    else if (isBoxPrim1(box, &p1)) {
        faustassert(lsig.size() == 1);
        // ' counts time : it is written on the current clock
        Tree r = (p1 == &primDelay1) ? sigDelay1(clk, lsig[0]) : p1(lsig[0]);
        num  n;
        return makeList((isNum(lsig[0], n) && foldsHere(clk, p1 == &primDelay1)) ? simplify(r) : r);
    }

    else if (isBoxPrim2(box, &p2)) {
        // cerr << "prim2 receive : " << ppsig(lsig) << endl;
        faustassert(lsig.size() == 2);
        if (p2 == &sigEnable) {
            if (gGlobal->gEnableFlag) {
                // special case for sigEnable that requires a transformation
                // enable(X,Y) -> sigControl(X*Y, Y!=0)
                Tree prod = sigMul(lsig[0], lsig[1]);
                Tree cond = sigNE(lsig[1], sigReal(0.0));
                return makeList(sigControl(prod, cond));
            } else {
                // If gEnableFlag is false we replace enable by a simple multiplication
                return makeList(sigMul(lsig[0], lsig[1]));
            }
        } else if (p2 == &sigControl) {
            if (gGlobal->gEnableFlag) {
                // special case for sigControl that requires a transformation
                // control(X,Y) -> sigControl(X, Y!=0)
                return makeList(sigControl(lsig[0], sigNE(lsig[1], sigReal(0.0))));
            } else {
                // If gEnableFlag is false we replace control by identity function
                return makeList(lsig[0]);
            }
        } else {
            // @ and prefix count time : they are written on the current clock
            Tree r = (p2 == &primDelay)    ? sigDelay(clk, lsig[0], lsig[1])
                     : (p2 == &primPrefix) ? sigPrefix(clk, lsig[0], lsig[1])
                                           : p2(lsig[0], lsig[1]);
            num        n, m;
            const bool timed = (p2 == &primDelay) || (p2 == &primPrefix);
            return makeList((isNum(lsig[0], n) && isNum(lsig[1], m) && foldsHere(clk, timed)) ? simplify(r) : r);
        }
    }

    else if (isBoxPrim3(box, &p3)) {
        faustassert(lsig.size() == 3);
        if (p3 == &sigReadOnlyTable) {
            // the content of a table is computed outside the region where the table is read
            return makeList(sigReadOnlyTable(lsig[0], outOfRegions(clk, lsig[1]), lsig[2]));
        }
        return makeList(p3(lsig[0], lsig[1], lsig[2]));
    }

    else if (isBoxPrim4(box, &p4)) {
        faustassert(lsig.size() == 4);
        return makeList(p4(lsig[0], lsig[1], lsig[2], lsig[3]));
    }

    else if (isBoxPrim5(box, &p5)) {
        if (p5 == &sigWriteReadTable) {
            // a table that is written is a memory on the current clock ; its initial
            // content is computed outside the region
            Tree init = outOfRegions(clk, lsig[1]);
            Tree gen  = sigGen(init);
            Tree tbl  = sigWRTbl(clk, lsig[0], gen, lsig[2], lsig[3]);
            return makeList(sigRDTbl(tbl, lsig[4]));
        }
        return makeList(p5(lsig[0], lsig[1], lsig[2], lsig[3], lsig[4]));
    }

    else if (isBoxFFun(box, ff)) {
        faustassert(int(lsig.size()) == ffarity(ff));
        if (lsig.empty() && clk != clkSamples()) {
            // a foreign function without argument counts time, and does not carry its clock yet
            stringstream error;
            error << "ERROR : the foreign function '" << ffname(ff)
                  << "' has no argument : it is not supported yet in a clock region" << endl;
            throw faustexception(error.str());
        }
        if (xtended* xt = hyperbolicPrimitive(ff)) {
            return makeList(xt->computeSigOutput(lsig));
        }
        return makeList(sigFFun(ff, listConvert(lsig)));
    }

    // User Interface Widgets

    else if (isBoxButton(box, label)) {
        faustassert(lsig.size() == 0);
        return makeList(heldControl(sigButton(normalizePath(cons(label, path)))));
    }

    else if (isBoxCheckbox(box, label)) {
        faustassert(lsig.size() == 0);
        return makeList(heldControl(sigCheckbox(normalizePath(cons(label, path)))));
    }

    else if (isBoxVSlider(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(heldControl(sigVSlider(normalizePath(cons(label, path)), cur, min, max, step)));
    }

    else if (isBoxHSlider(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(heldControl(sigHSlider(normalizePath(cons(label, path)), cur, min, max, step)));
    }

    else if (isBoxNumEntry(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(heldControl(sigNumEntry(normalizePath(cons(label, path)), cur, min, max, step)));
    }

    else if (isBoxVBargraph(box, label, min, max)) {
        faustassert(lsig.size() == 1);
        return makeList(sigVBargraph(normalizePath(cons(label, path)), min, max, lsig[0]));
    }

    else if (isBoxHBargraph(box, label, min, max)) {
        faustassert(lsig.size() == 1);
        return makeList(sigHBargraph(normalizePath(cons(label, path)), min, max, lsig[0]));
    }

    else if (isBoxSoundfile(box, label, chan)) {
        faustassert(lsig.size() == 2);
        Tree    soundfile = sigSoundfile(normalizePath(cons(label, path)));
        Tree    part      = lsig[0];
        int     c         = tree2int(chan);
        siglist lsig2(c + 2);
        lsig2[0] = sigSoundfileLength(soundfile, part);
        lsig2[1] = sigSoundfileRate(soundfile, part);

        // compute bound limited read index : int(max(0, min(ridx,length-1)))
        Tree zero = sigInt(0);
        Tree last = sigMin(lsig[1], sigSub(lsig2[0], sigInt(1)));
        Tree ridx = sigMax(zero, last);
        for (int i1 = 0; i1 < c; i1++) {
            lsig2[i1 + 2] = sigSoundfileBuffer(soundfile, sigInt(i1), part, ridx);
        }
        return lsig2;
    }

    else if (Tree cm; isBoxConvolve(box, label, chan, cm)) {
        // channel c of the input convolved with channel c of the current response ; the n
        // channels share the path of the element
        const int n = tree2int(chan);
        const int m = tree2int(cm);
        faustassert(int(lsig.size()) == n);
        if (clk != clkSamples()) {
            throw faustexception("ERROR : convolve(\"" + std::string(tree2str(label)) +
                                 "\", ...) is used inside a clock region (ondemand, upsampling, "
                                 "downsampling, interleaved, oneof, spectral) : it must be outside every region\n");
        }
        Tree    where = normalizePath(cons(label, path));
        siglist out(n);
        for (int c = 0; c < n; c++) {
            out[c] = sigConvolve(where, c, n, m, lsig[c]);
        }
        return out;
    }

    // User Interface Groups

    else if (isBoxVGroup(box, label, t1)) {
        return propagate(clk, slotenv, cons(cons(tree(0), label), path), t1, lsig);
    }

    else if (isBoxHGroup(box, label, t1)) {
        return propagate(clk, slotenv, cons(cons(tree(1), label), path), t1, lsig);
    }

    else if (isBoxTGroup(box, label, t1)) {
        return propagate(clk, slotenv, cons(cons(tree(2), label), path), t1, lsig);
    }

    // Block Diagram Composition Algebra

    else if (isBoxSeq(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        faustassert(out1 == in2);
        return propagate(clk, slotenv, path, t2, propagate(clk, slotenv, path, t1, lsig));
    }

    else if (isBoxPar(box, t1, t2)) {
        // No restriction in connection. The leaves of the tree of parallel compositions are
        // propagated left to right, each with its slice of the inputs : par(i, n, e) nests n
        // compositions, and a recursion would keep the n suffixes of the inputs alive at once,
        // n^2 signals, on n frames of the stack.
        siglist           out;
        int               first = 0;
        std::vector<Tree> todo{t2, t1};  // the next leaf on top
        while (!todo.empty()) {
            Tree b = todo.back();
            todo.pop_back();
            Tree b1, b2;
            if (isBoxPar(b, b1, b2)) {
                todo.push_back(b2);
                todo.push_back(b1);
                continue;
            }
            int in, o;
            getBoxType(b, &in, &o);
            siglist l = propagate(clk, slotenv, path, b, listRange(lsig, first, first + in));
            first += in;
            out.insert(out.end(), l.begin(), l.end());
        }
        return out;
    }

    else if (isBoxSplit(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l1 = propagate(clk, slotenv, path, t1, lsig);
        siglist l2 = split(l1, in2);
        return propagate(clk, slotenv, path, t2, l2);
    }

    else if (isBoxMerge(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l1 = propagate(clk, slotenv, path, t1, lsig);
        siglist l2 = mix(l1, in2);
        return propagate(clk, slotenv, path, t2, l2);
    }

    else if (isBoxRec(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // The environment must also be lifted
        Tree slotenv2 = lift(slotenv);
        // the current clock holds signals, its cadences : it goes under the group as they do
        Tree clk2     = lift(clk);
        // and so does the clock of the spectral processing that holds the controls
        std::unique_ptr<SpecHoldScope> held;
        if (!gSpecHolds.empty()) {
            SpecHoldContext h = gSpecHolds.back();
            h.fClock          = lift(h.fClock);
            h.fTime           = lift(h.fTime);
            held.reset(new SpecHoldScope(h));
        }

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l0 = makeMemSigProjList(clk2, ref(1), in2);
        siglist l1 = propagate(clk2, slotenv2, path, t2, l0);
        siglist l2 = propagate(clk2, slotenv2, path, t1, listConcat(l1, listLift(lsig)));
        Tree    g  = rec(listConvert(l2));

        // Compute output list of recursive signals
        siglist ol(out1);  // output list
        int     p = 0;     // projection number

        for (const auto& exp : l2) {
            if (exp->aperture() > 0) {
                // it is a regular recursive expression branch
                Tree y   = sigProj(p, g);
                ol[p]    = sigDelay0(clk, y);
            } else {
                // this expression is a closed term,
                // it doesn't need to be inside this recursion group.
                // cerr << "degenerate recursion " << exp << endl;
                ol[p] = exp;
            }
            p++;
        }

        return ol;
    }

    else if (isBoxEnvironment(box)) {
        faustassert(lsig.size() == 0);
        return siglist();

    } else if (isBoxOndemand(box, t1)) {
        // The rule of the region : the first input gives the cadence r, the body is propagated
        // under the current clock extended by r, and each output is brought back on the
        // current clock by an exit. A cadence that is the constant 1 makes no region : the
        // clock is the current one, and there is no exit.
        // The cadence of an ondemand is its demand h converted to an integer : a demand that
        // is a real signal, a button, is written as it is. The conversion of an integer is
        // removed by the normal form, the conversion of a number is made here.
        faustassert(lsig.size() >= 1);
        Tree    r    = sigIntCast(lsig[0]);
        if (int demand; isSigInt(r, &demand) && demand != 0 && demand != 1) {
            stringstream error;
            error << "ERROR : the demand of an 'ondemand' must be a signal in [0, 1], it is the constant "
                  << demand << endl;
            throw faustexception(error.str());
        }
        siglist rest = listRange(lsig, 1, (int)lsig.size());
        Tree    c    = clkDerive(clk, r, newOccurrence());
        BodyRecorder(clk, slotenv, path, box, lsig).add(c, rest);
        if (c == clk) {
            return propagate(clk, slotenv, path, t1, rest);
        }
        siglist ys = propagate(c, slotenv, path, t1, rest);
        siglist outs(ys.size());
        for (size_t k = 0; k < ys.size(); k++) {
            outs[k] = sigUp(c, ys[k]);
        }
        return outs;

    } else if (const char* region = isBoxClockRegion(box, t1)) {
        // upsampling(C)(N) and downsampling(C)(N) : the same rule of the region, N being a
        // constant. The cadence of an upsampling is N : C has N instants in each instant of
        // the current clock, and sees a sampling rate N times higher. The cadence of a
        // downsampling is 1 one instant out of N, when a counter modulo N written on the
        // current clock is 0 : C sees a sampling rate N times lower. N = 1 makes no region.
        faustassert(lsig.size() >= 1);
        int N;
        if (!isSigInt(lsig[0], &N) || N < 1) {
            stringstream error;
            error << "ERROR : the factor of an '" << region << "' must be a constant integer, 1 or more : "
                  << ppsig(lsig[0], MAX_ERROR_SIZE) << endl;
            throw faustexception(error.str());
        }
        siglist rest = listRange(lsig, 1, (int)lsig.size());
        BodyRecorder bodies(clk, slotenv, path, box, lsig);
        if (N == 1) {
            bodies.add(clk, rest);
            return propagate(clk, slotenv, path, t1, rest);
        }
        const bool up = string(region) == "upsampling";
        Tree       r;
        if (up) {
            r = sigInt(N);
        } else {
            // t mod N at the instant t of the current clock : ((+(1) : %(N)) ~ _)'
            Tree    one   = boxInt(1);
            Tree    size  = boxInt(N);
            Tree    add   = boxPrim2(sigAdd);
            Tree    rem   = boxPrim2(sigRem);
            Tree    mem   = boxPrim1(primDelay1);
            Tree    wire  = boxWire();
            Tree    plus1 = boxPar(wire, one);
            Tree    modn  = boxPar(wire, size);
            Tree    tail  = boxSeq(modn, rem);
            Tree    count = boxSeq(add, tail);
            Tree    step  = boxSeq(plus1, count);
            Tree    cycle = boxRec(step, wire);
            Tree    phase = boxSeq(cycle, mem);
            siglist ph    = propagate(clk, slotenv, path, phase, siglist());
            Tree    zero  = sigInt(0);
            r             = sigEQ(ph[0], zero);
        }
        Tree      c = clkDerive(clk, r, newOccurrence());
        RateScope seen(up ? N : 1, up ? 1 : N);
        bodies.add(c, rest);
        siglist   ys = propagate(c, slotenv, path, t1, rest);
        siglist   outs(ys.size());
        for (size_t k = 0; k < ys.size(); k++) {
            outs[k] = sigUp(c, ys[k]);
        }
        return outs;

    } else if (isBoxInterleaved(box, t1, t2, t3)) {
        // The rule of the frames. interleaved(n, m, C) gives to C, once per frame of k instants,
        // the k samples of each input, and unrolls the k results of each output over the k
        // instants that follow : a latency of k - 1. The clock of C is the current clock
        // extended by the cadence of the frames, 1 at the last instant of each frame.
        // Its two operations :
        //  - the sample j of an input x is Unbraid(c, phase, x, j, k), that is worth x delayed
        //    by k-1-j instants and seen from the clock of C : the samples of a frame are kept
        //    in the buffer of the frame of the input ;
        //  - an output is, at the instant t, the exit of the result j = (t + 1) mod k :
        //    Braid(c, phase, results), whose results are kept in the buffer of a frame.
        int n, m, ins, outs;
        const bool sizes = isBoxInt(t1, &n) && isBoxInt(t2, &m);
        faustassert(sizes);
        getBoxType(t3, &ins, &outs);
        const int k = ins / n;
        faustassert(k >= 2 && (int)lsig.size() == n && outs == k * m);

        // the phase, (t + 1) mod k at the instant t of the current clock : (+(1) : %(k)) ~ _
        Tree    one    = boxInt(1);
        Tree    size   = boxInt(k);
        Tree    add    = boxPrim2(sigAdd);
        Tree    rem    = boxPrim2(sigRem);
        Tree    wire   = boxWire();
        Tree    plus1  = boxPar(wire, one);
        Tree    modk   = boxPar(wire, size);
        Tree    tail   = boxSeq(modk, rem);
        Tree    count  = boxSeq(add, tail);
        Tree    step   = boxSeq(plus1, count);
        Tree    cycle  = boxRec(step, wire);
        siglist ph     = propagate(clk, slotenv, path, cycle, siglist());
        Tree    phase  = ph[0];
        Tree    zero   = sigInt(0);
        Tree    r      = sigEQ(phase, zero);
        Tree    c      = clkDerive(clk, r, newOccurrence());

        siglist frame;
        for (Tree x : lsig) {
            for (int j = 0; j < k; j++) {
                frame.push_back(sigUnbraid(c, phase, x, j, k));
            }
        }
        BodyRecorder(clk, slotenv, path, box, lsig).add(c, frame);
        siglist ys = propagate(c, slotenv, path, t3, frame);
        siglist braided(m);
        for (int b = 0; b < m; b++) {
            tvec results(ys.begin() + b * k, ys.begin() + b * k + k);
            braided[b] = sigBraid(c, phase, results);
        }
        return braided;

    } else if (isBoxOneOf(box, t1, t2, t3)) {
        // The rule of the choice. In oneof(P, Q, C), C is the parallel composition of n circuits
        // P -> Q. The first input, converted to an integer and saturated in [0, n-1], is the
        // selector sel ; the circuit number i is propagated on the P other inputs under the
        // current clock extended by the cadence sel == i, and the output q of the choice is
        // OneOf(sel, clocks, results), the result q of the circuit that runs. The clocks of a
        // choice have one occurrence. A constant selector makes no region : the circuit it
        // names is propagated under the current clock, and the others are not.
        int p, q, ins, outs;
        const bool sizes = isBoxInt(t1, &p) && isBoxInt(t2, &q);
        faustassert(sizes);
        getBoxType(t3, &ins, &outs);
        const int n = (p > 0) ? ins / p : outs / q;
        faustassert(n >= 2 && ins == n * p && outs == n * q && (int)lsig.size() == p + 1);

        const siglist     xs = listRange(lsig, 1, p + 1);
        std::vector<Tree> slices;
        const bool        sliced  = boxSlices(t3, p, q, slices);
        auto              circuit = [&](Tree c, int i) -> siglist {
            if (sliced) {
                return propagate(c, slotenv, path, slices[i], xs);
            }
            // C is not written as a parallel composition of its circuits : it is propagated
            // whole, each circuit receiving the same inputs, and the slice i is kept. The other
            // circuits do not reach it (areBoxSlicesIndependent)
            siglist all;
            for (int k = 0; k < n; k++) {
                all.insert(all.end(), xs.begin(), xs.end());
            }
            const siglist ys = propagate(c, slotenv, path, t3, all);
            return listRange(ys, i * q, (i + 1) * q);
        };

        BodyRecorder bodies(clk, slotenv, path, box, lsig);
        Tree         sel = sigIntCast(lsig[0]);
        if (int i; isSigInt(sel, &i)) {
            const int k = std::min(std::max(i, 0), n - 1);
            bodies.add(clk, xs, k);
            return circuit(clk, k);
        }
        Tree zero = sigInt(0);
        Tree last = sigInt(n - 1);
        Tree low  = gGlobal->gMaxPrim->computeSigOutput({zero, sel});
        sel       = gGlobal->gMinPrim->computeSigOutput({last, low});
        const int            occurrence = newOccurrence();
        tvec                 clks;
        std::vector<siglist> results;
        for (int i = 0; i < n; i++) {
            Tree num = sigInt(i);
            Tree r   = sigEQ(sel, num);
            Tree c   = clkDerive(clk, r, occurrence);
            clks.push_back(c);
            bodies.add(c, xs, i);
            results.push_back(circuit(c, i));
        }
        siglist chosen(q);
        for (int k = 0; k < q; k++) {
            tvec ys;
            for (int i = 0; i < n; i++) {
                ys.push_back(results[i][k]);
            }
            chosen[k] = sigOneOf(sel, clks, ys);
        }
        return chosen;

    } else if (Tree t4; isBoxSpectral(box, t1, t2, t3, t4)) {
        // The rule of the spectral processing. spectral(N, R, d, P) gives to P, once per hop of
        // h = N/R instants, the N/2 + 1 bins of the real FFT of the N last samples of each input,
        // windowed : SpecBin(c, time, x, N, R, d, b). The results of P are, for each output, the
        // bins of a frame, transformed back, windowed, and added to the output from d instants
        // after the end of the frame on : SpecOut(c, time, N, R, d, ys). The clock c of P is the
        // current clock extended by the cadence of the hops : 1 dp instants after the end of each
        // frame (spectralLayout, signals.hh). time = (t + 1) mod L at the instant t of the current
        // clock places the samples in the buffers of the frames. The imaginary parts of the bins 0
        // and N/2 are 0 at the entry of P, and ignored at its exit. P reads the user interface
        // elements at the end of its frame, whatever dp : with dp > 0, each one is held there,
        // SpecHold(c, time, w, N, R, d).
        int        n, r, d, ins, outs;
        const bool sizes = isBoxInt(t1, &n) && isBoxInt(t2, &r) && isBoxInt(t3, &d);
        faustassert(sizes);
        getBoxType(t4, &ins, &outs);
        const int w = n + 2;
        const int h = n / r;
        faustassert(ins % w == 0 && outs % w == 0 && (int)lsig.size() == ins / w);
        const SpectralLayout layout = spectralLayout(n, r, d);
        const int            span   = layout.span;

        // the time, (t + 1) mod L at the instant t of the current clock, L a power of 2 :
        // (+(1) : &(L - 1)) ~ _
        Tree    one   = boxInt(1);
        Tree    size  = boxInt(span - 1);
        Tree    add   = boxPrim2(sigAdd);
        Tree    rem   = boxPrim2(sigAND);
        Tree    wire  = boxWire();
        Tree    plus1 = boxPar(wire, one);
        Tree    modl  = boxPar(wire, size);
        Tree    tail  = boxSeq(modl, rem);
        Tree    count = boxSeq(add, tail);
        Tree    step  = boxSeq(plus1, count);
        Tree    cycle = boxRec(step, wire);
        siglist tm    = propagate(clk, slotenv, path, cycle, siglist());
        Tree    time  = tm[0];
        Tree hop   = sigInt(h - 1);
        Tree inhop = sigAND(time, hop);  // time mod h, h a power of 2
        Tree when  = sigInt(layout.dp);
        Tree cad   = sigEQ(inhop, when);
        if (layout.dp > 0) {
            // time is dp at the instant dp - 1, the instant of P of a frame entirely in the past,
            // which has none : the cadence starts at the instant of P of the first frame, h - 1 + dp,
            // where time is h + dp. started = (\(f, x).(f | (x == h + dp))) ~ _ on time
            Tree    first = boxInt(h + layout.dp);
            Tree    isEq  = boxPrim2(sigEQ);
            Tree    isOr  = boxPrim2(sigOR);
            Tree    test  = boxPar(wire, first);
            Tree    reach = boxSeq(test, isEq);
            Tree    both  = boxPar(wire, reach);
            Tree    latch = boxSeq(both, isOr);
            Tree    hold  = boxRec(latch, wire);
            siglist st    = propagate(clk, slotenv, path, hold, tm);
            cad           = sigAND(cad, st[0]);
        }
        Tree c     = clkDerive(clk, cad, newOccurrence());

        siglist bins;
        for (Tree x : lsig) {
            for (int b = 0; b < w; b++) {
                if (b == 1 || b == n + 1) {
                    bins.push_back(sigReal(0.0));
                } else {
                    bins.push_back(sigSpecBin(c, time, x, n, r, d, b));
                }
            }
        }
        // P computes the frame m at t_m + dp : with dp > 0, its controls are held from t_m on
        siglist      ys;
        BodyRecorder bodies(clk, slotenv, path, box, lsig);
        if (layout.dp > 0) {
            SpecHoldScope held({c, time, n, r, d});
            bodies.add(c, bins);
            ys = propagate(c, slotenv, path, t4, bins);
        } else {
            bodies.add(c, bins);
            ys = propagate(c, slotenv, path, t4, bins);
        }
        siglist results(outs / w);
        for (int o = 0; o < outs / w; o++) {
            tvec frame(ys.begin() + o * w, ys.begin() + o * w + w);
            frame[1]     = sigReal(0.0);
            frame[n + 1] = sigReal(0.0);
            results[o]   = sigSpecOut(c, time, n, r, d, frame);
        }
        return results;

    } else if (isBoxRoute(box, t1, t2, t3)) {
        int         ins, outs;
        vector<int> route;
        siglist     outsigs;
        // ins, outs, route are casted to int in realeval
        if (isBoxInt(t1, &ins) && isBoxInt(t2, &outs) && isIntTree(t3, route)) {
            // initialize output signals
            for (int i1 = 0; i1 < outs; i1++) {
                outsigs.push_back(sigInt(0));
            }

            // route propagation
            size_t m = route.size() - 1;
            for (size_t i1 = 0; i1 < m; i1 += 2) {
                int src = route[i1];
                int dst = route[i1 + 1];
                if ((dst > 0) & (dst <= outs)) {
                    // we have a destination
                    Tree exp = outsigs[dst - 1];
                    if ((src > 0) & (src <= ins)) {
                        // we have a source
                        outsigs[dst - 1] = simplifyingAdd(exp, lsig[src - 1]);
                    }
                }
            }
            return outsigs;

        } else {
            stringstream error;
            error << "ERROR : file " << __FILE__ << ':' << __LINE__
                  << ", invalid route expression : " << boxpp(box) << endl;
            throw faustexception(error.str());
        }
    }
    cerr << "ASSERT : file " << __FILE__ << ':' << __LINE__
         << ", unrecognised box expression : " << boxpp(box) << endl;
    faustassert(false);

    return siglist();
}

//------------------
// Public Interface
//------------------

/**
 * Propagate a list of signals into a block diagram. Do memoization.
 *
 * @param slotenv environment associating slots and signals
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */

siglist propagate(Tree slotenv, Tree path, Tree box, const siglist& lsig)
{
    return propagate(clkSamples(), slotenv, path, box, lsig);
}

siglist propagate(Tree clk, Tree slotenv, Tree path, Tree box, const siglist& lsig)
{
    FAUST_STATS_DO(gGlobal->gStats.fPropagateCalls++);

    int    profileKind  = kPropOther;
    double profileStart = 0;
    if (gTimingSwitch && propagateProfileSwitch()) {
        profileKind  = classifyPropagateBox(box);
        profileStart = profileSecond();
        gPropagateProfile[profileKind].calls++;
        gPropagateProfile[profileKind].inputSignals += lsig.size();
    }

    PropagateMemoKey key{clk, gRateUp, gRateDown, slotenv, path, box, lsig};
    siglist          result;
    if (!gPropagateMemo.get(key, result)) {
        FAUST_STATS_DO(gGlobal->gStats.fPropagateCacheMisses++);
        double realStart = (gTimingSwitch && propagateProfileSwitch()) ? profileSecond() : 0;
        result           = realPropagate(clk, slotenv, path, box, lsig);
        if (gTimingSwitch && propagateProfileSwitch()) {
            gPropagateProfile[profileKind].misses++;
            gPropagateProfile[profileKind].realTime += profileSecond() - realStart;
        }
        gPropagateMemo.set(std::move(key), result);
    } else {
        FAUST_STATS_DO(gGlobal->gStats.fPropagateCacheHits++);
        if (gTimingSwitch && propagateProfileSwitch()) {
            gPropagateProfile[profileKind].hits++;
        }
    }
    if (gTimingSwitch && propagateProfileSwitch()) {
        gPropagateProfile[profileKind].totalTime += profileSecond() - profileStart;
    }
    // cerr << "propagate in " << boxpp(box) << endl;
    // for (int i = 0; i < lsig.size(); i++) { cerr << " -> signal " << i << " : " << *(lsig[i]) <<
    // endl; } cerr << endl;
    return result;
}

PropagateScope::PropagateScope() : fClock(clkSamples())
{
}

PropagateScope PropagateScope::lifted() const
{
    PropagateScope s = *this;
    s.fClock         = lift(fClock);
    for (Hold& h : s.fHolds) {
        h.fClock = lift(h.fClock);
        h.fTime  = lift(h.fTime);
    }
    return s;
}

/// The propagation takes place in a scope as long as it lives
struct ScopeGuard {
    const int                    fUp, fDown;
    std::vector<SpecHoldContext> fHolds;
    explicit ScopeGuard(const PropagateScope& scope) : fUp(gRateUp), fDown(gRateDown), fHolds(gSpecHolds)
    {
        gRateUp    = scope.fRateUp;
        gRateDown  = scope.fRateDown;
        gSpecHolds = scope.fHolds;
    }
    ~ScopeGuard()
    {
        gRateUp    = fUp;
        gRateDown  = fDown;
        gSpecHolds = fHolds;
    }
};

siglist propagate(const PropagateScope& scope, Tree slotenv, Tree path, Tree box, const siglist& lsig)
{
    ScopeGuard in(scope);
    return propagate(scope.fClock, slotenv, path, box, lsig);
}

std::vector<RegionBody> regionBodies(const PropagateScope& scope, Tree slotenv, Tree path, Tree box,
                                     const siglist& lsig)
{
    propagate(scope, slotenv, path, box, lsig);
    auto it = gRegionBodies.find(
        PropagateMemoKey{scope.fClock, scope.fRateUp, scope.fRateDown, slotenv, path, box, lsig});
    return (it != gRegionBodies.end()) ? it->second : std::vector<RegionBody>();
}

//! build a list of n inputs
siglist makeSigInputList(int n)
{
    siglist l(n);
    for (int i = 0; i < n; i++) {
        l[i] = sigInput(i);
    }
    return l;
}
/**
 * Top level propagate a list of signals into a block diagram. Do memoization.
 *
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */

Tree boxPropagateSig(Tree path, Tree box, const siglist& lsig)
{
    if (gTimingSwitch && propagateProfileSwitch()) {
        resetPropagateProfile();
    }
    Tree result = listConvert(propagate(gGlobal->nil, path, box, lsig));
    if (gTimingSwitch && propagateProfileSwitch()) {
        printPropagateProfile();
    }
    return result;
}
