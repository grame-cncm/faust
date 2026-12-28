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

// The sum families (-fam, LES-FAMILLES-DE-LA-FORME-DE-CALCUL) : the ScalarCompiler methods
// that plan, schedule and emit the families found by families.hh. The declarations stay in
// compile_scal.hh.

#include <algorithm>
#include <climits>
#include <iostream>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "compile_scal.hh"
#include "spectral_loops.hh"
#include "computeForm.hh"
#include "computeSignals.hh"
#include "floats.hh"
#include "mixForm.hh"
#include "sumLayout.hh"
#include "global.hh"
#include "irm_weight.hh"
#include "ppsig.hh"
#include "prim2.hh"
#include "unit_weights.hh"
#include "xtendedCodegen.hh"

namespace {

bool famTrace()
{
    static const bool trace = getenv("FAUST_FAM_TRACE") != nullptr;
    return trace;
}

std::string famPrint(Tree t, int n)
{
    std::ostringstream os;
    os << ppsig(t, n);
    return os.str();
}

}  // namespace

/// The loop of a family as it is written : the template's nodes spelled once, its slots
/// read in the family's tables and arrays, its states in arrays of P cells
struct ScalarCompiler::FamCtx {
    int                                              id = 0, P = 0, locals = 0;
    std::string                                      ty;  // the real type of the members
    const FamilyPlan*                                plan = nullptr;
    std::map<Tree, int, treeorder>                   slotIndex;  // template leaf -> coefficient slot
    std::vector<bool>                                uniform;    // the slot is the same tree in every member
    std::set<int>                                    usedSlots;
    std::map<Tree, int, treeorder>                   aslotIndex;  // template leaf -> audio slot
    std::vector<bool>                                auniform;
    std::set<int>                                    usedASlots;
    std::map<Tree, int, treeorder>                   uses;  // parents inside the template
    std::map<Tree, std::string, treeorder>           val;
    std::vector<std::string>                         body;
    std::map<Tree, int, treeorder>                   groupState;  // 1 computing, 2 done
    std::map<Tree, std::map<int, std::string>, treeorder> projVal;
    std::map<Tree, std::map<int, int>, treeorder>    defState;  // 1 computing, 2 done
    std::map<std::string, int>                       need;        // state -> deepest past sample read
    std::map<std::string, std::string>               stateValue;  // state -> its value of the sample
    std::map<Tree, int, treeorder>                   sid;
    bool                                             failed = false;
    std::string                                      reason;
    std::string                                      idx = "c";  // the member's index in the tables and arrays
    // the members written four at a time : the values are vectors of four lanes, of the type
    // vty, each array read once into a local of the body
    bool                                             vec = false;
    std::string                                      vty;
    std::map<std::string, std::string>               loaded;
    // the automaton : its state arrays, and per audio slot the offset of the projection read
    std::string                                      states;
    std::vector<int>                                 neighbour;
    // a family accumulated in an automaton's loop : the audio slot of the cell, its value
    int                                              cellSlot = -1;
    std::string                                      cellValue;
    // the calls of the body that are written without a call of the libm
    int                                              inlineCalls = 0;
    TreeSet                                          inlined;
    // a trial when the families are planned (famWritable) : the same refusals as the writing,
    // without generating the code of a node read from outside or of a call
    bool                                             dry = false;
    // the loop of the bins of a spectral processing : the past of any node is kept, not only the
    // past of a state, and a member may hold integers
    bool                                             history = false;
    // the numbers of a bin of a spectral processing, read in tables, and the types of the nodes
    // that hold for every bin
    const SpectralLoop*                              bins = nullptr;
    std::set<int>                                    usedParams, declared;
    std::map<Tree, int, treeorder>                   paramIndex;
    std::map<std::string, std::string>               stateType;  // state -> int, when it is not real
    // the constants of a bin that depend on the sampling rate : tables written when it is known
    bool                                             atInit = false;  // in the loop that writes them
    std::map<Tree, std::string, treeorder>           constants;
    /// a node that every bin reads as it is : the alignment names the highest ones only
    bool shared(Tree t) const { return history && !plan->priv.count(t) && !paramIndex.count(t); }
    // the loop of the bins of a spectral processing : the block of P, where the commons the loop
    // reads are kept in fields (the slots after P read them there)
    std::string                                      commonBlock;

    std::string local() { return subst("fFam$0L$1", T(id), T(locals++)); }
    // the type of a local of the body
    std::string lty() const { return vec ? vty : ty; }
    bool        isInt(Tree t) const { return history && getCertifiedSigType(t)->nature() == kInt; }
    std::string lty(Tree t) const { return isInt(t) ? "int" : lty(); }
    /// The type of a node, with an interval that holds in every member
    ::Type typeOf(Tree t) const
    {
        ::Type ty0 = getCertifiedSigType(t);
        if (bins == nullptr) {
            return ty0;
        }
        const std::vector<Tree>* nodes = nullptr;
        if (auto it = bins->images.find(t); it != bins->images.end()) {
            nodes = &it->second;
        } else if (auto ip = bins->params.find(t); ip != bins->params.end()) {
            nodes = &ip->second;
        }
        if (nodes == nullptr) {
            return ty0;
        }
        interval i = ty0->getInterval();
        for (Tree x : *nodes) {
            i = itv::reunion(i, getCertifiedSigType(x)->getInterval());
        }
        return ty0->promoteInterval(i);
    }
    // the member's cell of an array : its element, or the four lanes from it loaded into a local
    std::string at(const std::string& a, const std::string& i)
    {
        if (!vec) {
            return subst("$0[$1]", a, i);
        }
        if (auto it = loaded.find(a); it != loaded.end()) {
            return it->second;
        }
        const std::string l = local();
        body.push_back(subst("$0 $1; __builtin_memcpy(&$1, &$2[$3], sizeof($1));", vty, l, a, i));
        return loaded[a] = l;
    }
    std::string stateKey(Tree node, int j)
    {
        auto it = sid.find(node);
        int  n  = (it == sid.end()) ? (sid[node] = int(sid.size())) : it->second;
        return subst("fFam$0S$1_$2", T(id), T(n), T(j));
    }
    void fail(const std::string& why)
    {
        if (!failed) {
            failed = true;
            reason = why;
        }
    }
};

void ScalarCompiler::planFamilies()
{
    fFamilies.clear();
    fFamHost.clear();
    fFamGroup.clear();
    fFamPrivate.clear();
    if (!gGlobal->optionApplies(global::ScopedOption::kFamilies) || fFamRoot == nullptr) {
        return;
    }
    std::map<int, int> idOf;  // the index of a family found -> its family
    int                index = -1;
    for (FamilyPlan& p : findFamilies(fFamRoot)) {
        index++;
        bool conditional = false;
        for (Tree t : p.priv) {
            conditional = conditional || !getConditionCode(t).empty();
        }
        for (Tree h : p.hosts) {
            conditional = conditional || !getConditionCode(h).empty();
        }
        if (Tree W, defs; p.group != nullptr && isRec(p.group, W, defs)) {
            for (Tree l = defs; isList(l); l = tl(l)) {
                conditional = conditional || !getConditionCode(hd(l)).empty();
            }
        }
        if (conditional) {
            if (famTrace()) {
                std::cerr << "fam refused : family of " << p.members.size() << " : conditional" << std::endl;
            }
            continue;
        }
        if (p.automaton >= 0) {
            auto it = idOf.find(p.automaton);
            if (it == idOf.end()) {
                continue;  // its automaton was refused
            }
            p.automaton = it->second;
        }
        Family f;
        f.plan = p;
        f.id   = int(fFamilies.size());
        idOf[index] = f.id;
        for (Tree h : p.hosts) {
            fFamHost[h] = f.id;
        }
        if (p.group != nullptr) {
            fFamGroup[p.group] = f.id;
        }
        if (p.automaton >= 0) {
            fFamilies[p.automaton].fused.push_back(f.id);
        }
        fFamPrivate.insert(p.priv.begin(), p.priv.end());
        fFamilies.push_back(f);
    }
    for (Family& f : fFamilies) {
        std::string why;
        if (!f.dismantled && !famWritable(f, why)) {
            if (famTrace()) {
                std::cerr << "fam dismantled : family of " << f.plan.members.size()
                          << ", its loop cannot be written : " << why << std::endl;
            }
            dismantleFamily(f);
        }
    }
}

/// the loop of a family written as a trial, its code thrown away : a family planned by the
/// shapes of its members can still hold what the writing refuses, and is then dismantled
/// before the schedule, its members kept as scalar code. A family accumulated in the loop
/// of an automaton is tried with the automaton
bool ScalarCompiler::famWritable(const Family& f, std::string& why)
{
    const FamilyPlan& plan = f.plan;
    if (plan.automaton >= 0) {
        return true;
    }
    FamCtx g;
    famSetup(g, f);
    g.dry = true;
    if (plan.group != nullptr) {
        g.states    = "S";
        g.neighbour = plan.neighbour;
    }
    famExpr(g, plan.tmpl);
    for (const auto& kv : g.need) {
        if (!g.stateValue.count(kv.first)) {
            g.fail("a state read but never computed");
        }
    }
    for (int k : f.fused) {
        const Family& ff = fFamilies[k];
        for (bool inLoop : {true, false}) {
            FamCtx u;
            famSetup(u, ff);
            u.dry       = true;
            u.idx       = "m";
            u.cellSlot  = ff.plan.cellSlot;
            u.cellValue = inLoop ? "v" : "S[cell]";
            famExpr(u, ff.plan.tmpl);
            if (u.failed) {
                g.fail(u.reason);
            }
        }
    }
    why = g.reason;
    return !g.failed;
}

/// the audio nodes a family reads from outside : its commons and audio slots ; for an
/// automaton or a family in its loop, not the projections of the automaton's group
static TreeSet famInputs(const FamilyPlan& p, Tree group = nullptr)
{
    TreeSet inputs(p.commons.begin(), p.commons.end());
    for (auto& v : p.aslots) {
        for (Tree t : v) {
            int  i;
            Tree h;
            if (group == nullptr || !(isProj(t, &i, h) && h == group)) {
                inputs.insert(t);
            }
        }
    }
    return inputs;
}

/// the projections of a group among the nodes, in serial order
template <typename Nodes>
static std::vector<Tree> famProjections(const Nodes& nodes, Tree group)
{
    std::vector<Tree> r;
    for (Tree t : nodes) {
        int  i;
        Tree h;
        if (isProj(t, &i, h) && h == group) {
            r.push_back(t);
        }
    }
    std::sort(r.begin(), r.end(), [](Tree a, Tree b) { return a->serial() < b->serial(); });
    return r;
}

