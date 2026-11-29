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
#include <functional>
#include <set>
#include <sstream>

#include "Schedule.hh"
#include "exception.hh"
#include "global.hh"
#include "ppsig.hh"
#include "rewrite.hh"
#include "sigclock.hh"
#include "sigclockrules.hh"
#include "signals.hh"

using namespace std;

// A zone is a tree, so that it can be a node of a graph of signals : ZONE(clock, rank, the
// zone that contains it). Two signals are in the same zone when their zones are one tree.
static Sym zoneSym()
{
    static Sym s = symbol("ZONE");
    return s;
}

Tree insertViews(Tree L)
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
    return treeRewritePaired(L, rule, memo);
}

// The exit key of Up(c, y) : EXIT(Up(c, y)), a node of the graphs that is not a signal
static Sym exitSym()
{
    static Sym s = symbol("EXIT");
    return s;
}

/// The exit of a region, Up(c, y), or of a framed circuit, Braid(c, phase, ys) : its clock,
/// and the signals of the region that it brings out
static bool isExit(Tree sig, Tree& clk, tvec& ys)
{
    Tree y, phase;
    if (isSigUp(sig, clk, y)) {
        ys = {y};
        return true;
    }
    return isSigBraid(sig, clk, phase, ys);
}

// The entry key of the entries of an input of a framed circuit : ENTRY(clock, phase, input)
static Sym entrySym()
{
    static Sym s = symbol("ENTRY");
    return s;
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

Tree Zones::exitKey(Tree up)
{
    return tree(exitSym(), up);
}

bool Zones::isExitKey(Tree node, Tree& up)
{
    return isTree(node, exitSym(), up);
}

void checkViews(Tree L, const string& when)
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
                stringstream text;
                text << ppsig(sig, MAX_ERROR_SIZE);
                stringstream error;
                error << "ERROR : " << when << ", an operation of a clock region reads the past of a signal of "
                      << "another clock, whose view is missing : " << text.str() << endl;
                throw faustexception(error.str());
            }
        }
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

int Zones::zoneRank(Tree zone)
{
    Tree c, r, p;
    faustassert(isTree(zone, zoneSym(), c, r, p));
    return tree2int(r);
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
        if (isSigUp(n) || isSigBraid(n) || !chain(clockOf(n)).empty()) {
            fHasRegions = true;
            break;
        }
    }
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
    return signalClock(node);
}

vector<Tree> Zones::needs(Tree node) const
{
    vector<Tree> ds;
    Tree         up, c;
    tvec         ys;
    Tree eclk, ephase, ex;
    if (isEntryKey(node, eclk, ephase, ex)) {
        ds.push_back(ex);  // the writing of a sample reads the input and the phase
        ds.push_back(ephase);
    } else if (isSigUnbraid(node)) {
        ds.push_back(entryKey(node));  // a sample is read once the frame is written
    } else if (isExitKey(node, up) && isExit(up, c, ys)) {
        ds = ys;  // the assignment reads the signals of the region
    } else if (isExit(node, c, ys)) {
        ds.push_back(exitKey(node));  // the exit is read once it is assigned
        Tree bclk, phase;
        if (isSigBraid(node, bclk, phase, ys)) {
            ds.push_back(phase);  // and, for a framed circuit, by its phase
        }
    } else if (fGraph.nodes().count(node) > 0) {
        for (const auto& d : fGraph.destinations(node)) {
            ds.push_back(d.first);
        }
    }
    for (Tree a : chain(clockOf(node))) {
        Tree r = clkCadence(a);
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
    for (Tree d : needs(sig)) {
        k = max(k, rank(d, clk));
    }
    Tree up, c;
    tvec ys;
    if (isExitKey(sig, up) && isExit(up, c, ys) && c == clk) {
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
    Tree zone = gGlobal->nil;
    for (Tree a : chain(clockOf(sig))) {
        // an exit key is executed in the region, before the exit is crossed
        int        k = rank(sig, a);
        const auto e = fExitRanks.find(pair<Tree, Tree>(sig, a));
        if (e != fExitRanks.end()) {
            k = e->second;
        }
        Tree rk = tree(k);
        zone    = tree(zoneSym(), a, rk, zone);
    }
    fZones[sig] = zone;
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
        // Two zones of one subdivision are two successive loops : the second one cannot read
        // a signal of the first where it was computed, the first loop being over. The signal
        // is carried : its value at each sub-instant is kept, for the loops that follow.
        if (a != b && !isNil(a) && !isNil(b) && zoneClock(a) == zoneClock(b)) {
            int cadence;
            if (isSigInt(clkCadence(zoneClock(a)), &cadence) && cadence >= 2) {
                Tree up, eclk, ephase, ex;
                if (zoneParent(a) == zoneParent(b) && !isExitKey(d, up) && !isEntryKey(d, eclk, ephase, ex)) {
                    fCarried.insert(d);
                } else {
                    // (the two loops are not in the same instant of an outer subdivision)
                    stringstream error;
                    error << "ERROR : a signal of an 'upsampling' is read by another loop of the same clock, "
                             "in another zone of an outer region, which is not compiled yet : "
                          << ppsig(d, MAX_ERROR_SIZE) << endl;
                    throw faustexception(error.str());
                }
            }
        }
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
    // the nodes : the signals, the exit keys of the exits, and what they need
    vector<Tree>           nodes;
    set<Tree, treeorder>   known;
    vector<Tree>           work(fGraph.nodes().begin(), fGraph.nodes().end());
    for (size_t i = 0; i < work.size(); i++) {
        Tree n = work[i];
        if (!known.insert(n).second) {
            continue;
        }
        nodes.push_back(n);
        for (Tree d : needs(n)) {
            work.push_back(d);
        }
    }
    for (Tree n : nodes) {
        place(n);
    }
    for (Tree n : nodes) {
        for (Tree d : needs(n)) {
            link(n, d);
        }
    }
    // each zone is ordered alone ; the order of a zone takes the place of its node
    vector<Tree>                 result;
    function<void(Tree)> emit = [&](Tree zone) {
        const schedule<Tree> s = dfschedule(graphs[zone]);
        for (Tree e : s.elements()) {
            if (isZone(e)) {
                emit(e);
            } else {
                result.push_back(e);
            }
        }
    };
    emit(gGlobal->nil);
    return result;
}
