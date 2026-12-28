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
#include "simplify.hh"
#include "xtended.hh"

#include <chrono>
#include <cstdlib>
#include <functional>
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
struct PropagateMemoKey {
    Tree    fSlotEnv;
    Tree    fPath;
    Tree    fBox;
    siglist fInputs;

    bool operator==(const PropagateMemoKey& other) const
    {
        return fSlotEnv == other.fSlotEnv && fPath == other.fPath && fBox == other.fBox &&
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

// The slots a box refers to without binding them, and the environments reduced to them.
//
// Why: the result of propagate() depends on the environment only through the slots that occur
// free in the box, but every abstraction propagates its body in a new environment. With the
// whole environment in the key, no box of the body is ever found in the memo, not even one
// that refers to no slot: a program where a box occurs in the bodies of nested abstractions
// (ba.selectn in the index of ba.selectn) was propagated in exponential time.
//
// How: propagate() first reduces its environment to the free slots of its box. A free slot
// that the environment does not bind is left out, so that realPropagate() still finds it
// unbound. Sets and environments list the slots in one order, the last created first: equal
// bindings give the same tree, one walk along both lists reduces an environment, and nested
// abstractions, whose inner slots are usually the last created, share the tails of their
// lists. A program can hold more than a thousand abstractions (construction.dsp of mi-faust
// has 1589), where a list copied at every level is felt. Both tables are filled only below an
// abstraction, a program without any pays nothing.
class FreeSlots {
    struct PairHash {
        size_t operator()(const std::pair<Tree, Tree>& p) const
        {
            size_t seed = 0;
            PropagateMemoKeyHash::combine(seed, std::hash<Tree>{}(p.first));
            PropagateMemoKeyHash::combine(seed, std::hash<Tree>{}(p.second));
            return seed;
        }
    };
    using SlotsMap = std::unordered_map<Tree, Tree>;
    using EnvMap   = std::unordered_map<std::pair<Tree, Tree>, Tree, PairHash>;

    SlotsMap fSlots;    // box -> set of its free slots
    EnvMap   fReduced;  // (environment, set of slots) -> reduced environment

    // put the elements back in front of the list l, the last one first
    static Tree prepend(const tvec& elements, Tree l)
    {
        for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
            l = cons(*it, l);
        }
        return l;
    }

    static Tree unionOf(Tree a, Tree b)
    {
        tvec front;
        while (a != b && isList(a) && isList(b)) {
            Tree x = hd(a);
            Tree y = hd(b);
            if (x->serial() >= y->serial()) {
                front.push_back(x);
                a = tl(a);
            } else {
                front.push_back(y);
            }
            if (y->serial() >= x->serial()) {
                b = tl(b);
            }
        }
        return prepend(front, isList(a) ? a : b);
    }

    static Tree without(Tree slot, Tree set)
    {
        tvec front;
        Tree l = set;
        while (isList(l) && hd(l)->serial() > slot->serial()) {
            front.push_back(hd(l));
            l = tl(l);
        }
        return (isList(l) && hd(l) == slot) ? prepend(front, tl(l)) : set;
    }

    // Every branch is visited, not only those realPropagate() goes through: a slot too many
    // only costs a hit, a slot forgotten would be read as an unbound one.
    Tree slots(Tree box)
    {
        Tree slot, body;

        if (isBoxSlot(box)) {
            return list1(box);
        }
        // a waveform holds numbers only, possibly very many
        if (box->arity() == 0 || isBoxWaveform(box)) {
            return gGlobal->nil;
        }
        auto it = fSlots.find(box);
        if (it != fSlots.end()) {
            return it->second;
        }
        Tree res = gGlobal->nil;
        if (isBoxSymbolic(box, slot, body)) {
            res = without(slot, slots(body));
        } else {
            for (Tree b : box->branches()) {
                Tree s = slots(b);
                res    = unionOf(res, s);
            }
        }
        fSlots.emplace(box, res);
        return res;
    }

   public:
    // The environment slotenv, built by pushSlotEnv(), reduced to the free slots of box
    Tree reduce(Tree slotenv, Tree box)
    {
        if (isNil(slotenv)) {
            return slotenv;
        }
        Tree free = slots(box);
        if (isNil(free)) {
            return free;
        }
        std::pair<Tree, Tree> key(slotenv, free);
        auto                  it = fReduced.find(key);
        if (it != fReduced.end()) {
            return it->second;
        }
        tvec front;
        Tree env  = slotenv;
        Tree set  = free;
        Tree tail = gGlobal->nil;
        while (isList(env) && isList(set)) {
            // the body of an abstraction : its slot, then the environment of the abstraction,
            // already reduced to the rest of the set
            it = fReduced.find(std::make_pair(env, set));
            if (it != fReduced.end()) {
                tail = it->second;
                break;
            }
            Tree bound = hd(hd(env));
            Tree slot  = hd(set);
            if (bound == slot) {
                front.push_back(hd(env));
            }
            if (bound->serial() >= slot->serial()) {
                env = tl(env);
            }
            if (slot->serial() >= bound->serial()) {
                set = tl(set);
            }
        }
        Tree res = prepend(front, tail);
        fReduced.emplace(key, res);
        // the reduced environment is its own reduction
        fReduced.emplace(std::make_pair(res, free), res);
        return res;
    }

    void clear()
    {
        // as PropagateMemo::clear(), releases the buckets too
        SlotsMap().swap(fSlots);
        EnvMap().swap(fReduced);
    }
};

static FreeSlots gFreeSlots;

Tree pushSlotEnv(Tree slot, Tree sig, Tree slotenv)
{
    if (isList(slotenv) && hd(hd(slotenv))->serial() >= slot->serial()) {
        // the slot is not the last created : keep the order, an inner binding hides an outer one
        Tree first = hd(slotenv);
        if (hd(first) == slot) {
            return pushEnv(slot, sig, tl(slotenv));
        }
        Tree rest = pushSlotEnv(slot, sig, tl(slotenv));
        return cons(first, rest);
    }
    return pushEnv(slot, sig, slotenv);
}

// The memo lives as long as one compilation : its entries point to the trees of the
// compilation, deleted with it (global::destroy, libfaust compiles again in the same
// process). It is cleared when a compilation starts and when it ends (global::init,
// global::~global), never between two calls of boxPropagateSig : the evaluator calls it to
// fold a pattern argument to a number, and an argument that grows by one node at every
// level of a recursion would otherwise be propagated again in full at every level.
void clearPropagateMemo()
{
    gPropagateMemo.clear();
    gFreeSlots.clear();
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
               isBoxSoundfile(box, label, chan)) {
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
        l[i] = sigDelay0(sigProj(i, t));
    }
    return l;
}

