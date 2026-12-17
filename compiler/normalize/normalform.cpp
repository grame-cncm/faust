/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2003-2018 GRAME, Centre National de Creation Musicale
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

#include <stdio.h>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "global.hh"
#include "revealIIR.hh"
#include "revealPhase.hh"
#include "ppbox.hh"
#include "ppsig.hh"
#include "sigNewConstantPropagation.hh"
#include "placeGains.hh"
#include "sigPromotion.hh"
#include "sigtyperules.hh"
#include "sigclockrules.hh"
#include "simplify.hh"
#include "timing.hh"
#include "tree.hh"
#include "rewrite.hh"

using namespace std;

//----------------------------------------------------------------------------------------
// Delayed-alias dissolution, caller side (spec GC-MEMBRES par.8).
//
// A member r of a recursive group whose definition is a pure literal delay
// x = y@n (literal n >= 0) stores nothing of its own : every reader can read
// y n taps deeper. The previous implementation lived INSIDE normalizeRecGroups
// behind three semantic callbacks (delayedBranch / shiftTerm / reshift) ;
// this one keeps the signal knowledge where it belongs :
//
//   1. detect the alias members, and drop every alias that reaches itself
//      through MENTION edges (its payload uses an alias whose payload uses...
//      -- the closure that makes the re-pointing rule terminate by
//      construction). A cycle keeps all its members : a delay loop needs its
//      storage, and if nothing external reads it, gcRecGroups collects it
//      wholesale. Alias-of-alias CHAINS stay lazy : the rule folds them on
//      demand ;
//   2. re-point every reference in ONE treeRewritePaired pass -- the rule
//      matches the ORIGINAL, where the group identity is unambiguous even
//      with nested groups, and folds the amounts locally (same doctrine as
//      the old reshift) so no nested delay is ever created ;
//   3. gcRecGroups : the now-unreferenced members disappear -- and whatever
//      they alone kept alive with them -- projections renumbered.
//----------------------------------------------------------------------------------------
/// The boundaries of normalizeRecGroups : the exits of the clock regions. A recursion inside
/// a region and a recursion outside it that read each other are on two clocks ; merged into
/// one group, the rule (proj) would give the outer projections the clock of the region.
static bool isRegionExit(Tree t)
{
    return isSigUp(t) || isSigBraid(t) || isSigOneOf(t) || isSigSpecOut(t);
}

