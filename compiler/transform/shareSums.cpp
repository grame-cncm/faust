/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2003-2026 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published by
    the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.
 ************************************************************************
 ************************************************************************/

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "exception.hh"
#include "global.hh"
#include "rewrite.hh"
#include "shareSums.hh"
#include "sigclock.hh"
#include "sigclockrules.hh"
#include "decisionCone.hh"
#include "typedAttributes.hh"
#include "sigtype.hh"

namespace {

bool numVal(Tree t, double& v)
{
    int i;
    if (isSigReal(t, &v)) {
        return true;
    }
    if (isSigInt(t, &i)) {
        v = i;
        return true;
    }
    return false;
}

/// two magnitudes the program cannot tell apart, lo <= hi : in single precision, equal once
/// rounded to a float (no value of the program moves) ; in double, within a relative 2^-46,
/// about 64 ulps -- the error of the coefficients computed at compilation, cos(pi/4) and
/// sin(pi/4) of an FFT -- a coefficient moving by 1.4e-14 at most. (A magnitude beyond
/// FLT_MAX is an infinity in single precision : the test is an equality, inf - inf being
/// no number.)
bool sameMagnitude(double hi, double lo)
{
    if (gGlobal->gFloatSize == 1) return double(float(hi)) == double(float(lo));
    return hi - lo <= std::ldexp(1.0, -46) * lo;
}

/// an atom of the rows : a signal, or a signal read d samples late (a tap), on the clock
/// of that delay (nullptr without delay)
struct AtomKey {
    Tree base;
    int  delay;
    Tree clock = nullptr;
    bool operator==(const AtomKey& o) const { return base == o.base && delay == o.delay && clock == o.clock; }
};

struct AtomKeyHash {
    size_t operator()(const AtomKey& k) const
    {
        return (std::hash<Tree>()(k.base) * 31 + std::hash<int>()(k.delay)) * 31 + std::hash<Tree>()(k.clock);
    }
};

/// a sum of atoms with coefficients +1 or -1, ordered by atom index
using Signed = std::map<int, int>;

/// a term of a symbolic coefficient : the atom, times k, times the coefficient c, a tree
/// slower than the sample, up to its sign (canonicalCoefficient)
struct SymTerm {
    int    atom;
    double k;
    Tree   c;
};

/// a dense row : the node and its terms (atom, coefficient), in the order of the node, and
/// the terms whose coefficient is a tree held by another term of the row
struct Row {
    Tree                                node;
    std::vector<std::pair<int, double>> terms;
    std::vector<SymTerm>                sym;
    bool candidate = false;  ///< two terms of two magnitudes : rewritten only if it holds a pair
};

/// what an atom index stands for : an original atom, a product c * S, a pair u + rel * v, or
/// a proportional pair u + coef * v
struct AtomDef {
    enum Kind { kOrig, kProduct, kPair, kRatio } kind;
    AtomKey orig{nullptr, 0};
    double  coef = 0;        ///< kProduct : the coefficient ; kRatio : the ratio
    Tree    sym  = nullptr;  ///< kProduct : the symbolic coefficient, times coef
    int     sum  = -1;  ///< kProduct : the index of S in fSums
    int     u = -1, v = -1, rel = 0;  ///< kPair, kRatio (u, v ; rel -1 when built v - u)
};

class Planner {
   public:
    bool                           fRegions = false;  ///< the program has a clock region
    std::unordered_map<Tree, Tree> fClocks;           ///< the clocks of its signals
    std::vector<AtomDef>                           fAtoms;
    std::unordered_map<AtomKey, int, AtomKeyHash>  fIndex;
    std::vector<Row>                               fRows;
    std::vector<Signed>                            fSums;      ///< the top sum of row r is fSums[r]
    std::map<std::tuple<double, size_t, Signed>, int>
                                                   fProducts;  ///< (coefficient, symbol, S) -> atom
    std::vector<bool>                              fRewrite;   ///< row r is rewritten
    std::unordered_map<Tree, int>                  fRowOf;     ///< node -> row
    std::unordered_map<int, Tree>                  fBuilt;     ///< atom -> its tree
    std::unordered_map<int, int>                   fReads;     ///< atom -> its readers

    explicit Planner(Tree L) : fCone(decisionCone(L, /*discontinuities*/ false)) {}

    void collect(Tree L);
    void plan();
    Tree rewrite(Tree L, std::unordered_map<Tree, Tree>& memo);

   private:
    TypedAttributes          fExact;
    std::unordered_set<Tree> fCone;  ///< the cone of the memory decisions : no row there

