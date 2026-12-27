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


/**
 * The clock regions (ondemand, upsampling, downsampling, interleaved, oneof) in the FIR.
 *
 * The class Zones says in which zone each signal is computed, and in which order (zones.hh). A
 * zone is a set of computations that the code executes in one piece, at each instant of a
 * clock : here it is a block of the FIR, the body of an 'if', of a loop or of a case. The
 * blocks of the zones being compiled are kept in a stack, from the outermost to the innermost ;
 * the body of the loop over the samples, the zone of the clock of the samples, is the one of the
 * container.
 *
 * A statement goes in the block of the zone of the signal that is compiled, not in the last one
 * opened : a computation of the outside, first asked for in a region, goes in the block that
 * contains the region, before it, since a block is added to its parent when it is closed.
 *
 * The state of a clock is advanced at the end of its block : the shift of its delay lines, and
 * the count of its instants, that indexes its ring buffers.
 */

#include "Text.hh"
#include "exception.hh"
#include "fir_to_fir.hh"
#include "global.hh"
#include "instructions_compiler.hh"
#include "ppsig.hh"
#include "sigDependenciesGraph.hh"
#include "sigclock.hh"
#include "signals.hh"
#include "sigtyperules.hh"

using namespace std;

// (out of the header, where Zones is only declared)
InstructionsCompiler::~InstructionsCompiler()
{
}

void InstructionsCompiler::buildZones(Tree L)
{
    fZones.reset();
    fZoneGraph.reset();
    if (!hasClockRegion(L)) {
        return;
    }
    checkViews(L, "in the code generation");  // a view lost by a pass is a defect of the compiler
    auto graph = make_unique<digraph<Tree>>(immediateGraph(L));
    auto zones = make_unique<Zones>(L, *graph);
    if (zones->hasRegions()) {
        fZoneGraph = std::move(graph);
        fZones     = std::move(zones);
        planSpectralLoops(L);
    }
}

/// The computations of a program with clock regions, in the order of the zones. The values are kept
/// in their variables, or are expressions that their only reader takes.
void InstructionsCompiler::compileZones()
{
    fZoneOrder = fZones->order();
    findSpectrals(fZoneOrder);
    for (Tree node : fZoneOrder) {
        if (fSpectralMembers.count(node)) {
            continue;  // computed by the loop over the bins (generateSpectralLoop)
        }
        enterZone(fZones->zoneOf(node));
        compileZoneNode(node);
    }
    enterZone(gGlobal->nil);  // every block is closed
}

void InstructionsCompiler::compileZoneNode(Tree node)
{
    Tree      sig, clk, phase, x;
    int       i;
    ZoneScope scope(this, fZones->zoneOf(node));
    if (Zones::isExitKey(node, sig)) {
        isSigSpecOut(sig) ? generateSpecExit(sig) : (void)generateExit(sig);
    } else if (Zones::isCaseKey(node, sig, i)) {
        ValueInst* value = zoneValue(sig->branch(2 + 2 * i), sig);
        pushComputeDSPMethod(IB::genStoreStructVar(oneOfName(sig), value));
    } else if (Zones::isEntryKey(node, clk, phase, x)) {
        generateEntry(node);
    } else if (int n, r, d; Zones::isSpecInKey(node, clk, phase, x, n, r, d)) {
        generateSpecIn(node);
    } else if (Zones::isSpecHoldKey(node, sig)) {
        generateSpecHoldKey(node);
    } else if (Zones::isCopyKey(node, sig)) {
        // an operation computed in several circuits of a selection : its code in this one, the
        // code of another one is out of reach
        fZones->enterCopy(node);
        fCompileProperty.clear(sig);
        CS(sig);
    } else {
        CS(node);
    }
}

/********************************************************************
******************************* BLOCKS *******************************
********************************************************************/

/// A statement of the zone that is compiled
StatementInst* InstructionsCompiler::pushZoneMethod(StatementInst* inst, bool post)
{
    if (fBinCode) {
        return pushBinMethod(post ? kBinPost : kBinCode, inst);
    }
    if (isNil(fEmitZone)) {
        return post ? fContainer->pushPostComputeDSPMethod(inst) : fContainer->pushComputeDSPMethod(inst);
    }
    for (ZoneBlock& block : fZoneBlocks) {
        if (block.fZone == fEmitZone) {
            (post ? block.fPost : block.fCode)->pushBackInst(inst);
            return inst;
        }
    }
    throw faustexception("INTERNAL ERROR : a computation of a clock region is out of its block\n");
}

