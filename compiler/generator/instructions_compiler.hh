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

#ifndef _INSTRUCTION_COMPILER_H
#define _INSTRUCTION_COMPILER_H

#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "definitionIndex.hh"
#include "sumLayout.hh"
#include "Text.hh"
#include "code_container.hh"
#include "dcond.hh"
#include "fir_fft.hh"
#include "garbageable.hh"
#include "global.hh"
#include "instructions.hh"
#include "occurrences.hh"
#include "property.hh"
#include "selectGuards.hh"
#include "spectral_loops.hh"
#include "zones.hh"

#define _DNF_ 1

class xtendedCodegen;

class InstructionsCompiler : public virtual Garbageable {
   protected:
    CodeContainer* fContainer;

    property<ValueInst*>                          fCompileProperty;
    property<std::string>                         fVectorProperty;
    property<std::pair<std::string, std::string>> fStaticInitProperty;
    property<std::pair<std::string, std::string>> fInstanceInitProperty;
    property<std::string>                         fTableProperty;

    // generator content -> the container of its class, where its tables are declared
    std::map<Tree, CodeContainer*, treeorder> fGeneratorContainers;

    std::map<Tree, Tree, treeorder>
        fConditionProperty;  // used with the new X,Y:enable --> sigControl(X*Y,Y>0) primitive

    Tree       fSharingKey;
    OccMarkup* fOccMarkup;

    // the temporaries read in one branch of a select2 with a slow selector (selectGuards.hh)
    std::unordered_map<Tree, SelectGuard> fSelectGuards;

    // Decoupled line writes (see generateDelayAccess) : projections of the
    // recursive groups being generated whose store is not emitted yet, and
    // the delayed expressions whose computation waits for those stores
    std::set<Tree>    fUnstoredRecMembers;
    std::vector<Tree> fPendingDelayWrites;

    // The settled regime (-st, LE-REGIME-FIGE) : the cone of the smoothers, the computations at the
    // sample rate that depend only on slow values and on smoothers of a slow target and pole, is
    // compiled in a block of its own, run once before the loop ; the loop runs it again at every
    // sample only while a smoother moves (finishSettledRegime)
    bool                           fSettled     = false;    ///< the regime applies to this compilation
    bool                           fInCone      = false;    ///< a node of the cone is being compiled
    BlockInst*                     fConeBlock   = nullptr;  ///< the cone, run once before the loop
    BlockInst*                     fConeUpdates = nullptr;  ///< the smoothers written by their error, updated in place
    ValueInst*                     fConeMoving  = nullptr;  ///< 1 while a smoother of the cone moves
    std::unordered_map<Tree, bool> fConeMemo;
    bool                           inCone(Tree sig);
    StatementInst*                 pushConeMethod(StatementInst* inst);
    void                           addConeTest(ValueInst* now, ValueInst* before, Typed::VarType type);
    void                           finishSettledRegime();

    // The clock regions (instructions_zones.cpp) : the zones of the program, nullptr without a region
    std::unique_ptr<digraph<Tree>> fZoneGraph;
    std::unique_ptr<Zones>         fZones;
    std::vector<Tree>              fZoneOrder;  ///< the nodes in the order of their execution
    /// A zone being compiled : its block, what ends an instant of its clock, and what executes it, a
    /// test, a number of turns, or a number among the circuits of a selection, whose cases it holds
    struct ZoneBlock {
        Tree                                    fZone;
        BlockInst*                              fCode;
        BlockInst*                              fPost;
        std::string                             fTest;   ///< the variable of the test, or of the selector
        int                                     fTurns;
        int                                     fCase;
        std::vector<std::pair<int, BlockInst*>> fCases;
    };
    std::vector<ZoneBlock>                 fZoneBlocks;  ///< from the outermost to the innermost
    Tree                                   fEmitZone;    ///< the zone of the signal that is compiled
    std::map<Tree, std::string, treeorder> fZoneIotas;
    std::map<Tree, std::string, treeorder> fExitNames;
    /// The compilation of a computation of a zone, until the end of the scope
    struct ZoneScope {
        InstructionsCompiler* fComp;
        Tree                  fFormer;
        ZoneScope(InstructionsCompiler* comp, Tree zone) : fComp(comp), fFormer(comp->fEmitZone)
        {
            fComp->fEmitZone = zone;
        }
        ~ZoneScope() { fComp->fEmitZone = fFormer; }
    };
    // convolve (instructions_convolve.cpp)
    struct ConvolveKind;
    struct ConvolveGroup;
    struct ConvolveWork;
    struct ConvolveZone {
        std::string fName;
        int         fN;
        int         fM;
        double      fRatio;  ///< its rate, as a factor of the rate of the host
    };
    std::map<Tree, ConvolveZone, treeorder>                        fConvolveZones;   ///< by path
    std::map<int, std::shared_ptr<ConvolveKind>>                   fConvolveKinds;   ///< by length
    std::vector<std::pair<Tree, std::shared_ptr<ConvolveGroup>>>   fConvolveGroups;  ///< with their clocks
    std::set<int>                                                  fFFTSizes;        ///< the tables declared