    bool isReal(Tree t) const { return fExact.nature(t) == kReal; }
    Tree clockOf(Tree t) const
    {
        auto it = fClocks.find(t);
        return (it != fClocks.end()) ? it->second : sigClockOf(t);
    }
    /// true when a sum of atoms holds a signal of the clock clk
    bool holdsClock(const Signed& s, Tree clk) const;
    int  atom(Tree base, int delay, Tree clk = nullptr);
    bool parseTerm(Tree t, double sign, std::vector<std::pair<int, double>>& terms,
                   std::vector<SymTerm>& sym);
    bool canonicalCoefficient(Tree c, Tree& canon, double& sign);
    Tree coefficientTree(const AtomDef& def, bool negated);
    bool rowOf(Tree t, Row& row);
    Tree buildAtom(int a, std::unordered_map<Tree, Tree>& memo);
    Tree buildSigned(const Signed& s, std::unordered_map<Tree, Tree>& memo);
    Tree buildRow(int r, std::unordered_map<Tree, Tree>& memo);
};

int Planner::atom(Tree base, int delay, Tree clk)
{
    // x@d with a constant d is the tap d of x, the same atom as the tap of a FIR on x, when
    // the two count on the same clock
    Tree dclk, x, d;
    int  k;
    // (the view of a signal from a clock, x@0 on another clock than the one of x, is where the past
    // of x at the instants of that clock is kept : it is an atom. Without it, a sum of such signals
    // would leave the clock, and the past of the sum with it)
    auto isView = [&]() { return fRegions && k == 0 && clockOf(x) != dclk; };
    if (isSigDelay(base, dclk, x, d) && isSigInt(d, &k) && k >= 0 && (delay == 0 || clk == dclk) && !isView()) {
        base = x;
        delay += k;
        clk = dclk;
    }
    AtomKey key{base, delay, (delay > 0 || clk != nullptr) ? clk : nullptr};
    auto    it = fIndex.find(key);
    if (it != fIndex.end()) {
        return it->second;
    }
    AtomDef def;
    def.kind = AtomDef::kOrig;
    def.orig = key;
    fAtoms.push_back(def);
    int a = int(fAtoms.size()) - 1;
    fIndex[key] = a;
    return a;
}

/// c, a real tree slower than the sample and not a number, up to its sign : neg(u) is u
/// negated, and a sum whose first term is negative is the opposite of the sum of the
/// opposite terms (E15 = -0.5 + E13 is -(0.5 - E13)), rebuilt as the normal form writes it,
/// so that two opposite coefficients are one tree (hash-consing) ; a sum rebuilt otherwise
/// than the other one is only a coefficient left unfactored
bool Planner::canonicalCoefficient(Tree c, Tree& canon, double& sign)
{
    double v;
    if (numVal(c, v) || !isReal(c) || fExact.variability(c) >= kSamp) {
        return false;
    }
    sign = 1;
    Tree u;
    while (isSigNeg(c, u)) {
        sign = -sign;
        c    = u;
    }
    tvec ts;
    if (isSigSum(c, ts) && !ts.empty()) {
        double v0;
        Tree   u0;
        if ((numVal(ts[0], v0) && v0 < 0) || isSigNeg(ts[0], u0)) {
            tvec ns;
            for (Tree t : ts) {
                double w;
                int    i;
                Tree   x;
                if (isSigReal(t, &w)) {
                    ns.push_back(sigReal(-w));
                } else if (isSigInt(t, &i)) {
                    ns.push_back(sigInt(-i));
                } else if (isSigNeg(t, x)) {
                    ns.push_back(x);
                } else {
                    ns.push_back(sigNeg(t));
                }
            }
            c    = sigSum(ns);
            sign = -sign;
        }
    }
    canon = c;
    return true;
}

// a term of a Sum : neg(x), c * x (a product, a binary multiplication or the gain kernel
// FIR[x, c]), or x itself ; c * y with c a tree slower than the sample is a symbolic term
bool Planner::parseTerm(Tree t, double sign, std::vector<std::pair<int, double>>& terms,
                        std::vector<SymTerm>& sym)
{
    Tree   x, a, b;
    tvec   fs;
    double c;
    if (isSigNeg(t, x)) {
        return parseTerm(x, -sign, terms, sym);
    }
    if (isSigProd(t, fs) && fs.size() == 2) {
        a = fs[0], b = fs[1];
    } else if (isSigMul(t, a, b)) {
    } else if (isSigFIR(t, fs) && fs.size() == 2 && numVal(fs[1], c)) {
        a = fs[1], b = fs[0];
    } else {
        a = b = nullptr;
    }
    if (a != nullptr) {
        double     ca, cb;
        const bool na = numVal(a, ca);
        const bool nb = numVal(b, cb);
        if (na != nb) {
            Tree         y = na ? b : a;
            const double k = na ? ca : cb;
            if (!isReal(y)) return false;
            terms.push_back({atom(y, 0), sign * k});
            return true;
        }
        Tree   canon;
        double s;
        if (!na && isReal(t) && isReal(a) && isReal(b)) {
            if (fExact.variability(b) == kSamp && canonicalCoefficient(a, canon, s)) {
                sym.push_back({atom(b, 0), sign * s, canon});
                terms.push_back({atom(t, 0), sign});  // the term itself, if its symbol is alone
                return true;
            }
            if (fExact.variability(a) == kSamp && canonicalCoefficient(b, canon, s)) {
                sym.push_back({atom(a, 0), sign * s, canon});
                terms.push_back({atom(t, 0), sign});
                return true;
            }
        }
    }
    if (!isReal(t)) return false;
    terms.push_back({atom(t, 0), sign});
    return true;
}

// a real Sum, or a real FIR with numeric coefficients, of three terms or more, or of two
// terms of one magnitude other than 1 (sameMagnitude) : c * a - c * b factored is
// c * (a - b), one product less, and a difference of close values exact before its scaling
// (the scaled difference of fds.bow, c * x - c * x', cancelled two rounded products in
// single precision). The coefficients may be trees slower than the sample, compared up to
// their sign (canonicalCoefficient) : a FIR whose taps all have one such coefficient
// (bells : FIR[x, E14, 0, E15], E15 = -E14), a sum whose terms c * y hold one twice. A real
// sum of two terms of two magnitudes is a candidate : rewritten only if it holds a pair.
bool Planner::rowOf(Tree t, Row& row)
{
    tvec subs;
    row.node = t;
    row.terms.clear();
    row.sym.clear();
    row.candidate = false;
    if (fCone.count(t) != 0) {
        return false;  // its rounding reaches a delay amount, an index, an integer conversion :
                       // left as the certification bounded it
    }
    if (isSigSum(t, subs)) {
        if (!isReal(t)) return false;
        std::vector<SymTerm> sym;
        for (Tree s : subs) {
            if (!parseTerm(s, 1, row.terms, sym)) {
                return false;
            }
        }
        // a symbolic term counts if another one holds its coefficient ; it then leaves the
        // numeric terms, where it stood as an atom of coefficient +-1
        std::map<size_t, int> uses;
        for (auto& st : sym) {
            uses[st.c->serial()]++;
        }
        for (auto& st : sym) {
            if (uses[st.c->serial()] >= 2) {
                row.sym.push_back(st);
            }
        }
        if (!row.sym.empty()) {
            // the numeric terms, without the products c * y whose symbol is held twice
            std::vector<std::pair<int, double>> kept;
            for (Tree s : subs) {
                std::vector<std::pair<int, double>> one;
                std::vector<SymTerm>                os;
                parseTerm(s, 1, one, os);
                const bool symbolic = !os.empty() && uses[os[0].c->serial()] >= 2;
                for (auto& tm : one) {
                    if (!symbolic) {
                        kept.push_back(tm);
                    }
                }
            }
            row.terms = kept;
        }
    } else if (isSigFIR(t, subs) && subs.size() > 2) {
        if (!isReal(t) || !isReal(subs[0])) return false;
        std::vector<double> cs;
        bool                numeric = true;
        for (size_t i = 1; i < subs.size(); i++) {
            double c;
            if (!numVal(subs[i], c)) {
                numeric = false;
                break;
            }
            cs.push_back(c);
        }
        if (numeric) {
            for (size_t i = 0; i < cs.size(); i++) {
                if (cs[i] != 0) {
                    row.terms.push_back({atom(subs[0], int(i), sigClock(t)), cs[i]});
                }
            }
        } else {
            // every non-null tap of one symbolic coefficient, up to its sign
            Tree common = nullptr;
            for (size_t i = 1; i < subs.size(); i++) {
                if (isZero(subs[i])) {
                    continue;
                }
                Tree   canon;
                double s;
                if (!canonicalCoefficient(subs[i], canon, s) || (common && canon != common)) {
                    return false;
                }
                common = canon;
                row.sym.push_back({atom(subs[0], int(i) - 1, sigClock(t)), s, canon});
            }
            if (row.sym.size() < 2) {
                return false;
            }
            return true;
        }
    } else {
        return false;
    }
    // an atom held twice : its coefficients are added
    std::map<int, double> merged;
    std::vector<int>      order;
    for (auto& [a, c] : row.terms) {
        if (merged.find(a) == merged.end()) order.push_back(a);
        merged[a] += c;
    }
    row.terms.clear();
    for (int a : order) {
        if (merged[a] != 0) row.terms.push_back({a, merged[a]});
    }
    if (!row.sym.empty()) {
        return true;  // a symbolic coefficient held twice : one product less
    }
    if (row.terms.size() == 2) {
        const double m0 = std::fabs(row.terms[0].second), m1 = std::fabs(row.terms[1].second);
        if (sameMagnitude(std::max(m0, m1), std::min(m0, m1))) {
            return m0 != 1.0 && m1 != 1.0;
        }
        row.candidate = true;  // c_u * u + c_v * v may hold a proportional pair (plan, 0.)
        return true;
    }
    return row.terms.size() >= 3;
}

void Planner::collect(Tree L)
{
    // a depth-first walk in the order of the branches, rec bodies included : the atoms
    // are numbered in the order they are met, never by address
    std::unordered_set<Tree> seen;
    std::vector<Tree>        work{L};
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        if (!seen.insert(t).second) continue;
        Tree var, body;
        if (isRec(t, var, body)) {
            if (body != nullptr) work.push_back(body);
            continue;
        }
        for (int i = t->arity() - 1; i >= 0; i--) {
            work.push_back(t->branch(i));
        }
        Row row;
        if (rowOf(t, row)) {
            fRowOf[t] = int(fRows.size());
            fRows.push_back(row);
        }
    }
}

