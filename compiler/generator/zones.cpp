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

#include "zones.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_set>

#include "Schedule.hh"
#include "exception.hh"
#include "global.hh"
#include "ppsig.hh"
#include "rewrite.hh"
#include "sigclock.hh"
#include "sigclockrules.hh"
#include "signals.hh"
#include "sigtyperules.hh"
#include "xtended.hh"

using namespace std;

/// A symbol, made on first use in each tlib session : libfaust compiles several programs in one process,
/// a session for each, and the symbols die with their session
class SessionSym {
    const char* fName;
    Sym         fSym     = nullptr;
    std::size_t fSession = 0;

   public:
    explicit SessionSym(const char* name) : fName(name) {}

    Sym get()
    {
        if (fSym == nullptr || fSession != CTree::session()) {
            fSym     = symbol(fName);
            fSession = CTree::session();
        }
        return fSym;
    }
};

// A zone is a tree, so that it can be a node of a graph of signals : ZONE(clock, rank, the
// zone that contains it). Two signals are in the same zone when their zones are one tree.
static Sym zoneSym()
{
    static SessionSym s("ZONE");
    return s.get();
}

Tree insertViews(Tree L, unordered_map<Tree, Tree>* image)
{
    const unordered_map<Tree, Tree> clocks  = sigClocks(L, "before the code generation");
    auto                            clockOf = [&](Tree sig) {
        auto c = clocks.find(sig);
        return (c != clocks.end()) ? c->second : clkRoot();
    };
    unordered_map<Tree, Tree>  memo;
    function<Tree(Tree, Tree)> rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree clk, x, d;
        tvec v;
        int  n;
        // the clock and the operands are read on the original, where the clocks are known ;
        // the node is built from its rebuilt form
        if (isSigDelay(orig, clk, x, d) && !(isSigInt(d, &n) && n == 0) && clockOf(x) != clk) {
            Tree       clk2, x2, d2;
            const bool delay = isSigDelay(rebuilt, clk2, x2, d2);
            faustassert(delay);
            Tree zero = sigInt(0);
            Tree view = sigDelay(clk2, x2, zero);
            return sigDelay(clk2, view, d2);
        }
        if (isSigFIR(orig, clk, v) && clockOf(v[0]) != clk) {
            Tree       clk2;
            tvec       v2;
            const bool fir = isSigFIR(rebuilt, clk2, v2);
            faustassert(fir);
            Tree zero = sigInt(0);
            v2[0]     = sigDelay(clk2, v2[0], zero);
            return sigFIR(clk2, v2);
        }
        return rebuilt;
    };
    Tree result = treeRewritePaired(L, rule, memo);
    if (image != nullptr) {
        *image = memo;
    }
    return result;
}

bool isMemoryless(Tree sig)
{
    int  op;
    Tree x, y, z, size, gen;
    if (Tree tbl; isSigRDTbl(sig, tbl, x)) {
        return isSigWRTbl(tbl, size, gen);  // a table that is not written
    }
    return isSigBinOp(sig, &op, x, y) || isSigIntCast(sig, x) || isSigFloatCast(sig, x) ||
           isSigSelect2(sig, x, y, z) || isSigSum(sig) || isSigProd(sig) || isSigFrac(sig, x) ||
           isSigCfrac(sig, x) || isSigMix(sig, x, y, z) || (sigXtendedData(sig) != nullptr);
}

/// true for the clock of an upsampling, whose cadence is a constant N >= 2
static bool isSubdivision(Tree clk)
{
    int n;
    return isSigInt(clkCadence(clk), &n) && n >= 2;
}

/**
 * The value of a signal at the instant 0 of its clock, when it is known. The exits of the
 * clock 'zero' are taken at 0, the value that they have before the first instant of that
 * clock ; nullptr for no clock.
 */