void ScalarCompiler::famScheduleEdges(digraph<Tree>& G)
{
    // the loop of a family is emitted at its first host : every host depends on every
    // input of every member, unless the edge would close a cycle (an input reading a host
    // through a delay) ; checkFamilyOrder then dismantles the family
    auto reaches = [&G](Tree from, Tree to) -> bool {
        TreeSet           seen;
        std::vector<Tree> work{from};
        while (!work.empty()) {
            Tree n = work.back();
            work.pop_back();
            if (n == to) {
                return true;
            }
            if (!seen.insert(n).second) {
                continue;
            }
            for (const auto& c : G.destinations(n)) {
                work.push_back(c.first);
            }
        }
        return false;
    };
    for (Family& f : fFamilies) {
        if (f.dismantled) {
            continue;
        }
        if (f.plan.group != nullptr) {
            // the automaton is emitted at the first read of its current generation : every
            // projection of the group depends on every definition (none reads the group at
            // the current step, the plan checked it) and on the inputs of the families in
            // its loop
            Tree W, defs;
            isRec(f.plan.group, W, defs);
            TreeSet fusedInputs;
            for (int k : f.fused) {
                const TreeSet in = famInputs(fFamilies[k].plan, f.plan.group);
                fusedInputs.insert(in.begin(), in.end());
            }
            for (Tree p : famProjections(G.nodes(), f.plan.group)) {
                for (Tree l = defs; isList(l); l = tl(l)) {
                    if (hd(l) != p && G.nodes().count(hd(l))) {
                        G.add(p, hd(l), 0);
                    }
                }
                for (Tree i : fusedInputs) {
                    int k;
                    if (isSigInput(i, &k) || !G.nodes().count(i) || i == p || reaches(i, p)) {
                        continue;
                    }
                    G.add(p, i, 0);
                }
            }
            continue;
        }
        const TreeSet inputs = famInputs(f.plan);
        for (Tree h : f.plan.hosts) {
            if (!G.nodes().count(h)) {
                continue;
            }
            for (Tree i : inputs) {
                int k;
                if (isSigInput(i, &k) || !G.nodes().count(i) || i == h || reaches(i, h)) {
                    continue;
                }
                G.add(h, i, 0);
            }
        }
    }
}

void ScalarCompiler::dismantleFamily(Family& f)
{
    for (Tree t : f.plan.priv) {
        fFamPrivate.erase(t);
    }
    for (Tree h : f.plan.hosts) {
        fFamHost.erase(h);
    }
    if (f.plan.group != nullptr) {
        fFamGroup.erase(f.plan.group);
    }
    f.dismantled = true;
    for (int k : f.fused) {
        if (!fFamilies[k].dismantled) {
            dismantleFamily(fFamilies[k]);
        }
    }
}

void ScalarCompiler::checkFamilyOrder()
{
    // every input of a family is scheduled before the family : its first host, or for an
    // automaton the first projection of its group
    auto latestOf = [&](const TreeSet& inputs, int& latest, Tree& culprit) {
        for (Tree t : inputs) {
            int k;
            if (isSigInput(t, &k) || getCertifiedSigType(t)->variability() < kSamp) {
                continue;
            }
            if (auto it = fSchedPos.find(t); it != fSchedPos.end() && it->second > latest) {
                latest  = it->second;
                culprit = t;
            }
        }
    };
    for (Family& f : fFamilies) {
        if (f.dismantled) {
            continue;
        }
        int     first = INT_MAX, latest = -1;
        Tree    culprit = nullptr;
        TreeSet inputs;
        if (f.plan.group != nullptr) {
            for (auto& kv : fSchedPos) {
                int  i;
                Tree h;
                if (isProj(kv.first, &i, h) && h == f.plan.group) {
                    first = std::min(first, kv.second);
                }
            }
            inputs = famInputs(f.plan, f.plan.group);
            Tree W, defs;
            isRec(f.plan.group, W, defs);
            for (Tree l = defs; isList(l); l = tl(l)) {
                if (!fFamPrivate.count(hd(l))) {
                    inputs.insert(hd(l));  // a border : computed by the schedule, read by the automaton
                }
            }
            for (int k : f.fused) {
                const TreeSet in = famInputs(fFamilies[k].plan, f.plan.group);
                inputs.insert(in.begin(), in.end());
            }
        } else {
            for (Tree h : f.plan.hosts) {
                if (auto it = fSchedPos.find(h); it != fSchedPos.end()) {
                    first = std::min(first, it->second);
                }
            }
            inputs = famInputs(f.plan);
        }
        latestOf(inputs, latest, culprit);
        if (first == INT_MAX || latest > first) {
            if (famTrace()) {
                std::cerr << "fam dismantled : family of " << f.plan.members.size() << ", "
                          << (first == INT_MAX ? std::string("no host scheduled")
                                               : "an input (" + famPrint(culprit, 40) + ") is scheduled after its first host")
                          << std::endl;
            }
            dismantleFamily(f);
        }
    }
}

/// the row of the automaton's arrays holding the generation d samples ago : the rows rotate
/// through the index fFam<id>R instead of being copied at every sample
static std::string famRow(const std::string& S, const std::string& d)
{
    return subst("$0[$1R[$2]]", S, S.substr(0, S.size() - 1), d);
}

std::string ScalarCompiler::famHist(FamCtx& g, Tree x, int k)
{
    if (g.failed) {
        return "0";
    }
    if (k == 0) {
        return famExpr(g, x);
    }
    if (auto it = g.aslotIndex.find(x); it != g.aslotIndex.end() && it->second < int(g.neighbour.size()) &&
                                        g.neighbour[it->second] != INT_MIN) {
        // the automaton's neighbourhood : the projection at its offset from the cell, read in
        // the group's arrays at the past sample k
        return subst("$0[cell + $1]", famRow(g.states, T(k)), T(g.neighbour[it->second]));
    }
    Tree x2, y;
    int  d;
    if (isSigDelay(x, x2, y) && isSigInt(y, &d)) {
        return famHist(g, x2, k + d);
    }
    tvec V;
    if (isSigIIR(x, V)) {
        famExpr(g, x);  // the state is updated this iteration
        const std::string key = g.stateKey(x, 0);
        g.need[key]           = std::max(g.need[key], k);
        return g.at(subst("$0_$1", key, T(k)), "c");
    }
    if (Tree ix, ip; g.history && isIrmNode(x, ix, ip)) {
        famExpr(g, x);  // the state is updated this iteration
        const std::string key = g.stateKey(x, 0);
        g.need[key]           = std::max(g.need[key], k);
        return g.at(subst("$0_$1", key, T(k)), "c");
    }
    int  i;
    Tree grp, W, defs;
    if (isProj(x, &i, grp)) {
        if (!isRec(grp, W, defs)) {
            g.fail("projection of a non recursive group");
            return "0";
        }
        if (g.groupState[grp] == 0) {
            famExpr(g, x);
        }
        const std::string key = g.stateKey(grp, i);
        g.need[key]           = std::max(g.need[key], k);
        return g.at(subst("$0_$1", key, T(k)), "c");
    }
    if (g.history) {
        // the loop of the bins of a spectral processing : the past of any node of the template,
        // its values of the last frames in arrays, shifted at the end of the iteration
        std::string v = famExpr(g, x);
        if (v.find(subst("fFam$0S", T(g.id))) != std::string::npos) {
            // the value reads the past of another node : it is computed before the arrays are
            // shifted, one after the other
            const std::string l = g.local();
            g.body.push_back(subst("$0 $1 = $2;", g.lty(x), l, v));
            v = g.val[x] = l;
        }
        const std::string key = g.stateKey(x, 0);
        g.stateType[key]      = g.lty(x);
        g.stateValue[key]     = v;
        g.need[key]           = std::max(g.need[key], k);
        return g.at(subst("$0_$1", key, T(k)), "c");
    }
    g.fail("history of a node that is not a state");
    return "0";
}

/// A constant of the bins that depends on the sampling rate, the node t of the template : a table of
/// the class, written for every place when the sampling rate is known
std::string ScalarCompiler::famConstant(FamCtx& g, Tree t)
{
    if (auto it = g.constants.find(t); it != g.constants.end()) {
        return subst("$0[c]", it->second);
    }
    FamCtx k;
    k.id = g.id, k.P = g.P, k.ty = g.ty, k.plan = g.plan, k.dry = g.dry, k.history = true, k.bins = g.bins;
    k.paramIndex        = g.paramIndex;
    k.uses              = g.uses;
    k.atInit            = true;
    const std::string e = famExpr(k, t);
    if (k.failed) {
        g.fail(k.reason);
        return "0";
    }
    const std::string name = subst("fFam$0K$1", T(g.id), T(int(g.constants.size())));
    g.constants[t]         = name;
    if (!g.dry) {
        std::string code;
        for (int p : k.usedParams) {
            code += famParam(g, p);
        }
        code += subst(" for (int c = 1; c < $0; c++) {", T(g.P - 1));
        for (const std::string& l : k.body) {
            code += " " + l;
        }
        fClass->addDeclCode(subst("$0 \t$1[$2];", g.lty(t), name, T(g.P)));
        fClass->addInitCode(subst("{$0 $1[c] = $2; } }", code, name, e));
    }
    return subst("$0[c]", name);
}

/// The table of a number of the bins, declared in the class once, read by the pointer t<k>
std::string ScalarCompiler::famParam(FamCtx& g, int k)
{
    for (const auto& kv : g.bins->params) {
        if (g.paramIndex.at(kv.first) != k) {
            continue;
        }
        int               i;
        const bool        isInt = isSigInt(kv.first, &i);
        const std::string type  = isInt ? "int" : g.ty;
        const std::string name  = subst("fFam$0T$1", T(g.id), T(k));
        if (g.declared.insert(k).second) {
            std::string cells = "0";
            for (size_t c = 1; c < kv.second.size(); c++) {
                double v;
                cells += (c % 16 == 0) ? ",\n\t\t" : ", ";
                cells += isInt ? (isSigInt(kv.second[c], &i), T(i)) : (isSigReal(kv.second[c], &v), realLiteral(v));
            }
            fClass->addDeclCode(subst("static const $0* $1() {\n\tstatic const $0 t[$2] = {$3};\n\treturn t;\n}", type,
                                      name, T(int(kv.second.size())), cells));
        }
        return subst(" const $0* __restrict t$1 = $2();", type, T(k), name);
    }
    faustassert(false);
    return "";
}