void Planner::plan()
{
    const size_t R = fRows.size();
    fRewrite.assign(R, false);
    if (R == 0) return;

    // 0. the proportional pairs : two atoms u < v of a row, of coefficients c_u and c_v,
    //    have the ratio rho = c_v / c_u. A pair (u, v, rho), rho other than +-1, that two
    //    rows at least hold, their ratios of one sign and of magnitudes the program cannot
    //    tell apart (sameMagnitude), becomes an atom P = u + rho * v, rho the ratio of the
    //    first row that holds it ; each of these rows replaces c_u * u + c_v * v by
    //    c_u * P. P is written on v, v + (1 / rho) * u, when more of its rows give v a
    //    coefficient of magnitude 1 than u, so that they read P without a product. The
    //    pair held by the most rows first, ties to the smallest (u, v, rho) ; a sub-sum of
    //    n terms that several rows hold at different scales is rebuilt by n - 1 pairs. A
    //    pair held by m rows saves m - 1 products and m - 1 additions. A term whose
    //    magnitude another term of its row holds stays out of the pairs : it belongs to the
    //    factoring by magnitude (1.) and to the pairs of coefficients +-1 (3.), which a
    //    proportional pair would break (the butterflies of FFT.dsp : 88 products more).
    {
        struct Cand {
            int    u, v;
            double rho;
            int    row;
        };
        size_t       work    = 0;
        const size_t kBudget = 50000000;
        auto         unit    = [](double rho) {
            const double m = std::fabs(rho);
            return sameMagnitude(std::max(m, 1.0), std::min(m, 1.0));
        };
        auto coefficient = [&](int r, int a) {
            for (auto& [b, c] : fRows[r].terms) {
                if (b == a) return c;
            }
            faustassert(false);
            return 0.0;
        };
        while (work <= kBudget) {
            // a shared pair is made of atoms that two rows at least hold
            std::unordered_map<int, int> holders;
            for (auto& row : fRows) {
                if (row.terms.size() < 2) continue;
                for (auto& [a, c] : row.terms) holders[a]++;
            }
            std::vector<Cand>                   cands;
            std::vector<std::pair<int, double>> shared;
            for (size_t r = 0; r < R; r++) {
                shared.clear();
                const auto& ts = fRows[r].terms;
                for (size_t i = 0; i < ts.size(); i++) {
                    // a term whose magnitude another term of the row holds is left to the
                    // factoring by magnitude (1.) and to the pairs of coefficients +-1 (3.)
                    bool alone = true;
                    for (size_t j = 0; j < ts.size() && alone; j++) {
                        const double mi = std::fabs(ts[i].second), mj = std::fabs(ts[j].second);
                        alone = (i == j) || !sameMagnitude(std::max(mi, mj), std::min(mi, mj));
                    }
                    if (alone && holders[ts[i].first] > 1) shared.push_back(ts[i]);
                }
                work += shared.size() * shared.size();
                for (size_t i = 0; i < shared.size(); i++) {
                    for (size_t j = i + 1; j < shared.size(); j++) {
                        auto [a, ca] = shared[i];
                        auto [b, cb] = shared[j];
                        if (a > b) {
                            std::swap(a, b);
                            std::swap(ca, cb);
                        }
                        const double rho = cb / ca;
                        if (!unit(rho) && std::isfinite(rho)) cands.push_back({a, b, rho, int(r)});
                    }
                }
            }
            if (cands.empty() || work > kBudget) break;
            std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) {
                return std::tie(x.u, x.v, x.rho, x.row) < std::tie(y.u, y.v, y.rho, y.row);
            });
            // the clusters : one (u, v), ratios of one sign the program cannot tell apart from
            // the first ratio of the cluster ; the largest first, ties to the first met
            size_t best = 0, bestEnd = 0;
            for (size_t i = 0; i < cands.size();) {
                size_t       j  = i + 1;
                const double m0 = std::fabs(cands[i].rho);
                while (j < cands.size() && cands[j].u == cands[i].u && cands[j].v == cands[i].v &&
                       (cands[j].rho > 0) == (cands[i].rho > 0) &&
                       sameMagnitude(std::max(m0, std::fabs(cands[j].rho)),
                                     std::min(m0, std::fabs(cands[j].rho)))) {
                    j++;
                }
                if (j - i >= 2 && j - i > bestEnd - best) {
                    best    = i;
                    bestEnd = j;
                }
                i = j;
            }
            if (bestEnd - best < 2) break;
            const int u = cands[best].u, v = cands[best].v;
            int       first = cands[best].row;
            double    rho   = cands[best].rho;
            int       unitU = 0, unitV = 0;
            for (size_t k = best; k < bestEnd; k++) {
                const int r = cands[k].row;
                if (r < first) {
                    first = r;
                    rho   = cands[k].rho;
                }
                unitU += std::fabs(coefficient(r, u)) == 1.0;
                unitV += std::fabs(coefficient(r, v)) == 1.0;
            }
            const bool onV = unitV > unitU;
            AtomDef    def;
            def.kind = AtomDef::kRatio;
            def.u    = onV ? v : u;
            def.v    = onV ? u : v;
            def.coef = onV ? 1.0 / rho : rho;
            def.rel  = 1;
            // a difference u - |rho| * v that most of its rows read negated is built
            // |rho| * v - u, read with the opposite coefficient : a row reduced to it is
            // then no negation
            int negated = 0;
            for (size_t k = best; k < bestEnd; k++) {
                negated += (coefficient(cands[k].row, def.u) < 0) ? 1 : -1;
            }
            if (def.coef < 0 && negated > 0) def.rel = -1;
            fAtoms.push_back(def);
            const int p = int(fAtoms.size()) - 1;
            for (size_t k = best; k < bestEnd; k++) {
                const int    r = cands[k].row;
                const double c = coefficient(r, def.u) * def.rel;
                std::vector<std::pair<int, double>> kept;
                for (auto& tc : fRows[r].terms) {
                    if (tc.first != u && tc.first != v) kept.push_back(tc);
                }
                kept.push_back({p, c});
                fRows[r].terms = kept;
            }
        }
    }

    // 1. the magnitudes of the coefficients, in clusters of the magnitudes the program
    //    cannot tell apart (sameMagnitude, a cluster always taking its first magnitude) ;
    //    the representative is 1 when the cluster holds it, else its most frequent value
    std::map<double, int> mags;
    for (auto& row : fRows) {
        for (auto& [a, c] : row.terms) mags[std::fabs(c)]++;
    }
    std::map<double, double> rep;
    for (auto it = mags.begin(); it != mags.end();) {
        const double                        start = it->first;
        std::vector<std::pair<double, int>> cluster;
        do {
            cluster.push_back(*it);
            ++it;
        } while (it != mags.end() && sameMagnitude(it->first, start));
        double best = cluster[0].first;
        int    n    = cluster[0].second;
        for (auto& [v, k] : cluster) {
            if (v == 1.0) {
                best = 1.0;
                n    = INT32_MAX;
            } else if (k > n) {
                best = v;
                n    = k;
            }
        }
        for (auto& [v, k] : cluster) rep[v] = best;
    }

    // 2. each row : the terms of magnitude 1 in its top sum, the others factored by
    //    magnitude into products c * S, S normalized with its first atom positive
    std::vector<int> groupsOf(R, 0);
    fSums.assign(R, Signed());
    for (size_t r = 0; r < R; r++) {
        // the groups by (magnitude, symbol serial, 0 for a number) ; the symbol of a serial
        std::map<std::pair<double, size_t>, Signed> groups;
        std::map<size_t, Tree>                      symbols;
        for (auto& [a, c] : fRows[r].terms) {
            const double m = rep[std::fabs(c)];
            const int    s = (c > 0) ? 1 : -1;
            if (m == 1.0) {
                fSums[r][a] += s;
            } else {
                groups[{m, 0}][a] += s;
            }
        }
        for (auto& st : fRows[r].sym) {
            const size_t key = st.c->serial();
            symbols[key]     = st.c;
            groups[{std::fabs(st.k), key}][st.atom] += (st.k > 0) ? 1 : -1;
        }
        for (auto& [ms, S] : groups) {
            const double m = ms.first;
            if (S.size() >= 2) groupsOf[r]++;
            const int flip = S.begin()->second;
            Signed    norm;
            for (auto& [a, s] : S) norm[a] = s * flip;
            auto key = std::make_tuple(m, ms.second, norm);
            auto it  = fProducts.find(key);
            int  p;
            if (it == fProducts.end()) {
                fSums.push_back(norm);
                AtomDef def;
                def.kind = AtomDef::kProduct;
                def.coef = m;
                def.sym  = ms.second ? symbols[ms.second] : nullptr;
                def.sum  = int(fSums.size()) - 1;
                fAtoms.push_back(def);
                p              = int(fAtoms.size()) - 1;
                fProducts[key] = p;
            } else {
                p = it->second;
            }
            fSums[r][p] += flip;
        }
    }

    // 3. the signed pair the most sums hold becomes an atom, until no pair is held twice ;
    //    ties go to the smallest (u, v, rel), so that the result does not depend on hashing
    size_t work = 0;
    for (auto& s : fSums) work += s.size() * s.size();
    const size_t kBudget = 50000000;
    while (work > 0) {
        // past the budget, stop before a counting pass whose result would be dropped (a
        // dense FIR of 32768 taps alone counts 5e8 pairs)
        if (work > kBudget) break;
        // a pair held twice is made of atoms held by two sums at least : the pairs of the
        // other atoms are counted once and never chosen, they are not counted. The work,
        // which the budget reads, stays that of the whole sums.
        std::unordered_map<int, int> holders;
        for (auto& s : fSums) {
            if (s.size() < 2) continue;
            for (auto& [a, sign] : s) holders[a]++;
        }
        std::unordered_map<uint64_t, int> count;
        size_t                            pass = 0;
        std::vector<std::pair<int, int>>  shared;
        for (auto& s : fSums) {
            if (s.size() < 2) continue;
            pass += s.size() * s.size();
            shared.clear();
            for (auto& [a, sign] : s) {
                if (holders[a] > 1) shared.emplace_back(a, sign);
            }
            for (size_t i = 0; i < shared.size(); ++i) {
                for (size_t j = i + 1; j < shared.size(); ++j) {
                    const uint64_t key = (uint64_t(shared[i].first) << 33) |
                                         (uint64_t(shared[j].first) << 1) |
                                         uint64_t(shared[i].second * shared[j].second > 0);
                    count[key]++;
                }
            }
        }
        uint64_t bestKey = 0;
        int      bestN   = 1;
        for (auto& [key, n] : count) {
            if (n > bestN || (n == bestN && n > 1 && key < bestKey)) {
                bestKey = key;
                bestN   = n;
            }
        }
        if (bestN < 2 || work > kBudget) break;
        work += pass;
        const int u   = int(bestKey >> 33);
        const int v   = int((bestKey >> 1) & 0xFFFFFFFF);
        const int rel = (bestKey & 1) ? 1 : -1;
        AtomDef   def;
        def.kind = AtomDef::kPair;
        def.u    = u;
        def.v    = v;
        def.rel  = rel;
        fAtoms.push_back(def);
        const int t = int(fAtoms.size()) - 1;
        for (auto& s : fSums) {
            auto iu = s.find(u);
            auto iv = s.find(v);
            if (iu != s.end() && iv != s.end() && iu->second * iv->second == rel) {
                const int su = iu->second;
                s.erase(iu);
                s.erase(v);
                s[t] = su;
            }
        }
    }

    // 3'. the orientation of a difference u - v, or u - |rho| * v of a proportional pair :
    //    a sum whose terms are all negated is emitted as a negation (emitSum), a row
    //    reduced to -(u - v) among them. The pair is built v - u (|rho| * v - u), the exact
    //    opposite in floating point, when that leaves fewer such sums among its readers,
    //    their signs inverted. A pair read by another pair keeps its orientation (u carries
    //    no sign there) ; u + v has no opposite without a negation.
    {
        std::unordered_set<int> inPair;
        for (const auto& def : fAtoms) {
            if (def.kind == AtomDef::kPair || def.kind == AtomDef::kRatio) {
                inPair.insert(def.u);
                inPair.insert(def.v);
            }
        }
        auto negation = [](const Signed& s) {
            for (const auto& [a, sg] : s) {
                if (sg > 0) return 0;
            }
            return s.empty() ? 0 : 1;
        };
        for (size_t t = 0; t < fAtoms.size(); t++) {
            const AtomDef& d          = fAtoms[t];
            const bool     difference = (d.kind == AtomDef::kPair && d.rel < 0) ||
                                    (d.kind == AtomDef::kRatio && d.coef < 0);
            if (!difference || inPair.count(int(t)) != 0) {
                continue;
            }
            int before = 0, after = 0;
            for (auto& s : fSums) {
                auto it = s.find(int(t));
                if (it == s.end()) continue;
                before += negation(s);
                it->second = -it->second;
                after += negation(s);
                it->second = -it->second;
            }
            if (after < before) {
                if (d.kind == AtomDef::kPair) {
                    std::swap(fAtoms[t].u, fAtoms[t].v);
                } else {
                    fAtoms[t].rel = -fAtoms[t].rel;  // |rho| * v - u, or back to u - |rho| * v
                }
                for (auto& s : fSums) {
                    auto it = s.find(int(t));
                    if (it != s.end()) it->second = -it->second;
                }
            }
        }
    }

    // 4. a row is rewritten when it gains : a factored group, a pair (proportional or
    //    not), a product held by another row or whose sum holds a pair
    std::map<int, int> productUses;
    for (size_t r = 0; r < R; r++) {
        for (auto& [a, s] : fSums[r]) {
            if (fAtoms[a].kind == AtomDef::kProduct) productUses[a]++;
        }
    }
    auto holdsPair = [&](const Signed& s) {
        for (auto& [a, x] : s) {
            if (fAtoms[a].kind == AtomDef::kPair || fAtoms[a].kind == AtomDef::kRatio) return true;
        }
        return false;
    };
    for (size_t r = 0; r < R; r++) {
        // a candidate row gains only by a pair, in its sum or in the sum of one of its products
        bool gain = holdsPair(fSums[r]) || (!fRows[r].candidate && groupsOf[r] > 0);
        for (auto& [a, s] : fSums[r]) {
            if (fAtoms[a].kind == AtomDef::kProduct &&
                ((!fRows[r].candidate && productUses[a] > 1) || holdsPair(fSums[fAtoms[a].sum]))) {
                gain = true;
            }
        }
        // a row of a region stays on its clock : when its terms on that clock cancel out, k x - k x,
        // the others may be signals of the outside, and the sum, whose past may be read, would
        // become one of them
        if (gain && fRegions) {
            Tree clk = clockOf(fRows[r].node);
            gain     = isClkRoot(clk) || clk == clkSamples() || holdsClock(fSums[r], clk);
        }
        fRewrite[r] = gain;
    }
    for (auto& s : fSums) {
        for (auto& [a, x] : s) fReads[a]++;
    }
    for (auto& def : fAtoms) {
        if (def.kind == AtomDef::kPair || def.kind == AtomDef::kRatio) {
            fReads[def.u]++;
            fReads[def.v]++;
        }
    }
}