static optional<double> valueAtStart(Tree sig, Tree zero, int depth = 0)
{
    int     i, op, n;
    int64_t i64;
    double  r;
    Tree    clk, x, y, d, group, var, body;
    if (depth > 64) {
        return nullopt;
    }
    auto at = [&](Tree t) { return valueAtStart(t, zero, depth + 1); };
    if (isSigInt(sig, &i)) {
        return double(i);
    }
    if (isSigInt64(sig, &i64)) {
        return double(i64);
    }
    if (isSigReal(sig, &r)) {
        return r;
    }
    if (isSigUp(sig, clk, x)) {
        return (clk == zero) ? optional<double>(0) : nullopt;
    }
    if (isSigDelay1(sig, x) || (isSigDelay(sig, x, d) && isSigInt(d, &n) && n >= 1)) {
        return 0;  // the past of the instant 0
    }
    if (isProj(sig, &i, group) && isRec(group, var, body)) {
        return at(nth(body, i));
    }
    if (isSigIntCast(sig, x)) {
        const optional<double> v = at(x);
        return v ? optional<double>(trunc(*v)) : v;
    }
    if (isSigFloatCast(sig, x)) {
        return at(x);
    }
    if (tvec v; isSigSum(sig, v) || isSigProd(sig, v)) {
        const bool sum    = isSigSum(sig);
        double     result = sum ? 0 : 1;
        bool       known  = true;
        for (Tree t : v) {
            const optional<double> a = at(t);
            if (!sum && a && *a == 0) {
                return 0;
            }
            known  = known && a;
            result = !a ? result : sum ? result + *a : result * *a;
        }
        return known ? optional<double>(result) : nullopt;
    }
    if (isSigBinOp(sig, &op, x, y)) {
        const optional<double> a = at(x), b = at(y);
        if (op == kMul && ((a && *a == 0) || (b && *b == 0))) {
            return 0;
        }
        if (op == kDiv && a && *a == 0 && b && *b != 0) {
            return 0;
        }
        if (!a || !b) {
            return nullopt;
        }
        switch (op) {
            case kAdd:
                return *a + *b;
            case kSub:
                return *a - *b;
            case kMul:
                return *a * *b;
            case kRem:
                return (*b != 0) ? optional<double>(fmod(*a, *b)) : nullopt;
            case kEQ:
                return *a == *b;
            case kNE:
                return *a != *b;
            case kLT:
                return *a < *b;
            case kLE:
                return *a <= *b;
            case kGT:
                return *a > *b;
            case kGE:
                return *a >= *b;
            default:
                return nullopt;
        }
    }
    if (sigXtendedData(sig) && sig->arity() == 1) {
        const optional<double> a = at(sig->branch(0));
        const string           f = ((xtended*)sigXtendedData(sig))->name();
        static const set<string> odd{"sin", "tan", "asin", "atan", "sinh", "tanh", "asinh", "atanh",
                                     "sqrt", "abs", "floor", "ceil", "rint", "round"};
        return (a && *a == 0 && odd.count(f)) ? a : nullopt;
    }
    return nullopt;
}

Tree settleExits(Tree L)
{
    const unordered_map<Tree, Tree> clocks  = sigClocks(L, "before the exits of the regions are settled");
    auto                            clockOf = [&](Tree sig) {
        auto c = clocks.find(sig);
        return (c != clocks.end()) ? c->second : clkRoot();
    };
    // the readers of each tree, the lists and the cadences of the clocks included : what is
    // not an operation or an exit prevents a move
    unordered_map<Tree, vector<Tree>> readers;
    unordered_set<Tree>               seen;
    vector<Tree>                      work;
    for (Tree l = L; isList(l); l = tl(l)) {
        readers[hd(l)].push_back(l);
        work.push_back(hd(l));
    }
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        Tree var, body;
        if (isRec(t, var, body)) {
            for (Tree l = body; isList(l); l = tl(l)) {
                readers[hd(l)].push_back(t);
                work.push_back(hd(l));
            }
            continue;
        }
        for (Tree b : t->branches()) {
            readers[b].push_back(t);
            work.push_back(b);
        }
    }
    // an operation of the clock c, a subdivision, that only the exits of c read, directly or
    // through other such operations
    map<pair<Tree, Tree>, bool>      outward;
    function<bool(Tree, Tree)> leaves = [&](Tree c, Tree y) -> bool {
        if (clockOf(y) != c || !isMemoryless(y)) {
            return false;
        }
        const pair<Tree, Tree> key(c, y);
        if (auto k = outward.find(key); k != outward.end()) {
            return k->second;
        }
        bool ok = true;
        for (Tree r : readers[y]) {
            Tree rc, ry;
            ok = ok && ((isSigUp(r, rc, ry) && rc == c) || leaves(c, r));
        }
        return outward[key] = ok;
    };
    unordered_map<Tree, Tree>  memo;
    // the exit of y : 'y' as it was, 'z' as it is rebuilt
    function<Tree(Tree, Tree, Tree, Tree)> bring = [&](Tree c, Tree c2, Tree y, Tree z) -> Tree {
        if (clockOf(y) != c) {
            return z;  // a signal of an ancestor : entering then leaving a subdivision changes nothing
        }
        const tvec from = y->branches();
        tvec       to   = z->branches();
        // (an operation of a region in the region may be another tree once rebuilt : it is now
        // the exit of the inner region)
        if (!leaves(c, y) || y->node() != z->node() || from.size() != to.size()) {
            return sigUp(c2, z);
        }
        // a cheap operation is not worth one more exit
        const set<Tree> inside = [&]() {
            set<Tree> signals;
            for (Tree b : from) {
                if (clockOf(b) == c) {
                    signals.insert(b);
                }
            }
            return signals;
        }();
        if (inside.size() > 1 && sigXtendedData(y) == nullptr) {
            return sigUp(c2, z);
        }
        for (size_t k = 0; k < from.size(); k++) {
            to[k] = bring(c, c2, from[k], to[k]);
        }
        return tree(z->node(), to);
    };
    function<Tree(Tree, Tree)> rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree c, y, c2, y2;
        if (isSigUp(orig, c, y) && isSubdivision(c)) {
            const bool up = isSigUp(rebuilt, c2, y2);
            faustassert(up);
            return bring(c, c2, y, y2);
        }
        if (!isMemoryless(orig) || !isMemoryless(rebuilt) || orig->arity() != rebuilt->arity()) {
            return rebuilt;
        }
        // U(Up(c, y), constants), c being a selection : the exits must have no other reader, so
        // that their number does not grow
        Tree clk   = nullptr;
        tvec inner = rebuilt->branches();
        for (int k = 0; k < rebuilt->arity(); k++) {
            if (isSigUp(rebuilt->branch(k), c, y) && !isSubdivision(c) && (clk == nullptr || clk == c)) {
                for (Tree r : readers[orig->branch(k)]) {
                    if (r != orig) {
                        return rebuilt;
                    }
                }
                clk      = c;
                inner[k] = y;
            } else if (Tree b = orig->branch(k);
                       b != rebuilt->branch(k) || getCertifiedSigType(b)->variability() != kKonst) {
                return rebuilt;
            }
        }
        if (clk == nullptr) {
            return rebuilt;
        }
        const optional<double> first = valueAtStart(clkCadence(clk), nullptr);
        if (!(first && *first >= 1)) {
            const optional<double> zero = valueAtStart(rebuilt, clk);
            if (!(zero && *zero == 0)) {
                return rebuilt;
            }
        }
        Tree u = tree(rebuilt->node(), inner);
        return sigUp(clk, u);
    };
    return treeRewritePaired(L, rule, memo);
}