    FirFFT              fftOfSize(int M);
    const ConvolveKind& convolveKind(int m);
    int64_t             convolveDataBytes(int n, int m);
    std::string         generateConvolveZone(Tree sig, Tree path, int n, int m);
    BlockInst*          generateConvolvePreparation(int n, int m);
    ConvolveGroup&      convolveGroup(const std::string& zone, int n, int m);
    ValueInst*          realValue(Tree sig);
    ValueInst*          generateConvolve(Tree sig);
    virtual void        finishConvolves();
    FirArray            constantTable(const std::string& name, const std::vector<int>& values);

    // spectral (instructions_spectral.cpp)
    struct Spectral;
    struct SpectralWork;
    std::map<Tree, std::shared_ptr<Spectral>, treeorder> fSpectrals;  ///< by clock
    std::set<std::pair<int, int>>                        fWindows;    ///< the tables declared, (N, R)

    /// The code of the bin of a loop (spectral_loops.hh), while it is compiled : it is collected, to be
    /// written once for all the bins
    struct SpectralBin;
    enum BinPart { kBinCode, kBinPost, kBinState, kBinClear };
    SpectralBin*                fBinCode = nullptr;
    std::map<Tree, SpectralLoop, treeorder> fSpectralLoops;    ///< by output
    std::unordered_set<Tree>    fSpectralMembers;  ///< the nodes that the loops compute

    StatementInst* pushBinMethod(BinPart part, StatementInst* inst);
    void           planSpectralLoops(Tree L);
    void           generateSpectralLoop(const SpectralLoop& loop, Spectral& sp);
    struct BinScope;
    FirArray       binNumbers(Tree param, const std::vector<Tree>& values);
    std::map<Tree, FirArray, treeorder> binConstants(const SpectralLoop& loop,
                                                     const std::map<Tree, FirArray, treeorder>& numbers);
    bool           spectralSpread(const Spectral& sp) const;

    void         findSpectrals(const std::vector<Tree>& order);
    FirArray     spectralWindows(int N, int R);
    void         spectralFrames(Spectral& sp, Tree time);
    void         generateSpecIn(Tree key);
    ValueInst*   generateSpecBin(Tree sig);
    std::string  generateSpecHoldKey(Tree key);
    void         generateSpecExit(Tree out);
    ValueInst*   generateSpecOut(Tree sig);
    void         finishSpectrals();

    // what the code reads of the architecture
    virtual ValueInst* convolveCoefficient(ValueInst* i);
    virtual FirArray   convolveBlock(int n, int m);  ///< where prepare writes, for N channels of M coefficients
    virtual ValueInst* convolveCount(const std::string& zone);
    virtual ValueInst* convolveCurrent(const std::string& zone);
    virtual FirArray   convolveData(FirBlock& c, const std::string& zone);

    void           buildZones(Tree L);
    void           compileZones();
    void           compileZoneNode(Tree node);
    void           enterZone(Tree zone);
    void           openZone(Tree zone);
    void           closeZone();
    std::string    zoneTest(const std::string& prefix, ValueInst* value);
    StatementInst* pushZoneMethod(StatementInst* inst, bool post);
    std::string    iotaName();
    std::string    reserveLine(Tree exp);
    ValueInst*     zoneValue(Tree sig, Tree as);
    std::string    zoneVariable(Tree sig, const std::string& prefix);
    std::string    zoneArray(Tree sig, const std::string& prefix, int size);
    std::string    generateExit(Tree up);
    std::string    generateEntry(Tree key);
    std::string    oneOfName(Tree sig);
    ValueInst*     generateZoneProj(Tree sig, Tree group, int i);
    ValueInst*     generateZoneSignal(Tree sig);