/// The compilation goes on in a zone : the blocks that it leaves are closed, then those that hold it
/// are opened, from the outermost
void InstructionsCompiler::enterZone(Tree zone)
{
    vector<Tree> path;
    for (Tree z = zone; !isNil(z); z = Zones::zoneParent(z)) {
        path.insert(path.begin(), z);
    }
    size_t common = 0;
    while (common < path.size() && common < fZoneBlocks.size() && fZoneBlocks[common].fZone == path[common]) {
        common++;
    }
    while (fZoneBlocks.size() > common) {
        closeZone();
    }
    for (size_t k = common; k < path.size(); k++) {
        openZone(path[k]);
    }
}

/// The guard, the number of instants or the selector of a zone is computed in the block of its parent
void InstructionsCompiler::openZone(Tree zone)
{
    Tree      clk = Zones::zoneClock(zone);
    Tree      out = Zones::zoneParent(zone);
    ZoneBlock block;
    block.fZone = zone;
    block.fCode = IB::genBlockInst();
    block.fPost = IB::genBlockInst();
    block.fTurns = 0;
    block.fCase  = -1;
    {
        ZoneScope scope(this, out);
        int       n;
        if (Zones::isChoice(clk)) {
            block.fTest = zoneTest("iChoice", CS(Zones::choiceSelector(clk)));
        } else if (!isNil(out) && Zones::isChoice(Zones::zoneClock(out))) {
            block.fCase = Zones::choiceCase(Zones::zoneClock(out), clk);
        } else if (isSigInt(clkCadence(clk), &n) && n >= 2) {
            block.fTurns = n;
        } else {
            Tree       cadence = clkCadence(clk);
            ValueInst* demand  = CS(cadence);
            ValueInst* zero    = IB::genTypedZero(
                IB::genBasicTyped(convert2FIRType(getCertifiedSigType(cadence)->nature())));
            block.fTest = zoneTest("iGuard", IB::genNotEqual(demand, zero));
        }
    }
    fZoneBlocks.push_back(block);
}

/// The test of a zone, in a variable of the block of its parent : a computation of the zone may
/// change what it was computed from
string InstructionsCompiler::zoneTest(const string& prefix, ValueInst* value)
{
    const string name = gGlobal->getFreshID(prefix);
    pushComputeDSPMethod(IB::genDecStackVar(name, IB::genInt32Typed(), value));
    return name;
}

/// The block of a zone is complete, with what ends an instant of its clock : it becomes a statement
/// of the block that contains it
void InstructionsCompiler::closeZone()
{
    ZoneBlock block = fZoneBlocks.back();
    fZoneBlocks.pop_back();
    block.fCode->merge(block.fPost);
    if (block.fCase >= 0) {
        fZoneBlocks.back().fCases.push_back({block.fCase, block.fCode});  // the parent is the choice
        return;
    }
    Tree      clk = Zones::zoneClock(block.fZone);
    ZoneScope scope(this, Zones::zoneParent(block.fZone));
    if (Zones::isChoice(clk)) {
        // one test for each circuit that computes something, the last one without a test when the
        // circuits are all there
        const bool     complete = block.fCases.size() == Zones::choiceClocks(clk).size();
        StatementInst* chain    = nullptr;
        for (auto c = block.fCases.rbegin(); c != block.fCases.rend(); ++c) {
            if (chain == nullptr && complete) {
                chain = c->second;
                continue;
            }
            ValueInst* test = IB::genEqual(IB::genLoadStackVar(block.fTest), IB::genInt32NumInst(c->first));
            BlockInst* other = IB::genBlockInst();
            if (chain != nullptr) {
                if (BlockInst* last = dynamic_cast<BlockInst*>(chain)) {
                    other = last;
                } else {
                    other->pushBackInst(chain);
                }
            }
            chain = IB::genIfInst(test, c->second, other);
        }
        if (chain != nullptr) {
            pushComputeDSPMethod(chain);
        }
    } else if (block.fTurns > 0) {
        ForLoopInst* loop = IB::genForLoopInst(gGlobal->getFreshID("j"), 0, block.fTurns);
        for (StatementInst* st : block.fCode->fCode) {
            loop->pushBackInst(st);
        }
        pushComputeDSPMethod(loop);
    } else {
        pushComputeDSPMethod(IB::genIfInst(IB::genLoadStackVar(block.fTest), block.fCode));
    }
}