// The exit key of Up(c, y) : EXIT(Up(c, y)), a node of the graphs that is not a signal
static Sym exitSym()
{
    static SessionSym s("EXIT");
    return s.get();
}

/// The exit of a region, Up(c, y), of an interleaved circuit, Braid(c, phase, ys), or of a spectral
/// processing, SpecOut(c, time, n, r, d, ys) : its clock, and the signals of the region that it
/// brings out
static bool isExit(Tree sig, Tree& clk, tvec& ys)
{
    Tree y, phase;
    if (isSigUp(sig, clk, y)) {
        ys = {y};
        return true;
    }
    int n, r, d;
    if (isSigSpecOut(sig, clk, phase, n, r, d, ys)) {
        return true;
    }
    return isSigBraid(sig, clk, phase, ys);
}

// The input key of the entries of a spectral processing : SPECIN(clock, time, input, (n, r, d)),
// the writing of the samples of the input in its frames, and the transforms of the frames
static Sym specInSym()
{
    static SessionSym s("SPECIN");
    return s.get();
}

Tree Zones::specInKey(Tree specbin)
{
    Tree       clk, time, x;
    int        n, r, d, b;
    const bool entry = isSigSpecBin(specbin, clk, time, x, n, r, d, b);
    faustassert(entry);
    return specInKey(clk, time, x, n, r, d);
}

Tree Zones::specInKey(Tree clk, Tree time, Tree x, int n, int r, int d)
{
    Tree dd     = tree(d);
    Tree rr     = tree(r);
    Tree nn     = tree(n);
    Tree tail   = cons(dd, gGlobal->nil);
    Tree middle = cons(rr, tail);
    Tree sizes  = cons(nn, middle);
    return tree(specInSym(), clk, time, x, sizes);
}

bool Zones::isSpecInKey(Tree node, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d)
{
    Tree sizes;
    if (!isTree(node, specInSym(), clk, time, x, sizes)) {
        return false;
    }
    n = tree2int(nth(sizes, 0));
    r = tree2int(nth(sizes, 1));
    d = tree2int(nth(sizes, 2));
    return true;
}

// The hold key of a control read by a spectral processing : SPECHOLD(node), the writing of the
// value of the control at each end of a frame
static Sym specHoldSym()
{
    static SessionSym s("SPECHOLD");
    return s.get();
}