/**
 * The nodes that a family of filters does not hold and that the bins of a spectral processing may
 * hold, written as in the scalar code (compile_scal.cpp) : the conversions, the smoother, the
 * fractional parts, the phase, the functions by pieces and the foreign functions. operand gives an
 * operand that is read twice.
 */
bool ScalarCompiler::famBinExpr(FamCtx& g, Tree t, const std::function<std::string(Tree)>& operand, std::string& e)
{
    const std::string one = realLiteral(1.0);
    Tree              x, y, ff, largs;
    bool              flag;
    tvec              th, rg;
    IrmForm           form;
    if (isSigIntCast(t, x)) {
        e = subst("int(+$0)", famExpr(g, x));
        return true;
    }
    if (isCfIrm(t, x, y, form)) {
        // y@1 + (1 - p) * (x - y@1), in the form of the node (generateIRM)
        if (form == IrmForm::kError) {
            g.fail("a smoother written by its error");
            return true;
        }
        const std::string key  = g.stateKey(t, 0);
        const std::string prev = subst("$0_1[c]", key);
        g.need[key]            = std::max(g.need[key], 1);
        const std::string sx   = operand(x);
        Tree              w    = irmInputWeight(y);
        if (form == IrmForm::kWeightedInput) {
            const std::string sp = operand(y);
            e                    = subst("($0 + $1 * $2)", sx, sp, prev);
        } else if (form == IrmForm::kFromStateWeight) {
            const std::string sp = operand(y);
            e                    = subst("($0 + $1 * ($2 - $0))", prev, sp, sx);
        } else if (form == IrmForm::kWeighted) {
            const std::string sp = operand(y);
            e                    = subst("((($0 - $1) * $2) + $1 * $3)", one, sp, sx, prev);
        } else if (form == IrmForm::kFromX) {
            const std::string sp = operand(y);
            e                    = subst("($0 + $1 * ($2 - $0))", sx, sp, prev);
        } else {
            const std::string sw = w ? operand(w) : subst("($0 - $1)", one, operand(y));
            e                    = subst("($0 + $1 * ($2 - $0))", prev, sw, sx);
        }
        const std::string l = g.local();
        g.body.push_back(subst("$0 $1 = $2;", g.lty(t), l, e));
        g.stateValue[key] = l;
        e = g.val[t] = l;
        return true;
    }
    auto call = [&](xtended* p, const std::vector<std::string>& args, const std::vector<::Type>& types) {
        return g.dry ? std::string("f()") : static_cast<xtendedCodegen*>(p)->generateCode(fClass, args, types);
    };
    const bool cfrac = isSigCfrac(t, x);
    if (cfrac || isCfFrac(t, x, flag)) {
        xtended*          round = cfrac ? gGlobal->gRintPrim : flag ? gGlobal->gFloorApproxPrim : gGlobal->gFloorPrim;
        const std::string sx    = operand(x);
        const std::string sr    = call(round, {sx}, {g.typeOf(x)});
        e                       = subst("($0 - $1)", sx, sr);
        return true;
    }
    if (isSigTpt(t, x)) {
        e = subst("($0 / ($0 + $1))", operand(x), one);
        return true;
    }
    if (isCfPhase(t, x, y, flag)) {
        const bool        isInt = g.isInt(x) && g.isInt(y);
        const std::string sx    = operand(x);
        std::string       sp    = operand(y);
        std::string       sr;
        if (isInt) {
            sr = subst("$2(($0 % $1))", sx, sp, ifloat());
            sp = subst("$1($0)", sp, ifloat());
        } else {
            sr = call(gGlobal->gFmodPrim, {sx, sp}, {g.typeOf(x), g.typeOf(y)});
        }
        e = (isInt && flag) ? subst("($0 * ($1 / $2))", sr, one, sp) : subst("($0 / $1)", sr, sp);
        return true;
    }
    if (isSigBpf(t, x, th, rg)) {
        const std::string        sx = operand(x);
        std::vector<std::string> st, sr;
        for (Tree u : th) {
            st.push_back(famExpr(g, u));
        }
        for (Tree u : rg) {
            sr.push_back(famExpr(g, u));
        }
        e = sr.back();
        for (size_t k = th.size(); k-- > 0;) {
            e = subst("(($0 < $1) ? $2 : $3)", sx, st[k], sr[k], e);
        }
        return true;
    }
    if (isSigFFun(t, ff, largs)) {
        if (!g.dry) {
            addIncludeFile(ffincfile(ff));
            addLibrary(fflibfile(ff));
        }
        std::string args;
        for (int k = 0; k < ffarity(ff); k++) {
            const std::string a = famExpr(g, nth(largs, k));
            args += (k > 0 ? ", " : "") + a;
        }
        e = subst("$0($1)", ffname(ff), args);
        return true;
    }
    return false;
}