/********************************************************************
*************************** STATE OF A CLOCK *************************
********************************************************************/

/// The count of the instants of the clock that is compiled : it indexes its ring buffers
string InstructionsCompiler::iotaName()
{
    if (!fZones || isNil(fEmitZone)) {
        ensureIotaCode();
        return fCurrentIOTA;
    }
    auto i = fZoneIotas.find(fEmitZone);
    if (i == fZoneIotas.end()) {
        // (the bins of a loop share the count of their clock)
        SpectralBin* bin = fBinCode;
        fBinCode         = nullptr;
        const string name = gGlobal->getFreshID("IOTA");
        pushDeclare(IB::genDecStructVar(name, IB::genInt32Typed()));
        pushClearMethod(IB::genStoreStructVar(name, IB::genInt32NumInst(0)));
        FIRIndex value = FIRIndex(IB::genLoadStructVar(name)) + 1;
        pushPostComputeDSPMethod(IB::genStoreStructVar(name, value));
        i = fZoneIotas.insert({fEmitZone, name}).first;
        fBinCode = bin;
    }
    return i->second;
}

/// The name of the delay line of a signal, that is compiled at its place in the order
string InstructionsCompiler::reserveLine(Tree exp)
{
    string vname;
    if (!getVectorNameProperty(exp, vname)) {
        BasicTyped* ctype;
        getTypedNames(getCertifiedSigType(exp), "Vec", ctype, vname);
        setVectorNameProperty(exp, vname);
    }
    return vname;
}

/// A projection of a recursive group : the members of a group may be in several zones, each one is
/// compiled at its place in the order
ValueInst* InstructionsCompiler::generateZoneProj(Tree sig, Tree group, int i)
{
    Tree       var, le;
    const bool rec = isRec(group, var, le);
    faustassert(rec);
    BasicTyped* ctype;
    string      vname, name;
    getTypedNames(getCertifiedSigType(sig), "Rec", ctype, name);
    if (!getVectorNameProperty(sig, vname)) {
        vname = name;
        setVectorNameProperty(sig, vname);
    }
    const int           mxd   = fOccMarkup->retrieve(sig)->getMaxDelay();
    ValueInst*          value = CS(nth(le, i));
    Address::AccessType access;
    generateDelayLine(value, ctype, vname, mxd, access, IB::genNullValueInst());
    // the readers of the instant take the value that was stored
    return (mxd == 0) ? static_cast<ValueInst*>(IB::genLoadStackVar(vname)) : lineRead(vname, mxd, 0);
}

/********************************************************************
************************** ENTRIES AND EXITS *************************
********************************************************************/

/// The value of a signal that is kept as a value of the signal 'as' : an integer kept with the real
/// numbers of the other circuits, or of the other places of a frame, becomes a real number
ValueInst* InstructionsCompiler::zoneValue(Tree sig, Tree as)
{
    ValueInst* value = CS(sig);
    return (getCertifiedSigType(sig)->nature() == kInt && getCertifiedSigType(as)->nature() == kReal)
               ? IB::genCastRealInst(value)
               : value;
}

/// A variable of the object, 0 at the start
string InstructionsCompiler::zoneVariable(Tree sig, const string& prefix)
{
    BasicTyped* ctype;
    string      vname;
    getTypedNames(getCertifiedSigType(sig), prefix, ctype, vname);
    pushDeclare(IB::genDecStructVar(vname, ctype));
    pushClearMethod(IB::genStoreStructVar(vname, IB::genTypedZero(ctype)));
    return vname;
}

/// An array of the object, 0 at the start
string InstructionsCompiler::zoneArray(Tree sig, const string& prefix, int size)
{
    BasicTyped* ctype;
    string      vname;
    getTypedNames(getCertifiedSigType(sig), prefix, ctype, vname);
    pushClearMethod(generateInitArray(vname, ctype, size));  // (declares it too)
    return vname;
}