    // Ensure IOTA base fixed delays are computed once
    std::map<int, std::string> fIOTATable;

    // Several 'IOTA' variables may be needed when subcontainers are inlined in the main module
    std::string fCurrentIOTA;

    UITree       fUITree;
    Description* fDescription;

    /*
     -dlt <N> : threshold between 'mask' and 'select' based ring-buffer delay line model.
     'mask' delay-lines use the next power-of-two value size and a mask (faster but use more memory)
     'select' delay-line use N+1 and use select to wrap the read/write indexes (use less memory but
     slower)
    */

    void getTypedNames(::Type t, const std::string& prefix, Typed::VarType& ctype,
                       std::string& vname);
    void getTypedNames(::Type t, const std::string& prefix, BasicTyped*& ctype, std::string& vname);

    bool      getCompiledExpression(Tree sig, ValueType& cexp);
    ValueType setCompiledExpression(Tree sig, const ValueType& cexp);

    bool getVectorNameProperty(Tree sig, std::string& vecname);
    void setVectorNameProperty(Tree sig, const std::string& vecname);

    bool getTableNameProperty(Tree sig, std::string& vecname);
    void setTableNameProperty(Tree sig, const std::string& vecname);

    // Redefined by RustInstructionsCompiler
    virtual StatementInst* generateInitArray(const std::string& vname, BasicTyped* ctype,
                                             int delay);
    virtual StatementInst* generateCopyArray(const std::string& vname, int index_from,
                                             int index_to);
    virtual StatementInst* generateCopyArray(const std::string& vname_to,
                                             const std::string& vname_from, int size);

    // Redefined in InterpreterInstructionsCompiler
    virtual StatementInst* generateShiftArray(const std::string& vname, int delay);

    virtual ValueInst* generateButtonAux(Tree sig, Tree path, const std::string& name);
    virtual ValueInst* generateSliderAux(Tree sig, Tree path, Tree cur, const std::string& name);
    virtual ValueInst* generateBargraphAux(Tree sig, Tree path, ValueInst* exp,
                                           const std::string& name);
    virtual ValueInst* generateSelect2Aux(Tree sig, Tree s1, Tree s2, ValueInst* cond,
                                          ValueInst* v1, ValueInst* v2);

    // Wrapper functions to access code container
    StatementInst* pushInitMethod(StatementInst* inst) { return fContainer->pushInitMethod(inst); }
    StatementInst* pushResetUIInstructions(StatementInst* inst)
    {
        return fContainer->pushResetUIInstructions(inst);
    }
    StatementInst* pushClearMethod(StatementInst* inst)
    {
        return fBinCode ? pushBinMethod(kBinClear, inst) : fContainer->pushClearMethod(inst);
    }
    StatementInst* pushPostInitMethod(StatementInst* inst)
    {
        return fContainer->pushPostInitMethod(inst);
    }
    StatementInst* pushPreInitMethod(StatementInst* inst)
    {
        return fContainer->pushPreInitMethod(inst);
    }
    StatementInst* pushAllocateMethod(StatementInst* inst)
    {
        return fContainer->pushAllocateMethod(inst);
    }
    StatementInst* pushDestroyMethod(StatementInst* inst)
    {
        return fContainer->pushDestroyMethod(inst);
    }
    // The static part belongs to the program : a generator's compiler writes it in the top
    // container, whose classInit fills every constant table (LES-TABLES-DU-PROGRAMME)
    StatementInst* pushStaticInitMethod(StatementInst* inst)
    {
        return fContainer->getTopParentContainer()->pushStaticInitMethod(inst);
    }
    StatementInst* pushPostStaticInitMethod(StatementInst* inst)
    {
        return fContainer->getTopParentContainer()->pushPostStaticInitMethod(inst);
    }
    StatementInst* pushStaticDestroyMethod(StatementInst* inst)
    {
        return fContainer->getTopParentContainer()->pushStaticDestroyMethod(inst);
    }
    StatementInst* pushComputeBlockMethod(StatementInst* inst)
    {
        return fContainer->pushComputeBlockMethod(inst);
    }
    StatementInst* pushPostComputeBlockMethod(StatementInst* inst)
    {
        return fContainer->pushPostComputeBlockMethod(inst);
    }
    StatementInst* pushUserInterfaceMethod(StatementInst* inst)
    {
        return fContainer->pushUserInterfaceMethod(inst);
    }