std::string ScalarCompiler::famExpr(FamCtx& g, Tree t)
{
    if (g.failed) {
        return "0";
    }
    if (auto it = g.val.find(t); it != g.val.end()) {
        return it->second;
    }
    if (g.vec && getCertifiedSigType(t)->nature() != kReal) {
        // the lanes hold reals : an integer, read or computed, keeps the scalar loop
        g.fail("an integer in the vector members");
        return "0";
    }
    // a node read twice in the template gets a local
    auto keep = [&](const std::string& e) {
        if (g.uses[t] > 1) {
            const std::string l = g.local();
            g.body.push_back(subst("$0 $1 = $2;", g.lty(t), l, e));
            return g.val[t] = l;
        }
        return g.val[t] = e;
    };
    // an operand that a definition reads twice, in a local unless it is a name or a number
    auto operand = [&](Tree x) {
        const std::string e = famExpr(g, x);
        if (e.find_first_of("(+-*/ ?") == std::string::npos) {
            return e;
        }
        const std::string l = g.local();
        g.body.push_back(subst("$0 $1 = $2;", g.lty(x), l, e));
        return g.val[x] = l;
    };
    if (auto it = g.paramIndex.find(t); it != g.paramIndex.end()) {
        g.usedParams.insert(it->second);
        return g.val[t] = subst("t$0[c]", T(it->second));  // a number of the bin
    }
    if (g.history && !g.atInit && g.plan->priv.count(t) && getCertifiedSigType(t)->variability() == kKonst) {
        return g.val[t] = famConstant(g, t);
    }
    if (auto it = g.slotIndex.find(t); it != g.slotIndex.end()) {
        if (g.uniform[it->second]) {
            return g.val[t] = g.dry ? std::string("o") : CS(t);
        }
        if (it->second < int(g.plan->cellOffset.size()) && g.plan->cellOffset[it->second] != INT_MIN) {
            // an integer that is the index of the member's cell, up to a constant : exact
            return g.val[t] = subst("(cell + $0)", T(g.plan->cellOffset[it->second]));
        }
        g.usedSlots.insert(it->second);
        return g.val[t] = g.at(subst("fFam$0T$1", T(g.id), T(it->second)), g.idx);
    }
    if (g.plan->commons.count(t) || g.shared(t)) {
        if (g.dry) {
            return g.val[t] = "o";
        }
        // what the family reads from outside is the tree's node ; an operand of it, that its occurrences
        // did not see, is stored at its rate
        const std::string v = g.plan->commons.count(t) ? CS(t) : operandAtRate(t);
        int               iv;
        double            rv;
        if (g.commonBlock.empty() || isSigInt(t, &iv) || isSigReal(t, &rv)) {
            return g.val[t] = v;
        }
        // the loop of the bins of a spectral processing : the value at P, kept in a field
        std::string ctype, vname;
        getTypedNames(getCertifiedSigType(t), "SpecCommon", ctype, vname);
        fClass->addDeclCode(subst("$0 \t$1;", ctype, vname));
        fClass->addClearCode(subst("$0 = 0;", vname));
        fClass->addExecCode(Statement(g.commonBlock, subst("$0 = $1;", vname, v)));
        return g.val[t] = vname;
    }
    if (auto it = g.aslotIndex.find(t); it != g.aslotIndex.end()) {
        if (it->second == g.cellSlot) {
            return g.val[t] = g.cellValue;  // the cell the member reads, at the current step
        }
        if (it->second < int(g.neighbour.size()) && g.neighbour[it->second] != INT_MIN) {
            g.fail("the automaton's group read at the current step");
            return "0";
        }
        if (g.auniform[it->second]) {
            return g.val[t] = g.dry ? std::string("o") : CS(t);
        }
        g.usedASlots.insert(it->second);
        return g.val[t] = g.at(subst("fFam$0In$1", T(g.id), T(it->second)), g.idx);
    }
    // the layout of the filters (sumLayout.hh, emitFIR and emitIIR), the late term last as in
    // the scalar code : the states in their arrays, a coefficient that differs between the
    // members read in its table and never as 0, 1 or -1
    struct Ops {
        ScalarCompiler* fC;
        FamCtx&         fG;
        Tree            fNode;
        bool            real = true;  // a family is real (famCheck), a bin may hold integers

        bool fixed(Tree c)
        {
            if (fG.paramIndex.count(c)) {
                return false;
            }
            auto it = fG.slotIndex.find(c);
            return it == fG.slotIndex.end() || fG.uniform[it->second];
        }
        std::string input()
        {
            tvec V;
            isSigIIR(fNode, V);
            return fC->famExpr(fG, V[0]);
        }
        std::string self(int d)
        {
            const std::string key = fG.stateKey(fNode, 0);
            fG.need[key]          = std::max(fG.need[key], d);
            fG.stateType[key]     = fG.lty(fNode);
            return fG.at(subst("$0_$1", key, T(d)), "c");
        }
        std::string tap(int d)
        {
            tvec V;
            isSigFIR(fNode, V);
            return fC->famHist(fG, V[0], d);
        }
        std::string firTap(int d)
        {
            tvec V, F;
            isSigIIR(fNode, V);
            isSigFIR(V[0], F);
            return fC->famHist(fG, F[0], d);
        }
        // the FIR input read by its IIR alone in the template, and not computed yet
        bool fusable(Tree fir) { return fG.uses[fir] <= 1 && !fG.val.count(fir); }
        // a coefficient of the member (a slot, a node of its own), or the magnitude of a
        // negation read on a fixed coefficient, computed outside the loop
        std::string coef(Tree c, bool)
        {
            // the bins of a spectral processing read what they share in the fields of P
            if (fG.history || fG.plan->priv.count(c) || fG.slotIndex.count(c) || fG.aslotIndex.count(c)) {
                return fC->famExpr(fG, c);
            }
            return fG.dry ? std::string("o") : fC->CS(c);
        }
        // an int filter wraps, as in the scalar code
        std::string mul(const std::string& a, const std::string& b) { return subst(real ? "($0 * $1)" : "faust_wrap_mul($0, $1)", a, b); }
        std::string add(const std::string& a, const std::string& b) { return subst(real ? "($0 + $1)" : "faust_wrap_add($0, $1)", a, b); }
        std::string sub(const std::string& a, const std::string& b) { return subst(real ? "($0 - $1)" : "faust_wrap_sub($0, $1)", a, b); }
        std::string neg(const std::string& a) { return real ? subst("(-$0)", a) : subst("faust_wrap_sub(0, $0)", a); }
        std::string negAdd(const std::string& a, const std::string& b) { return neg(add(a, b)); }
        std::string zero() { return "0"; }
    };
    tvec V;
    if (isSigIIR(t, V)) {
        Ops               ops{this, g, t, !g.isInt(t)};
        const std::string e = emitIIR<std::string>(t, V, ops);
        if (g.failed) {
            return "0";
        }
        const std::string l = g.local();
        g.body.push_back(subst("$0 $1 = $2;", g.lty(t), l, e));
        g.stateValue[g.stateKey(t, 0)] = l;
        return g.val[t] = l;
    }
    if (isSigFIR(t, V)) {
        Ops ops{this, g, t, !g.isInt(t)};
        return keep(emitFIR<std::string>(t, V, ops));
    }
    Tree x, y;
    int  d;
    if (isSigDelay(t, x, y)) {
        if (!isSigInt(y, &d)) {
            g.fail("variable delay inside a member");
            return "0";
        }
        return keep(famHist(g, x, d));
    }
    int  i;
    Tree grp, W, defs;
    if (isProj(t, &i, grp)) {
        if (!isRec(grp, W, defs)) {
            g.fail("projection of a non recursive group");
            return "0";
        }
        // a definition of the group, each in a local : the value of the sample, then the
        // state. A definition may read another one of its group at the current sample (the
        // normal form gathers the recursions of a circuit in one group) : that one is written
        // first ; only a definition that reaches itself at the current sample is refused
        auto define = [&](int j) {
            if (g.defState[grp][j] == 2) {
                return;
            }
            if (g.defState[grp][j] == 1) {
                g.fail("instantaneous self reference");
                return;
            }
            Tree l = defs;
            for (int k = 0; k < j && isList(l); k++) {
                l = tl(l);
            }
            if (!isList(l)) {
                g.fail("projection out of its group");
                return;
            }
            g.defState[grp][j]   = 1;
            const std::string e  = famExpr(g, hd(l));
            const std::string lv = g.local();
            g.body.push_back(subst("$0 $1 = $2;", g.lty(hd(l)), lv, e));
            g.stateType[g.stateKey(grp, j)]  = g.lty(hd(l));
            g.projVal[grp][j]                = lv;
            g.stateValue[g.stateKey(grp, j)] = lv;
            g.defState[grp][j]               = 2;
        };
        // the first read of the group writes every definition, in order, since each carries a
        // state ; a read made while they are written writes only the definition it needs
        if (g.groupState[grp] == 0) {
            g.groupState[grp] = 1;
            int j             = 0;
            for (Tree l = defs; isList(l); l = tl(l), j++) {
                define(j);
            }
            g.groupState[grp] = 2;
        } else {
            define(i);
        }
        auto it = g.projVal[grp].find(i);
        if (g.failed || it == g.projVal[grp].end()) {
            g.fail("projection out of its group");
            return "0";
        }
        return g.val[t] = it->second;
    }
    int  op;
    Tree a, b;
    if (isSigBinOp(t, &op, a, b)) {
        const std::string ca = famExpr(g, a);
        const std::string cb = famExpr(g, b);
        if (g.isInt(t)) {
            // the defined form of an operation that may leave Int32, as in the scalar code
            IntRange       ra = intRange(g.typeOf(a)), rb = intRange(g.typeOf(b)), rr;
            const bool     arith = op == kAdd || op == kSub || op == kMul;
            const bool     shift = op == kLsh || op == kARsh || op == kLRsh;
            if ((arith && intOpWraps(op, ra, rb, rr)) || (shift && shiftWraps(op, ra, rb))) {
                return keep(subst("$0($1, $2)", wrapHelper(op), ca, cb));
            }
        }
        return keep(subst("($0 $1 $2)", ca, gBinOpTable[op]->fName, cb));
    }
    if (isSigNeg(t, a) && g.isInt(t)) {
        return keep(subst("faust_wrap_mul(-1, $0)", famExpr(g, a)));
    }
    if (isSigNeg(t, a)) {
        return keep(subst("(-$0)", famExpr(g, a)));
    }
    if (isSigSum(t, V) && g.isInt(t)) {
        // the chain of the node modulo 2^32 : the same value whatever its order
        std::string acc;
        for (Tree u : V) {
            Tree              x2;
            const bool        sub = !acc.empty() && isSigNeg(u, x2);
            const std::string e   = famExpr(g, sub ? x2 : u);
            acc = acc.empty() ? e : subst(sub ? "faust_wrap_sub($0, $1)" : "faust_wrap_add($0, $1)", acc, e);
        }
        return keep(acc);
    }
    if (isSigProd(t, V) && g.isInt(t)) {
        std::string acc;
        for (Tree u : V) {
            const std::string e = famExpr(g, u);
            acc                 = acc.empty() ? e : subst("faust_wrap_mul($0, $1)", acc, e);
        }
        return keep(acc);
    }
    if (isSigSum(t, V)) {
        // the layout of emitSum (sumLayout.hh) : the chain of the node, a negated term
        // subtracted, the leading negated terms subtracted from the first positive one ; a
        // term is left out, or read as a negation, only on a coefficient that is the same in
        // every member
        auto uniformIs = [&](Tree u, bool (*test)(Tree)) {
            auto sl = g.slotIndex.find(u);
            return sl != g.slotIndex.end() && g.uniform[sl->second] && test(u);
        };
        std::vector<std::pair<bool, Tree>> st;
        for (Tree u : V) {
            Tree x2, a2, b2;
            tvec fc;
            if (uniformIs(u, [](Tree z) { return isZero(z); })) {
                continue;
            }
            if (isSigNeg(u, x2)) {
                st.push_back({false, x2});
            } else if (isSigMul(u, a2, b2) && uniformIs(a2, isMinusOne)) {
                st.push_back({false, b2});
            } else if (isSigMul(u, a2, b2) && uniformIs(b2, isMinusOne)) {
                st.push_back({false, a2});
            } else if (isSigFIR(u, fc) && fc.size() == 2 && uniformIs(fc[1], isMinusOne)) {
                st.push_back({false, fc[0]});
            } else {
                st.push_back({true, u});
            }
        }
        if (st.empty()) {
            if (g.vec) {
                g.fail("a constant member value in the vector members");
            }
            return keep("0");
        }
        size_t first = 0;
        while (first < st.size() && !st[first].first) {
            first++;
        }
        std::string lead;
        for (size_t k = 0; k < first; k++) {
            const std::string x2 = famExpr(g, st[k].second);
            lead                 = lead.empty() ? x2 : subst("($0 + $1)", lead, x2);
        }
        if (first == st.size()) {
            return keep(subst("(-$0)", lead));
        }
        std::string acc = famExpr(g, st[first].second);
        if (!lead.empty()) {
            acc = subst("($0 - $1)", acc, lead);
        }
        for (size_t k = first + 1; k < st.size(); k++) {
            const std::string x2 = famExpr(g, st[k].second);
            acc                  = subst("($0 $1 $2)", acc, st[k].first ? "+" : "-", x2);
        }
        return keep(acc);
    }
    if (isSigProd(t, V)) {
        // the chain of emitProd : a factor that is 1, the same in every member, left out
        tvec kept;
        for (Tree u : V) {
            auto sl = g.slotIndex.find(u);
            if (!(sl != g.slotIndex.end() && g.uniform[sl->second] && isOneAtPrecision(u))) {
                kept.push_back(u);
            }
        }
        if (kept.empty()) {
            kept = V;
        }
        std::string acc;
        for (Tree u : kept) {
            const std::string x2 = famExpr(g, u);
            acc                  = acc.empty() ? x2 : subst("($0 * $1)", acc, x2);
        }
        return keep(acc);
    }
    Tree sel, s0, s1;
    if (g.vec && (sigXtendedData(t) != nullptr || isSigFloatCast(t, x) || isSigSelect2(t, sel, s0, s1))) {
        // a call, a conversion or a choice applies to a number : the scalar loop
        g.fail("a call, a conversion or a choice in the vector members");
        return "0";
    }
    if (isSigSelect2(t, sel, s0, s1)) {
        const std::string csel = famExpr(g, sel);
        const std::string c1   = famExpr(g, s1);
        const std::string c0   = famExpr(g, s0);
        return keep(subst("(($0) ? $1 : $2)", csel, c1, c0));
    }
    if (sigXtendedData(t) != nullptr) {
        // a math primitive : its own generator, on the members' expressions
        xtendedCodegen*          p = static_cast<xtendedCodegen*>((xtended*)sigXtendedData(t));
        std::vector<std::string> args;
        std::vector<::Type>      types;
        for (int k = 0; k < t->arity(); k++) {
            args.push_back(famExpr(g, t->branch(k)));
            types.push_back(g.typeOf(t->branch(k)));
        }
        // in the loop of the bins, the sine and the cosine of one argument take their inline
        // versions : without a call, the loop computes several bins at once
        xtendedCodegen::CallSite site(isPairedCall(t) && !g.history);
        if (xtendedCodegen::inlineMathVersion(p->name(), types) >= 0) {
            g.inlineCalls++;
            g.inlined.insert(t);
        }
        if (g.dry) {
            return keep("f()");
        }
        return keep(p->generateCode(fClass, args, types));
    }
    if (isSigFloatCast(t, x)) {
        return keep(subst("$0($1)", ifloat(), famExpr(g, x)));
    }
    if (g.history) {
        if (std::string e; famBinExpr(g, t, operand, e)) {
            return g.failed ? std::string("0") : isIrmNode(t) ? e : keep(e);
        }
    }
    MixForm form;
    if (isCfMix(t, sel, s0, s1, form)) {
        // the spellings of generateMix : a + c * (b - a), b + (1 - c) * (a - b), and from the
        // weight, c written 1 - w, b + w * (a - b)
        const std::string sa = famExpr(g, s0);
        const std::string sb = famExpr(g, s1);
        if (form == MixForm::kFromWeight) {
            Tree w;
            faustassert(mixComplementOf(sel, w));
            const std::string sw = famExpr(g, w);
            return keep(subst("($0 + $1 * ($2 - $0))", sb, sw, sa));
        }
        const std::string sc = famExpr(g, sel);
        if (form == MixForm::kFromB) {
            const std::string one = (gGlobal->gFloatSize == 1) ? "1.0f" : "1.0";
            return keep(subst("($0 + ($1 - $2) * ($3 - $0))", sb, one, sc, sa));
        }
        return keep(subst("($0 + $1 * ($2 - $0))", sa, sc, sb));
    }
    g.fail("unsupported node " + famPrint(t, 12));
    return "0";
}

