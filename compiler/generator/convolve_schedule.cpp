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

#include "convolve_schedule.hh"
#include "unit_weights.hh"
#include "exception.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>

namespace {

typedef long long i64;
const i64 kInf = i64(1) << 40;

// the kinds of the table of the weights, for the kinds of ConvolveSegment (a product : cmac, or
// cmul for the first one of an accumulator)
const UnitWeights::Kind kUnitKind[9] = {UnitWeights::kFwd4,  UnitWeights::kFwd4Q1, UnitWeights::kR2,
                                        UnitWeights::kSplit, UnitWeights::kCmac,   UnitWeights::kMerge,
                                        UnitWeights::kR2,    UnitWeights::kInv4,   UnitWeights::kInv4Q1};

const int    kHead    = 128;  // H
const double kAlpha   = 0.5;  // the margin of a segment, alpha L
const int    kGrain   = 16;   // the instants between two ends of grain
const int    kChunk   = 32;   // the units of an atom
const int    kTie     = 2;    // the plans that cost the same, in percent
const int    kWindow  = 0;    // the steps a spectrum waits for its products

// ------------------------------------------------------------------------------------------------
// The partition : a dynamic programming on the offsets, on the measured weights (unit_weights.hh). A
// cost is an exact integer, per output sample, in tenths of a unit over kLMax, the largest size.

const int kLMax = 65536;

// the weight of the units of a frame of a segment of P parts of size L, those of its stages (the
// template Segment) : it grows with P
i64 frameWeight(int L, int P)
{
    using namespace UnitWeights;
    i64  w  = 0;
    auto up = [&](Kind k, i64 units, int Q) { w += units * unit(k, L, Q); };
    for (int Q = L / 4; Q >= 1; Q /= 4) {
        up(Q == 1 ? kFwd4Q1 : kFwd4, L / 4, Q);
        up(Q == 1 ? kInv4Q1 : kInv4, L / 4, Q);
    }
    int LM = 0;
    while ((1 << LM) < L) {
        LM++;
    }
    if (LM & 1) {
        up(kR2, L, 1);  // L / 2 in the forward transform, L / 2 in the inverse one
    }
    up(kSplit, L / 2 + 1, L / 2 + 1);
    up(kMerge, L / 2 + 1, L / 2 + 1);
    up(kCmul, L + 1, L + 1);
    up(kCmac, i64(P - 1) * (L + 1), L + 1);
    return w;
}

// a segment runs a frame every L samples
i64 segmentCost(int L, int P)
{
    const UnitWeights::SampleCosts c = UnitWeights::samples();
    return 10 * frameWeight(L, P) * (kLMax / L) + (i64(c.segment) + i64(c.part) * P) * kLMax;
}

// The states of the dynamic programming are (o, i) : covered up to o, the smallest allowed size the
// index i. The offsets are h plus multiples of 64, the smallest size : a state is a cell of a table.
// A state keeps its cost, its first segment and the state that follows it. The cost of a segment
// grows with P and the cost of the rest is not negative : once the segment alone costs as much as
// the best plan of the state, no larger P can do strictly better, the loop on P stops there.
struct Partitioner {
    struct Best {
        i64    cost  = 0;
        int    L     = 0, P = 0;
        int    next  = -1;  // the state after the first segment, -1 at the end
        bool   known = false;
    };
    int                              m = 0, h = 0;
    double                           alpha = 0;
    std::vector<int>                 sizes;
    std::vector<Best>                memo;
    std::vector<std::vector<i64>>    costs;  // per size, per P - 1 : segmentCost, as it is computed

    void setup()
    {
        memo.assign(size_t((m - h) / 64 + 1) * sizes.size(), Best());
        costs.assign(sizes.size(), std::vector<i64>());
    }
    int state(int o, int i) const { return int(size_t((o - h) / 64) * sizes.size() + size_t(i)); }
    i64 cost(int j, int P)
    {
        std::vector<i64>& c = costs[j];
        while (int(c.size()) < P) {
            c.push_back(segmentCost(sizes[j], int(c.size()) + 1));
        }
        return c[P - 1];
    }

