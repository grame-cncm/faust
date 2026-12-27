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

#include "spectral_loops.hh"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <sstream>

#include "exception.hh"
#include "ppsig.hh"
#include "signals.hh"

namespace {

std::string printed(Tree t)
{
    std::ostringstream s;
    s << ppsig(t, 200);
    return s.str();
}

int specReverse(int k, int m)
{
    int lm = 0;
    while ((1 << lm) < m) {
        lm++;
    }
    int p = 0;
    for (int b = 0; b < lm; b++) {
        if (k & (1 << b)) {
            p |= 1 << (lm - 1 - b);
        }
    }
    return p;
}

template <typename F>
void spectralChildren(Tree t, F f)
{
    Tree id, body;
    if (isRec(t, id, body) && body) {
        f(body);
        return;
    }
    for (int k = 0; k < t->arity(); k++) {
        f(t->branch(k));
    }
}

/// a node of the template aligned with the node of a bin : its image, a node of the bin
struct SpecAlign {
    int                              kT = 0, kB = 0;  // the bins of the template and of the member
    std::unordered_map<Tree, Tree>   image;
    std::string                      why;

    bool walk(Tree a, Tree b)
    {
        if (auto it = image.find(a); it != image.end()) {
            if (it->second != b) {
                why = "a node of the template read at two positions of different images";
            }
            return it->second == b;
        }
        image[a] = b;
        if (a == b) {
            return true;
        }
        Tree ca, ta, xa, cb, tb, xb;
        int  na, ra, da, ba, nb, rb, db, bb;
        if (isSigSpecBin(a, ca, ta, xa, na, ra, da, ba)) {
            const bool ok = isSigSpecBin(b, cb, tb, xb, nb, rb, db, bb) && ca == cb && ta == tb && xa == xb &&
                            na == nb && ra == rb && da == db && (ba & 1) == (bb & 1) && ba / 2 == kT && bb / 2 == kB;
            if (!ok) {
                why = "a bin read that is not the bin of the member";
            }
            return ok;
        }
        int  ia, ib;
        Tree ga, gb;
        if (isProj(a, &ia, ga)) {
            if (!(isProj(b, &ib, gb) && ia == ib)) {
                why = "a projection aligned with another node";
                return false;
            }
            return walk(ga, gb);
        }
        Tree va, bodyA, vb, bodyB;
        if (isRec(a, va, bodyA) && bodyA) {
            if (!(isRec(b, vb, bodyB) && bodyB)) {
                why = "a recursive group aligned with another node";
                return false;
            }
            return walk(bodyA, bodyB);
        }
        if (!(a->node() == b->node()) || a->arity() != b->arity()) {
            // each operand printed apart, left to right : printing may create trees
            const std::string pa = printed(a);
            const std::string pb = printed(b);
            why                  = "two nodes of different operators : " + pa + " and " + pb;
            return false;
        }
        for (int k = 0; k < a->arity(); k++) {
            if (!walk(a->branch(k), b->branch(k))) {
                return false;
            }
        }
        return true;
    }
};

}  // namespace

void traceSpectralLoop(int n, const std::string& what)
{
    static const bool trace = getenv("FAUST_SPECTRAL_LOOP_TRACE") != nullptr;
    if (trace) {
        std::cerr << "spectral loop : N = " << n << ", " << what << std::endl;
    }
}

