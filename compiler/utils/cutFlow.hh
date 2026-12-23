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