static Tree dissolveDelayedAliases(Tree L)
{
    // ---- 1a. collect the raw aliases, keyed by their (hash-consed)
    // projection node : projNode -> (payload, literal amount)
    struct Alias {
        Tree payload;
        int  amount;
        Tree clock;  // the clock of the delay the alias stands for, nullptr at depth 0
    };
    map<Tree, Alias, treeorder> raw;
    {
        set<Tree, treeorder>  seen;
        vector<Tree>          work{L};
        while (!work.empty()) {
            Tree n = work.back();
            work.pop_back();
            if (!seen.insert(n).second) {
                continue;
            }
            Tree id, body;
            if (isRec(n, id, body)) {
                // In a complete signal term these are malformations, not
                // cases : a SYMREC without its RECDEF is a never-defined
                // reference (the guide's 'fatal erasure', asserted by
                // rewrite.hh as well), and every signal-level letrec is a
                // LIST of definitions accessed through projections.
                faustassert(body != nullptr);
                faustassert(isList(body));
                int i = 0;
                for (Tree l = body; isList(l); l = tl(l), i++) {
                    Tree def = hd(l);
                    Tree y, ny, clk;
                    int  amt, j;
                    Tree h;
                    // The rule is UNIFORM over n >= 0 : for all d,
                    // x = y@0 implies x@d = y@d -- the zero case is not an
                    // exception, and keeping an arbitrary n >= 1 boundary
                    // here would be doctrine debt. The LITERAL restriction,
                    // however, is semantics, not caution : with a variable
                    // amount v, (y@v)@d = y@(d + v@d) -- the amount is read
                    // at the SHIFTED time -- not y@(v+d) ; folding would
                    // substitute v(t) for v(t-d). Even a slow amount fails
                    // at parameter changes, and the correct generalized form
                    // would need v's own history line, killing the storage
                    // argument. Only a compile-time literal is truly
                    // time-invariant : isSigInt is the exact guard. At depth 0 the payload is
                    // restricted to a PROJECTION : only a member COPY
                    // duplicates storage (x = E just names E's history, the
                    // line would merely move). Empirically the zero case
                    // never fires today (corpus byte-identical with and
                    // without it, 2026-08-15) : the uniformity is kept for
                    // the semantics, not for the corpus.
                    if (isSigDelay(def, clk, y, ny) && isSigInt(ny, &amt) && amt >= 1) {
                        raw[proj(i, n)] = {y, amt, clk};
                    } else if (isProj(def, j, h) ||
                               (isSigDelay(def, y, ny) && isSigInt(ny, &amt) && amt == 0 &&
                                isProj(y, j, h))) {
                        raw[proj(i, n)] = {isProj(def, j, h) ? def : y, 0, nullptr};
                    }
                    work.push_back(def);
                }
                continue;
            }
            for (int i = 0; i < n->arity(); i++) {
                work.push_back(n->branch(i));
            }
        }
    }
    if (raw.empty()) {
        return L;
    }

    // ---- 1b. drop alias CYCLES whole -- the guard that makes the
    // re-pointing rule below terminate by construction, not by traversal
    // order. The rule rewrites an alias's payload on demand, and that
    // payload may use other aliases, whose payloads are rewritten on
    // demand in turn : the reentrant chain follows the MENTION edges
    // a -> b, "the payload of a contains a use of alias b", found by
    // walking the payload through BRANCHES only. (Branches only,
    // deliberately : a RECDEF body met during the real rewrite is
    // pre-memoized before its definitions descend, and walking it here
    // would kill every intra-group alias for nothing.) A mention CYCLE
    // never completes a memo entry -- the payload of x = (y@1)@9 chains
    // to y whatever wraps it, a compound payload like (y+1)@4 mentions y
    // all the same, and a pure delay loop is the projection-only case --
    // so every alias that reaches itself through mention edges is left
    // undissolved. Its storage was needed anyway (a delay loop keeps a
    // line), and if nothing external reads the cycle, gcRecGroups
    // collects it wholesale : the old ad hoc cycle guard became a
    // theorem. On the acyclic remainder the reentrant chain descends a
    // finite DAG : termination is structural. Self-reach is the one-step
    // case of the closure. Chains stay LAZY : a surviving alias keeps
    // its collected payload untouched, the rule folds on demand.
    map<Tree, Alias, treeorder> resolved;
    {
        // the mention edges, one branch walk per alias
        map<Tree, vector<Tree>, treeorder> mentions;
        for (const auto& [p, a] : raw) {
            set<Tree, treeorder> seen;
            vector<Tree>         work{a.payload};
            while (!work.empty()) {
                Tree n = work.back();
                work.pop_back();
                if (!seen.insert(n).second) {
                    continue;
                }
                if (raw.count(n)) {
                    mentions[p].push_back(n);
                }
                for (int i = 0; i < n->arity(); i++) {
                    work.push_back(n->branch(i));
                }
            }
        }
        // transitive self-reach over the mention edges
        for (const auto& [p, a] : raw) {
            set<Tree, treeorder> seen;
            vector<Tree>         work;
            if (auto it = mentions.find(p); it != mentions.end()) {
                work = it->second;
            }
            bool cyclic = false;
            while (!work.empty() && !cyclic) {
                Tree n = work.back();
                work.pop_back();
                if (n == p) {
                    cyclic = true;
                    break;
                }
                if (!seen.insert(n).second) {
                    continue;
                }
                if (auto it = mentions.find(n); it != mentions.end()) {
                    work.insert(work.end(), it->second.begin(), it->second.end());
                }
            }
            if (!cyclic) {
                resolved[p] = a;
            }
        }
    }
    if (resolved.empty()) {
        return L;
    }

    // ---- 2. one re-pointing pass. The rule matches ORIGINAL nodes ; the
    // payload is itself rewritten on demand through the shared memo (it may
    // read other aliases).
    unordered_map<Tree, Tree>        memo;
    function<Tree(Tree, Tree)> rule = [&](Tree orig, Tree rebuilt) -> Tree {
        int  i;
        Tree g;
        Tree oclk, op, oy;
        // a delay over an alias projection folds : (proj@n)@k -> payload@(n+k), when the two
        // delays count on the same clock
        if (isSigDelay(orig, oclk, op, oy)) {
            auto a = resolved.find(op);
            if (a != resolved.end() && (a->second.clock == nullptr || a->second.clock == oclk)) {
                Tree pay = treeRewritePaired(a->second.payload, rule, memo);
                Tree clk, x2, k;  // the rewritten clock, the rewritten amount
                const bool delay = isSigDelay(rebuilt, clk, x2, k);
                faustassert(delay);
                return sigDelay(clk, pay,
                                simplifyExpression(sigAdd(sigInt(a->second.amount), k)));
            }
        }
        // a bare alias projection reads the payload at the alias depth --
        // and a zero-depth alias reads it directly, no delay node
        if (isProj(orig, i, g)) {
            auto a = resolved.find(orig);
            if (a != resolved.end()) {
                Tree pay = treeRewritePaired(a->second.payload, rule, memo);
                if (a->second.amount == 0) {
                    return pay;
                }
                // the clock of the delay, as the rewriting leaves it : the cadence it
                // carries is a signal, rewritten as the others
                Tree clk    = treeRewritePaired(a->second.clock, rule, memo);
                Tree amount = sigInt(a->second.amount);
                return sigDelay(clk, pay, amount);
            }
        }
        return rebuilt;
    };
    Tree L2 = treeRewritePaired(L, rule, memo);

    // ---- 3. the dead members -- and their cascades -- disappear
    return gcRecGroups(L2);
}