bool Planner::holdsClock(const Signed& s, Tree clk) const
{
    for (const auto& [a, sg] : s) {
        const AtomDef& def = fAtoms[a];
        bool           on;
        if (def.kind == AtomDef::kOrig) {
            on = (def.orig.delay > 0 ? def.orig.clock : clockOf(def.orig.base)) == clk;
        } else if (def.kind == AtomDef::kProduct) {
            on = holdsClock(fSums[def.sum], clk);
        } else {
            on = holdsClock({{def.u, 1}}, clk) || holdsClock({{def.v, 1}}, clk);
        }
        if (on) {
            return true;
        }
    }
    return false;
}

Tree Planner::buildAtom(int a, std::unordered_map<Tree, Tree>& memo)
{
    auto it = fBuilt.find(a);
    if (it != fBuilt.end()) return it->second;
    const AtomDef& def = fAtoms[a];
    Tree           t;
    if (def.kind == AtomDef::kOrig) {
        auto m = memo.find(def.orig.base);
        faustassert(m != memo.end());
        t = m->second;
        // a member of a recursion is read at the current tick as x@0, the form the code
        // generators expect there ; another signal read without delay is itself
        int  i;
        Tree g;
        if (def.orig.delay > 0 || isProj(def.orig.base, &i, g)) {
            Tree d = sigInt(def.orig.delay);
            // The clock of the tap, as the rewriting leaves it : the cadence it carries is a
            // signal, rewritten as the others. A projection read at the current tick without
            // a tap has no clock of its own : it is read on its own clock.
            Tree clk = def.orig.clock;
            if (clk == nullptr) {
                clk = fRegions ? clockOf(def.orig.base) : clkSamples();
            }
            if (auto c = memo.find(clk); c != memo.end()) {
                clk = c->second;
            }
            t = sigDelay(clk, t, d);
        }
    } else if (def.kind == AtomDef::kProduct) {
        Tree c = coefficientTree(def, false);
        Tree s = buildSigned(fSums[def.sum], memo);
        t      = sigProd({c, s});
    } else if (def.kind == AtomDef::kRatio) {
        // u + rho * v, or |rho| * v - u when built opposite (rel -1, rho < 0)
        Tree u = buildAtom(def.u, memo);
        Tree v = buildAtom(def.v, memo);
        Tree c = sigReal(std::fabs(def.coef));
        Tree p = sigProd({c, v});
        if (def.rel < 0) {
            Tree n = sigNeg(u);
            t      = sigSum({p, n});
        } else if (def.coef < 0) {
            Tree n = sigNeg(p);
            t      = sigSum({u, n});
        } else {
            t = sigSum({u, p});
        }
    } else {
        Tree u = buildAtom(def.u, memo);
        Tree v = buildAtom(def.v, memo);
        if (def.rel < 0) v = sigNeg(v);
        t = sigSum({u, v});
    }
    fBuilt[a] = t;
    return t;
}

