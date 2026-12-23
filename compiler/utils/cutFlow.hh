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

#pragma once

#include <algorithm>
#include <climits>
#include <vector>

/// The maximum flow of a graph of integer capacities (Dinic), then the side of the source of a
/// minimum cut : the vertices the source still reaches in the residual graph, the smallest such side
struct CutFlow {
    struct Edge {
        int  to, rev;
        long cap;
    };
    std::vector<std::vector<Edge>> g;
    std::vector<int>               level, next;

    explicit CutFlow(int n) : g(n), level(n), next(n) {}

    void add(int a, int b, long c)
    {
        int ra = int(g[b].size());
        int rb = int(g[a].size());
        g[a].push_back({b, ra, c});
        g[b].push_back({a, rb, 0});
    }

    bool levels(int s, int t)
    {
        std::fill(level.begin(), level.end(), -1);
        std::vector<int> q{s};
        level[s] = 0;
        for (size_t h = 0; h < q.size(); h++) {
            int v = q[h];
            for (const Edge& e : g[v]) {
                if (e.cap > 0 && level[e.to] < 0) {
                    level[e.to] = level[v] + 1;
                    q.push_back(e.to);
                }
            }
        }
        return level[t] >= 0;
    }

    long push(int v, int t, long f)
    {
        if (v == t) {
            return f;
        }
        for (int& i = next[v]; i < int(g[v].size()); i++) {
            Edge& e = g[v][i];
            if (e.cap > 0 && level[e.to] == level[v] + 1) {
                long d = push(e.to, t, std::min(f, e.cap));
                if (d > 0) {
                    e.cap -= d;
                    g[e.to][e.rev].cap += d;
                    return d;
                }
            }
        }
        return 0;
    }

    std::vector<char> sourceSide(int s, int t)
    {
        while (levels(s, t)) {
            std::fill(next.begin(), next.end(), 0);
            while (push(s, t, LONG_MAX) > 0) {
            }
        }
        std::vector<char> seen(g.size(), 0);
        std::vector<int>  st{s};
        seen[s] = 1;
        while (!st.empty()) {
            int v = st.back();
            st.pop_back();
            for (const Edge& e : g[v]) {
                if (e.cap > 0 && !seen[e.to]) {
                    seen[e.to] = 1;
                    st.push_back(e.to);
                }
            }
        }
        return seen;
    }
};

/// A value of a piece, with the pieces that read it
struct PieceValue {
    int              piece;
    std::vector<int> readers;
};

/// Two loops, the pieces of a program computed in the first one or in the last one, a piece never
/// before what it reads. readers : for each piece, the pieces that read it. What the pieces of
/// first read is in the first loop (side 1), what reads the pieces of last in the last one
/// (side 2) ; the other pieces go where the fewest values are computed in the first loop and read
/// in the last, by a minimum cut whose source is the last loop, in the first loop between equals.
/// False when a piece would be in both loops
inline bool splitPieces(const std::vector<std::vector<int>>& readers, const std::vector<int>& first,
                        const std::vector<int>& last, const std::vector<PieceValue>& values, std::vector<char>& side)
{
    const int                     n = int(readers.size());
    std::vector<std::vector<int>> operands(n);
    for (int c = 0; c < n; c++) {
        for (int r : readers[c]) {
            operands[r].push_back(c);
        }
    }
    side.assign(n, 0);
    auto hold = [&](std::vector<int> work, char where, const std::vector<std::vector<int>>& next) {
        while (!work.empty()) {
            int c = work.back();
            work.pop_back();
            if (side[c] == 0) {
                side[c] = where;
                work.insert(work.end(), next[c].begin(), next[c].end());
            } else if (side[c] != where) {
                return false;
            }
        }
        return true;
    };
    if (!hold(last, 2, readers) || !hold(first, 1, operands)) {
        return false;
    }

    std::vector<int> free(n, -1);
    int              m = 0;
    for (int c = 0; c < n; c++) {
        if (side[c] == 0) {
            free[c] = m++;
        }
    }
    if (m == 0) {
        return true;
    }
    const int  s = m, t = m + 1;
    const long big    = long(values.size()) + 1;
    auto       vertex = [&](int c) { return side[c] == 2 ? s : side[c] == 1 ? t : free[c]; };
    CutFlow    G(m + 2 + int(values.size()));
    for (int c = 0; c < n; c++) {
        if (free[c] >= 0) {
            for (int r : readers[c]) {
                G.add(free[c], vertex(r), big);
            }
        }
    }
    for (size_t j = 0; j < values.size(); j++) {
        const int b = m + 2 + int(j);
        G.add(b, vertex(values[j].piece), 1);
        for (int r : values[j].readers) {
            G.add(vertex(r), b, big);
        }
    }
    const std::vector<char> inLast = G.sourceSide(s, t);
    for (int c = 0; c < n; c++) {
        if (free[c] >= 0) {
            side[c] = inLast[free[c]] ? 2 : 1;
        }
    }
    return true;
}
