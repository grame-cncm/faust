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

#include "firSearch.hh"

#include <algorithm>
#include <functional>
#include <set>
#include <unordered_map>

#include "computeSignals.hh"
#include "cutFlow.hh"
#include "kernelWorkVec.hh"
#include "sigtype.hh"
#include "sigtyperules.hh"

namespace {

bool isNumber(Tree t)
{
    double v;
    int    i;
    return isSigReal(t, &v) || isSigInt(t, &i);
}

bool atSampleRate(Tree t)
{
    return t->getType() != nullptr && getCertifiedSigType(t)->variability() == kSamp;
}

/// calls f(u), or f(e) for every element e of u when u is a list
template <typename F>
void forElements(Tree u, F f)
{
    for (; isList(u); u = tl(u)) {
        forElements(hd(u), f);
    }
    if (!isNil(u)) {
        f(u);
    }
}

/// calls f(u) for every operand u of t, an operand that is a list standing for its elements :
/// the definitions of a recursive group are the operands of the group ; a generator, computed
/// at the initialisation, has none
template <typename F>
void forOperands(Tree t, F f)
{
    Tree var, body, content;
    if (isRec(t, var, body)) {
        if (body != nullptr) {
            forElements(body, f);
        }
    } else if (!isSigGen(t, content)) {
        for (int i = 0; i < t->arity(); i++) {
            forElements(t->branch(i), f);
        }
    }
}

/// every node of L, in the order in which a walk from the roots meets it : the order does
/// not depend on addresses. The cells of the lists are not among them
std::vector<Tree> nodesOf(Tree L)
{
    std::vector<Tree>        nodes, work;
    std::unordered_set<Tree> seen;
    auto                     visit = [&](Tree root) {
        work.push_back(root);
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) {
                continue;
            }
            nodes.push_back(t);
            const size_t first = work.size();
            forOperands(t, [&](Tree u) { work.push_back(u); });
            std::reverse(work.begin() + first, work.end());
        }
    };
    forElements(L, visit);
    return nodes;
}

}  // namespace

std::vector<FirFound> findFirs(Tree L)
{
    std::vector<FirFound> firs;
    for (Tree t : nodesOf(L)) {
        tvec V;
        if (!kernelWorkVec(t, V) || !atSampleRate(t)) {
            continue;
        }
        FirFound f;
        f.fir = t;
        f.x   = V[0];
        f.coefs.assign(V.begin() + 1, V.end());
        f.real     = getCertifiedSigType(t)->nature() == kReal;
        f.constant = std::all_of(f.coefs.begin(), f.coefs.end(), isNumber);
        f.nonZero  = int(std::count_if(f.coefs.begin(), f.coefs.end(), [](Tree c) { return !isZero(c); }));
        firs.push_back(f);
    }
    std::stable_sort(firs.begin(), firs.end(),
                     [](const FirFound& a, const FirFound& b) { return a.nonZero > b.nonZero; });
    return firs;
}

DelaysRead delaysRead(Tree L, Tree x)
{
    DelaysRead    r;
    std::set<int> delays;
    auto          read = [&](int d) {
        if (d > 0) {
            delays.insert(d);
            r.longest = std::max(r.longest, d);
        }
    };
    for (Tree t : nodesOf(L)) {
        Tree a, b;
        tvec V;
        if (isSigDelay(t, a, b)) {
            if (a == x) {
                read(checkDelayInterval(getCertifiedSigType(b)));
            }
        } else if (isSigPrefix(t, a, b)) {
            if (b == x) {
                read(1);
            }
        } else if (kernelWorkVec(t, V)) {
            for (size_t k = 1; V[0] == x && k < V.size(); k++) {
                if (!isZero(V[k])) {
                    read(int(k) - 1);
                }
            }
        } else if (t == x && isSigIIR(t, V)) {
            for (size_t k = 1; k < V.size(); k++) {
                if (!isZero(V[k])) {
                    read(int(k));
                }
            }
        } else if (t == x && isIrmNode(t, a, b)) {
            read(1);
        }
    }
    r.count = int(delays.size());
    return r;
}