Tree Zones::specHoldKey(Tree spechold)
{
    faustassert(isSigSpecHold(spechold));
    return tree(specHoldSym(), spechold);
}

bool Zones::isSpecHoldKey(Tree node, Tree& spechold)
{
    return isTree(node, specHoldSym(), spechold);
}

// The entry key of the entries of an input of an interleaved circuit : ENTRY(clock, phase, input)
static Sym entrySym()
{
    static SessionSym s("ENTRY");
    return s.get();
}

Tree Zones::entryKey(Tree unbraid)
{
    Tree clk, phase, x;
    int  j, k;
    const bool entry = isSigUnbraid(unbraid, clk, phase, x, j, k);
    faustassert(entry);
    Tree size = tree(k);
    return tree(entrySym(), clk, phase, x, size);
}

bool Zones::isEntryKey(Tree node, Tree& clk, Tree& phase, Tree& x)
{
    Tree size;
    return isTree(node, entrySym(), clk, phase, x, size);
}

int Zones::entrySize(Tree key)
{
    Tree clk, phase, x, size;
    const bool entry = isTree(key, entrySym(), clk, phase, x, size);
    faustassert(entry);
    return tree2int(size);
}

// The case key of an output of a selection : CASE(output, i)
static Sym caseSym()
{
    static SessionSym s("CASE");
    return s.get();
}

Tree Zones::caseKey(Tree oneof, int i)
{
    Tree num = tree(i);
    return tree(caseSym(), oneof, num);
}

bool Zones::isCaseKey(Tree node, Tree& oneof, int& i)
{
    Tree num;
    if (!isTree(node, caseSym(), oneof, num)) {
        return false;
    }
    i = tree2int(num);
    return true;
}

// The copy key of an operation without memory computed in several cases : COPY(operation, zone)
static Sym copySym()
{
    static SessionSym s("COPY");
    return s.get();
}

// The choice of a selection, CHOICE(sel, c0, c1, ...) : the outputs of one selection have the
// same selector and the same clocks, and one choice
static Sym choiceSym()
{
    static SessionSym s("CHOICE");
    return s.get();
}

bool Zones::isChoice(Tree t)
{
    return t->node() == Node(choiceSym());
}

/// true for the clock of a circuit that is proved never chosen
static bool isNever(Tree clk)
{
    int r;
    return isSigInt(clkCadence(clk), &r) && r == 0;
}

vector<Tree> Zones::choiceClocks(Tree choice)
{
    vector<Tree> clks;
    for (int k = 1; k < choice->arity(); k++) {
        if (!isNever(choice->branch(k))) {
            clks.push_back(choice->branch(k));
        }
    }
    return clks;
}

int Zones::choiceCase(Tree choice, Tree clk)
{
    for (int k = 1; k < choice->arity(); k++) {
        if (choice->branch(k) == clk) {
            return k - 1;
        }
    }
    faustassert(false);
    return -1;
}

Tree Zones::guardOf(Tree clk) const
{
    auto c = fChoices.find(clk);
    return (c != fChoices.end()) ? choiceSelector(c->second) : clkCadence(clk);
}

Tree Zones::innerZone(Tree clk, Tree parent) const
{
    Tree rk = tree(0);
    auto c  = fChoices.find(clk);
    if (c != fChoices.end()) {
        parent = tree(zoneSym(), c->second, rk, parent);
    }
    return tree(zoneSym(), clk, rk, parent);
}

Tree Zones::exitKey(Tree up)
{
    return tree(exitSym(), up);
}

bool Zones::isExitKey(Tree node, Tree& up)
{
    return isTree(node, exitSym(), up);
}

/// An operation of a clock of L that reads the past of a signal of another clock, nullptr when
/// there is none
static Tree missingView(Tree L, const string& when)
{
    const unordered_map<Tree, Tree> clocks = sigClocks(L, when);
    for (const auto& [sig, clock] : clocks) {
        Tree clk, x, d;
        tvec v;
        int  n;
        Tree source = nullptr;
        if (isSigDelay(sig, clk, x, d) && !(isSigInt(d, &n) && n == 0)) {
            source = x;
        } else if (isSigFIR(sig, clk, v)) {
            source = v[0];
        }
        if (source != nullptr) {
            auto c = clocks.find(source);
            if (c != clocks.end() && c->second != clk) {
                return sig;
            }
        }
    }
    return nullptr;
}

bool hasMissingView(Tree L)
{
    return missingView(L, "in the computation form") != nullptr;
}