    StatementInst* pushDeclare(StatementInst* inst)
    {
        return fBinCode ? pushBinMethod(kBinState, inst) : fContainer->pushDeclare(inst);
    }
    StatementInst* pushControlDeclare(StatementInst* inst)
    {
        return fContainer->pushControlDeclare(inst);
    }
    StatementInst* pushGlobalDeclare(StatementInst* inst)
    {
        return fContainer->pushGlobalDeclare(inst);
    }
    StatementInst* pushExtGlobalDeclare(StatementInst* inst)
    {
        return fContainer->pushExtGlobalDeclare(inst);
    }

    StatementInst* pushPreComputeDSPMethod(StatementInst* inst)
    {
        return fContainer->pushPreComputeDSPMethod(inst);
    }
    StatementInst* pushComputeDSPMethod(StatementInst* inst)
    {
        if (fZones) {
            return pushZoneMethod(inst, false);
        }
        return fInCone ? pushConeMethod(inst) : fContainer->pushComputeDSPMethod(inst);
    }
    StatementInst* pushPostComputeDSPMethod(StatementInst* inst)
    {
        return fZones ? pushZoneMethod(inst, true) : fContainer->pushPostComputeDSPMethod(inst);
    }

    void ensureIotaCode();

    CodeContainer* signal2Container(const std::string& name, Tree sig);

    FIRIndex getCurrentLoopIndex() { return FIRIndex(fContainer->getCurLoop()->getLoopIndex()); }

    void declareWaveform(Tree sig, std::string& vname, int& size);

    // Enable/control
    void conditionAnnotation(Tree l);
    void conditionAnnotation(Tree t, Tree nc);
    void conditionStatistics(Tree l);

    ValueInst* cnf2code(Tree cc);
    ValueInst* or2code(Tree oc);

    ValueInst* dnf2code(Tree cc);
    ValueInst* and2code(Tree oc);

    ValueInst* getConditionCode(Tree sig);
    ValueInst* guardedValue(Tree sig, BasicTyped* ctype, ValueInst* exp);

    // Casting for inputs/ousputs
    virtual ValueInst* genCastedInput(ValueInst* value);
    ValueInst*         genCastedOutput(int type, ValueInst* value);
    ValueInst*         genCastedOutput(ValueInst* value);

    virtual BasicTyped* genFloatType(::Type type);

    virtual ValueInst* CS(Tree sig);

   public:
    InstructionsCompiler(CodeContainer* container);

    virtual ~InstructionsCompiler();

    virtual void compileMultiSignal(Tree sig);
    virtual void compileSingleSignal(Tree sig);

    virtual ValueInst* generateVariableStore(Tree sig, ValueInst* inst);
    virtual ValueInst* generateCacheCode(Tree sig, ValueInst* inst);
    virtual ValueInst* forceCacheCode(Tree sig, ValueInst* inst);

    // Code generation
    virtual ValueInst* generateCode(Tree sig);

    virtual ValueInst* generateXtended(Tree sig);
    virtual ValueInst* generateDelayAccess(Tree sig, Tree arg, Tree size);
    virtual ValueInst* generateTapAccess(Tree exp, int delay);  ///< exp@delay, a tap of a FIR
    virtual ValueInst* lineRead(const std::string& vname, int mxd, int delay);  ///< a past sample of a line
    virtual ValueInst* writeIIRLine(Tree sig, ValueInst* exp, BasicTyped* ctype, const std::string& vname, int mxd);
    std::string        delayLineName(Tree exp, int mxd, const char* prefix, ValueInst*& immediate);
    void               flushPendingDelayWrites();
    ValueInst*         generateIRM(Tree sig, Tree x, Tree p, IrmForm form);
    ValueInst*         generateIRMError(Tree sig, Tree x, Tree p);
    ValueInst*         generateMemoCall(Tree sig, xtendedCodegen* p, Values& args, std::vector<::Type>& types);