    // the cost of the state (o, i), o < m
    i64 go(int o, int i)
    {
        const int s = state(o, i);
        if (memo[s].known) {
            return memo[s].cost;
        }
        Best res;
        res.cost = std::numeric_limits<i64>::max();
        for (int j = i; j < int(sizes.size()); j++) {
            const int L = sizes[j];
            if (double(o) < L - 1 + alpha * L) {
                break;
            }
            for (int P = 1;; P++) {
                const i64 c = cost(j, P);
                if (c >= res.cost) {
                    break;  // the rest costs 0 or more : no larger P is better
                }
                const int    o2   = o + P * L;
                const i64    rest = o2 < m ? go(o2, j + 1) : 0;
                if (rest == std::numeric_limits<i64>::max()) {
                    if (P >= 4096) {
                        break;
                    }
                    continue;  // no plan covers the rest from there
                }
                const i64 tot = c + rest;
                if (tot < res.cost) {
                    res.cost = tot;
                    res.L    = L;
                    res.P    = P;
                    res.next = o2 < m ? state(o2, j + 1) : -1;
                }
                if (o2 >= m || P >= 4096) {
                    break;
                }
            }
        }
        res.known = true;
        memo[s]   = res;
        return res.cost;
    }

    std::vector<std::pair<int, int>> plan(int o, int i)
    {
        go(o, i);
        std::vector<std::pair<int, int>> res;
        for (int s = state(o, i); s >= 0 && memo[s].L > 0; s = memo[s].next) {
            res.push_back(std::make_pair(memo[s].L, memo[s].P));
        }
        return res;
    }
};

// ------------------------------------------------------------------------------------------------
// The template of the frame of a segment : its stages and their units, each unit with its
// predecessors, a unit (stage, index) or an input place (-1, place).

struct Pred {
    int s, u;
};

struct Stage {
    int                            kind, Q, m;
    std::vector<std::vector<Pred>> preds;  // per unit, the units are 0 .. n - 1
};

struct Segment {
    int                  L, P, o;
    std::vector<Stage>   stages;
    std::map<int, int>   sProd;               // the part -> its stage
    std::map<std::pair<int, int>, i64> outDl;  // a unit of the last stage -> its first output
    std::vector<std::vector<i64>> rel, dl;
    std::vector<std::vector<int>> rank;       // per stage, the rank of each unit

    static std::pair<int, int> pair(int u)
    {
        if (u < 2) {
            return {u, u};
        }
        int j = 0;
        while ((1 << j) <= u - 1) {
            j++;
        }
        const int p = (1 << j) + u - 1 - (1 << (j - 1));
        return {p, 3 * (1 << j) - 1 - p};
    }