void checkViews(Tree L, const string& when)
{
    if (Tree sig = missingView(L, when)) {
        stringstream text;
        text << ppsig(sig, MAX_ERROR_SIZE);
        stringstream error;
        error << "ERROR : " << when << ", an operation of a clock region reads the past of a signal of "
              << "another clock, whose view is missing : " << text.str() << endl;
        throw faustexception(error.str());
    }
}

bool Zones::isZone(Tree t)
{
    Tree c, r, p;
    return isTree(t, zoneSym(), c, r, p);
}

Tree Zones::zoneClock(Tree zone)
{
    Tree c, r, p;
    faustassert(isTree(zone, zoneSym(), c, r, p));
    return c;
}

Tree Zones::zoneParent(Tree zone)
{
    Tree c, r, p;
    faustassert(isTree(zone, zoneSym(), c, r, p));
    return p;
}

vector<Tree> Zones::chain(Tree clk)
{
    vector<Tree> clocks;
    Tree         p, r;
    while (clk != clkSamples() && isClkDerive(clk, p, r)) {
        clocks.push_back(clk);
        clk = p;
    }
    reverse(clocks.begin(), clocks.end());
    return clocks;
}

Zones::Zones(Tree L, const digraph<Tree>& G) : fGraph(G)
{
    fClocks = sigClocks(L, "in the code generation");
    // (an exit is enough : a region may compute nothing on its own clock, the exit of a
    // constant for instance)
    for (Tree n : fGraph.nodes()) {
        Tree sel;
        tvec clks, ys;
        if (isSigOneOf(n, sel, clks, ys)) {
            tvec br{sel};
            br.insert(br.end(), clks.begin(), clks.end());
            Tree choice = tree(choiceSym(), br);
            for (Tree c : clks) {
                fChoices[c] = choice;
            }
            fHasRegions = true;
        } else if (isSigUp(n) || isSigBraid(n) || isSigSpecOut(n) || !chain(clockOf(n)).empty()) {
            fHasRegions = true;
        }
        if (isSigSpecOut(n) || isSigSpecBin(n)) {
            fSpectral.insert(n->branch(0));
        }
    }
    if (fHasRegions) {
        settle(L);
    }
}

bool Zones::inSpectral(Tree sig) const
{
    if (fSpectral.empty()) {
        return false;
    }
    const vector<Tree> clocks = chain(signalClock(sig));
    return any_of(clocks.begin(), clocks.end(), [this](Tree c) { return fSpectral.count(c) > 0; });
}

/**
 * The zone where each operation without memory is computed. Its readers are known : the
 * nodes that need it in the instant, and the guards, computed in the block of the parent of
 * their clock. It goes down from the zone of its clock towards the smallest zone that holds
 * them all, and stops before a subdivision.
 */