/// the coefficient of a product, negated or not : the number, or the symbol times the number
Tree Planner::coefficientTree(const AtomDef& def, bool negated)
{
    if (def.sym == nullptr) {
        return sigReal(negated ? -def.coef : def.coef);
    }
    Tree c = (def.coef == 1.0) ? def.sym : sigProd({sigReal(def.coef), def.sym});
    return negated ? sigNeg(c) : c;
}

Tree Planner::buildSigned(const Signed& s, std::unordered_map<Tree, Tree>& memo)
{
    tvec terms;
    for (auto& [a, sg] : s) {
        Tree x = buildAtom(a, memo);
        if (sg < 0) x = sigNeg(x);
        terms.push_back(x);
    }
    faustassert(!terms.empty());
    return (terms.size() == 1) ? terms[0] : sigSum(terms);
}

// the top sum of row r. A row reduced to -(c * S), S normalized with its first atom positive
// and read by no other row, is c * (-S), its positive terms first, or (-c) * S when S has
// no negative term : no negation left
Tree Planner::buildRow(int r, std::unordered_map<Tree, Tree>& memo)
{
    const Signed& top = fSums[r];
    if (top.size() == 1 && top.begin()->second < 0) {
        const int      p   = top.begin()->first;
        const AtomDef& def = fAtoms[p];
        if (def.kind == AtomDef::kProduct && fReads[p] == 1) {
            const Signed& S = fSums[def.sum];
            tvec          pos, neg;
            for (auto& [a, sg] : S) {
                Tree x = buildAtom(a, memo);
                if (sg < 0) {
                    pos.push_back(x);
                } else {
                    neg.push_back(sigNeg(x));
                }
            }
            if (pos.empty()) {
                return sigProd({coefficientTree(def, true), buildSigned(S, memo)});
            }
            pos.insert(pos.end(), neg.begin(), neg.end());
            return sigProd({coefficientTree(def, false), (pos.size() == 1) ? pos[0] : sigSum(pos)});
        }
    }
    return buildSigned(top, memo);
}