// Implementation

//----------------------------------------------------------------------------------------
// The normalization fixpoint (-eta / -etai <n>).
//
// Interval-driven constant propagation changes the TOPOLOGY of recursions: a
// projection with a singleton interval becomes a constant, edges of the dependency
// graph disappear, groups shrink -- and two distinct recursive expressions can become
// alpha-EQUIVALENT. The symbolic representation cannot fuse them (distinct variables),
// but in de Bruijn form alpha-equivalence IS syntactic equality, so hash-consing
// fuses them for free. Fusion in turn makes pointers equal, the canonical maps of the
// polynomial normal form collect the newly identical terms, intervals tighten, new
// constants appear... hence the loop, iterated until the de Bruijn form is
// POINTER-stable. Termination: (distinct recursive groups, non-constant nodes)
// decreases on every productive iteration.
//----------------------------------------------------------------------------------------

/**
 * The AC hash of a (de Bruijn) tree: a memoized structural hash that is INSENSITIVE
 * to permutations inside commutative operations. At a commutative binop, the whole
 * same-operator spine is FLATTENED (a normalized sum is a binary comb, so a
 * permutation also changes the associativity) and the MULTISET of its leaves is
 * combined orderlessly. Two successive iterations of the normalization loop with
 * equal AC hashes differ only by alpha-renaming (the de Bruijn form has no names)
 * and commutative permutations: nothing that counts -- the loop can stop. A 64-bit
 * collision would stop one iteration early, with a correct (just possibly less
 * simplified) tree: a benign failure mode.
 */
static uint64_t acHash(Tree t, std::map<Tree, uint64_t, treeorder>& memo);

static void acFlatten(Tree t, int op, std::vector<uint64_t>& leaves,
                      std::map<Tree, uint64_t, treeorder>& memo)
{
    int  op2;
    Tree x, y;
    if (isSigBinOp(t, &op2, x, y) && op2 == op) {
        acFlatten(x, op, leaves, memo);
        acFlatten(y, op, leaves, memo);
    } else {
        leaves.push_back(acHash(t, memo));
    }
}

static uint64_t acHash(Tree t, std::map<Tree, uint64_t, treeorder>& memo)
{
    auto it = memo.find(t);
    if (it != memo.end()) {
        return it->second;
    }

    uint64_t h;
    int      op;
    Tree     x, y;
    if (isSigBinOp(t, &op, x, y) && isCommutativeOpcode(op)) {
        // orderless combine of the flattened spine's leaves
        std::vector<uint64_t> leaves;
        acFlatten(x, op, leaves, memo);
        acFlatten(y, op, leaves, memo);
        uint64_t sum = 0;
        for (uint64_t l : leaves) {
            // mix each leaf so the sum resists simple collisions
            l ^= l >> 33;
            l *= 0xff51afd7ed558ccdULL;
            l ^= l >> 33;
            sum += l;
        }
        h = 0x9e3779b97f4a7c15ULL * (static_cast<uint64_t>(op) + 1) ^ sum;
    } else {
        h = t->hashkey();
        for (int i = 0; i < t->arity(); i++) {
            // hash_combine-style: the addition breaks the XOR-linearity that made
            // 'h = h*F ^ child' cancel on repeated identical elements (a stereo
            // program with equal outputs hashed to a CONSTANT, blinding the judge)
            h ^= acHash(t->branch(i), memo) + 0x9e3779b97f4a7c15ULL + (h << 12) + (h >> 4);
        }
    }
    memo[t] = h;
    return h;
}