void Zones::settle(Tree L)
{
    // the nodes : the signals, the exit and entry keys, and what they need
    unordered_map<Tree, vector<Tree>> readers;  // the readers of a node in the instant
    unordered_map<Tree, vector<Tree>> guards;   // the clocks whose guard reads a node
    unordered_set<Tree>               known, pinned;
    vector<Tree>                      work(fGraph.nodes().begin(), fGraph.nodes().end());
    for (size_t i = 0; i < work.size(); i++) {
        Tree n = work[i];
        if (!known.insert(n).second) {
            continue;
        }
        fNodes.push_back(n);
        const vector<Tree> clocks = chain(clockOf(n));
        for (Tree a : clocks) {
            guards[guardOf(a)].push_back(a);
        }
        for (Tree d : operands(n)) {
            work.push_back(d);
            bool guard = false;
            for (Tree a : clocks) {
                guard = guard || guardOf(a) == d;
            }
            if (!guard) {
                readers[d].push_back(n);
            }
        }
        // the past of a signal is kept in a line, that every instant of its clock fills
        Tree x, d;
        tvec v;
        int  k;
        if (isSigDelay(n, x, d) && !(isSigInt(d, &k) && k == 0)) {
            pinned.insert(x);
        } else if (isSigDelay1(n, x) || isSigPrefix(n, d, x)) {
            pinned.insert(x);
        } else if (isSigFIR(n, v) || (isSigIIR(n, v) && isSigFIR(v[0], v))) {
            pinned.insert(v[0]);  // the input of a FIR, of a FIR that an IIR reads too
        }
    }
    for (Tree l = L; isList(l); l = tl(l)) {
        pinned.insert(hd(l));
    }
    auto zoneOfClock = [&](Tree clk) {
        Tree zone = gGlobal->nil;
        for (Tree a : chain(clk)) {
            zone = innerZone(a, zone);
        }
        return zone;
    };
    auto path = [](Tree zone) {
        vector<Tree> zones;  // from the outermost
        for (; !isNil(zone); zone = zoneParent(zone)) {
            zones.insert(zones.begin(), zone);
        }
        return zones;
    };
    function<Tree(Tree)> place;
    // the zones that read a node : the zone of each reader, or the zones of its copies
    auto readingPaths = [&](Tree n) {
        vector<vector<Tree>> paths;
        for (Tree r : readers[n]) {
            Tree zone = place(r);
            if (auto c = fCopies.find(r); c != fCopies.end()) {
                for (Tree z : c->second) {
                    paths.push_back(path(z));
                }
            } else {
                paths.push_back(path(zone));
            }
        }
        for (Tree a : guards[n]) {
            paths.push_back(path(zoneOfClock(clkParent(a))));
        }
        return paths;
    };
    // from the zone of the given depth, the smallest zone that holds the paths, no subdivision
    // being entered
    auto descend = [&](Tree n, const vector<vector<Tree>>& paths, Tree zone, size_t depth) {
        for (bool down = !paths.empty(); down;) {
            Tree next = nullptr;
            for (const vector<Tree>& p : paths) {
                if (p.size() <= depth || (next != nullptr && next != p[depth])) {
                    down = false;
                    break;
                }
                next = p[depth];
            }
            down = down && !isSubdivision(zoneClock(next));
            if (down) {
                zone = next;
                depth++;
            }
        }
        if (!isNil(zone) && isChoice(zoneClock(zone))) {
            // read by several circuits of a selection. When some of the others do not read it,
            // it is copied in each of those that do : one of them runs at most, it is computed
            // once at most, and not at all for the others. When they all read it, it is computed
            // before the choice.
            map<Tree, vector<vector<Tree>>, treeorder> cases;
            for (const vector<Tree>& p : paths) {
                cases[p[depth]].push_back(p);
            }
            if (cases.size() < choiceClocks(zoneClock(zone)).size()) {
                return pair<Tree, size_t>(zone, depth);
            }
            zone = zoneParent(zone);
            depth--;
        }
        for (const vector<Tree>& p : paths) {
            for (size_t k = depth; k < p.size(); k++) {
                if (isSubdivision(zoneClock(p[k]))) {
                    fHoisted.insert(n);
                }
            }
        }
        return pair<Tree, size_t>(zone, depth);
    };
    place = [&](Tree n) -> Tree {
        if (auto z = fZones.find(n); z != fZones.end()) {
            return z->second;
        }
        Tree own = clockZone(n);
        // (a value computed once per block or at the initialization is not in a zone)
        if (pinned.count(n) || !isMemoryless(n) ||
            getCertifiedSigType(n)->variability() != kSamp) {
            fZones[n] = own;
            return own;
        }
        // the zones where it is computed : one, or one for each copy
        vector<Tree>                                          zones;
        function<void(const vector<vector<Tree>>&, Tree, size_t)> settleIn =
            [&](const vector<vector<Tree>>& paths, Tree from, size_t first) {
                const auto [zone, depth] = descend(n, paths, from, first);
                if (isNil(zone) || !isChoice(zoneClock(zone))) {
                    zones.push_back(zone);
                    return;
                }
                for (Tree clk : choiceClocks(zoneClock(zone))) {
                    vector<vector<Tree>> inCase;
                    for (const vector<Tree>& p : paths) {
                        if (zoneClock(p[depth]) == clk) {
                            inCase.push_back(p);
                        }
                    }
                    if (!inCase.empty()) {
                        settleIn(inCase, inCase[0][depth], depth + 1);
                    }
                }
            };
        const vector<vector<Tree>> paths = readingPaths(n);
        settleIn(paths, own, path(own).size());
        if (zones.size() > 1) {
            fCopies[n] = zones;
        }
        fZones[n] = zones[0];
        return zones[0];
    };
    for (Tree n : fNodes) {
        place(n);
    }
    // a node that is copied is executed by its copies
    vector<Tree> nodes;
    for (Tree n : fNodes) {
        auto c = fCopies.find(n);
        if (c == fCopies.end()) {
            nodes.push_back(n);
            continue;
        }
        for (Tree z : c->second) {
            Tree key    = tree(copySym(), n, z);
            fZones[key] = z;
            nodes.push_back(key);
        }
    }
    fNodes = nodes;
}

bool Zones::isCopyKey(Tree node, Tree& sig)
{
    Tree zone;
    return isTree(node, copySym(), sig, zone);
}