    Segment(int L_, int P_, int o_) : L(L_), P(P_), o(o_)
    {
        const int M  = L;
        int       LM = 0;
        while ((1 << LM) < M) {
            LM++;
        }
        std::vector<Pred> holder(M);
        for (int p = 0; p < M; p++) {
            holder[p] = Pred{-1, p};
        }
        auto add = [&](int kind, int Q, std::vector<std::vector<Pred>> preds, int m) {
            stages.push_back(Stage{kind, Q, m, std::move(preds)});
            return int(stages.size()) - 1;
        };
        auto radix4 = [&](int kind, int Q) {
            std::vector<std::vector<Pred>> preds(M / 4);
            for (int b = 0; b < M / (4 * Q); b++) {
                for (int k = 0; k < Q; k++) {
                    for (int j = 0; j < 4; j++) {
                        preds[b * Q + k].push_back(holder[b * 4 * Q + k + j * Q]);
                    }
                }
            }
            const int s = add(kind, Q, preds, -1);
            for (int b = 0; b < M / (4 * Q); b++) {
                for (int k = 0; k < Q; k++) {
                    for (int j = 0; j < 4; j++) {
                        holder[b * 4 * Q + k + j * Q] = Pred{s, b * Q + k};
                    }
                }
            }
        };
        auto radix2 = [&](int kind) {
            std::vector<std::vector<Pred>> preds(M / 2);
            for (int u = 0; u < M / 2; u++) {
                preds[u] = {holder[2 * u], holder[2 * u + 1]};
            }
            const int s = add(kind, 1, preds, -1);
            for (int u = 0; u < M / 2; u++) {
                holder[2 * u] = holder[2 * u + 1] = Pred{s, u};
            }
        };
        std::vector<int> qs;
        for (int Q = M / 4; Q >= 1; Q /= 4) {
            qs.push_back(Q);
        }
        for (int Q : qs) {
            radix4(Q == 1 ? ConvolveSegment::kFwd4Q1 : ConvolveSegment::kFwd4, Q);
        }
        if (LM & 1) {
            radix2(ConvolveSegment::kR2F);
        }
        std::vector<std::vector<Pred>> sp(M / 2 + 1);
        for (int u = 0; u <= M / 2; u++) {
            auto pq = pair(u);
            sp[u]   = {holder[pq.first], holder[pq.second]};
        }
        const int         sSplit = add(ConvolveSegment::kSplit, M / 2 + 1, sp, -1);
        std::vector<Pred> slot(M + 1);
        for (int u = 0; u <= M / 2; u++) {
            auto pq                         = pair(u);
            slot[pq.first] = slot[pq.second] = Pred{sSplit, u};
        }
        slot[M] = Pred{sSplit, 0};
        for (int m = P - 1; m >= 0; m--) {
            std::vector<std::vector<Pred>> pp(M + 1);
            for (int p = 0; p <= M; p++) {
                pp[p] = {slot[p]};
            }
            sProd[m] = add(ConvolveSegment::kProd, M + 1, pp, m);
        }
        const int                      s0 = sProd[0];
        std::vector<std::vector<Pred>> mp(M / 2 + 1);
        for (int u = 0; u <= M / 2; u++) {
            auto pq = pair(u);
            mp[u]   = {Pred{s0, pq.first}, Pred{s0, pq.second}};
            if (u == 0) {
                mp[u].push_back(Pred{s0, M});
            }
        }
        const int sMerge = add(ConvolveSegment::kMerge, M / 2 + 1, mp, -1);
        for (int u = 0; u <= M / 2; u++) {
            auto pq                             = pair(u);
            holder[pq.first] = holder[pq.second] = Pred{sMerge, u};
        }
        if (LM & 1) {
            radix2(ConvolveSegment::kR2I);
        }
        for (auto q = qs.rbegin(); q != qs.rend(); ++q) {
            radix4(*q == 1 ? ConvolveSegment::kInv4Q1 : ConvolveSegment::kInv4, *q);
        }
        // the place p of the accumulator holds the samples 2p and 2p + 1 ; the sample q = 2p
        // leaves at q + o, and is summed at the end of the grain before it
        for (int p = 0; p < M; p++) {
            const i64 t   = i64(2 * p + o) / kGrain * kGrain - 1;
            auto      key = std::make_pair(holder[p].s, holder[p].u);
            auto      f   = outDl.find(key);
            outDl[key]    = f == outDl.end() ? t : std::min(f->second, t);
        }
    }

    static i64 down(i64 t) { return ((t + 1) / kGrain) * kGrain - 1; }
    static i64 up(i64 t) { return (t / kGrain) * kGrain + kGrain - 1; }