/// Does t contain the node g? Traverses nested recursive definitions through their
/// bodies; cycle-safe by coinduction (a cycle not passing through g is g-free).
static bool containsNode(Tree t, Tree g, std::map<Tree, bool, treeorder>& memo)
{
    if (t == g) {
        return true;
    }
    auto it = memo.find(t);
    if (it != memo.end()) {
        return it->second;
    }
    memo[t] = false;  // coinductive pre-mark: cycles resolve to "no" unless found
    bool found = false;
    Tree var, body;
    if (isRec(t, var, body)) {
        found = body != nullptr && containsNode(body, g, memo);
    } else {
        for (int i = 0; !found && i < t->arity(); i++) {
            found = containsNode(t->branch(i), g, memo);
        }
    }
    memo[t] = found;
    return found;
}

/**
 * The eta rule of the fixpoint, per definition: a projection of a definition that no
 * longer references its group (the tree became invariant under recursion) is replaced
 * by the definition itself -- the recursion, and its generated state, disappear.
 * Chains harvest themselves across loop iterations: replacing proj_k everywhere
 * (inside other definitions too) frees their referencers for the next round.
 */
static Tree degroupInvariants(Tree L)
{
    // one containment memo PER GROUP: a subtree can be g1-free yet contain g2
    std::map<Tree, std::map<Tree, bool, treeorder>, treeorder> memos;
    return treeRewrite(L, [&memos](Tree r) -> Tree {
        int  i;
        Tree g;
        if (isProj(r, i, g)) {
            Tree var, body;
            if (isRec(g, var, body) && body != nullptr) {
                Tree def = nth(body, i);
                if (def != nullptr && !isNil(def) && !containsNode(def, g, memos[g])) {
                    return def;
                }
            }
        }
        return r;
    });
}

/// Write each long chain of additions, ((a + b) + c) + d ... in any association, as one n-ary sum.
///
/// The normal form of an addition reads all the terms below it. On a chain of M additions it
/// reads them again at every level, M*M terms ; on the sum, it reads them once. The merge ':>'
/// and sum(i, N, C) give such chains : fi.conv of 8192 coefficients, 8192 terms.
///
/// The short chains stay as they are, for the code they give : each level puts its gains in
/// factor, and the next level reads the product as one term. The sum of all the terms at once
/// loses these factors (three times the operations in the decoder of oneSourceToStereo.dsp).
/// Under kLongChain terms, the M*M terms cost less than a few milliseconds.
///
/// The propagation keeps the binary additions : two recursions are one group only when
/// their trees are the same, and 'a, b :> f' must share the recursion of 'f(a + b)'.
/// An addition with several readers stays a term of the sums that read it, and a
/// conversion ends a chain : an integer addition, which wraps, stays an integer addition.
static const size_t kLongChain = 64;

static Tree gatherAdditions(Tree L)
{
    // the additions read once, by another addition : the links of the chains
    std::unordered_map<Tree, int> readers;
    std::unordered_set<Tree>      underAdd;
    std::unordered_set<Tree>      seen{L};
    std::vector<Tree>             work{L};
    Tree                          x, y;
    while (!work.empty()) {
        Tree t = work.back();
        work.pop_back();
        Tree var, body;
        if (isRec(t, var, body)) {
            if (body && seen.insert(body).second) {
                work.push_back(body);
            }
            continue;
        }
        const bool add = isSigAdd(t, x, y);
        for (int i = 0; i < t->arity(); i++) {
            Tree b = t->branch(i);
            readers[b]++;
            if (add) {
                underAdd.insert(b);
            }
            if (seen.insert(b).second) {
                work.push_back(b);
            }
        }
    }
    auto isLink = [&](Tree t) {
        Tree u, v;
        return isSigAdd(t, u, v) && underAdd.count(t) > 0 && readers[t] == 1;
    };

    std::unordered_map<Tree, Tree> memo;
    auto                           rule = [&](Tree orig, Tree rebuilt) -> Tree {
        Tree xo, yo, xr, yr;
        if (!isSigAdd(orig, xo, yo) || isLink(orig) || !(isLink(xo) || isLink(yo))) {
            return rebuilt;
        }
        // the head of a chain : its links were rebuilt as additions, read side by side
        tvec                               terms;
        std::vector<std::pair<Tree, Tree>> spine{{orig, rebuilt}};
        while (!spine.empty()) {
            auto [o, r] = spine.back();
            spine.pop_back();
            if ((o == orig || isLink(o)) && isSigAdd(o, xo, yo) && isSigAdd(r, xr, yr)) {
                spine.push_back({yo, yr});
                spine.push_back({xo, xr});
            } else {
                terms.push_back(r);
            }
        }
        return (terms.size() < kLongChain) ? rebuilt : sigSum(terms);
    };
    return treeRewritePaired(L, rule, memo);
}