//! build a list of n mem projections of a recursive group
static siglist makeMemSigProjList(Tree t, int n)
{
    siglist l(n);
    for (int i = 0; i < n; i++) {
        l[i] = sigDelay1(sigProj(i, t));
    }
    return l;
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
static siglist realPropagate(Tree slotenv, Tree path, Tree box, const siglist& lsig);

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
static siglist realPropagate(Tree slotenv, Tree path, Tree box, const siglist& lsig)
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
        siglist   content = makeList(sigWaveform(br));
        return listConcat(size, content);
    }

    else if (isBoxFConst(box, type, name, file)) {
        faustassert(lsig.size() == 0);
        return makeList(sigFConst(type, name, file));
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
        return propagate(pushSlotEnv(slot, lsig[0], slotenv), path, body,
                         listRange(lsig, 1, (int)lsig.size()));
    }

    // Primitives

    else if (isBoxPrim0(box, &p0)) {
        faustassert(lsig.size() == 0);
        return makeList(p0());
    }

    else if (isBoxPrim1(box, &p1)) {
        faustassert(lsig.size() == 1);
        num n;
        if (isNum(lsig[0], n)) {
            return makeList(simplify(p1(lsig[0])));
        } else {
            return makeList(p1(lsig[0]));
        }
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
            num n, m;
            if (isNum(lsig[0], n) && isNum(lsig[1], m)) {
                return makeList(simplify(p2(lsig[0], lsig[1])));
            } else {
                return makeList(p2(lsig[0], lsig[1]));
            }
        }
    }

    else if (isBoxPrim3(box, &p3)) {
        faustassert(lsig.size() == 3);
        return makeList(p3(lsig[0], lsig[1], lsig[2]));
    }

    else if (isBoxPrim4(box, &p4)) {
        faustassert(lsig.size() == 4);
        return makeList(p4(lsig[0], lsig[1], lsig[2], lsig[3]));
    }

    else if (isBoxPrim5(box, &p5)) {
        return makeList(p5(lsig[0], lsig[1], lsig[2], lsig[3], lsig[4]));
    }

    else if (isBoxFFun(box, ff)) {
        faustassert(int(lsig.size()) == ffarity(ff));
        if (xtended* xt = hyperbolicPrimitive(ff)) {
            return makeList(xt->computeSigOutput(lsig));
        }
        return makeList(sigFFun(ff, listConvert(lsig)));
    }

    // User Interface Widgets

    else if (isBoxButton(box, label)) {
        faustassert(lsig.size() == 0);
        return makeList(sigButton(normalizePath(cons(label, path))));
    }

    else if (isBoxCheckbox(box, label)) {
        faustassert(lsig.size() == 0);
        return makeList(sigCheckbox(normalizePath(cons(label, path))));
    }

    else if (isBoxVSlider(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(sigVSlider(normalizePath(cons(label, path)), cur, min, max, step));
    }

    else if (isBoxHSlider(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(sigHSlider(normalizePath(cons(label, path)), cur, min, max, step));
    }

    else if (isBoxNumEntry(box, label, cur, min, max, step)) {
        faustassert(lsig.size() == 0);
        return makeList(sigNumEntry(normalizePath(cons(label, path)), cur, min, max, step));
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

    // User Interface Groups

    else if (isBoxVGroup(box, label, t1)) {
        return propagate(slotenv, normalizeGroupPath(0, label, path), t1, lsig);
    }

    else if (isBoxHGroup(box, label, t1)) {
        return propagate(slotenv, normalizeGroupPath(1, label, path), t1, lsig);
    }

    else if (isBoxTGroup(box, label, t1)) {
        return propagate(slotenv, normalizeGroupPath(2, label, path), t1, lsig);
    }

    // Block Diagram Composition Algebra

    else if (isBoxSeq(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        faustassert(out1 == in2);
        return propagate(slotenv, path, t2, propagate(slotenv, path, t1, lsig));
    }

    else if (isBoxPar(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // No restriction in connection
        siglist l1 = propagate(slotenv, path, t1, listRange(lsig, 0, in1));
        siglist l2 = propagate(slotenv, path, t2, listRange(lsig, in1, in1 + in2));
        return listConcat(l1, l2);
    }

    else if (isBoxSplit(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l1 = propagate(slotenv, path, t1, lsig);
        siglist l2 = split(l1, in2);
        return propagate(slotenv, path, t2, l2);
    }

    else if (isBoxMerge(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l1 = propagate(slotenv, path, t1, lsig);
        siglist l2 = mix(l1, in2);
        return propagate(slotenv, path, t2, l2);
    }

    else if (isBoxRec(box, t1, t2)) {
        int in1, out1, in2, out2;
        getBoxType(t1, &in1, &out1);
        getBoxType(t2, &in2, &out2);

        // The environment must also be lifted
        Tree slotenv2 = lift(slotenv);

        // Connection coherency is checked in evaluateBlockDiagram
        siglist l0 = makeMemSigProjList(ref(1), in2);
        siglist l1 = propagate(slotenv2, path, t2, l0);
        siglist l2 = propagate(slotenv2, path, t1, listConcat(l1, listLift(lsig)));
        Tree    g  = rec(listConvert(l2));

        // Compute output list of recursive signals
        siglist ol(out1);  // output list
        int     p = 0;     // projection number

        for (const auto& exp : l2) {
            if (exp->aperture() > 0) {
                // it is a regular recursive expression branch
                ol[p] = sigDelay0(sigProj(p, g));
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
 * @param slotenv environment associating slots and signals, built by pushSlotEnv()
 * @param path user interface group path
 * @param box the block diagram
 * @param lsig the list of input signals to propagate
 * @return the resulting list of output signals
 */

siglist propagate(Tree slotenv, Tree path, Tree box, const siglist& lsig)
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

    // The environment of the key and of the propagation holds the free slots of the box only
    slotenv = gFreeSlots.reduce(slotenv, box);

    PropagateMemoKey key{slotenv, path, box, lsig};
    siglist          result;
    if (!gPropagateMemo.get(key, result)) {
        FAUST_STATS_DO(gGlobal->gStats.fPropagateCacheMisses++);
        double realStart = (gTimingSwitch && propagateProfileSwitch()) ? profileSecond() : 0;
        result           = realPropagate(slotenv, path, box, lsig);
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