Tree Planner::rewrite(Tree L, std::unordered_map<Tree, Tree>& memo)
{
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        auto it = fRowOf.find(orig);
        if (it == fRowOf.end() || !fRewrite[it->second]) return rebuilt;
        return buildRow(it->second, memo);
    };
    return treeRewritePaired(L, rule, memo);
}

/// a real product at the sample rate that holds a slower factor (a control, a constant of
/// the initialization) : a number held in one of its factors -- a product k * S, as the
/// planner builds it or the normal form holds it, a gain kernel FIR[x, k] -- joins the
/// product, its factors ordered by rate, so that the generators compute k * slow at the slow
/// rate : one product less per sample (karplus32 : 0.5 * (a + b) in a product by a control,
/// fSlow4 * (0.5f * (a + b)) instead of fSlow3 * (a + b)). A factor read elsewhere stays
/// whole : its product is computed once, and released in each of its readers it would be
/// computed again (vocal, the gain of a filter section read by its two states)
Tree foldSlowGains(Tree L, std::unordered_map<Tree, Tree>& memo)
{
    const TypedAttributes          exact;
    const std::unordered_set<Tree> cone = decisionCone(L, /*discontinuities*/ false);
    // the number of reads of every signal, one per branch that holds it
    std::unordered_map<Tree, int> reads;
    {
        std::unordered_set<Tree> seen;
        std::vector<Tree>        work{L};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) {
                continue;
            }
            Tree var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    reads[body]++;
                    work.push_back(body);
                }
                continue;
            }
            for (int i = 0; i < t->arity(); i++) {
                reads[t->branch(i)]++;
                work.push_back(t->branch(i));
            }
        }
    }
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        tvec fo, fr;
        if (!isSigProd(orig, fo) || !isSigProd(rebuilt, fr) || fo.size() != fr.size() ||
            exact.nature(orig) != kReal || exact.variability(orig) != kSamp || cone.count(orig) != 0) {
            return rebuilt;
        }
        bool slow = false;
        for (Tree f : fo) {
            slow = slow || exact.variability(f) < kSamp;
        }
        if (!slow) {
            return rebuilt;
        }
        // the factors, (rebuilt factor, its rate), the numbers of the inner products and
        // gain kernels released
        std::vector<std::pair<Tree, int>> out;
        bool                              changed = false;
        double                            v;
        for (size_t k = 0; k < fo.size(); k++) {
            tvec so, sr;
            if (reads[fo[k]] != 1) {
                out.push_back({fr[k], exact.variability(fo[k])});
                continue;
            }
            if (exact.nature(fo[k]) == kReal && exact.variability(fo[k]) == kSamp &&
                isSigProd(fo[k], so) && isSigProd(fr[k], sr) && so.size() == sr.size()) {
                bool number = false;
                for (Tree s : so) {
                    number = number || numVal(s, v);
                }
                if (number) {
                    for (size_t j = 0; j < so.size(); j++) {
                        out.push_back({sr[j], exact.variability(so[j])});
                    }
                    changed = true;
                    continue;
                }
            }
            if (exact.nature(fo[k]) == kReal && isSigFIR(fo[k], so) && so.size() == 2 &&
                isSigFIR(fr[k], sr) && sr.size() == 2 && numVal(sr[1], v)) {
                out.push_back({sr[1], kKonst});
                out.push_back({sr[0], exact.variability(so[0])});
                changed = true;
                continue;
            }
            out.push_back({fr[k], exact.variability(fo[k])});
        }
        if (!changed) {
            return rebuilt;
        }
        std::stable_sort(out.begin(), out.end(),
                         [](const std::pair<Tree, int>& a, const std::pair<Tree, int>& b) {
                             return a.second < b.second;
                         });
        tvec fs;
        for (auto& [f, r] : out) {
            fs.push_back(f);
        }
        return sigProd(fs);
    };
    return treeRewritePaired(L, rule, memo);
}