/// Count the distinct recursive groups reachable from t (SYMREC nodes, definitions
/// traversed through their bodies).
static int countRecGroups(Tree t)
{
    std::set<Tree, treeorder>    seen;
    std::set<Tree, treeorder>    groups;
    std::vector<Tree> work{t};
    while (!work.empty()) {
        Tree s = work.back();
        work.pop_back();
        if (!seen.insert(s).second) {
            continue;
        }
        Tree var, body;
        if (isRec(s, var, body)) {
            groups.insert(s);
            if (body) {
                work.push_back(body);
            }
            continue;
        }
        for (int i = 0; i < s->arity(); i++) {
            work.push_back(s->branch(i));
        }
    }
    return static_cast<int>(groups.size());
}

/// Under FAUST_OPT=FAUST_CLOCK_STAGES the clock rules are checked after each pass of the
/// normal form : the first pass that does not preserve the clocks is named.
static void clockStage(Tree L, const char* pass)
{
    static const bool on = global::isOpt("FAUST_CLOCK_STAGES");
    if (on) {
        checkClockRules(L, std::string("after the pass ") + pass);
    }
}

static Tree normalizeFixpoint(Tree L)
{
    // (-etar : the input arrives already normalized -- the entry pass of
    // simplifyToNormalFormAux runs at the birth of the symbolic form, which
    // also protects the sym2deBruijn below from the exponential mutual
    // inlining of fragmented knots, jprev's old pathology. The in-loop
    // regroup below remains : each iteration's simplifications may
    // disentangle groups again.)
    const int groupsBefore = countRecGroups(L);
    Tree      prev         = nullptr;
    int       iter         = 0;

    uint64_t   prevAch  = 0;
    bool       haveAch  = false;
    // Iteration budget (-etai, default 1): one pass isolates the eta harvest
    // (merge + propagation + simplify + eta) from the effects of iterated
    // re-normalization -- the two measure differently; the AC judge may stop
    // the loop before the budget is spent.
    const int maxIter = gGlobal->gEtaIterations;
    while (iter < maxIter) {
        Tree d = sym2deBruijn(L);
        if (d == prev) {
            break;  // the de Bruijn form is pointer-stable: fixpoint reached
        }
        {
            // the AC judge: stop when the iteration changed nothing that counts
            // (only alpha-renamings and commutative permutations)
            std::map<Tree, uint64_t, treeorder> achMemo;
            uint64_t                 ach = acHash(d, achMemo);
            if (haveAch && ach == prevAch) {
                break;
            }
            prevAch = ach;
            haveAch = true;
        }
        prev     = d;
        // the merge: alpha-equivalent groups are now shared, back to symbolic --
        // with CONTENT-DERIVED variable names (deBruijn2Sym), so every name-derived
        // order is a pure function of the structure, stable across iterations
        L = deBruijn2Sym(d);
        clockStage(L, "deBruijn2Sym");
        typeAnnotation(L, gGlobal->gLocalCausalityCheck);
        L = newConstantPropagation(L);
        clockStage(L, "newConstantPropagation");
        L = simplify(L);
        clockStage(L, "simplify");
        if (gGlobal->gEtaRegroup) {
            // -etar : complete the loop's two half-measures -- the merge (this
            // loop's deBruijn round trip) and the dissolution (the eta harvest
            // below) -- into the full re-partition of the letrecs along the
            // projection SCCs. The loop's own round trip canonicalizes at the
            // next iteration : no final trip here (canonical=false). The
            // simplifications of THIS iteration may have disentangled groups ;
            // the regroup of this iteration exposes new simplifications to the
            // next one -- the AC judge stops at their joint fixpoint.
            L = normalizeRecGroups(L, false, nullptr, isRegionExit);
            clockStage(L, "normalizeRecGroups");
        }
        // the eta rule: harvest the definitions the simplifications made invariant
        Tree Lh = degroupInvariants(L);
        clockStage(Lh, "degroupInvariants");
        if (Lh != L) {
            // a harvest substitutes definition trees for projections, creating
            // compositions (nested delays, foldable constants) the backends must
            // never see: re-normalize NOW, not at the next iteration -- with -eta
            // (a single pass) there is no next iteration
            L = Lh;
            typeAnnotation(L, gGlobal->gLocalCausalityCheck);
            L = newConstantPropagation(L);
            clockStage(L, "newConstantPropagation");
            L = simplify(L);
            clockStage(L, "simplify");
        }
        typeAnnotation(L, gGlobal->gLocalCausalityCheck);
        L = signalPromote(L);
        clockStage(L, "signalPromote");
        iter++;
    }

    const int groupsAfter = countRecGroups(L);
    std::cerr << "NORMFIX : " << iter << " iteration(s), " << groupsBefore << " -> "
              << groupsAfter << " recursive group(s)" << std::endl;
    return L;
}