    ValueInst*         generateBpf(Tree sig);
    ValueInst*         generateBpfTable(Tree sig, Tree x, const struct BpfTable& tb);
    bool               reachesUnstoredRecMember(Tree t);
    std::vector<int> instantaneousMemberOrder(Tree sig, Tree le, const std::vector<bool>& used);
    virtual ValueInst* generatePrefix(Tree sig, Tree x, Tree e);
    virtual ValueInst* generateBinOp(Tree sig, int opcode, Tree arg1, Tree arg2);
    DefinitionIndex    fDefinitions;  // the subterms of compound definitions the program holds
    virtual ValueInst* generateNeg(Tree sig, Tree x);
    virtual ValueInst* compoundOperand(Tree x);
    ValueInst*         compoundSlowStore(int variability, ValueInst* exp, bool isInt = false);
    ValueInst*         generateSum(Tree sig, const tvec& subs);
    ValueInst*         generateProd(Tree sig, const tvec& factors);
    ValueInst*         generateFIR(Tree sig, const tvec& fir);
    ValueInst*         generateIIR(Tree sig, const tvec& iir);
    bool               fusableFirInput(Tree fir);
    std::set<Tree>     fStoredFirs;  ///< the FIR filters compiled into a variable or a line
    ValueInst*         operandAtRate(Tree x);
    virtual ValueInst* generateRemainder(Tree sig, Tree x, xtended* round);
    virtual ValueInst* generateTpt(Tree sig, Tree x);
    virtual ValueInst* generatePhase(Tree sig, Tree x, Tree p, bool byInverse);
    virtual ValueInst* generateMix(Tree sig, Tree c, Tree a, Tree b, MixForm form);

    virtual ValueInst* generateFFun(Tree sig, Tree ff, Tree largs);
    virtual ValueInst* generateWaveform(Tree sig);

    virtual ValueInst* generateInput(Tree sig, int idx);

    virtual ValueInst* generateTable(Tree sig, Tree tsize, Tree content);
    virtual ValueInst* generateStaticTable(Tree sig, Tree tsize, Tree content);
    virtual ValueInst* generateWRTbl(Tree sig, Tree size, Tree gen, Tree wi, Tree ws);
    virtual ValueInst* generateRDTbl(Tree sig, Tree tbl, Tree ri);
    virtual ValueInst* generateSigGen(Tree sig, Tree content);
    virtual ValueInst* generateStaticSigGen(Tree sig, Tree content);

    virtual ValueInst* generateSelect2(Tree sig, Tree sel, Tree s1, Tree s2);

    virtual ValueInst* generateRecProj(Tree sig, Tree exp, int i);
    virtual ValueInst* generateRec(Tree sig, Tree var, Tree le, int index = -1);

    virtual ValueInst* generateIntCast(Tree sig, Tree x);
    virtual ValueInst* generateBitCast(Tree sig, Tree x);
    virtual ValueInst* generateFloatCast(Tree sig, Tree x);

    virtual ValueInst* generateButton(Tree sig, Tree label);
    virtual ValueInst* generateCheckbox(Tree sig, Tree label);
    virtual ValueInst* generateVSlider(Tree sig, Tree label, Tree cur);
    virtual ValueInst* generateHSlider(Tree sig, Tree label, Tree cur);
    virtual ValueInst* generateNumEntry(Tree sig, Tree label, Tree cur);

    virtual ValueInst* generateVBargraph(Tree sig, Tree label, ValueInst* exp);
    virtual ValueInst* generateHBargraph(Tree sig, Tree label, ValueInst* exp);

    virtual ValueInst* generateSoundfile(Tree sig, Tree label);
    virtual ValueInst* generateSoundfileLength(Tree sig, ValueInst* sf, ValueInst* part);
    virtual ValueInst* generateSoundfileRate(Tree sig, ValueInst* sf, ValueInst* part);
    virtual ValueInst* generateSoundfileBuffer(Tree sig, ValueInst* sf, ValueInst* x, ValueInst* y,
                                               ValueInst* z);