/// the gain of a recursive filter carried into its slower input (3e). A linear filter is
/// time-invariant : for a constant gain k, k * IIR(x; a) = IIR(k * x; a), the state of the
/// second k times that of the first. In a real product outside the cone of the memory
/// decisions, a factor IIR(x; a) that this product alone reads, its input x real and slower
/// than the sample, and the constant factors of the product (numbers, constants of the
/// initialization) become the factor IIR(k * x; a) : k * x is computed at the rate of x, one
/// product less per sample (volume : input * (0.001 * IIR(gain; 0.999)) becomes
/// input * IIR(0.001 * gain; 0.999), as master-dev computes it ; a smoother of numeric pole
/// is no IRM, the normal form keeps it a filter of unit input gain, its gain 1 - p a
/// factor). A gain that changes at the control rate is no constant : the state would keep
/// the former scale.
Tree foldIirGains(Tree L, std::unordered_map<Tree, Tree>& memo)
{
    const TypedAttributes          exact;
    const std::unordered_set<Tree> cone = decisionCone(L, /*discontinuities*/ false);
    std::unordered_map<Tree, int>  reads;
    {
        std::unordered_set<Tree> seen;
        std::vector<Tree>        work{L};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) continue;
            Tree var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    reads[body]++;
                    work.push_back(body);
                }
                continue;
            }
            for (int i = 0; i < t->arity(); i++) {
                reads[t->branch(i)]++;
                work.push_back(t->branch(i));
            }
        }
    }
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree       oa, ob, a, b;
        tvec       fo, fr;
        const bool nary = isSigProd(orig, fo) && isSigProd(rebuilt, fr) && fo.size() == fr.size();
        const bool bin  = !nary && isSigMul(orig, oa, ob) && isSigMul(rebuilt, a, b);
        if ((!nary && !bin) || orig->getType() == nullptr || exact.nature(orig) != kReal ||
            cone.count(orig) != 0) {
            return rebuilt;
        }
        if (bin) {
            fo = {oa, ob};
            fr = {a, b};
        }
        // the filter, and the constant factors of the product
        int               filter = -1;
        std::vector<bool> constant(fo.size(), false);
        tvec              gains;
        for (size_t k = 0; k < fo.size(); k++) {
            tvec iir;
            if (filter < 0 && isSigIIR(fo[k], iir) && reads[fo[k]] == 1 && cone.count(fo[k]) == 0 &&
                exact.nature(fo[k]) == kReal && exact.nature(iir[0]) == kReal &&
                exact.variability(iir[0]) < kSamp) {
                filter = int(k);
            } else if (exact.nature(fo[k]) == kReal && exact.variability(fo[k]) == kKonst) {
                constant[k] = true;
                gains.push_back(fr[k]);
            }
        }
        if (filter < 0 || gains.empty()) {
            return rebuilt;
        }
        tvec iir;
        isSigIIR(fr[filter], iir);
        gains.push_back(iir[0]);
        Tree x  = sigProd(gains);  // k * x, at the rate of x
        iir[0]  = x;
        Tree f  = sigIIR(sigClock(fr[filter]), iir);
        tvec rest;
        for (size_t k = 0; k < fo.size(); k++) {
            if (int(k) == filter) {
                rest.push_back(f);
            } else if (!constant[k]) {
                rest.push_back(fr[k]);
            }
        }
        if (rest.size() == 1) {
            return rest[0];
        }
        return nary ? sigProd(rest) : sigMul(rest[0], rest[1]);
    };
    return treeRewritePaired(L, rule, memo);
}