/**
 * The exit of a region : a variable that keeps the last value computed by the region, 0 as long as
 * it has computed nothing. The exit of an interleaved circuit is an array, the results of a frame,
 * written once per frame.
 */
string InstructionsCompiler::generateExit(Tree up)
{
    auto v = fExitNames.find(up);
    if (v != fExitNames.end()) {
        return v->second;
    }
    ZoneScope scope(this, fZones->zoneOf(Zones::exitKey(up)));
    Tree      clk, phase, y;
    if (tvec ys; isSigBraid(up, clk, phase, ys)) {
        const string vname = zoneArray(up, "Frame", int(ys.size()));
        fExitNames[up]     = vname;
        for (size_t j = 0; j < ys.size(); j++) {
            ValueInst* value = zoneValue(ys[j], up);
            pushComputeDSPMethod(IB::genStoreArrayStructVar(vname, IB::genInt32NumInst(int(j)), value));
        }
        return vname;
    }
    const bool exits = isSigUp(up, clk, y);
    faustassert(exits);
    const string vname = zoneVariable(up, "Up");
    fExitNames[up]     = vname;
    ValueInst* value   = CS(y);
    pushComputeDSPMethod(IB::genStoreStructVar(vname, value));
    return vname;
}

/// The samples of a frame of an input of an interleaved circuit : one is written at each instant of
/// the parent of the frames, at the cell that the phase names
string InstructionsCompiler::generateEntry(Tree key)
{
    auto v = fExitNames.find(key);
    if (v != fExitNames.end()) {
        return v->second;
    }
    ZoneScope  scope(this, fZones->zoneOf(key));
    Tree       clk, phase, x;
    const bool entry = Zones::isEntryKey(key, clk, phase, x);
    faustassert(entry);
    const string vname = zoneArray(x, "InFrame", Zones::entrySize(key));
    fExitNames[key]    = vname;
    ValueInst* value   = CS(x);
    ValueInst* index   = CS(phase);
    pushComputeDSPMethod(IB::genStoreArrayStructVar(vname, index, value));
    return vname;
}

/// An output of a selection of circuits, assigned by the circuit that is chosen
string InstructionsCompiler::oneOfName(Tree sig)
{
    auto v = fExitNames.find(sig);
    if (v == fExitNames.end()) {
        v = fExitNames.insert({sig, zoneVariable(sig, "One")}).first;
    }
    return v->second;
}

/// The value of a node of the regions, as a signal of its own clock ; nullptr for another signal
ValueInst* InstructionsCompiler::generateZoneSignal(Tree sig)
{
    Tree clk, x, y;
    int  j, k;
    if (isSigUp(sig, clk, y)) {
        ValueInst* value = IB::genLoadStructVar(generateExit(sig));
        return (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) ? generateCacheCode(sig, value) : value;
    }
    if (isSigSpecBin(sig)) {
        return generateSpecBin(sig);
    }
    if (isSigSpecHold(sig)) {
        return generateCacheCode(sig, IB::genLoadStructVar(generateSpecHoldKey(Zones::specHoldKey(sig))));
    }
    if (isSigSpecOut(sig)) {
        return generateSpecOut(sig);
    }
    if (isSigOneOf(sig)) {
        ValueInst* value = IB::genLoadStructVar(oneOfName(sig));
        return (fOccMarkup->retrieve(sig)->getMaxDelay() > 0) ? generateCacheCode(sig, value) : value;
    }
    if (Tree phase; isSigUnbraid(sig, clk, phase, x, j, k)) {
        // the sample j of a frame was written when the phase was (j + 1) mod k
        const string frame = generateEntry(Zones::entryKey(sig));
        return generateCacheCode(sig, IB::genLoadArrayStructVar(frame, IB::genInt32NumInst((j + 1) % k)));
    }
    if (Tree phase; isSigBraid(sig)) {
        tvec ys;
        isSigBraid(sig, clk, phase, ys);
        const string frame = generateExit(sig);
        ValueInst*   index = CS(phase);
        return generateCacheCode(sig, IB::genLoadArrayStructVar(frame, index));
    }
    if (isSigDelay(sig, x, y) && isZero(y) && !fZones->sameClock(x, sig)) {
        // the view of a signal from another clock : the signal itself, kept at the instants of that
        // clock in a variable, or in a line of that clock
        return forceCacheCode(sig, CS(x));
    }
    return nullptr;
}
