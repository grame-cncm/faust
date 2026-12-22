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

#include "spectral_schedule.hh"
#include "unit_weights.hh"
#include "exception.hh"
#include "signals.hh"

#include <algorithm>
#include <array>
#include <climits>
#include <map>
#include <set>
#include <utility>

using namespace std;

namespace {

// a unit : (stage, natural index) ; an input of the frame : stage -1, index m for z[m]
typedef pair<int, int> Unit;

struct Stage {
    int                  kind;
    int                  Q;
    vector<int>          units;  // the natural indices, b Q + k for a butterfly
    vector<vector<Unit>> preds;  // the units each one reads
};

// a pre stage runs before P : the stages up to the separation (a radix-2 stage is pre or post,
// by its place)
bool isPre(const vector<Stage>& stages, int s)
{
    for (int i = s; i < int(stages.size()); i++) {
        if (stages[i].kind == SpectralSchedule::kSplit) {
            return true;
        }
    }
    return false;
}

// the places of the pair u of the separation and the merge : (0, 0) for u = 0 (with the place M),
// (1, 1) for u = 1, then the mirror places (p, q) of each octave [2^j, 2^(j+1)), p in its first half
pair<int, int> pairOf(int u)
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

// the stages of a frame, and the deadline (within the frame, before d) of each unit that last
// writes a place of the output buffer : the place p holds the output samples 2p and 2p + 1
void build(int N, vector<Stage>& stages, map<Unit, int>& outDl, bool withLoop)
{
    const int   M = N / 2;
    int         LM = 0;
    while ((1 << LM) < M) {
        LM++;
    }
    vector<Unit> holder(M + 1);
    for (int m = 0; m < M; m++) {
        holder[m] = Unit(-1, m);
    }
    auto add = [&](int kind, int Q) {
        stages.push_back(Stage{kind, Q, {}, {}});
        return int(stages.size()) - 1;
    };
    auto radix4 = [&](int kind, int Q) {
        const int s = add(kind, Q);
        for (int b = 0; b < M / (4 * Q); b++) {
            for (int k = 0; k < Q; k++) {
                vector<Unit> ps;
                for (int j = 0; j < 4; j++) {
                    ps.push_back(holder[b * 4 * Q + k + j * Q]);
                }
                stages[s].units.push_back(b * Q + k);
                stages[s].preds.push_back(ps);
            }
        }
        for (int b = 0; b < M / (4 * Q); b++) {
            for (int k = 0; k < Q; k++) {
                for (int j = 0; j < 4; j++) {
                    holder[b * 4 * Q + k + j * Q] = Unit(s, b * Q + k);
                }
            }
        }
    };
    auto radix2 = [&]() {
        const int s = add(SpectralSchedule::kR2, 1);
        for (int u = 0; u < M / 2; u++) {
            stages[s].units.push_back(u);
            stages[s].preds.push_back({holder[2 * u], holder[2 * u + 1]});
        }
        for (int u = 0; u < M / 2; u++) {
            holder[2 * u] = holder[2 * u + 1] = Unit(s, u);
        }
    };
    vector<int> qs;
    for (int Q = M / 4; Q >= 1; Q /= 4) {
        qs.push_back(Q);
    }
    for (int Q : qs) {
        radix4(Q == 1 ? SpectralSchedule::kFwd4Q1 : SpectralSchedule::kFwd4, Q);
    }
    if (LM & 1) {
        radix2();
    }
    // the separation reads the pairs of mirror places ; P reads every bin at the end of the frame,
    // and the merge reads what P writes : it has no unit before it, its release is the end of the
    // frame
    const int sp = add(SpectralSchedule::kSplit, M / 2 + 1);
    for (int u = 0; u <= M / 2; u++) {
        const pair<int, int> pq = pairOf(u);
        stages[sp].units.push_back(u);
        stages[sp].preds.push_back({holder[pq.first], holder[pq.second]});
    }
    // the loop of the bins of P : one unit per place 1 .. M - 1 ; the places 0 and M are written
    // at P
    int lp = -1;
    if (withLoop) {
        lp = add(SpectralSchedule::kP, 1);
        for (int p = 1; p < M; p++) {
            stages[lp].units.push_back(p);
            stages[lp].preds.push_back({});
        }
    }
    const int mg = add(SpectralSchedule::kMerge, M / 2 + 1);
    for (int u = 0; u <= M / 2; u++) {
        const pair<int, int> pq = pairOf(u);
        vector<Unit>         ps;
        if (lp >= 0) {
            for (int p : {pq.first, pq.second}) {
                if (p >= 1 && p < M && find(ps.begin(), ps.end(), Unit(lp, p)) == ps.end()) {
                    ps.push_back(Unit(lp, p));
                }
            }
        }
        stages[mg].units.push_back(u);
        stages[mg].preds.push_back(ps);
        holder[pq.first] = holder[pq.second] = Unit(mg, u);
    }
    if (LM & 1) {
        radix2();
    }
    for (auto q = qs.rbegin(); q != qs.rend(); ++q) {
        radix4(*q == 1 ? SpectralSchedule::kInv4Q1 : SpectralSchedule::kInv4, *q);
    }
    for (int p = 0; p < M; p++) {
        const int t = N - 1 + 2 * p;
        auto      o = outDl.find(holder[p]);
        if (o == outDl.end() || o->second > t) {
            outDl[holder[p]] = t;
        }
    }
}

// the rectangles of the units of a stage that run at one instant : the same k in consecutive
// blocks, then consecutive k in the same blocks
vector<array<int, 4>> rectangles(const vector<int>& units, int Q)
{
    map<int, vector<int>> ks;
    for (int u : units) {
        ks[u % Q].push_back(u / Q);
    }
    map<pair<int, int>, vector<int>> runs;
    for (auto& kb : ks) {
        vector<int>& bs = kb.second;
        sort(bs.begin(), bs.end());
        for (size_t i = 0; i < bs.size();) {
            size_t j = i;
            while (j + 1 < bs.size() && bs[j + 1] == bs[j] + 1) {
                j++;
            }
            runs[{bs[i], bs[j] + 1}].push_back(kb.first);
            i = j + 1;
        }
    }
    vector<array<int, 4>> out;
    for (auto& r : runs) {
        vector<int>& kk = r.second;
        sort(kk.begin(), kk.end());
        for (size_t i = 0; i < kk.size();) {
            size_t j = i;
            while (j + 1 < kk.size() && kk[j + 1] == kk[j] + 1) {
                j++;
            }
            out.push_back({r.first.first, r.first.second, kk[i], kk[j] + 1});
            i = j + 1;
        }
    }
    sort(out.begin(), out.end());
    return out;
}

}  // namespace