void ScalarCompiler::famSetup(FamCtx& g, const Family& f)
{
    const FamilyPlan& plan = f.plan;
    const int         P    = int(plan.members.size());
    g.id                   = f.id;
    g.P                    = P;
    g.ty                   = ifloat();
    g.plan                 = &plan;
    g.uniform.assign(plan.leaves.size(), true);
    for (size_t k = 0; k < plan.leaves.size(); k++) {
        g.slotIndex.emplace(plan.leaves[k], int(k));
        for (int m = 0; m < P; m++) {
            g.uniform[k] = g.uniform[k] && plan.slots[m][k] == plan.leaves[k];
        }
    }
    g.auniform.assign(plan.aleaves.size(), true);
    for (size_t k = 0; k < plan.aleaves.size(); k++) {
        g.aslotIndex.emplace(plan.aleaves[k], int(k));
        for (int m = 0; m < P; m++) {
            g.auniform[k] = g.auniform[k] && plan.aslots[m][k] == plan.aleaves[k];
        }
    }
    // the parents inside the template, to name a shared subexpression once
    TreeSet           seen;
    std::vector<Tree> st{plan.tmpl};
    while (!st.empty()) {
        Tree t = st.back();
        st.pop_back();
        if (!seen.insert(t).second || g.slotIndex.count(t) || g.aslotIndex.count(t) || plan.commons.count(t)) {
            continue;
        }
        Tree id, body;
        if (isRec(t, id, body) && body) {
            st.push_back(body);
            continue;
        }
        for (int k = 0; k < t->arity(); k++) {
            g.uses[t->branch(k)]++;
            st.push_back(t->branch(k));
        }
    }
}

void ScalarCompiler::famTables(FamCtx& g)
{
    const FamilyPlan& plan = *g.plan;
    // the coefficients that differ between members : a table, filled once per block
    for (int k : g.usedSlots) {
        const std::string ct = (getCertifiedSigType(plan.leaves[k])->nature() == kInt) ? "int" : g.ty;
        fClass->addDeclCode(subst("$0 \tfFam$1T$2[$3];", ct, T(g.id), T(k), T(g.P)));
        for (int m = 0; m < g.P; m++) {
            const std::string cc = CS(plan.slots[m][k]);
            fClass->addZone3(subst("fFam$0T$1[$2] = $3;", T(g.id), T(k), T(m), cc));
        }
    }
    // the audio inputs that differ between members : an array filled every sample
    for (int k : g.usedASlots) {
        fClass->addExecCode(Statement("", subst("$0 \tfFam$1In$2[$3];", g.ty, T(g.id), T(k), T(g.P))));
        for (int m = 0; m < g.P; m++) {
            const std::string cc = CS(plan.aslots[m][k]);
            fClass->addExecCode(Statement("", subst("fFam$0In$1[$2] = $3;", T(g.id), T(k), T(m), cc)));
        }
    }
}

/// the balanced tree of the lanes acc[0] .. acc[W - 1]
static std::string famLaneTree(const std::string& acc, int W)
{
    std::vector<std::string> S;
    for (int j = 0; j < W; j++) {
        S.push_back(subst("$0[$1]", acc, T(j)));
    }
    while (S.size() > 1) {
        std::vector<std::string> R;
        for (size_t k = 0; k + 1 < S.size(); k += 2) {
            R.push_back(subst("($0 + $1)", S[k], S[k + 1]));
        }
        if (S.size() % 2) {
            R.push_back(S.back());
        }
        S = R;
    }
    return S[0];
}

/// the operations of a member : the nodes of the template, its leaves and the expressions
/// common to every member aside
static int famOps(const FamilyPlan& plan)
{
    TreeSet leaves(plan.leaves.begin(), plan.leaves.end());
    leaves.insert(plan.aleaves.begin(), plan.aleaves.end());
    TreeSet           seen;
    std::vector<Tree> st{plan.tmpl};
    int               ops = 0;
    while (!st.empty()) {
        Tree t = st.back();
        st.pop_back();
        if (!seen.insert(t).second || leaves.count(t) || plan.commons.count(t)) {
            continue;
        }
        Tree id, body;
        if (isRec(t, id, body) && body) {
            st.push_back(body);
            continue;
        }
        ops += (t->arity() > 0) ? 1 : 0;
        for (int k = 0; k < t->arity(); k++) {
            st.push_back(t->branch(k));
        }
    }
    return ops;
}

/// the sum of the n terms tm[lo] .. tm[lo + n - 1] in W lanes : term k into lane k mod W, the
/// terms beyond the last whole group of W into lane 0, in order, the lanes added in a balanced
/// tree (a reassociation outside the cone of the decisions, spec LA-FORME-DE-CALCUL). The terms
/// are stored by a loop of their own : a loop that both computes the members and accumulates the
/// lanes carries the lanes from one iteration to the next, and a C++ compiler may then
/// vectorize across the iterations and add every term one at a time, in order
static std::vector<std::string> famLaneSum(const std::string& ty, const std::string& acc, const std::string& tm, int lo,
                                           int n, int W)
{
    const int                main = lo + (n / W) * W;
    std::vector<std::string> code{subst("$0 \t$1L[$2] = {};", ty, acc, T(W)),
                                  subst("for (int c0 = $0; c0 < $1; c0 += $2) { for (int j = 0; j < $2; j++) { $3L[j] += $4[c0 + j]; } }",
                                        T(lo), T(main), T(W), acc, tm)};
    if (main < lo + n) {
        code.push_back(subst("for (int c = $0; c < $1; c++) { $2L[0] += $3[c]; }", T(main), T(lo + n), acc, tm));
    }
    code.push_back(subst("$0 \t$1 = $2;", ty, acc, famLaneTree(acc + "L", W)));
    return code;
}