    virtual ValueInst* generateAttach(Tree sig, Tree x, Tree y);

    virtual ValueInst* generateIntNumber(Tree sig, int num);
    virtual ValueInst* generateInt64Number(Tree sig, int64_t num);
    virtual ValueInst* generateRealNumber(Tree sig, double num);
    virtual ValueInst* generateFConst(Tree sig, Tree type, const std::string& file,
                                      const std::string& name);
    virtual ValueInst* generateFVar(Tree sig, Tree type, const std::string& file,
                                    const std::string& name);

    virtual ValueInst* generateDelayVec(Tree sig, ValueInst* exp, BasicTyped* ctype,
                                        const std::string& vname, int mxd);
    virtual ValueInst* generateDelayLine(ValueInst* exp, BasicTyped* ctype,
                                         const std::string& vname, int mxd,
                                         Address::AccessType& access, ValueInst* ccs);

    virtual ValueInst* generateControl(Tree sig, Tree x, Tree y);

    // UI hierachy description
    void generateUserInterfaceTree(Tree t, bool root = false);
    void generateUserInterfaceElements(Tree elements);
    void generateWidgetCode(Tree fulllabel, Tree varname, Tree sig);

    void generateMacroInterfaceTree(const std::string& pathname, Tree t);
    void generateMacroInterfaceElements(const std::string& pathname, Tree elements);
    void generateWidgetMacro(const std::string& pathname, Tree fulllabel, Tree varname, Tree sig);

    void         setDescription(Description* descr) { fDescription = descr; }
    Description* getDescription() { return fDescription; }

    Tree prepare(Tree LS);
    Tree prepare2(Tree L0);
};

// =========================================
// Special version for -fx mode compilation
// =========================================

class InstructionsFXCompiler : public InstructionsCompiler {
   protected:
    ValueInst*          castFX(Tree sig, ValueInst* value);
    virtual BasicTyped* genFloatType(::Type type) override;
    virtual ValueInst*  genCastedInput(ValueInst* value) override;

   public:
    InstructionsFXCompiler(CodeContainer* container) : InstructionsCompiler(container) {}

    ValueInst* generateCacheCode(Tree sig, ValueInst* inst) override;
    ValueInst* generateRealNumber(Tree sig, double num) override;
    ValueInst* generateRec(Tree sig, Tree var, Tree le, int index) override;

    /*
    ValueInst* generateXtended(Tree sig) override;

    ValueInst* generateWaveform(Tree sig) override;
    ValueInst* generateInput(Tree sig, int input) override;
    ValueInst* generateDelay(Tree sig, Tree x, Tree y) override;
    ValueInst* generatePrefix(Tree sig, Tree x, Tree y) override;

    ValueInst* generateBinOp(Tree sig, int op, Tree x, Tree y) override;

    ValueInst* generateFFun(Tree sig, Tree ff, Tree largs) override;
    ValueInst* generateFConst(Tree sig, Tree type, const std::string& file, const std::string& name)
    override; ValueInst* generateFVar(Tree sig, Tree type, const std::string& file, const
    std::string& name) override;

    ValueInst* generateTable(Tree sig, Tree x, Tree y) override;
    ValueInst* generateRDTbl(Tree sig, Tree x, Tree y) override;
    ValueInst* generateSigGen(Tree sig, Tree x) override;
    */
    ValueInst* generateSelect2(Tree sig, Tree sel, Tree x, Tree y) override;

    /*
    ValueInst* generateRecProj(Tree sig, Tree x, int proj) override;
    ValueInst* generateFloatCast(Tree sig, Tree x) override;
    ValueInst* generateButtonAux(Tree sig, Tree path, const std::string& name) override;
    ValueInst* generateSliderAux(Tree sig, Tree path, Tree cur, const std::string& name) override;
    ValueInst* generateBargraphAux(Tree sig, Tree path, ValueInst* exp, const std::string& name)
    override; ValueInst* generateAttach(Tree sig, Tree x, Tree y) override;
    */
};

#endif