FirPartition partitionAround(Tree L, const FirFound& f, const std::vector<std::vector<Tree>>& together)
{
    const std::vector<Tree>       nodes = nodesOf(L);
    const int                     n     = int(nodes.size());
    std::unordered_map<Tree, int> ix;
    for (int v = 0; v < n; v++) {
        ix[nodes[v]] = v;
    }

    // a node both loops read as it is
    std::function<bool(Tree)> anywhere = [&](Tree t) {
        int  k;
        Tree a, d, w;
        if (isNumber(t) || isSigInput(t, &k)) {
            return true;
        }
        if (isRec(t, a, d)) {
            return false;
        }
        if (isSigDelay(t, a, d) && a == f.x) {
            return anywhere(d);
        }
        // (a node without a type, a label, is no signal ; a recursion is computed in the loop,
        // whatever its type)
        return !isProj(t, &k, w) && (t->getType() == nullptr || getCertifiedSigType(t)->variability() < kSamp);
    };
    std::vector<char> both(n);
    for (int v = 0; v < n; v++) {
        both[v] = anywhere(nodes[v]);
    }

    // the pieces : classes of nodes that share a loop
    std::vector<int> uf(n);
    for (int v = 0; v < n; v++) {
        uf[v] = v;
    }
    auto root = [&uf](int a) {
        while (uf[a] != a) {
            uf[a] = uf[uf[a]];
            a     = uf[a];
        }
        return a;
    };
    auto unite = [&](Tree a, Tree b) {
        // (the line of the filter's own output is written by the last loop, x is read in both)
        auto ia = ix.find(a), ib = ix.find(b);
        if (a != f.fir && b != f.fir && a != f.x && b != f.x && ia != ix.end() && ib != ix.end() && !both[ia->second] && !both[ib->second]) {
            uf[root(ib->second)] = root(ia->second);
        }
    };
    for (Tree t : nodes) {
        Tree a, b, sz, gen;
        int  k;
        tvec V;
        if (t == f.fir) {
            continue;
        }
        if (isSigDelay(t, a, b)) {
            unite(a, t);
        } else if (isSigPrefix(t, b, a)) {
            unite(a, t);
        } else if (kernelWorkVec(t, V)) {
            unite(V[0], t);
        } else if (isProj(t, &k, a)) {
            unite(a, t);
        } else if (isSigRDTbl(t, a, b) && isSigWRTbl(a, sz, gen)) {
            // a constant table is read in both loops
        } else if (isSigRDTbl(t, a, b)) {
            unite(a, t);
        } else if (Tree wi, ws; isSigWRTbl(t, sz, gen, wi, ws)) {
            unite(t, wi);
            unite(t, ws);
        }
    }
    FirPartition p;
    for (const auto& set : together) {
        for (Tree t : set) {
            unite(set[0], t);
            p.possible = p.possible && t != f.fir;
        }
    }

    // the edges between the pieces, an operand and its readers ; the filter is between the loops
    const int                     fv = ix.at(f.fir);
    std::vector<std::vector<int>> readers(n), pieceReaders(n), pieceOperands(n);
    for (int v = 0; v < n; v++) {
        if (both[v] || v == fv) {
            continue;
        }
        forOperands(nodes[v], [&](Tree u) {
            int j = ix.at(u);
            if (both[j]) {
                return;
            }
            readers[j].push_back(v);
            if (j != fv && root(j) != root(v)) {
                pieceReaders[root(j)].push_back(root(v));
                pieceOperands[root(v)].push_back(root(j));
            }
        });
    }

    // the pieces held by the filter : side 1, the first loop ; side 2, the last one
    std::vector<char> side(n, 0);
    auto              hold = [&](std::vector<int> work, char where, const std::vector<std::vector<int>>& next) {
        while (!work.empty()) {
            int c = work.back();
            work.pop_back();
            if (c == fv || (side[c] != 0 && side[c] != where)) {
                p.possible = false;
                return;
            }
            if (side[c] == 0) {
                side[c] = where;
                work.insert(work.end(), next[c].begin(), next[c].end());
            }
        }
    };
    std::vector<int> input, output;
    if (int xv = ix.at(f.x); !both[xv]) {
        input.push_back(root(xv));
    }
    for (int r : readers[fv]) {
        output.push_back(root(r));
    }
    hold(output, 2, pieceReaders);
    hold(input, 1, pieceOperands);
    if (!p.possible) {
        return p;
    }

    // the free pieces, by a minimum cut whose source is the last loop : a piece of the last loop
    // has its readers there, and a value of the first one read there costs a buffer
    {
        std::vector<int> free(n, -1);
        int              m = 0;
        for (int v = 0; v < n; v++) {
            if (!both[v] && v != fv && root(v) == v && side[v] == 0) {
                free[v] = m++;
            }
        }
        if (m > 0) {
            const int  s = m, t = m + 1;
            const long big    = long(n) + 1;
            auto       vertex = [&](int v) {
                int c = root(v);
                return side[c] == 2 ? s : side[c] == 1 ? t : free[c];
            };
            std::vector<int> valued;
            for (int v = 0; v < n; v++) {
                if (!readers[v].empty() && v != fv && nodes[v] != f.x && vertex(v) != s) {
                    valued.push_back(v);
                }
            }
            CutFlow G(m + 2 + int(valued.size()));
            for (int c = 0; c < n; c++) {
                if (free[c] >= 0) {
                    for (int r : pieceReaders[c]) {
                        G.add(free[c], vertex(r), big);
                    }
                }
            }
            for (size_t j = 0; j < valued.size(); j++) {
                const int b = m + 2 + int(j);
                G.add(b, vertex(valued[j]), 1);
                for (int r : readers[valued[j]]) {
                    G.add(vertex(r), b, big);
                }
            }
            const std::vector<char> last = G.sourceSide(s, t);
            for (int c = 0; c < n; c++) {
                if (free[c] >= 0) {
                    side[c] = last[free[c]] ? 2 : 1;
                }
            }
        }
    }

    for (int v = 0; v < n; v++) {
        if (both[v] || v == fv) {
            continue;
        }
        const bool after = side[root(v)] == 2;
        if (after) {
            p.after.insert(nodes[v]);
        }
        if (atSampleRate(nodes[v])) {
            (after ? p.nAfter : p.nBefore)++;
        }
        if (!after && nodes[v] != f.x &&
            std::any_of(readers[v].begin(), readers[v].end(), [&](int r) { return side[root(r)] == 2; })) {
            p.buffers.push_back(nodes[v]);
        }
    }
    return p;
}