    void analyse()
    {
        const int n = int(stages.size());
        rel.assign(n, {});
        dl.assign(n, {});
        for (int s = 0; s < n; s++) {
            const int nu = int(stages[s].preds.size());
            rel[s].assign(nu, 0);
            for (int u = 0; u < nu; u++) {
                i64 r = 0;
                for (const Pred& p : stages[s].preds[u]) {
                    // the place L/2 + p of the second half is set to zero with the sample 2p
                    const i64 v = p.s < 0 ? (p.u < L / 2 ? 2 * p.u + 1 : 2 * (p.u - L / 2) + 1) : rel[p.s][p.u];
                    r           = std::max(r, v);
                }
                rel[s][u] = r;
            }
            dl[s].assign(nu, kInf);
        }
        for (const auto& e : outDl) {
            dl[e.first.first][e.first.second] = std::min(dl[e.first.first][e.first.second], e.second);
        }
        const int s0 = sProd[0];
        for (int s = n - 1; s >= 0; s--) {
            const Stage& st = stages[s];
            const int    nu = int(st.preds.size());
            if (st.kind == ConvolveSegment::kProd && st.m > 0) {
                // the product of part m of the frame t goes into the accumulator of t + m : due m
                // steps after the product of part 0, and within the window
                for (int u = 0; u < nu; u++) {
                    dl[s][u] = std::min(dl[s0][u] + i64(st.m) * L, rel[s][u] + i64(kWindow) * L + L - 1);
                }
            }
            for (int u = 0; u < nu; u++) {
                for (const Pred& p : st.preds[u]) {
                    if (p.s >= 0) {
                        dl[p.s][p.u] = std::min(dl[p.s][p.u], dl[s][u]);
                    }
                }
            }
        }
        rank.assign(n, {});
        for (int s = 0; s < n; s++) {
            const Stage&            st    = stages[s];
            const std::vector<i64>& keyDl = st.kind == ConvolveSegment::kProd ? dl[s0] : dl[s];
            const int               nu    = int(st.preds.size());
            std::vector<int>        order(nu);
            for (int u = 0; u < nu; u++) {
                order[u] = u;
            }
            std::sort(order.begin(), order.end(), [&](int a, int b) {
                return std::make_tuple(down(keyDl[a]), up(rel[s][a]), a) <
                       std::make_tuple(down(keyDl[b]), up(rel[s][b]), b);
            });
            rank[s].assign(nu, 0);
            for (int i = 0; i < nu; i++) {
                rank[s][order[i]] = i;
            }
        }
    }
};

// the weight of a unit of a stage of a segment
int unitWeight(const Stage& st, const Segment& sg)
{
    const bool first = st.kind == ConvolveSegment::kProd && st.m == sg.P - 1;
    return UnitWeights::unit(first ? UnitWeights::kCmul : kUnitKind[st.kind], sg.L, st.Q);
}

struct Atom {
    int              seg, stage, chunk;
    std::vector<int> units;
};

// the instant of every unit of every segment, relative to the start of its frame : at[i][s][u]
typedef std::vector<std::vector<std::vector<i64>>> Instants;

Instants schedule(std::vector<Segment>& segs, bool oneBlock, double& capacity, double& flat)
{
    int lmax = 0;
    for (const Segment& sg : segs) {
        lmax = std::max(lmax, sg.L);
    }
    const int         slots = lmax / kGrain;
    std::vector<Atom> atoms;
    std::map<std::tuple<int, int, int>, int> atomOf;
    for (int i = 0; i < int(segs.size()); i++) {
        const Segment& sg = segs[i];
        for (int s = 0; s < int(sg.stages.size()); s++) {
            const int        nu = int(sg.stages[s].preds.size());
            std::vector<int> us(nu);
            for (int u = 0; u < nu; u++) {
                us[sg.rank[s][u]] = u;
            }
            for (int c = 0, k = 0; k < nu; k += kChunk, c++) {
                Atom a{i, s, c, {}};
                for (int j = k; j < std::min(nu, k + kChunk); j++) {
                    a.units.push_back(us[j]);
                    atomOf[std::make_tuple(i, s, us[j])] = int(atoms.size());
                }
                atoms.push_back(a);
            }
        }
    }
    Instants at(segs.size());
    for (int i = 0; i < int(segs.size()); i++) {
        at[i].resize(segs[i].stages.size());
        for (int s = 0; s < int(segs[i].stages.size()); s++) {
            at[i][s].assign(segs[i].stages[s].preds.size(), 0);
        }
    }
    if (oneBlock) {
        // every unit of a frame at the end of its block
        for (int i = 0; i < int(segs.size()); i++) {
            for (auto& st : at[i]) {
                std::fill(st.begin(), st.end(), i64(segs[i].L - 1));
            }
        }
        capacity = flat = 1;
        return at;
    }
    const int        n = int(atoms.size());
    std::vector<i64> arel(n, 0), adl(n, kInf), acost(n, 0);
    std::vector<std::set<int>> apreds(n);
    for (int a = 0; a < n; a++) {
        const Atom&    at_ = atoms[a];
        const Segment& sg  = segs[at_.seg];
        const Stage&   st  = sg.stages[at_.stage];
        for (int u : at_.units) {
            arel[a] = std::max(arel[a], sg.rel[at_.stage][u]);
            adl[a]  = std::min(adl[a], sg.dl[at_.stage][u]);
            for (const Pred& p : st.preds[u]) {
                if (p.s >= 0) {
                    const int pa = atomOf.at(std::make_tuple(at_.seg, p.s, p.u));
                    if (pa != a) {
                        apreds[a].insert(pa);
                    }
                }
            }
        }
        const int w = unitWeight(st, sg);
        acost[a]    = i64(w) * i64(at_.units.size());
    }
    for (int a = n - 1; a >= 0; a--) {
        for (int pa : apreds[a]) {
            adl[pa] = std::min(adl[pa], adl[a]);
        }
    }
    // the chain of an accumulator : (part m, chunk c) at most L after (m - 1, c)
    std::map<std::tuple<int, int, int>, int> prodAtom;
    for (int a = 0; a < n; a++) {
        const Stage& st = segs[atoms[a].seg].stages[atoms[a].stage];
        if (st.kind == ConvolveSegment::kProd) {
            prodAtom[std::make_tuple(atoms[a].seg, st.m, atoms[a].chunk)] = a;
        }
    }
    std::vector<int> chainUp(n, -1), chainLo(n, -1);
    for (const auto& e : prodAtom) {
        int i, m, c;
        std::tie(i, m, c) = e.first;
        auto f            = prodAtom.find(std::make_tuple(i, m - 1, c));
        if (f != prodAtom.end()) {
            chainUp[e.second] = f->second;
        }
        auto g = prodAtom.find(std::make_tuple(i, m + 1, c));
        if (g != prodAtom.end()) {
            chainLo[e.second] = g->second;
        }
    }
    std::vector<int> order(n);
    for (int a = 0; a < n; a++) {
        order[a] = a;
    }
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return std::make_tuple(segs[atoms[a].seg].L, Segment::down(adl[a]), atoms[a].stage, a) <
               std::make_tuple(segs[atoms[b].seg].L, Segment::down(adl[b]), atoms[b].stage, b);
    });
    std::vector<i64> placed(n, -1);
    auto             place = [&](i64 cap) {
        std::vector<i64>          load(slots, 0);
        std::fill(placed.begin(), placed.end(), -1);
        std::map<std::pair<int, int>, i64> last;
        for (int a : order) {
            const int i = atoms[a].seg, s = atoms[a].stage, L = segs[i].L;
            i64       lo = arel[a];
            auto      f  = last.find(std::make_pair(i, s));
            if (f != last.end()) {
                lo = std::max(lo, f->second);
            }
            for (int pa : apreds[a]) {
                if (placed[pa] < 0) {
                    throw std::logic_error("convolve schedule : a predecessor is placed after its unit");
                }
                lo = std::max(lo, placed[pa]);
            }
            if (chainLo[a] >= 0 && placed[chainLo[a]] >= 0) {
                lo = std::max(lo, placed[chainLo[a]] - L);
            }
            i64 t   = Segment::up(lo);
            i64 lim = Segment::down(adl[a]);
            if (chainUp[a] >= 0 && placed[chainUp[a]] >= 0) {
                lim = std::min(lim, placed[chainUp[a]] + L);
            }
            for (; t <= lim; t += kGrain) {
                bool fits = true;
                for (int r = 0; r < lmax && fits; r += L) {
                    fits = load[((t + r) % lmax) / kGrain] + acost[a] <= cap;
                }
                if (fits) {
                    break;
                }
            }
            if (t > lim) {
                return false;
            }
            placed[a]                 = t;
            last[std::make_pair(i, s)] = t;
            for (int r = 0; r < lmax; r += L) {
                load[((t + r) % lmax) / kGrain] += acost[a];
            }
        }
        return true;
    };
    i64 total = 0, largest = 0, work = 0;
    for (int a = 0; a < n; a++) {
        total += acost[a];
        largest = std::max(largest, acost[a]);
        work += acost[a] * (lmax / segs[atoms[a].seg].L);
    }
    if (!place(total)) {
        throw std::logic_error("convolve schedule : no schedule even without a capacity, a margin is negative");
    }
    i64 lo = largest, hi = total;
    while (lo < hi) {
        const i64 mid = (lo + hi) / 2;
        if (place(mid)) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    if (!place(lo)) {
        throw std::logic_error("convolve schedule : the final capacity is not placed");
    }
    capacity = double(lo);
    flat     = double(work) / slots;
    for (int a = 0; a < n; a++) {
        for (int u : atoms[a].units) {
            at[atoms[a].seg][atoms[a].stage][u] = placed[a];
        }
    }
    return at;
}