void ScalarCompiler::emitFamily(Family& f)
{
    if (f.emitted || f.dismantled) {
        return;
    }
    if (f.plan.automaton >= 0) {
        emitAutomaton(fFamilies[f.plan.automaton]);  // the family is accumulated in its loop
        return;
    }
    f.emitted              = true;
    const FamilyPlan& plan = f.plan;
    const int         P    = int(plan.members.size());
    FamCtx            g;
    famSetup(g, f);
    const std::string term = famExpr(g, plan.tmpl);
    for (const auto& kv : g.need) {
        if (!g.stateValue.count(kv.first)) {
            g.fail("a state read but never computed");
        }
    }
    // the plan checked what the loop can write (famCheck) : the private nodes have left the
    // schedule, and a refusal here would leave them uncompiled
    if (g.failed) {
        std::cerr << "ASSERT : the loop of a planned family cannot be written : " << g.reason << std::endl;
        faustassert(false);
    }
    // the states : arrays of P cells, cleared with the other states, shifted at the end of
    // each member's iteration
    std::ostringstream shifts;
    for (const auto& kv : g.need) {
        for (int k = 1; k <= kv.second; k++) {
            fClass->addDeclCode(subst("$0 \t$1_$2[$3];", g.ty, kv.first, T(k), T(P)));
            fClass->addClearCode(subst("for (int c = 0; c < $1; c++) { $0_$2[c] = 0; }", kv.first, T(P), T(k)));
        }
        for (int k = kv.second; k >= 2; k--) {
            shifts << subst(" $0_$1[c] = $0_$2[c];", kv.first, T(k), T(k - 1));
        }
        shifts << subst(" $0_1[c] = $1;", kv.first, g.stateValue[kv.first]);
    }
    famTables(g);
    std::string bodyCode;
    for (const std::string& l : g.body) {
        bodyCode += " " + l;
    }
    // the members four at a time, in vectors of four lanes (the vector extension of gcc and
    // clang) : the same template, every array read into a vector and the states written back
    // from them. A member that is not arithmetic on reals keeps the scalar loop
    FamCtx      v;
    std::string vterm, vbody, vshifts;
    if (gGlobal->gFloatSize == 1 || gGlobal->gFloatSize == 2) {
        famSetup(v, f);
        v.vec    = true;
        v.vty    = (gGlobal->gFloatSize == 1) ? "faust_v4f" : "faust_v4d";
        vterm    = famExpr(v, plan.tmpl);
        v.failed = v.failed || v.need != g.need;
    } else {
        v.failed = true;
    }
    if (!v.failed) {
        for (const std::string& l : v.body) {
            vbody += " " + l;
        }
        for (const auto& kv : v.need) {
            for (int k = kv.second; k >= 2; k--) {
                vshifts += subst(" __builtin_memcpy(&$0_$1[c], &$0_$2[c], sizeof($3));", kv.first, T(k), T(k - 1), v.vty);
            }
            vshifts += subst(" __builtin_memcpy(&$0_1[c], &$1, sizeof($1));", kv.first, v.stateValue[kv.first]);
        }
    }
    // one loop per host over its members. A member of many operations : its term stored, then
    // summed in lanes by a loop of its own (famLaneSum). A member of few operations : the lanes
    // accumulated in the loop, member c0 + j into lane j, where storing and reloading the term
    // would cost more than the member ; the outer loop is kept from clang's loop vectorizer,
    // which would vectorize across c0 and add the terms one at a time, so that the lanes are
    // vectorized whole
    const int  ops   = famOps(plan);
    const bool split = ops >= gGlobal->gFamilySplit;  // -fam-split
    // several hosts whose member calls a function written without a call of the libm : the terms
    // of every host stored by one loop over all the members, then each host summed from its
    // terms, in the lanes and the order of its own loop. The function is the whole cost of the
    // member, and a C++ compiler vectorizes it across more members than a host has. clang
    // vectorizes a plain loop, and gets the members in plain loops of whole vectors : the
    // multiples of 16, then 8, then 4, then the members that remain. Given one loop over all the
    // members, it computes those beyond its last whole vector one at a time, up to 15 of them,
    // or all the members in one masked vector, which costs more than the loops of the hosts.
    // The others get the members in groups of four, which gcc vectorizes where it leaves a
    // plain loop scalar (it does not vectorize the rounding of the function while a
    // floating-point exception may be observed). A compiler told that no floating-point
    // exception is observed (-fno-trapping-math, which gcc reports by __NO_TRAPPING_MATH__)
    // vectorizes the plain loops, and gets them : they are then its fastest text
    const bool        joint = plan.hosts.size() > 1 && g.inlineCalls > 0 && v.failed;
    const std::string terms = subst("fFam$0Tm", T(g.id));
    if (joint) {
        const std::string member = subst("$0 $1[c] = $2;$3", bodyCode, terms, term, shifts.str());
        const int         main   = (P / 4) * 4;
        fClass->addExecCode(Statement("", subst("$0 \t$1[$2];", g.ty, terms, T(P))));
        fClass->addExecCode(Statement("", "#if defined(__clang__) || defined(__NO_TRAPPING_MATH__)"));
        int from = 0;
        for (int size : {16, 8, 4, 1}) {
            // every whole vector of 16 in one loop, at most one loop of 8 and one of 4
            const int n = (size == 16 || size == 1) ? ((P - from) / size) * size : (P - from >= size) ? size : 0;
            if (n > 0) {
                fClass->addExecCode(Statement("", subst("for (int c = $0; c < $1; c++) {$2 }", T(from), T(from + n), member)));
                from += n;
            }
        }
        fClass->addExecCode(Statement("", "#else"));
        fClass->addExecCode(Statement(
            "", subst("for (int c0 = 0; c0 < $0; c0 += 4) { for (int j = 0; j < 4; j++) { int c = c0 + j;$1 } }", T(main), member)));
        if (main < P) {
            fClass->addExecCode(Statement("", subst("for (int c = $0; c < $1; c++) {$2 }", T(main), T(P), member)));
        }
        fClass->addExecCode(Statement("", "#endif"));
    }
    for (size_t h = 0; h < plan.hosts.size(); h++) {
        int lo = -1, hi = -1;
        for (int m = 0; m < P; m++) {
            if (plan.memberHost[m] == int(h)) {
                lo = (lo < 0) ? m : lo;
                hi = m + 1;
            }
        }
        const int         n   = hi - lo;
        const int         W   = std::max(1, std::min(4, n));
        const std::string acc = subst("fFam$0H$1", T(g.id), T(int(h)));
        if (joint) {
            for (const std::string& s : famLaneSum(g.ty, acc, terms, lo, n, W)) {
                fClass->addExecCode(Statement("", s));
            }
        } else if (split) {
            fClass->addExecCode(Statement("", subst("$0 \t$1Tm[$2];", g.ty, acc, T(n))));
            fClass->addExecCode(Statement("", subst("for (int c = $0; c < $1; c++) {$2 $3Tm[c - $0] = $4;$5 }", T(lo),
                                                    T(hi), bodyCode, acc, term, shifts.str())));
            for (const std::string& s : famLaneSum(g.ty, acc, acc + "Tm", 0, n, W)) {
                fClass->addExecCode(Statement("", s));
            }
        } else if (!v.failed && n >= 8) {
            // G groups of four lanes, so that a lane adds few members in sequence : member
            // c0 + 4g + j into lane j of group g, the groups of a lane added in a balanced tree,
            // the members beyond the last whole step into lane 0, in order. The code for
            // compilers without the vector extension adds in the same order, lane 4g + j
            const int G    = std::max(1, std::min(4, n / 16));
            const int main = lo + (n / (4 * G)) * (4 * G);
            // a vector reads and writes the cells c .. c + 3 of arrays of P cells, with c + 4 <= main
            faustassert(main <= hi && hi <= P && (main - lo) % (4 * G) == 0);
            auto      lanes = [&](const std::string& a, bool vector) {
                std::vector<std::string> out;
                for (int j = 0; j < 4; j++) {
                    std::vector<std::string> S;
                    for (int k = 0; k < G; k++) {
                        S.push_back(vector ? subst("$0[$1][$2]", a, T(k), T(j)) : subst("$0[$1]", a, T(4 * k + j)));
                    }
                    while (S.size() > 1) {
                        std::vector<std::string> R;
                        for (size_t k = 0; k + 1 < S.size(); k += 2) {
                            R.push_back(subst("($0 + $1)", S[k], S[k + 1]));
                        }
                        if (S.size() % 2) {
                            R.push_back(S.back());
                        }
                        S = R;
                    }
                    out.push_back(subst("$0L[$1] = $2;", acc, T(j), S[0]));
                }
                return out;
            };
            std::string steps;
            for (int k = 0; k < G; k++) {
                steps += subst(" { int c = c0 + $0;$1 $2A[$3] += $4;$5 }", T(4 * k), vbody, acc, T(k), vterm, vshifts);
            }
            // in double with a single group, the vectors are slower than the scalar code on arm64
            // (djembeMIDI, drums on Apple M1); both add in the same order, so the outputs are the same
            const bool scalarArm = gGlobal->gFloatSize == 2 && G == 1;
            fClass->addExecCode(Statement("", subst("$0 \t$1L[4];", g.ty, acc)));
            fClass->addExecCode(Statement("", scalarArm ? "#if (defined(__GNUC__) || defined(__clang__)) && !defined(__aarch64__)"
                                                        : "#if defined(__GNUC__) || defined(__clang__)"));
            fClass->addExecCode(Statement("", "{"));
            fClass->addExecCode(Statement(
                "", subst("typedef $0 $1 __attribute__((vector_size($2)));", g.ty, v.vty, T(4 * gGlobal->gFloatSize * 4))));
            fClass->addExecCode(Statement("", subst("$0 $1A[$2] = {};", v.vty, acc, T(G))));
            fClass->addExecCode(Statement("", "#if defined(__clang__)"));
            fClass->addExecCode(Statement("", "#pragma clang loop unroll(full)"));
            fClass->addExecCode(Statement("", "#else"));
            fClass->addExecCode(Statement("", "#pragma GCC unroll 8"));
            fClass->addExecCode(Statement("", "#endif"));
            fClass->addExecCode(
                Statement("", subst("for (int c0 = $0; c0 < $1; c0 += $2) {$3 }", T(lo), T(main), T(4 * G), steps)));
            for (const std::string& s : lanes(acc + "A", true)) {
                fClass->addExecCode(Statement("", s));
            }
            fClass->addExecCode(Statement("", "}"));
            fClass->addExecCode(Statement("", "#else"));
            fClass->addExecCode(Statement("", subst("$0 \t$1A[$2] = {};", g.ty, acc, T(4 * G))));
            fClass->addExecCode(Statement(
                "", subst("for (int c0 = $0; c0 < $1; c0 += $2) { for (int j = 0; j < $2; j++) { int c = c0 + j;$3 $4A[j] += $5;$6 } }",
                          T(lo), T(main), T(4 * G), bodyCode, acc, term, shifts.str())));
            for (const std::string& s : lanes(acc + "A", false)) {
                fClass->addExecCode(Statement("", s));
            }
            fClass->addExecCode(Statement("", "#endif"));
            if (main < hi) {
                fClass->addExecCode(Statement("", subst("for (int c = $0; c < $1; c++) {$2 $3L[0] += $4;$5 }", T(main),
                                                        T(hi), bodyCode, acc, term, shifts.str())));
            }
            fClass->addExecCode(Statement("", subst("$0 \t$1 = $2;", g.ty, acc, famLaneTree(acc + "L", 4))));
        } else {
            const int main   = lo + (n / W) * W;
            auto      member = [&](const std::string& lane) {
                return subst("$0 $1L[$2] += $3;$4", bodyCode, acc, lane, term, shifts.str());
            };
            fClass->addExecCode(Statement("", subst("$0 \t$1L[$2] = {};", g.ty, acc, T(W))));
            fClass->addExecCode(Statement("", "#if defined(__clang__)"));
            fClass->addExecCode(Statement("", "#pragma clang loop vectorize(disable)"));
            fClass->addExecCode(Statement("", "#endif"));
            fClass->addExecCode(Statement(
                "", subst("for (int c0 = $0; c0 < $1; c0 += $2) { for (int j = 0; j < $2; j++) { int c = c0 + j;$3 } }",
                          T(lo), T(main), T(W), member("j"))));
            if (main < hi) {
                fClass->addExecCode(Statement("", subst("for (int c = $0; c < $1; c++) {$2 }", T(main), T(hi), member("0"))));
            }
            fClass->addExecCode(Statement("", subst("$0 \t$1 = $2;", g.ty, acc, famLaneTree(acc + "L", W))));
        }
        f.hostExpr.push_back(acc);
    }
    if (famTrace()) {
        std::cerr << "fam emitted : family " << g.id << ", " << P << " members, " << plan.hosts.size() << " host(s), "
                  << g.need.size() << " states, " << g.usedSlots.size() << " tables, " << g.usedASlots.size()
                  << " input arrays, " << g.body.size() << " statements per member, " << ops << " operations, "
                  << (joint ? "one loop of terms for the hosts" : split ? "split" : "one loop")
                  << (v.failed ? ", no vector template : " + v.reason : ", vector template")
                  << std::endl;
    }
}

bool ScalarCompiler::famAutoRead(Tree exp, const std::string& delayidx, std::string& out)
{
    int  j;
    Tree group;
    if (fFamGroup.empty() || !isProj(exp, &j, group)) {
        return false;
    }
    auto it = fFamGroup.find(group);
    if (it == fFamGroup.end()) {
        return false;
    }
    Family& f = fFamilies[it->second];
    if (delayidx == "0") {
        emitAutomaton(f);  // the current generation : computed by the automaton
    }
    // the group's arrays : row R[0] the current generation, row R[d] the generation d samples ago
    out = subst("$0[$1]", famRow(subst("fFam$0S", T(f.id)), delayidx), T(j));
    return true;
}

