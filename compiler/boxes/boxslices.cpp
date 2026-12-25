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

#include "boxslices.hh"

#include <set>
#include <unordered_map>

#include "boxes.hh"
#include "exception.hh"
#include "xtended.hh"

using namespace std;

/// The leaves of a tree of parallel compositions, from left to right (par(i, n, e) nests n of
/// them)
static vector<Tree> parallelLeaves(Tree c)
{
    vector<Tree> leaves, todo{c};
    while (!todo.empty()) {
        Tree b = todo.back();
        todo.pop_back();
        Tree x, y;
        if (isBoxPar(b, x, y)) {
            todo.push_back(y);
            todo.push_back(x);
        } else {
            leaves.push_back(b);
        }
    }
    return leaves;
}

bool boxSlices(Tree c, int p, int q, vector<Tree>& slices)
{
    int ins, outs;
    getBoxType(c, &ins, &outs);
    const size_t n = size_t((p > 0) ? ins / p : outs / q);
    vector<Tree> slice;  // the leaves of the current slice
    int          i = 0, o = 0;
    slices.clear();
    for (Tree leaf : parallelLeaves(c)) {
        int li, lo;
        getBoxType(leaf, &li, &lo);
        i += li;
        o += lo;
        slice.push_back(leaf);
        if (i > p || o > q) {
            return false;  // a leaf on two slices
        }
        if (i == p && o == q && slices.size() < n) {
            Tree s = slice.back();
            for (size_t k = slice.size() - 1; k-- > 0;) {
                s = boxPar(slice[k], s);
            }
            slices.push_back(s);
            slice.clear();
            i = 0;
            o = 0;
        }
    }
    return slices.size() == n;
}

namespace {

/// What each output of a box depends on : its inputs, k >= 0, and the free slots of the box,
/// -1 - id
using Deps = vector<set<int>>;

class BoxDependences {
    unordered_map<Tree, Deps> fMemo;

    static void join(set<int>& to, const set<int>& from) { to.insert(from.begin(), from.end()); }

    /// The dependences of a box of dependences d whose input k depends on inputs[k]
    static Deps apply(const Deps& d, const Deps& inputs)
    {
        Deps r(d.size());
        for (size_t o = 0; o < d.size(); o++) {
            for (int k : d[o]) {
                if (k < 0) {
                    r[o].insert(k);
                } else {
                    join(r[o], inputs[k]);
                }
            }
        }
        return r;
    }

    static bool routeInts(Tree l, vector<int>& v)
    {
        for (Tree e : parallelLeaves(l)) {
            int    n;
            double r;
            if (isBoxInt(e, &n)) {
                v.push_back(n);
            } else if (isBoxReal(e, &r)) {
                v.push_back(int(r));
            } else {
                return false;
            }
        }
        return true;
    }

    Deps compute(Tree box)
    {
        Tree a, b, c, l, slot;
        int  ins, outs, id;
        getBoxType(box, &ins, &outs);
        if (getUserData(box) == nullptr) {
            if (isBoxSlot(box, &id)) {
                return {{-1 - id}};
            }
            if (isBoxSymbolic(box, slot, b)) {
                const bool isSlot = isBoxSlot(slot, &id);
                faustassert(isSlot);
                Deps d = of(b), r(d.size());
                for (size_t o = 0; o < d.size(); o++) {
                    for (int k : d[o]) {
                        r[o].insert((k == -1 - id) ? 0 : (k < 0) ? k : k + 1);
                    }
                }
                return r;
            }
            if (isBoxVGroup(box, l, a) || isBoxHGroup(box, l, a) || isBoxTGroup(box, l, a) ||
                isBoxMetadata(box, a, l)) {
                return of(a);
            }
            if (isBoxPar(box, a, b)) {
                Deps r;
                int  first = 0;
                for (Tree leaf : parallelLeaves(box)) {
                    int li, lo;
                    getBoxType(leaf, &li, &lo);
                    for (const set<int>& s : of(leaf)) {
                        set<int> shifted;
                        for (int k : s) {
                            shifted.insert((k < 0) ? k : k + first);
                        }
                        r.push_back(shifted);
                    }
                    first += li;
                }
                return r;
            }
            const bool split = isBoxSplit(box, a, b), merge = !split && isBoxMerge(box, a, b);
            if (split || merge || isBoxSeq(box, a, b)) {
                const Deps da = of(a), db = of(b);
                int        bi, bo;
                getBoxType(b, &bi, &bo);
                Deps inputs(bi);
                if (split) {
                    for (int k = 0; k < bi; k++) {
                        inputs[k] = da[k % int(da.size())];
                    }
                } else {
                    for (int k = 0; k < int(da.size()); k++) {
                        join(inputs[k % bi], da[k]);
                    }
                }
                return apply(db, inputs);
            }
            if (isBoxRec(box, a, b)) {
                // the first inputs of a are the outputs of b, that reads the first outputs of a
                const Deps da = of(a), db = of(b);
                int        ai, ao;
                getBoxType(a, &ai, &ao);
                const int back = int(db.size());
                Deps      r(ao);
                for (bool changed = true; changed;) {
                    const Deps fb = apply(db, r);
                    Deps       inputs(ai);
                    for (int k = 0; k < ai; k++) {
                        if (k < back) {
                            inputs[k] = fb[k];
                        } else {
                            inputs[k].insert(k - back);
                        }
                    }
                    const Deps next = apply(da, inputs);
                    changed         = (next != r);
                    r               = next;
                }
                return r;
            }
            if (isBoxRoute(box, a, b, c)) {
                if (vector<int> v; routeInts(c, v)) {
                    Deps r(outs);
                    for (size_t k = 0; k + 1 < v.size(); k += 2) {
                        if (v[k] >= 1 && v[k] <= ins && v[k + 1] >= 1 && v[k + 1] <= outs) {
                            r[v[k + 1] - 1].insert(v[k] - 1);
                        }
                    }
                    return r;
                }
            }
            set<int> free;  // the slots read in the body of a region
            if (isBoxClockRegion(box, b) || isBoxInterleaved(box, a, c, b) || isBoxOneOf(box, a, c, b)) {
                for (const set<int>& s : of(b)) {
                    for (int k : s) {
                        if (k < 0) {
                            free.insert(k);
                        }
                    }
                }
            }
            // a primitive, a region : each output reads every input
            for (int k = 0; k < ins; k++) {
                free.insert(k);
            }
            return Deps(outs, free);
        }
        set<int> all;
        for (int k = 0; k < ins; k++) {
            all.insert(k);
        }
        return Deps(outs, all);
    }

   public:
    const Deps& of(Tree box)
    {
        if (auto m = fMemo.find(box); m != fMemo.end()) {
            return m->second;
        }
        Deps d = compute(box);
        return fMemo[box] = std::move(d);
    }
};

}  // namespace

bool areBoxSlicesIndependent(Tree c, int p, int q, int& out, int& in)
{
    vector<Tree> slices;
    if (p == 0 || q == 0 || boxSlices(c, p, q, slices)) {
        return true;
    }
    BoxDependences deps;
    const Deps&    d = deps.of(c);
    for (size_t o = 0; o < d.size(); o++) {
        for (int k : d[o]) {
            if (k >= 0 && k / p != int(o) / q) {
                out = int(o);
                in  = k;
                return false;
            }
        }
    }
    return true;
}