// the rectangles [b0, b1) x [k0, k1) of a set of units u = b Q + k
std::vector<std::tuple<int, int, int, int>> rectangles(const std::vector<int>& units, int Q)
{
    std::map<int, std::vector<int>> ks;
    std::vector<int>                korder;
    for (int u : units) {
        if (!ks.count(u % Q)) {
            korder.push_back(u % Q);
        }
        ks[u % Q].push_back(u / Q);
    }
    std::map<std::pair<int, int>, std::vector<int>> runs;
    for (int k : korder) {
        std::vector<int>& bs = ks[k];
        std::sort(bs.begin(), bs.end());
        for (size_t i = 0; i < bs.size();) {
            size_t j = i;
            while (j + 1 < bs.size() && bs[j + 1] == bs[j] + 1) {
                j++;
            }
            runs[std::make_pair(bs[i], bs[j] + 1)].push_back(k);
            i = j + 1;
        }
    }
    std::vector<std::tuple<int, int, int, int>> out;
    for (auto& r : runs) {
        std::vector<int>& kk = r.second;
        std::sort(kk.begin(), kk.end());
        for (size_t i = 0; i < kk.size();) {
            size_t j = i;
            while (j + 1 < kk.size() && kk[j + 1] == kk[j] + 1) {
                j++;
            }
            out.push_back(std::make_tuple(r.first.first, r.first.second, kk[i], kk[j] + 1));
            i = j + 1;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

const char* convolveForcedPartition()
{
    const char* s = std::getenv("FAUST_CONV_PARTITION");
    return (s && *s) ? s : nullptr;
}

// The partition given by FAUST_CONV_PARTITION, "L:P,L:P,..." in the order of the offsets, for the
// measure only : each size a power of 2 from 64 to 65536, each margin at least alpha L, the parts
// covering the m - h coefficients after the head, and the last part needed.
static std::vector<std::pair<int, int>> forcedPartition(const std::string& spec, int m, double alpha, int h)
{
    auto fail = [&](const std::string& why) {
        throw faustexception("ERROR : FAUST_CONV_PARTITION=\"" + spec + "\" for " + std::to_string(m) +
                             " coefficients : " + why + "\n");
    };
    std::vector<std::pair<int, int>> res;
    long                             o = h;
    std::size_t                      i = 0;
    while (i <= spec.size()) {
        std::size_t e = spec.find(',', i);
        if (e == std::string::npos) {
            e = spec.size();
        }
        const std::string item = spec.substr(i, e - i);
        int               L = 0, P = 0;
        char              rest = 0;
        if (std::sscanf(item.c_str(), "%d:%d%c", &L, &P, &rest) != 2) {
            fail("'" + item + "' is not L:P");
        }
        if (L < 64 || L > 65536 || (L & (L - 1)) != 0 || P < 1) {
            fail("'" + item + "' : L a power of 2 from 64 to 65536, P at least 1");
        }
        if (double(o - L + 1) < alpha * L) {
            fail("the segment of size " + std::to_string(L) + " at " + std::to_string(o) +
                 " has a margin below alpha L");
        }
        res.push_back(std::make_pair(L, P));
        o += long(L) * P;
        i = e + 1;
    }
    if (o < m) {
        fail("the parts do not cover the coefficients");
    }
    if (o - res.back().first >= m) {
        fail("the last part is not needed");
    }
    return res;
}

std::vector<std::pair<int, int>> convolvePartition(int m, double alpha, int h)
{
    if (m <= h) {
        return {};
    }
    if (const char* forced = convolveForcedPartition()) {
        return forcedPartition(forced, m, alpha, h);
    }
    // the plan of smallest cost with the sizes of 64 to lmax
    auto best = [&](int lmax, i64& cost) {
        Partitioner pt;
        pt.m     = m;
        pt.h     = h;
        pt.alpha = alpha;
        for (int L = 64; L <= lmax; L *= 2) {
            pt.sizes.push_back(L);
        }
        pt.setup();
        cost = pt.go(h, 0);
        return pt.plan(h, 0);
    };
    i64                              least;
    std::vector<std::pair<int, int>> res = best(kLMax, least);
    // many plans cost nearly the same, closer than the weights are known : among those within kTie
    // percent of the least cost, the one whose largest segment is the smallest has the shortest worst
    // block, the smallest memory, and takes a change of response into account the soonest
    while (res.back().first > 64) {
        i64  cost;
        auto smaller = best(res.back().first / 2, cost);
        if (cost > least / 100 * (100 + kTie)) {
            break;
        }
        res = smaller;
    }
    return res;
}

int convolveHeadLength()
{
    return kHead;
}

long long convolveModelCost(int m)
{
    const UnitWeights::SampleCosts c    = UnitWeights::samples();
    const int                      h    = (std::min(kHead, m) + kGrain - 1) / kGrain * kGrain;
    i64                            cost = (i64(c.headFixed) + i64(c.head) * h) * kLMax;
    for (const auto& lp : convolvePartition(m, kAlpha, kHead)) {
        cost += segmentCost(lp.first, lp.second);
    }
    return cost;
}

long long convolveDirectCost(int nnz)
{
    return i64(UnitWeights::samples().direct) * nnz * kLMax;
}

ConvolveSchedule convolveSchedule(int m, bool oneBlock)
{
    ConvolveSchedule res;
    res.m     = m;
    res.grain = kGrain;
    const int h = std::min(kHead, m);
    res.head    = (h + kGrain - 1) / kGrain * kGrain;
    std::vector<Segment> segs;
    int                  o = h;
    for (const auto& lp : convolvePartition(m, kAlpha, kHead)) {
        segs.emplace_back(lp.first, lp.second, o);
        o += lp.first * lp.second;
    }
    for (Segment& sg : segs) {
        // the partition counts the units that the schedule places
        i64 w = 0;
        for (const Stage& st : sg.stages) {
            w += i64(st.preds.size()) * unitWeight(st, sg);
        }
        faustassert(w == frameWeight(sg.L, sg.P));
        sg.analyse();
    }
    res.lmax = 64;
    for (const Segment& sg : segs) {
        res.lmax = std::max(res.lmax, sg.L);
    }
    res.nr = (res.head + res.lmax - 1) / res.lmax + 2;
    if (segs.empty()) {
        return res;
    }
    Instants at = schedule(segs, oneBlock, res.capacity, res.flat);
    for (int i = 0; i < int(segs.size()); i++) {
        const Segment&  sg = segs[i];
        ConvolveSegment cs;
        cs.L = sg.L;
        cs.P = sg.P;
        cs.o = sg.o;
        i64 span = 0, tx = 0, tfirst = kInf;
        for (int s = 0; s < int(sg.stages.size()); s++) {
            const Stage& st = sg.stages[s];
            cs.stageKind.push_back(st.kind);
            cs.stageQ.push_back(st.Q);
            cs.stagePart.push_back(st.m);
            if (st.kind <= ConvolveSegment::kSplit) {
                cs.nfwd++;
            }
            for (i64 t : at[i][s]) {
                span = std::max(span, t + 1);
                if (st.kind <= ConvolveSegment::kProd) {
                    tx = std::max(tx, t);
                }
                if (st.kind == ConvolveSegment::kProd && st.m == sg.P - 1) {
                    tfirst = std::min(tfirst, t);
                }
            }
        }
        cs.spang          = int((span + kGrain - 1) / kGrain);
        cs.nf             = int(tx / sg.L) + 2;
        const i64 lastRd  = 2 * i64(sg.L) - 1 + sg.o;
        const i64 occ     = lastRd - (-(i64(sg.P) - 1) * sg.L + tfirst) + 1;
        cs.na             = int((occ + sg.L - 1) / sg.L) + 1;
        // the entries of each slot, stage by stage, as rectangles
        std::map<std::pair<int, int>, std::vector<int>> per;
        for (int s = 0; s < int(sg.stages.size()); s++) {
            for (int u = 0; u < int(at[i][s].size()); u++) {
                per[std::make_pair(int(at[i][s][u] / kGrain), s)].push_back(u);
            }
        }
        for (int g = 0; g < cs.spang; g++) {
            cs.start.push_back(int(cs.entStage.size()));
            for (int s = 0; s < int(sg.stages.size()); s++) {
                auto f = per.find(std::make_pair(g, s));
                if (f == per.end()) {
                    continue;
                }
                for (const auto& r : rectangles(f->second, sg.stages[s].Q)) {
                    cs.entStage.push_back(s);
                    cs.entB0.push_back(std::get<0>(r));
                    cs.entB1.push_back(std::get<1>(r));
                    cs.entK0.push_back(std::get<2>(r));
                    cs.entK1.push_back(std::get<3>(r));
                }
            }
        }
        cs.start.push_back(int(cs.entStage.size()));
        res.nr = std::max(res.nr, int((i64(cs.spang) * kGrain + sg.L + res.lmax - 1) / res.lmax) + 2);
        res.segs.push_back(cs);
    }
    return res;
}