static Tree simplifyToNormalFormAux(Tree LS)
{
    // Convert deBruijn recursion into symbolic recursion
    startTiming("deBruijn2Sym");
    Tree L1 = deBruijn2Sym(LS);
    clockStage(L1, "deBruijn2Sym");
    endTiming("deBruijn2Sym");

    // Normalize the recursive structure AT THE BIRTH of the symbolic form,
    // unconditionally : the letrec packaging is a syntactic accident, the
    // projection SCCs are the real structure, and every downstream stage
    // (simplifications, typing, sharing, the eta loop, the backends) sees
    // minimal groups. canonical=true here : we just received content-derived
    // names and owe the same downstream ; the internal round trip runs on
    // the flattened structure (positional, cheap). Validated against the
    // 2026-07-27 reference milestone : impulse responses at rounding level
    // on the whole corpus, cost within noise.
    // The classifier tells normalizeRecGroups which branches shift time :
    // the delayed branch of a delay whose amount is a literal >= 1, the delayed
    // branch of mem and prefix. Every other reference counts as instantaneous, so
    // the member order of each rebuilt group puts current-tick dependencies
    // first -- the order the backends that emit definitions in list order
    // rely on (a member read undelayed one position too early costs exactly
    // one sample : the freeverb comb regression of 2026-08-11).
    // The dissolution now precedes the normalization, on the caller's side
    // (spec GC-MEMBRES par.8) : detection, re-pointing and GC are signal
    // knowledge and live here ; normalizeRecGroups keeps only the ORDER
    // classifier below. The old shiftTerm/reshift callbacks are gone.
    startTiming("dissolveDelayedAliases");
    L1 = dissolveDelayedAliases(L1);
    clockStage(L1, "dissolveDelayedAliases");
    endTiming("dissolveDelayedAliases");
    startTiming("normalizeRecGroups");
    L1 = normalizeRecGroups(L1, true, [](Tree t, int k) -> bool {
        Tree x, y;
        int  n;
        // branch 0 of these operations is their clock
        if (isSigDelay(t, x, y)) {
            return k == 1 && isSigInt(y, &n) && n >= 1;
        }
        if (isSigDelay1(t, x)) {
            return k == 1;
        }
        if (isSigPrefix(t, x, y)) {
            return k == 2;
        }
        return false;
    }, isRegionExit);
    endTiming("normalizeRecGroups");
    clockStage(L1, "normalizeRecGroups");
/*
    // PROBE: cost of the symbolic -> deBruijn -> symbolic round-trip on the
    // recursive-group representation (scalarization abandoned: n-ary groups
    // are the right canonical form for dense mutual recursion, see
    // SCALARIZE-CARTOGRAPHY.md). The round-trip is the identity on the
    // already-canonical L0; it measures the benefit of the invariance
    // predicate on real programs.
    startTiming("sharing-roundtrip-1/2 sym2deBruijn");
    Tree LD = sym2deBruijn(L0);
    endTiming("sharing-roundtrip-1/2 sym2deBruijn");

    startTiming("sharing-roundtrip-2/2 deBruijn2Sym");
    Tree L1 = deBruijn2Sym(LD);
    endTiming("sharing-roundtrip-2/2 deBruijn2Sym");
*/
    // The transformations of the source come first : they read no type, and every
    // decision taken on the types (the natures, then what follows them) is taken once,
    // on the program they produce. -fui freezes a control as if its value were written.
    if (gGlobal->gRangeUI) {
        // Generate safe values for range UI items (sliders and nentry)
        startTiming("Safe values for range UI items");
        L1 = signalUIPromote(L1);
        clockStage(L1, "signalUIPromote");
        endTiming("Safe values for range UI items");
    }

    if (gGlobal->gFreezeUI) {
        // Freeze range UI items (sliders and nentry) to their init value
        startTiming("Freeze values for range UI items");
        L1 = signalUIFreezePromote(L1);
        clockStage(L1, "signalUIFreezePromote");
        endTiming("Freeze values for range UI items");
    }

    // The multiplicative algebra, before the natures : x/x is 1, (n*4)/(n*2) is 2
    startTiming("Multiplicative algebra");
    L1 = multiplicativeForm(L1);
    clockStage(L1, "multiplicativeForm");
    endTiming("Multiplicative algebra");

    // Annotate L1 with type information
    startTiming("L1 typeAnnotation");
    typeAnnotation(L1, gGlobal->gLocalCausalityCheck, false);
    endTiming("L1 typeAnnotation");

    // The nature of the powers of integers, decided once on the natures just computed : an
    // exponent not proven >= 0 makes the power real
    {
        startTiming("Nature of the powers of integers");
        Tree L1p = signalPowerNaturePromote(L1);
        clockStage(L1p, "signalPowerNaturePromote");
        endTiming("Nature of the powers of integers");
        if (L1p != L1) {
            L1 = L1p;
            typeAnnotation(L1, gGlobal->gLocalCausalityCheck, false);
        }
    }

    if (gGlobal->gFTZMode > 0) {
        // Wrap real signals with FTZ
        startTiming("FTZ on recursive signals");
        L1 = signalFTZPromote(L1);
        clockStage(L1, "signalFTZPromote");
        endTiming("FTZ on recursive signals");

        // Annotate L1 with type information
        startTiming("L1 typeAnnotation");
        typeAnnotation(L1, gGlobal->gLocalCausalityCheck, false);
        endTiming("L1 typeAnnotation");
    }

    // The explicit conversions are frontiers the identities of the normal form do not
    // cross : float(e) keeps an integer expression e, which wraps, out of the real
    // algebra (the noise generators compute modulo 2^32)
    startTiming("Cast and Promotion");
    Tree L2 = signalPromote(L1);
    clockStage(L2, "signalPromote");
    endTiming("Cast and Promotion");

    // One n-ary sum per long chain of additions, before the simplification normalizes them
    startTiming("Gather additions");
    L2 = gatherAdditions(L2);
    clockStage(L2, "gatherAdditions");
    endTiming("Gather additions");

    // Simplify by executing every computable operation
    startTiming("L2 simplification");
    Tree L3 = simplify(L2);
    clockStage(L3, "simplify");
    endTiming("L2 simplification");

    // the linear recursions of the normal form, y = x + FIR[y, 0, c1, ...] or x + c y@k,
    // become IIR[x, c1, ...] nodes (the smoothers are mixes already)
    startTiming("IIR revealer");
    L3 = revealIIR(L3);
    clockStage(L3, "revealIIR");
    endTiming("IIR revealer");

    // the smoothers y = mix(c, x, y@1) become IRM nodes, bounded by an invariant of the mix
    startTiming("IRM revealer");
    L3 = revealIRM(L3);
    clockStage(L3, "revealIRM");
    endTiming("IRM revealer");

    // the chains of select2 on x < constant become Bpf nodes, bounded region by region
    startTiming("Bpf revealer");
    L3 = revealBpf(L3);
    clockStage(L3, "revealBpf");
    endTiming("Bpf revealer");

    // one place for a gain through a FIR, an IIR or an IRM, whatever the writing : a number
    // in the coefficients of a FIR, any other gain at the output of the node
    startTiming("Gain placement");
    L3 = placeGains(L3);
    clockStage(L3, "placeGains");
    endTiming("Gain placement");

    // Annotate L3 with type information
    startTiming("L3 typeAnnotation");
    typeAnnotation(L3, gGlobal->gLocalCausalityCheck, false);
    endTiming("L3 typeAnnotation");

    // phase(x, P) = (x % P) / P, decided on the types of the normal form, which it
    // completes : the promotion and the typing below see the new nodes
    startTiming("Phase revealer");
    L3 = revealPhase(L3);
    clockStage(L3, "revealPhase");
    endTiming("Phase revealer");
    typeAnnotation(L3, gGlobal->gLocalCausalityCheck, false);

    startTiming("Cast and Promotion");
    Tree L4 = signalPromote(L3);
    clockStage(L4, "signalPromote");
    endTiming("Cast and Promotion");

    startTiming("L4 typeAnnotation");
    typeAnnotation(L4, gGlobal->gLocalCausalityCheck, false);
    endTiming("L4 typeAnnotation");

    // Must be done after simplification so that 'size' signal is properly simplified to a constant
    if (gGlobal->gCheckTable) {
        // Check and generate safe access to rdtable/rwtable
        startTiming("Safe access to rdtable/rwtable");
        L4 = signalTablePromote(L4);
        clockStage(L4, "signalTablePromote");
        endTiming("Safe access to rdtable/rwtable");

        // Annotate L4 with type information
        startTiming("L4 typeAnnotation");
        typeAnnotation(L4, gGlobal->gLocalCausalityCheck, false);
        endTiming("L4 typeAnnotation");
    }

    {
        // A conversion to an integer is always defined : a value that the analysis cannot
        // place within the integers is clamped first, and a value that may be NaN gives 0
        // (its interval stays invalid). Always on ; -cir is kept as an option without
        // further effect.
        startTiming("Safe float to integer conversion");
        L4 = signalIntCastPromote(L4);
        clockStage(L4, "signalIntCastPromote");
        endTiming("Safe float to integer conversion");

        // Annotate L4 with type information
        startTiming("L4 typeAnnotation");
        typeAnnotation(L4, gGlobal->gLocalCausalityCheck, false);
        endTiming("L4 typeAnnotation");
    }

    if (gGlobal->gEtaHarvest) {
        startTiming("normalizeFixpoint");
        L4 = normalizeFixpoint(L4);
        clockStage(L4, "normalizeFixpoint");
        endTiming("normalizeFixpoint");
    }

    // Whoever rebuilt trees above (the renaming, or the -eta fixpoint) leaves them
    // without type annotations : re-annotate for the passes that follow. This is
    // tied to the REBUILDERS, not to -co -- the eta loop under serial order needs
    // it just as much (first caught by zitaRev -etai 10 : assert sigtyperules:224).
    if (gGlobal->gEtaHarvest) {
        startTiming("L4 typeAnnotation");
        typeAnnotation(L4, gGlobal->gLocalCausalityCheck, false);
        endTiming("L4 typeAnnotation");
    }

    // The groups were made minimal at the birth of the symbolic form, before the
    // simplifications : a member they disconnect (the unselected branch of a constant
    // select2 inside a recursion, issue #1447) stays in its group, read only by itself
    // or by other dead members. The members nobody reads are collected here, once no
    // simplification follows, so that the intervals below and every backend see only
    // the live ones ; the survivors keep their order.
    startTiming("Dead members of the recursive groups");
    L4 = gcRecGroups(L4);
    endTiming("Dead members of the recursive groups");

    // The passes above read the few intervals they need through sigInterval, computed
    // on demand ; the normal form leaves with all its intervals, for every consumer
    startTiming("L4 typeAnnotation with intervals");
    typeAnnotation(L4, gGlobal->gLocalCausalityCheck);
    endTiming("L4 typeAnnotation with intervals");
    releaseDeferredIntervals();

    // Check signal tree
    startTiming("L4 signalChecker");
    SignalChecker checker(L4);
    endTiming("L4 signalChecker");
    return L4;
}