void Zones::enterCopy(Tree key)
{
    Tree       sig, zone;
    const bool copy = isTree(key, copySym(), sig, zone);
    faustassert(copy);
    fZones[sig] = zone;
}

vector<Tree> Zones::needs(Tree node)
{
    Tree         sig;
    Tree         reader = isCopyKey(node, sig) ? sig : node;
    vector<Tree> ds     = operands(reader);
    for (Tree& d : ds) {
        auto c = fCopies.find(d);
        if (c == fCopies.end()) {
            continue;
        }
        // the copy whose zone holds the reader
        Tree found = nullptr;
        for (Tree z = zoneOf(node); found == nullptr && !isNil(z); z = zoneParent(z)) {
            if (find(c->second.begin(), c->second.end(), z) != c->second.end()) {
                found = tree(copySym(), d, z);
            }
        }
        faustassert(found != nullptr);
        d = found;
    }
    return ds;
}

Tree Zones::signalClock(Tree sig) const
{
    auto c = fClocks.find(sig);
    return (c != fClocks.end()) ? c->second : clkRoot();
}

Tree Zones::clockOf(Tree node) const
{
    Tree up, c, phase, x;
    tvec ys;
    if (isExitKey(node, up) && isExit(up, c, ys)) {
        return c;
    }
    if (isEntryKey(node, c, phase, x)) {
        return clkParent(c);  // a sample is written at each instant of the parent of the frames
    }
    if (int i; isCaseKey(node, up, i)) {
        return up->branch(1 + 2 * i);  // the clock of the circuit number i
    }
    if (int n, r, d; isSpecInKey(node, c, phase, x, n, r, d)) {
        return clkParent(c);  // a sample is written at each instant of the parent of the frames
    }
    if (Tree hold; isSpecHoldKey(node, hold)) {
        return clkParent(hold->branch(0));  // the value is written at the instants of the parent
    }
    return signalClock(node);
}

vector<Tree> Zones::operands(Tree node) const
{
    vector<Tree> ds;
    Tree         up, c;
    tvec         clks, ys;
    Tree eclk, ephase, ex;
    if (isEntryKey(node, eclk, ephase, ex)) {
        ds.push_back(ex);  // the writing of a sample reads the input and the phase
        ds.push_back(ephase);
    } else if (isSigUnbraid(node)) {
        ds.push_back(entryKey(node));  // a sample is read once the frame is written
    } else if (int i; isCaseKey(node, up, i)) {
        ds.push_back(up->branch(2 + 2 * i));  // the assignment reads the result of the circuit
    } else if (Tree sel; isSigOneOf(node, sel, clks, ys)) {
        ds.push_back(sel);
        for (size_t k = 0; k < clks.size(); k++) {
            if (!isNever(clks[k])) {
                ds.push_back(caseKey(node, int(k)));  // read once it is assigned, by each circuit
            }
        }
    } else if (int sn, sr, sd; isSpecInKey(node, eclk, ephase, ex, sn, sr, sd)) {
        ds.push_back(ex);  // the writing of a sample reads the input and the time
        ds.push_back(ephase);
    } else if (isSigSpecBin(node)) {
        ds.push_back(specInKey(node));  // a bin is read once the frame is written and transformed
    } else if (Tree hold; isSpecHoldKey(node, hold)) {
        ds.push_back(hold->branch(2));  // the writing of the value reads the control and the time
        ds.push_back(hold->branch(1));
    } else if (isSigSpecHold(node)) {
        ds.push_back(specHoldKey(node));  // a control is read once its value is written
    } else if (isExitKey(node, up) && isExit(up, c, ys)) {
        ds = ys;  // the assignment reads the signals of the region
        if (isSigSpecOut(up)) {
            ds.push_back(up->branch(1));  // and, for a spectral processing, the time
        }
    } else if (isExit(node, c, ys)) {
        ds.push_back(exitKey(node));  // the exit is read once it is assigned
        Tree bclk, phase;
        if (isSigBraid(node, bclk, phase, ys)) {
            ds.push_back(phase);  // and, for an interleaved circuit, by its phase
        }
        if (isSigSpecOut(node)) {
            ds.push_back(node->branch(1));  // and, for a spectral processing, by its time
        }
    } else if (fGraph.nodes().count(node) > 0) {
        for (const auto& d : fGraph.destinations(node)) {
            ds.push_back(d.first);
        }
    }
    for (Tree a : chain(clockOf(node))) {
        Tree r = guardOf(a);
        if (r != node) {
            ds.push_back(r);
        }
    }
    return ds;
}