std::vector<SpectralLoop> findSpectralLoops(Tree L, Zones& zones, const std::function<void(Tree)>& inZone)
{
    std::vector<SpectralLoop> loops;
    // the nodes of the program and their parents, the outputs of the spectral processings
    std::unordered_map<Tree, std::vector<Tree>> parents;
    std::unordered_set<Tree>                    seen;
    std::vector<Tree>                           outs, st;
    for (Tree l = L; isList(l); l = tl(l)) {
        st.push_back(hd(l));
    }
    while (!st.empty()) {
        Tree t = st.back();
        st.pop_back();
        if (!seen.insert(t).second) {
            continue;
        }
        if (isSigSpecOut(t)) {
            outs.push_back(t);
        }
        spectralChildren(t, [&](Tree c) {
            parents[c].push_back(t);
            st.push_back(c);
        });
    }
    for (Tree out : outs) {
        Tree       clk, time;
        int        n, r, d;
        tvec       ys;
        const bool exits = isSigSpecOut(out, clk, time, n, r, d, ys);
        faustassert(exits);
        const int m = n / 2;
        if (m < 4) {
            continue;
        }
        auto refuse = [&](const std::string& why) { traceSpectralLoop(n, "refused : " + why); };
        // the members by place : the place c holds the bin rev c
        const int         kT = specReverse(1, m);
        std::vector<int>  bin(m, 0);
        for (int c = 1; c < m; c++) {
            bin[c] = specReverse(c, m);
        }
        SpectralLoop sl;
        sl.out = out;
        sl.n   = n;
        sl.re  = ys[2 * kT];
        sl.im  = ys[2 * kT + 1];
        std::vector<SpecAlign> al(m);
        bool                   ok = true;
        std::string            why;
        for (int c = 2; c < m && ok; c++) {
            al[c].kT = kT;
            al[c].kB = bin[c];
            ok       = al[c].walk(sl.re, ys[2 * bin[c]]) && al[c].walk(sl.im, ys[2 * bin[c] + 1]);
            why      = al[c].why;
        }
        if (!ok) {
            refuse(why);
            continue;
        }
        // the nodes of the template : common when every member has it, a bin read, or its own
        std::vector<Tree> nodes;
        for (const auto& kv : al[2].image) {
            nodes.push_back(kv.first);
        }
        std::sort(nodes.begin(), nodes.end(), [](Tree a, Tree b) { return a->serial() < b->serial(); });
        for (Tree a : nodes) {
            int same = 0, diff = 0;
            for (int c = 2; c < m; c++) {
                auto it = al[c].image.find(a);
                if (it == al[c].image.end()) {
                    continue;
                }
                (it->second == a ? same : diff)++;
            }
            if (same > 0 && diff > 0) {
                ok  = false;
                why = "a node of the template shared with a member";
                break;
            }
            if (diff == 0) {
                sl.commons.insert(a);
            } else if (isSigSpecBin(a)) {
                sl.bins.insert(a);
            } else {
                sl.priv.insert(a);
            }
        }
        if (!ok) {
            refuse(why);
            continue;
        }
        // the nodes of each member : its own, read by its own nodes or by the output alone
        Tree                          block = zones.zoneOf(Zones::exitKey(out));
        inZone(block);
        std::unordered_map<Tree, int> owner;
        std::vector<std::vector<Tree>> own(m);
        for (int c = 1; c < m && ok; c++) {
            auto add = [&](Tree x) {
                auto [it, fresh] = owner.emplace(x, c);
                if (!fresh && it->second != c) {
                    ok  = false;
                    why = "a node shared by two members";
                }
                own[c].push_back(x);
            };
            for (Tree a : nodes) {
                if (sl.commons.count(a)) {
                    continue;
                }
                add(c == 1 ? a : al[c].image.at(a));
            }
        }
        for (int c = 1; c < m && ok; c++) {
            for (Tree x : own[c]) {
                bool alone = true;
                for (Tree q : parents[x]) {
                    auto it = owner.find(q);
                    alone   = alone && (q == out || (it != owner.end() && it->second == c));
                }
                if (!alone && !isSigSpecBin(x)) {
                    ok  = false;
                    why = "a node of a member read outside its member : " + printed(x);
                    break;
                }
                Tree rid, rbody;
                const bool signal = !isList(x) && !isNil(x) && !(isRec(x, rid, rbody) && rbody);
                if (signal) {
                    inZone(zones.zoneOf(x));
                }
                if (signal && zones.zoneOf(x) != block) {
                    ok  = false;
                    why = "a node of a member outside the block of the output : " + printed(x);
                    break;
                }
                if (alone) {
                    sl.members.push_back(x);  // a bin read elsewhere too is also computed by the scalar code
                }
            }
        }
        if (!ok) {
            refuse(why);
            continue;
        }
        loops.push_back(sl);
    }
    return loops;
}