// Public API
LIBFAUST_API Tree simplifyToNormalForm(Tree sig)
{
    if (isList(sig)) {
        startTiming("simplifyToNormalForm");
        Tree t2;
        auto it = gGlobal->gNormalForms.find(sig);
        if (it != gGlobal->gNormalForms.end()) {
            t2 = it->second;
        } else {
            t2                         = simplifyToNormalFormAux(sig);
            gGlobal->gNormalForms[sig] = t2;
            gGlobal->gNormalForms[t2]  = t2;  // a normal form is its own normal form
        }
        endTiming("simplifyToNormalForm");
        return t2;
    } else {
        return simplifyToNormalForm(cons(sig, gGlobal->nil));
    }
}

LIBFAUST_API tvec simplifyToNormalForm2(tvec siglist)
{
    tvec res;
    for (const auto& it : siglist) {
        res.push_back(simplifyToNormalForm(it));
    }
    return res;
}

LIBFAUST_API string printSignal(Tree sig, bool shared, int max_size)
{
    // Clear print state
    gGlobal->clear();
    stringstream str;
    if (shared) {
        ppsigShared(sig, str, max_size);
    } else {
        str << ppsig(sig, max_size) << endl;
    }
    return str.str();
}

LIBFAUST_API string printBox(Tree box, bool shared, int max_size)
{
    // Clear print state
    gGlobal->clear();
    stringstream str;
    if (shared) {
        boxppShared(box, str);
    } else {
        str << mBox(box, max_size) << endl;
    }
    return str.str();
}