int spectralLoopSpan(int N, int R, int d)
{
    const SpectralLayout layout = spectralLayout(N, R, d);
    const int            H      = layout.hop;
    // the frame f + inFrames writes the buffer of f from its first grain, inFrames h - N - dp
    // instants after the P of f ; spectralLayout chooses inFrames so that this is at least h - g
    const int kept = layout.inFrames * H - N - layout.dp;
    return max(0, min(H - layout.grain, kept));
}

SpectralSchedule spectralSchedule(int N, int R, int d, int k, int l, bool oneBlock, int pWeight, int pSpan)
{
    SpectralSchedule     sch;
    const SpectralLayout layout = spectralLayout(N, R, d);
    const int            H      = layout.hop;
    const int            G      = layout.grain;
    const int            TP     = N - 1 + layout.dp;  // the instant of P in the frame
    sch.grain                   = G;

    vector<Stage>  stages;
    map<Unit, int> outDl;
    build(N, stages, outDl, pWeight > 0);
    const int S = int(stages.size());
    for (const Stage& st : stages) {
        sch.stageKind.push_back(st.kind);
        sch.stageQ.push_back(st.Q);
    }
    // the index of a unit in its stage, from its natural index
    vector<map<int, int>> index(S);
    for (int s = 0; s < S; s++) {
        for (size_t i = 0; i < stages[s].units.size(); i++) {
            index[s][stages[s].units[i]] = int(i);
        }
    }
    auto up   = [G](int t) { return (t / G) * G + G - 1; };
    auto down = [G](int t) { return ((t + 1) / G) * G - 1; };

    // release and deadline of each unit
    const int           INF = INT_MAX / 4;
    vector<vector<int>> rel(S), dl(S);
    for (int s = 0; s < S; s++) {
        const Stage& st = stages[s];
        rel[s].assign(st.units.size(), 0);
        dl[s].assign(st.units.size(), INF);
        for (size_t i = 0; i < st.units.size(); i++) {
            int r = (st.kind == SpectralSchedule::kMerge || st.kind == SpectralSchedule::kP) ? TP : 0;
            for (const Unit& p : st.preds[i]) {
                r = max(r, p.first < 0 ? 2 * p.second + 1 : rel[p.first][index[p.first][p.second]]);
            }
            rel[s][i] = r;
            if (st.kind == SpectralSchedule::kSplit) {
                dl[s][i] = TP;  // P reads the bins
            }
            if (st.kind == SpectralSchedule::kP) {
                dl[s][i] = TP + pSpan;  // before the next P, while the input frame is kept
            }
        }
    }
    for (auto& o : outDl) {
        int& t = dl[o.first.first][index[o.first.first][o.first.second]];
        t      = min(t, o.second + d);
    }
    for (int s = S - 1; s >= 0; s--) {
        for (size_t i = 0; i < stages[s].units.size(); i++) {
            for (const Unit& p : stages[s].preds[i]) {
                if (p.first >= 0) {
                    int& t = dl[p.first][index[p.first][p.second]];
                    t      = min(t, dl[s][i]);
                }
            }
        }
    }
    // the rank of each unit in its stage : by deadline, then release, at the resolution of the
    // grain, then natural order (the blocks stay whole)
    vector<vector<int>> order(S);
    for (int s = 0; s < S; s++) {
        vector<int>& o = order[s];
        for (size_t i = 0; i < stages[s].units.size(); i++) {
            o.push_back(int(i));
        }
        sort(o.begin(), o.end(), [&](int a, int b) {
            const int da = down(dl[s][a]), db = down(dl[s][b]);
            if (da != db) return da < db;
            const int ra = up(rel[s][a]), rb = up(rel[s][b]);
            if (ra != rb) return ra < rb;
            return stages[s].units[a] < stages[s].units[b];
        });
    }

    // the atoms : chunks of consecutive ranks of a stage
    int                       chunk = oneBlock ? 1 << 30 : 32;
    vector<int>               at;
    vector<vector<int>>       atomUnit(S);
    vector<int>               aStage, aRel, aDl, aCost;
    vector<vector<int>>       aPreds;
    vector<vector<int>>       aUnits;
    for (;;) {
        aStage.clear();
        aRel.clear();
        aDl.clear();
        aCost.clear();
        aPreds.clear();
        aUnits.clear();
        for (int s = 0; s < S; s++) {
            atomUnit[s].assign(stages[s].units.size(), -1);
            // the kinds of the transforms are those of the table (the stages of FaustFFT)
            const int w = stages[s].kind == SpectralSchedule::kP
                              ? pWeight
                              : UnitWeights::unit(UnitWeights::Kind(stages[s].kind), N / 2, stages[s].Q) *
                                    (isPre(stages, s) ? max(k, 1) : l);
            for (size_t i = 0; i < order[s].size(); i += chunk) {
                const int   a = int(aStage.size());
                vector<int> us;
                int         r = 0, t = INF;
                for (size_t j = i; j < order[s].size() && j < i + size_t(chunk); j++) {
                    const int u = order[s][j];
                    atomUnit[s][u] = a;
                    us.push_back(u);
                    r = max(r, rel[s][u]);
                    t = min(t, dl[s][u]);
                }
                aStage.push_back(s);
                aRel.push_back(r);
                aDl.push_back(t);
                aCost.push_back(w * int(us.size()));
                aUnits.push_back(us);
            }
        }
        const int n = int(aStage.size());
        aPreds.assign(n, {});
        for (int s = 0; s < S; s++) {
            for (size_t i = 0; i < stages[s].units.size(); i++) {
                const int a = atomUnit[s][i];
                for (const Unit& p : stages[s].preds[i]) {
                    if (p.first >= 0) {
                        const int pa = atomUnit[p.first][index[p.first][p.second]];
                        if (pa != a && find(aPreds[a].begin(), aPreds[a].end(), pa) == aPreds[a].end()) {
                            aPreds[a].push_back(pa);
                        }
                    }
                }
            }
        }
        // an atom is due before the atoms that need it
        for (int a = n - 1; a >= 0; a--) {
            for (int pa : aPreds[a]) {
                aDl[pa] = min(aDl[pa], aDl[a]);
            }
        }
        vector<int> aorder(n);
        for (int a = 0; a < n; a++) {
            aorder[a] = a;
        }
        sort(aorder.begin(), aorder.end(), [&](int a, int b) {
            const int da = down(aDl[a]), db = down(aDl[b]);
            if (da != db) return da < db;
            if (aStage[a] != aStage[b]) return aStage[a] < aStage[b];
            return a < b;
        });
        // the placement under a capacity, the load folded on the hop ; the pre atoms of the one
        // block run at the end of the frame, the post atoms just after P
        auto place = [&](long cap, vector<int>& when) {
            map<int, long> load;
            map<int, int>  last;
            when.assign(n, -1);
            for (int a : aorder) {
                const int s = aStage[a];
                int       t;
                if (oneBlock) {
                    t = TP;
                } else {
                    t = max(aRel[a], last.count(s) ? last[s] : 0);
                    for (int pa : aPreds[a]) {
                        t = max(t, when[pa]);
                    }
                    t = up(t);
                    while (t <= down(aDl[a]) && load[t % H] + aCost[a] > cap) {
                        t += G;
                    }
                    if (t > down(aDl[a])) {
                        return false;
                    }
                }
                when[a] = last[s] = t;
                load[t % H] += aCost[a];
            }
            return true;
        };
        long total = 0, most = 0;
        for (int c : aCost) {
            total += c;
            most = max<long>(most, c);
        }
        if (oneBlock) {
            place(total, at);
            sch.capacity = int(total);
            sch.total    = int(total);
            break;
        }
        if (chunk == 1 || place(total, at)) {
            long lo = most, hi = total;
            while (lo < hi) {
                const long mid = (lo + hi) / 2;
                if (place(mid, at)) {
                    hi = mid;
                } else {
                    lo = mid + 1;
                }
            }
            // hi is always a capacity that was placed (total, or a mid that succeeded), and the
            // placement is deterministic : the bisection ends on a placement that succeeds
            const bool placed = place(lo, at);
            faustassert(placed);
            sch.capacity = int(lo);
            sch.total    = int(total);
            break;
        }
        chunk /= 2;
    }
    sch.chunk = oneBlock ? 0 : chunk;

    // the tables : for each slot, the rectangles of each stage, stage by stage
    map<pair<int, int>, vector<int>> per;  // (instant, stage) -> natural indices
    int                              lastPost = TP;
    for (size_t a = 0; a < aUnits.size(); a++) {
        const int s = aStage[a];
        for (int u : aUnits[a]) {
            per[{at[a], s}].push_back(stages[s].units[u]);
        }
        if (!isPre(stages, s)) {
            lastPost = max(lastPost, at[a]);
        }
    }
    const int preSlots  = (TP + 1) / G;
    const int postSlots = (lastPost - TP) / G + 1;
    auto      emit      = [&](int t, bool pre) {
        for (int s = 0; s < S; s++) {
            if (isPre(stages, s) != pre || stages[s].kind == SpectralSchedule::kP) {
                continue;
            }
            auto e = per.find({t, s});
            if (e == per.end()) {
                continue;
            }
            for (const array<int, 4>& r : rectangles(e->second, stages[s].Q)) {
                sch.entStage.push_back(s);
                sch.entB0.push_back(r[0]);
                sch.entB1.push_back(r[1]);
                sch.entK0.push_back(r[2]);
                sch.entK1.push_back(r[3]);
            }
        }
    };
    for (int i = 0; i < preSlots; i++) {
        sch.preStart.push_back(int(sch.entStage.size()));
        emit((i + 1) * G - 1, true);
    }
    sch.preStart.push_back(int(sch.entStage.size()));
    for (int j = 0; j < postSlots; j++) {
        sch.postStart.push_back(int(sch.entStage.size()));
        emit(TP + j * G, false);
    }
    sch.postStart.push_back(int(sch.entStage.size()));
    // the places of the loop of P run at each slot after P : runs of consecutive places
    for (int s = 0; s < S; s++) {
        if (stages[s].kind != SpectralSchedule::kP) {
            continue;
        }
        for (int j = 0; j < postSlots; j++) {
            sch.pStart.push_back(int(sch.pLo.size()));
            auto e = per.find({TP + j * G, s});
            if (e == per.end()) {
                continue;
            }
            for (const array<int, 4>& r : rectangles(e->second, 1)) {
                sch.pLo.push_back(r[0]);
                sch.pHi.push_back(r[1]);
            }
        }
        sch.pStart.push_back(int(sch.pLo.size()));
    }
    return sch;
}