/// a negated factor, one whose code costs exactly a negation, and its opposite : neg(x), x ;
/// FIR(x; -1, ..., -1), FIR(x; 1, ..., 1) ; a sum of negations neg(a) + neg(b) + ..., a + b
/// + .... A FIR of other negative taps is written with negative literals, no negation.
bool negatedFactor(Tree f, Tree& opposite)
{
    Tree x;
    tvec ts;
    if (isSigNeg(f, x)) {
        opposite = x;
        return true;
    }
    if (isSigFIR(f, ts) && ts.size() >= 2) {
        tvec opp{ts[0]};
        for (size_t i = 1; i < ts.size(); i++) {
            double v;
            int    k;
            if (isSigReal(ts[i], &v) && v == -1.0) {
                opp.push_back(sigReal(1.0));
            } else if (isSigInt(ts[i], &k) && k == -1) {
                opp.push_back(sigInt(1));
            } else {
                return false;
            }
        }
        opposite = sigFIR(sigClock(f), opp);
        return true;
    }
    if (isSigSum(f, ts) && !ts.empty()) {
        tvec opp;
        for (Tree t : ts) {
            if (!isSigNeg(t, x)) return false;
            opp.push_back(x);
        }
        opposite = sigSum(opp);
        return true;
    }
    return false;
}

/// the negations out of the products (3d.3) : in a real product, a negated factor is
/// replaced by its opposite, and the product negated when they are odd in number ;
/// neg(neg(y)) is y. Bottom-up, a negation rises through nested products to the sum that
/// reads it, which subtracts it (emitSum) ; another reader reads one negation, as before.
/// The normal form keeps the slower coefficient of a product positive and its sign in the
/// other factor : E3 * FIR(x; -1, -1), written fConst5 * (-x0 - x1) + t where t -
/// fConst5 * (x0 + x1) holds no negation. Exact : the rounding to nearest commutes with the
/// negation, and emitSum computes a sum as its signed chain. A FIR or a sum read elsewhere
/// stays as it is (its opposite would be computed besides it) ; a neg(x) is replaced by x,
/// computed anyway. Real arithmetic only, outside the cone of the memory decisions.
Tree liftNegations(Tree L, std::unordered_map<Tree, Tree>& memo)
{
    const TypedAttributes          exact;
    const std::unordered_set<Tree> cone = decisionCone(L, /*discontinuities*/ false);
    std::unordered_map<Tree, int>  reads;
    {
        std::unordered_set<Tree> seen;
        std::vector<Tree>        work{L};
        while (!work.empty()) {
            Tree t = work.back();
            work.pop_back();
            if (!seen.insert(t).second) continue;
            Tree var, body;
            if (isRec(t, var, body)) {
                if (body != nullptr) {
                    reads[body]++;
                    work.push_back(body);
                }
                continue;
            }
            for (int i = 0; i < t->arity(); i++) {
                reads[t->branch(i)]++;
                work.push_back(t->branch(i));
            }
        }
    }
    auto rule = [&](Tree orig, Tree rebuilt) -> Tree {
        // a negation, or a product, real and outside the cone (the form first : only signals
        // carry a type)
        Tree       x, y, a, b, oa, ob;
        tvec       fo, fr;
        const bool neg  = isSigNeg(orig, x);
        const bool nary = !neg && isSigProd(orig, fo) && isSigProd(rebuilt, fr) && fo.size() == fr.size();
        const bool bin  = !neg && !nary && isSigMul(orig, oa, ob) && isSigMul(rebuilt, a, b);
        if ((!neg && !nary && !bin) || orig->getType() == nullptr || exact.nature(orig) != kReal ||
            cone.count(orig) != 0) {
            return rebuilt;
        }
        if (neg) {
            return (isSigNeg(rebuilt, x) && isSigNeg(x, y)) ? y : rebuilt;
        }
        if (bin) {
            fo = {oa, ob};
            fr = {a, b};
        }
        int  negated = 0;
        tvec fs;
        for (size_t k = 0; k < fr.size(); k++) {
            Tree opp;
            if (exact.nature(fo[k]) == kReal && negatedFactor(fr[k], opp) &&
                (isSigNeg(fr[k], x) || reads[fo[k]] == 1)) {
                fs.push_back(opp);
                negated++;
            } else {
                fs.push_back(fr[k]);
            }
        }
        if (negated == 0) {
            return rebuilt;
        }
        Tree p = nary ? sigProd(fs) : sigMul(fs[0], fs[1]);
        return (negated % 2 == 1) ? sigNeg(p) : p;
    };
    return treeRewritePaired(L, rule, memo);
}

}  // namespace

Tree shareSums(Tree L, std::unordered_map<Tree, Tree>* image)
{
    Planner p(L);
    p.fRegions = hasClockRegion(L);
    if (p.fRegions) {
        p.fClocks = sigClocks(L, "in the sharing of the sums");
    }
    p.collect(L);
    p.plan();
    bool any = false;
    for (bool b : p.fRewrite) any = any || b;
    std::unordered_map<Tree, Tree> rows, gains;
    Tree                           L1 = L;
    if (any) {
        L1 = p.rewrite(L, rows);
        completeTypes(L1, rows);
    }
    std::unordered_map<Tree, Tree> iirs;
    Tree                           L1b = foldIirGains(L1, iirs);
    completeTypes(L1b, iirs);
    Tree L2 = foldSlowGains(L1b, gains);
    completeTypes(L2, gains);
    std::unordered_map<Tree, Tree> negs;
    Tree                           L3 = liftNegations(L2, negs);
    completeTypes(L3, negs);
    if (image != nullptr) {
        *image = any ? rows : iirs;
        if (any) {
            composeImage(*image, iirs);
        }
        composeImage(*image, gains);
        composeImage(*image, negs);
    }
    return L3;
}