void ScalarCompiler::emitAutomaton(Family& f)
{
    if (f.emitted || f.dismantled) {
        return;
    }
    f.emitted              = true;
    const FamilyPlan& plan = f.plan;
    const int         P    = int(plan.members.size());
    const int         N    = plan.size;
    const int         D    = plan.depth;
    const std::string S    = subst("fFam$0S", T(f.id));
    // the arrays of the group : one row per generation, cleared with the other states ; the
    // index R names the row of each generation and rotates at the end of the sample, after
    // every read : the oldest row becomes the current one
    const std::string R = subst("fFam$0R", T(f.id));
    fClass->addDeclCode(subst("$0 \t$1[$2][$3];", ifloat(), S, T(D + 1), T(N)));
    fClass->addDeclCode(subst("int \t$0[$1];", R, T(D + 1)));
    fClass->addClearCode(subst("for (int d = 0; d < $0; d++) { $1[d] = d; for (int j = 0; j < $2; j++) { $3[d][j] = 0; } }",
                               T(D + 1), R, T(N), S));
    std::string rotate = subst("int r = $0[$1];", R, T(D));
    for (int d = D; d >= 1; d--) {
        rotate += subst(" $0[$1] = $0[$2];", R, T(d), T(d - 1));
    }
    fClass->addPostCode(Statement("", subst("{ $0 $1[0] = r; }", rotate, R)));

    // the cells : the template, read in the arrays at its neighbourhood
    FamCtx g;
    famSetup(g, f);
    g.states    = S;
    g.neighbour = plan.neighbour;
    const std::string term = famExpr(g, plan.tmpl);
    for (const auto& kv : g.need) {
        if (!g.stateValue.count(kv.first)) {
            g.fail("a state read but never computed");
        }
    }
    std::ostringstream shifts;
    for (const auto& kv : g.need) {
        for (int k = 1; k <= kv.second; k++) {
            fClass->addDeclCode(subst("$0 \t$1_$2[$3];", g.ty, kv.first, T(k), T(P)));
            fClass->addClearCode(subst("for (int c = 0; c < $1; c++) { $0_$2[c] = 0; }", kv.first, T(P), T(k)));
        }
        for (int k = kv.second; k >= 2; k--) {
            shifts << subst(" $0_$1[c] = $0_$2[c];", kv.first, T(k), T(k - 1));
        }
        shifts << subst(" $0_1[c] = $1;", kv.first, g.stateValue[kv.first]);
    }
    // the families accumulated in the loop : in the loop, the member reads the cell's value
    // still in a register ; outside, a member of a border reads the cell in the arrays
    struct Fused {
        Family*     f;
        FamCtx      in, out;
        std::string termIn, termOut, bodyIn, bodyOut;
        int         first = 0;  // the member of the loop's first cell
    };
    std::vector<Fused> fused;
    for (int k : f.fused) {
        Family& ff = fFamilies[k];
        if (ff.dismantled) {
            continue;
        }
        fused.push_back(Fused());
        Fused& u = fused.back();
        u.f      = &ff;
        famSetup(u.in, ff);
        famSetup(u.out, ff);
        u.in.idx  = u.out.idx = "m";
        u.in.cellSlot = u.out.cellSlot = ff.plan.cellSlot;
        u.in.cellValue  = "v";
        u.out.cellValue = subst("$0[cell]", famRow(S, "0"));
        u.termIn        = famExpr(u.in, ff.plan.tmpl);
        u.termOut       = famExpr(u.out, ff.plan.tmpl);
        for (const std::string& l : u.in.body) {
            u.bodyIn += " " + l;
        }
        for (const std::string& l : u.out.body) {
            u.bodyOut += " " + l;
        }
        while (ff.plan.cell[u.first] != plan.base) {
            u.first++;
        }
        g.failed = g.failed || u.in.failed || u.out.failed;
        g.reason += u.in.reason + u.out.reason;
    }
    if (g.failed) {
        std::cerr << "ASSERT : the loop of a planned automaton cannot be written : " << g.reason << std::endl;
        faustassert(false);
    }
    famTables(g);
    for (Fused& u : fused) {
        u.in.usedSlots.insert(u.out.usedSlots.begin(), u.out.usedSlots.end());
        u.in.usedASlots.insert(u.out.usedASlots.begin(), u.out.usedASlots.end());
        famTables(u.in);
    }
    // the borders : computed by the schedule, stored in the current generation
    Tree W, defs;
    isRec(plan.group, W, defs);
    int j = 0;
    for (Tree l = defs; isList(l); l = tl(l), j++) {
        if (j < plan.base || j >= plan.base + P) {
            const std::string code = CS(hd(l));
            fClass->addExecCode(Statement("", subst("$0[$1] = $2;", famRow(S, "0"), T(j), code)));
        }
    }
    std::string bodyCode;
    for (const std::string& l : g.body) {
        bodyCode += " " + l;
    }
    // the cell c : its value stored, then the terms of the members that read it
    std::string code = subst(" int cell = c + $0;$1 $2 v = $3; $4[cell] = v;$5", T(plan.base), bodyCode, g.ty, term,
                             famRow(S, "0"), shifts.str());
    for (Fused& u : fused) {
        fClass->addExecCode(Statement("", subst("$0 \tfFam$1H0Tm[$2];", g.ty, T(u.f->id), T(P))));
        code += subst(" { int m = c + $0;$1 fFam$2H0Tm[c] = $3; }", T(u.first), u.bodyIn, T(u.f->id), u.termIn);
    }
    fClass->addExecCode(Statement("", subst("for (int c = 0; c < $0; c++) {$1 }", T(P), code)));
    if (!fused.empty()) {
        // the lanes : a register of 256 bits, 8 floats or 4 doubles ; the lanes in a balanced
        // tree, then the members of the borders, in order
        const int W = std::max(1, std::min(gGlobal->gFloatSize == 1 ? 8 : 4, P));
        for (Fused& u : fused) {
            const std::string acc = subst("fFam$0H0", T(u.f->id));
            for (const std::string& s : famLaneSum(g.ty, acc, acc + "Tm", 0, P, W)) {
                fClass->addExecCode(Statement("", s));
            }
            const int Pf = int(u.f->plan.members.size());
            for (int m = 0; m < Pf; m++) {
                const int cell = u.f->plan.cell[m];
                if (cell >= plan.base && cell < plan.base + P) {
                    continue;
                }
                fClass->addExecCode(Statement("", subst("{ int m = $0; int cell = $1;$2 $3 = ($3 + $4); }", T(m), T(cell),
                                                        u.bodyOut, acc, u.termOut)));
            }
            u.f->hostExpr.push_back(acc);
            u.f->emitted = true;
        }
    }
    if (famTrace()) {
        std::cerr << "fam emitted : automaton " << g.id << ", " << P << " cells of " << N << " definitions, depth " << D
                  << ", " << g.usedSlots.size() << " tables, " << g.usedASlots.size() << " input arrays, "
                  << fused.size() << " famil" << (fused.size() == 1 ? "y" : "ies") << " in its loop, " << g.body.size()
                  << " statements per cell" << std::endl;
    }
}

std::string ScalarCompiler::generateFamilySum(Tree sig)
{
    Family& f = fFamilies[fFamHost.at(sig)];
    emitFamily(f);
    size_t h = 0;
    while (f.plan.hosts[h] != sig) {
        h++;
    }
    tvec terms;
    isSigSum(sig, terms);
    TreeSet            in(f.plan.members.begin(), f.plan.members.end());
    std::string code = f.hostExpr[h];
    for (Tree t : terms) {
        if (!in.count(t)) {
            code = subst("($0 + $1)", code, CS(t));  // the terms outside the family, after the lanes, in order
        }
    }
    return generateCacheCode(sig, code);
}

/**
 * spectral(N, R, d, P) : the bins 1 .. N/2 - 1 of an output of P computed the same way, read
 * at their own bin. The bin k is at the place rev k of the buffers of the frames, and these
 * bins fill the places 1 .. N/2 - 1 : one loop over the places c, whose template is the bin at
 * the place 1. Each node of a bin is aligned on the node of the template at its position : the
 * same operator and arity, the same projection index ; a node the same in every bin is read as
 * it is (a common, computed before the loop) ; a bin read is the bin of the template's input
 * and part, read at the place c. The nodes of each bin are its own (no other bin and nothing
 * outside the output reads them) : they leave the schedule, and the loop computes them, the
 * states of a bin in the cell c of arrays of N/2 + 1 cells. The bins 0 and N/2 stay scalar.
 */
void ScalarCompiler::planSpecLoops(Tree L)
{
    fSpecLoops.clear();
    if (!fZones || global::isOpt("FAUST_SPECTRAL_NO_LOOP")) {
        return;
    }
    // (the guards of the zones are named here first)
    for (const SpectralLoop& found : findSpectralLoops(L, *fZones, [this](Tree zone) { zonePath(zone); })) {
        SpecLoop sl;
        sl.n            = found.n;
        sl.re           = found.re;
        sl.im           = found.im;
        sl.id           = int(fSpecLoops.size());
        sl.plan.commons = found.commons;
        sl.plan.priv    = found.priv;
        sl.bins         = found.bins;
        sl.loop         = found;
        // the loop written as a trial
        FamCtx g;
        specLoopSetup(g, sl, true);
        famExpr(g, sl.re);
        famExpr(g, sl.im);
        for (const auto& kv : g.need) {
            if (!g.stateValue.count(kv.first)) {
                g.fail("a state read but never computed");
            }
        }
        if (g.failed) {
            traceSpectralLoop(sl.n, "refused : " + g.reason);
            continue;
        }
        traceSpectralLoop(sl.n, std::to_string(sl.n / 2 - 1 - int(found.apart.size())) + " bins, " + std::to_string(sl.plan.priv.size()) +
                                    " nodes per bin, " + std::to_string(sl.plan.commons.size()) + " commons, " +
                                    std::to_string(g.need.size()) + " states" +
                                    (found.apart.empty() ? std::string()
                                                         : ", " + std::to_string(found.apart.size()) + " bins apart") +
                                    (g.usedParams.empty() ? std::string()
                                                          : ", " + std::to_string(g.usedParams.size()) + " parameters"));
        fFamPrivate.insert(found.members.begin(), found.members.end());
        fSpecLoops.emplace(found.out, sl);
    }
}