int Zones::rank(Tree sig, Tree clk)
{
    const pair<Tree, Tree> key(sig, clk);
    if (auto k = fRanks.find(key); k != fRanks.end()) {
        if (k->second < 0) {
            stringstream error;
            error << "ERROR : a signal depends on itself in the same instant : " << ppsig(sig, MAX_ERROR_SIZE) << endl;
            throw faustexception(error.str());
        }
        return k->second;
    }
    fRanks[key] = -1;
    int k = 0;
    for (Tree d : operands(sig)) {
        k = max(k, rank(d, clk));
    }
    Tree up, c;
    tvec ys;
    if (int i; (isExitKey(sig, up) && isExit(up, c, ys) && c == clk) ||
               (isCaseKey(sig, up, i) && clockOf(sig) == clk)) {
        // the exit of the clock is assigned in the zone of that rank, and crossed by its
        // readers : the only rule that adds a detour
        fExitRanks[key] = k;
        k += 1;
    }
    fRanks[key] = k;
    return k;
}

Tree Zones::zoneOf(Tree sig)
{
    if (auto z = fZones.find(sig); z != fZones.end()) {
        return z->second;
    }
    Tree zone   = clockZone(sig);
    fZones[sig] = zone;
    return zone;
}

Tree Zones::clockZone(Tree sig)
{
    Tree zone = gGlobal->nil;
    for (Tree a : chain(clockOf(sig))) {
        // an exit key is executed in the region, before the exit is crossed
        int        k = rank(sig, a);
        const auto e = fExitRanks.find(pair<Tree, Tree>(sig, a));
        if (e != fExitRanks.end()) {
            k = e->second;
        }
        if (k != 0) {
            // The clock of a region is the clock of its occurrence, the region applied to its
            // inputs : a path cannot leave it and come back in the same instant, the inputs of
            // the region would depend on its own exit. A rank is a defect of the compiler.
            stringstream text;
            text << ppsig(sig, MAX_ERROR_SIZE);
            stringstream error;
            error << "ERROR : internal, a path leaves a clock region and comes back to it in the same "
                     "instant : "
                  << text.str() << endl;
            throw faustexception(error.str());
        }
        zone = innerZone(a, zone);
    }
    return zone;
}

static int depth(Tree zone)
{
    int d = 0;
    while (!isNil(zone)) {
        zone = Zones::zoneParent(zone);
        d++;
    }
    return d;
}

vector<Tree> Zones::order()
{
    // the graph of each zone : its signals, and one node for each zone it contains
    map<Tree, digraph<Tree>, treeorder> graphs;
    auto place = [&](Tree n) {
        Tree z = zoneOf(n);
        graphs[z].add(n);
        while (!isNil(z)) {
            Tree p = zoneParent(z);
            graphs[p].add(z);
            z = p;
        }
    };
    // a dependency between two signals is a dependency, in the smallest zone that holds
    // them both, between what stands for each of them there : itself or a zone
    auto link = [&](Tree n, Tree d) {
        Tree a = zoneOf(n), b = zoneOf(d);
        Tree ra = n, rb = d;
        int  da = depth(a), db = depth(b);
        while (da > db) {
            ra = a;
            a  = zoneParent(a);
            da--;
        }
        while (db > da) {
            rb = b;
            b  = zoneParent(b);
            db--;
        }
        while (a != b) {
            ra = a;
            a  = zoneParent(a);
            rb = b;
            b  = zoneParent(b);
        }
        if (ra != rb) {
            graphs[a].add(ra, rb);
        }
    };
    for (Tree n : fNodes) {
        place(n);
    }
    for (Tree n : fNodes) {
        for (Tree d : needs(n)) {
            link(n, d);
        }
    }
    // each zone is ordered alone ; the order of a zone takes the place of its node
    vector<Tree>                 result;
    function<void(Tree)> emit = [&](Tree zone) {
        if (!isNil(zone) && isChoice(zoneClock(zone))) {
            // the cases of a choice, that do not depend on each other, in the order of its circuits
            Tree                    choice = zoneClock(zone);
            const digraph<Tree>&    g      = graphs[zone];
            for (Tree clk : choiceClocks(choice)) {
                Tree rk    = tree(0);
                Tree inner = tree(zoneSym(), clk, rk, zone);
                if (g.nodes().count(inner)) {
                    emit(inner);
                }
            }
            return;
        }
        const schedule<Tree> s = dfschedule(graphs[zone]);
        for (Tree e : s.elements()) {
            if (isZone(e)) {
                emit(e);
            } else if (e->getType() == nullptr || getCertifiedSigType(e)->variability() == kSamp) {
                result.push_back(e);
            }
        }
    };
    emit(gGlobal->nil);
    return result;
}