void ScalarCompiler::specLoopSetup(FamCtx& g, const SpecLoop& sl, bool dry)
{
    g.id   = 1000 + sl.id;
    g.P    = sl.n / 2 + 1;
    g.ty   = ifloat();
    g.plan    = &sl.plan;
    g.dry     = dry;
    g.history = true;
    g.bins    = &sl.loop;
    for (const auto& kv : sl.loop.params) {
        g.paramIndex.emplace(kv.first, int(g.paramIndex.size()));
    }
    for (Tree b : sl.bins) {
        if (dry) {
            g.val[b] = "o";
            continue;
        }
        Tree         clk, time, x;
        int          n, r, d, k;
        const bool   isBin = isSigSpecBin(b, clk, time, x, n, r, d, k);
        faustassert(isBin);
        const std::string frame = generateSpecIn(Zones::specInKey(b));
        g.val[b]                = subst("p$0$1[c]", frame, (k & 1) ? "I" : "R");
    }
    // the parents inside the template, to name a shared subexpression once
    TreeSet           visited;
    std::vector<Tree> st{sl.re, sl.im};
    while (!st.empty()) {
        Tree t = st.back();
        st.pop_back();
        if (!visited.insert(t).second || g.val.count(t) || g.shared(t) || g.paramIndex.count(t)) {
            continue;
        }
        Tree id, body;
        if (isRec(t, id, body) && body) {
            st.push_back(body);
            continue;
        }
        for (int k = 0; k < t->arity(); k++) {
            g.uses[t->branch(k)]++;
            st.push_back(t->branch(k));
        }
    }
    if (sl.re == sl.im) {
        g.uses[sl.re]++;
    }
}

// the operations of a sine or a cosine written without a call (printInlineMath, xtendedCodegen.cpp)
static const int kInlineCallOperations = 14;

// the exponent of a power that powprim.hh writes as products : an integer constant from 0 to 8,
// integer or real
static bool smallPower(Tree e, int& k)
{
    double r;
    if (isSigReal(e, &r) && r >= 0 && r <= 8 && r == int(r)) {
        k = int(r);
        return true;
    }
    return isSigInt(e, &k) && k >= 0 && k <= 8;
}

void ScalarCompiler::emitSpecLoop(Tree out, const std::string& base, const std::string& helper,
                                  const std::string& time)
{
    const SpecLoop& sl = fSpecLoops.at(out);
    Tree            clk, tm;
    int             n, r, d;
    tvec            ys;
    const bool      exits = isSigSpecOut(out, clk, tm, n, r, d, ys);
    faustassert(exits);
    const SpectralLayout lay   = spectralLayout(n, r, d);
    const std::string    block = zonePath(fZones->zoneOf(Zones::exitKey(out)));
    FamCtx               g;
    specLoopSetup(g, sl, false);
    // the commons the loop reads, kept in fields at P : the slots after P read them there
    g.commonBlock = block;
    const std::string re = famExpr(g, sl.re);
    const std::string im = famExpr(g, sl.im);
    for (const auto& kv : g.need) {
        if (!g.stateValue.count(kv.first)) {
            g.fail("a state read but never computed");
        }
    }
    if (g.failed) {
        std::cerr << "ASSERT : the loop of the bins of a spectral processing cannot be written : " << g.reason
                  << std::endl;
        faustassert(false);
    }
    // the weight of a place for the schedule, from its operations by class (unit_weights.hh)
    UnitWeights::PlaceOps      ops;
    std::map<std::string, int> calls;  // the functions called -> the number of calls
    ops.access = 2 + int(sl.bins.size()) + int(g.usedParams.size() + g.constants.size());
    for (const auto& kv : g.need) {
        ops.access += 2 * kv.second;
    }
    for (Tree t : sl.plan.priv) {
        if (!isList(t) && t->getType() != nullptr && getCertifiedSigType(t)->variability() == kKonst) {
            continue;  // computed when the sampling rate is known
        }
        int    op, ne = 0;
        double base2 = 0;
        Tree   x, y, ff, largs;
        tvec   V;
        if (isSigBinOp(t, &op, x, y) && (op == kDiv || op == kRem)) {
            if (op == kRem && getCertifiedSigType(t)->nature() == kReal) {
                calls["fmod"]++;
            } else {
                ops.div++;
            }
        } else if (xtended* f = (xtended*)getUserData(t)) {
            const std::string name = f->name();
            if (g.inlined.count(t)) {
                ops.arith += kInlineCallOperations;
            } else if (name == "sqrt") {
                ops.sqrt++;
            } else if (name == "min" || name == "max" || name == "abs") {
                ops.arith++;
            } else if (name == "pow" && smallPower(t->branch(1), ne)) {
                ops.arith += std::max(1, ne - 1);  // x^k, k from 0 to 8 : products (powprim.hh)
            } else if (name == "pow" && (isSigInt(t->branch(0), &ne) || isSigReal(t->branch(0), &base2)) &&
                       (ne == 2 || base2 == 2.0)) {
                calls["exp"]++;  // 2^x : exp2 (powprim.hh), at the weight of exp
            } else {
                calls[name]++;
            }
        } else if (isSigFFun(t, ff, largs)) {
            calls[ffname(ff)]++;
        } else if (isSigFIR(t, V) || isSigIIR(t, V)) {
            ops.arith += 2 * int(V.size());
        } else if (isIrmNode(t)) {
            ops.arith += 3;
        } else {
            ops.arith++;
        }
    }
    std::ostringstream names;
    for (const auto& f : calls) {
        ops.calls += f.second * UnitWeights::function(f.first);
        names << (names.tellp() > 0 ? "," : "") << f.first << ":" << f.second;
    }
    const int weight = UnitWeights::place(ops);
    fSpecHelpers[clk].loopWeight += weight;
    // the states : arrays of N/2 + 1 cells, the cell c the bin at the place c
    std::ostringstream shifts;
    for (const auto& kv : g.need) {
        for (int k = 1; k <= kv.second; k++) {
            const auto it = g.stateType.find(kv.first);
            fClass->addDeclCode(
                subst("$0 \t$1_$2[$3];", it == g.stateType.end() ? g.ty : it->second, kv.first, T(k), T(g.P)));
            fClass->addClearCode(subst("for (int c = 0; c < $1; c++) { $0_$2[c] = 0; }", kv.first, T(g.P), T(k)));
        }
        for (int k = kv.second; k >= 2; k--) {
            shifts << subst(" $0_$1[c] = $0_$2[c];", kv.first, T(k), T(k - 1));
        }
        shifts << subst(" $0_1[c] = $1;", kv.first, g.stateValue[kv.first]);
    }
    std::string bodyCode;
    for (const std::string& l : g.body) {
        bodyCode += " " + l;
    }
    // the loop, a method of the class : the places of the slot (the table helperPlaces) of the
    // frames iSpecI and iSpecO. The buffers of the frames are read and written through pointers
    // that alias nothing else : two arrays of the object at offsets known at run time only, the
    // C++ compiler would otherwise keep the loop scalar
    const std::string  fn = subst("$0Loop$1", helper, T(sl.id));
    const std::string  on = subst("i$0Loop$1On", helper, T(sl.id));
    std::ostringstream f;
    f << "// a place weighs " << weight << " : " << ops.access << " accesses, " << ops.arith << " operations, " << ops.div
      << " divisions, " << ops.sqrt << " square roots, calls " << (calls.empty() ? "-" : names.str()) << "\n";
    f << "void " << fn << "(int slot, int iSpecI, int iSpecO) {\n";
    for (int k : g.usedParams) {
        f << "\t" << famParam(g, k).substr(1) << "\n";
    }
    f << "\tconst int* t = " << helper << "Places();\n";
    std::set<std::string> frames;
    for (Tree b : sl.bins) {
        Tree       bclk, bt, x;
        int        bn, br, bd, k;
        const bool isBin = isSigSpecBin(b, bclk, bt, x, bn, br, bd, k);
        faustassert(isBin);
        frames.insert(generateSpecIn(Zones::specInKey(b)) + ((k & 1) ? "I" : "R"));
    }
    for (const std::string& fr : frames) {
        f << "\tconst " << g.ty << "* __restrict p" << fr << " = &" << fr << "[iSpecI];\n";
    }
    for (const char* part : {"R", "I"}) {
        f << "\t" << g.ty << "* __restrict p" << base << part << " = &" << base << part << "[iSpecO];\n";
    }
    f << "\tfor (int e = t[1 + slot]; e < t[2 + slot]; e++) {\n";
    f << "\t\tconst int lo = t[t[0] + 2 + 2 * e], hi = t[t[0] + 3 + 2 * e];\n";
    f << subst("\t\tfor (int c = lo; c < hi; c++) {$0 p$1R[c] = $2; p$1I[c] = $3;$4 }\n", bodyCode, base, re, im,
               shifts.str());
    if (!sl.loop.apart.empty()) {
        // the bins of another form, computed at P, take their places when the loop has passed there
        const std::string kept = subst("fFam$0Apart", T(g.id));
        const int         size = int(sl.loop.apart.size());
        std::string       places;
        fClass->addDeclCode(subst("$0 \t$1[$2];", g.ty, kept, T(2 * size)));
        for (int k = 0; k < size; k++) {
            const auto [place, bin] = sl.loop.apart[k];
            const std::string xr = CS(ys[2 * bin]);
            const std::string xi = CS(ys[2 * bin + 1]);
            places += (k > 0 ? ", " : "") + T(place);
            fClass->addExecCode(Statement(block, subst("$0[$1] = $2;", kept, T(2 * k), xr)));
            fClass->addExecCode(Statement(block, subst("$0[$1] = $2;", kept, T(2 * k + 1), xi)));
        }
        f << subst("\t\tstatic const int apart[$0] = {$1};\n", T(size), places);
        f << subst("\t\tfor (int k = 0; k < $0; k++) { const int c = apart[k]; if (c >= lo && c < hi) { p$1R[c] = $2[2 * k]; "
                   "p$1I[c] = $2[2 * k + 1]; } }\n",
                   T(size), base, kept);
    }
    f << "\t}\n}";
    fClass->addDeclCode(f.str());
    fClass->addDeclCode(subst("int \t$0;", on));
    fClass->addClearCode(subst("$0 = 0;", on));
    // at P, the places of the slot 0 ; the frame has reached P, its later slots may run
    fClass->addExecCode(Statement(block, subst("$0(0, $1.inFrame($2), $1.outFrame($2));", fn, helper, time)));
    fClass->addExecCode(Statement(block, subst("$0 = 1;", on)));
    // at the ends of the grains after P, the places of the slot j of the frame that reached P j
    // grains before ; a frame runs its slots before the next one reaches P (spectralLoopSpan)
    const std::string parent = zonePath(fZones->zoneOf(out));
    fClass->addExecCode(Statement(
        parent, subst("if ($0 && (($1 & $2) == 0)) { const int j = (($1 - $3) & $4) / $5; if (j > 0 && j < $6Places()[0]) "
                      "{ $7(j, $6.inFrame($1 - j * $5), $6.outFrame($1 - j * $5)); } }",
                      std::vector<std::string>{on, time, T(lay.grain - 1), T(lay.dp), T(lay.hop - 1), T(lay.grain),
                                               helper, fn})));
}
