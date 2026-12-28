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

#ifndef _COMPILE_SCAL_
#define _COMPILE_SCAL_

#define _DNF_ 1

#include <functional>
#include <map>
#include <unordered_set>
#include <utility>

#include "DirectedGraph.hh"
#include "definitionIndex.hh"
#include "families.hh"
#include "sumLayout.hh"
#include "compile.hh"
#include "dcond.hh"
#include <memory>
#include "occurrences.hh"
#include "zones.hh"
#include "sigclockrules.hh"
#include "property.hh"
#include "selectGuards.hh"
#include "sigtyperules.hh"
#include "spectral_loops.hh"

////////////////////////////////////////////////////////////////////////
/**
 * Compile a list of FAUST signals into a scalar C++ class
 */
///////////////////////////////////////////////////////////////////////

class xtendedCodegen;

/// The helper of the class header for an Int32 operation that may leave Int32 (binOpWraps,
/// sumLayout.hh), nullptr for the other operations
const char* wrapHelper(int opcode);
/// A real constant as C++ source, in the precision of the program
std::string realLiteral(double r);

class ScalarCompiler : public Compiler {
    friend class LoopSplitEmitter;  // -ls experimental loop-split emission

   protected:
    property<std::string> fCompileProperty;
    property<std::string> fSoundfileVariableProperty;  // variable associated to a soundfile
    property<std::string> fVectorProperty;
    property<std::pair<std::string, std::string> >
        fStaticInitProperty;  // property added to solve 20101208 kjetil bug
    property<std::pair<std::string, std::string> >
        fInstanceInitProperty;  // property added to solve 20101208 kjetil bug

    std::map<Tree, Tree, treeorder>
        fConditionProperty;  // used with the new X,Y:enable --> sigControl(X*Y,Y>0) primitive

    // the temporaries read in one branch of a select2 with a slow selector (selectGuards.hh)
    std::unordered_map<Tree, SelectGuard> fSelectGuards;

    static std::map<std::string, int>  fIDCounters;
    Tree                               fSharingKey;
    std::vector<std::string> fSingleDelayScalarCandidates;  // [2]-vectors, schedule-verified demotion
    // A-priori mono election, stage 3 (readers first). The soft-edge block
    // records its promise per writer x of a delayed read : kept = every edge
    // x -> reader was added ; sacrificed = at least one was dropped to break
    // a preference cycle. The schedule positions are the FACT the election
    // asserts against (promise to elect, fact to witness).
    std::set<Tree>                 fRFKeptWriters;
    std::set<Tree>                 fRFSacrificedWriters;
    // Writers actually elected at stage 3. The election is granted ONLY
    // when the schedule places the LAST consumer of the old-value read
    // before the write (an inlined read is emitted at its consumer's
    // slot) ; otherwise the type falls back to kSingleDelay, whose
    // [2]-vector is order-robust by distinct cells. A forced capture at
    // the read's slot was tried instead and measurably costs (brassMIDI
    // +30%, flute +14% : it hoists a live range across the whole body).
    std::set<Tree>                 fRFStage3Elected;
    std::unordered_map<Tree, int>  fConsumerMaxPos;  // delayed-read node -> last consumer slot
    std::unordered_map<Tree, int>  fSchedPos;
    OccMarkup*                         fOccMarkup;
    int                                fMaxIota;
    // The zones of a program with clock regions (zones.hh), null without a region. Each
    // derived clock has a guard, a variable that is true at the instants of the clock, and
    // its own count of instants for the delay lines that are rings.
    std::unique_ptr<digraph<Tree>>     fZoneGraph;
    std::unique_ptr<Zones>             fZones;
    std::map<Tree, std::string, treeorder> fGuardNames;    // the clock of a selection -> its guard
    std::set<std::string>              fGuardsDeclared;    // the guards that are declared
    std::set<std::string>              fGuardsEmitted;     // the guards that are computed : block and guard
    std::map<Tree, std::string, treeorder> fLoopHeaders;   // the zone of a subdivision -> the header of its loop
    std::map<Tree, std::string, treeorder> fChoiceNames;   // the choice of a selection of circuits -> its selector
    std::map<Tree, int, treeorder>         fHeldSelectors; // the selectors that do not change in a block -> their numbers
    // the blocks that end the instants of the clocks they hold : the loop of a subdivision and
    // the case of a selection of circuits
    std::vector<std::string>           fOpenBlocks;        // the ones whose statements are being emitted
    std::map<std::string, size_t>      fBlockStart;        // a block -> its first statement
    std::map<std::string, std::vector<Statement>> fBlockPost;  // a block -> what ends an instant in it
    std::set<std::string>              fIotasAdvanced;     // the counts of instants that advance in their block
    bool                               fGuardEmission = false;  // the guards are computed when they are asked
    std::map<std::string, std::string> fRegionIotas;       // guard -> the count of instants of its clock
    std::map<Tree, std::string, treeorder> fExitNames;     // the exit of a region -> its variable
    struct SpecHelper {
        std::string name;  // the object of the transforms
        int         n, r, d;
        int         inputs, outputs;
        int         loopWeight = 0;  // the weight per place of the loops of the bins of P (0 : none)
    };
    std::map<Tree, SpecHelper, treeorder> fSpecHelpers;  // the clock of a spectral processing -> its transforms
    // the stages of the FFT (fft_code.hh), declared once in the class before the first spectral or convolve
    bool fFFTKernel = false;
    void declareFFTKernel();
    // convolve(label, N, M) (compile_convolve.cpp) : the element of a path, the lengths whose struct is
    // written, the cases of the method prepare
    struct ConvolveZone {
        std::string name;
        int         n, m;
        double      ratio;  // the rate of its region, as a factor of the rate of the host
    };
    std::map<Tree, ConvolveZone, treeorder> fConvolveZones;
    std::set<int>                           fConvolveKinds;
    std::map<int, size_t>                   fConvolveChannelBytes;  // m -> CBYTES, as the emitted code computes it
    std::vector<std::string>                fConvolvePrepare;
    // -fftfir (compile_convolve.cpp) : the FIRs computed by the construction
    int fFFTFirCount = 0;
    // The bins 1 .. N/2 - 1 of an output of P computed the same way : one loop over their places
    // c, the bins of the template read at the place c, the states of the bins in arrays of N/2 + 1
    // cells (planSpecLoops, emitSpecLoop in compile_fam.cpp)
    struct SpecLoop {
        FamilyPlan plan;                      ///< commons (read as they are) and priv (the template's nodes)
        Tree       re = nullptr, im = nullptr;  ///< the outputs of the template bin
        TreeSet    bins;                      ///< the bins of the template, read at the place c
        SpectralLoop loop;                    ///< the alignment of the bins (spectral_loops.hh)
        int        n  = 0;
        int        id = 0;
    };
    std::map<Tree, SpecLoop, treeorder> fSpecLoops;  // a SpecOut -> the loop of its bins
    void                                planSpecLoops(Tree L);
    void                                emitSpecLoop(Tree out, const std::string& base, const std::string& helper,
                                                     const std::string& time);
    std::map<std::string, std::string> fIotaCache;
    // The display frontier (spec SIGNAUX-ATTACHES) : bargraph stores and
    // their stateless tails evaluate ONCE PER BLOCK. fDisplayList holds
    // the harvested bargraph nodes (D) ; fDisplayStateful their stateful
    // sub-signals (S, compiled at audio rate as extra roots) ; capture
    // points map to end-of-loop capture variables read by the block-rate
    // tail.
    Tree                                   fDisplayList = nullptr;
    std::set<Tree>                         fDisplayPreserved;  // widgets of harvested cones
    std::vector<Tree>                      fDisplayStateful;
    std::vector<Tree>                      fDisplayCapturePoints;
    std::map<Tree, std::string, treeorder> fDisplayCaptures;
    // the control context (spec LE-CONTEXTE-DES-OCCURRENCES) : the nodes of
    // control usage rate and their control occurrences, compiled once per
    // block (Zone4) by the same generator, with a memo of their own
    std::map<Tree, int, treeorder>         fDisplayUses;
    std::map<Tree, std::string, treeorder> fControlCode;
    bool                                   fControlContext = false;
    Tree        harvestDisplay(Tree L);
    Tree        programRoots(Tree L2);
    Tree        rewriteProgram(Tree L2, const std::function<Tree(Tree)>& rewrite);
    void        computeDisplayFrontier(Tree L2);
    std::string controlCS(Tree sig);
    void        emitDisplayList();
    void        emitDisplayWidgets();
    // iota caches hoisted to the head of the loop body (ring-preload) :
    // only an index whose delay amount is sub-sample-rate may hoist, and
    // only a ring access through a hoisted index may preload
    std::set<std::string> fIotaHeadNames;
    // adjacent-pair collapse (spec PAIRE-ADJACENTE) : a ring read at d,
    // when the same ring is also read at d-1, carries the previous
    // iteration's d-1 value in a scalar instead of loading -- the same
    // cell, the same bits (the damp+tap pattern of every damped comb).
    struct AdjHigh {
        Tree        exp;   // the delayed writer
        int         d;     // the collapsed delay
        std::string name;  // the carried scalar
    };
    struct AdjLow {
        Tree        exp;
        int         d;
        std::string var;  // cached variable of the real read at d
    };
    // spec LE-SELECTN : side table, no tree surgery -- a certified root
    // keeps its select2 spelling (every downstream walker intact) ; only
    // conditionAnnotation (saturating atoms) and compileSignal (multiplex
    // emission) consult the table. The spine below a root is never
    // compiled from it (dead), unless shared externally (normal path).
    struct SelectNLeaf {
        Tree branch;              // leaf signal for this entry
        std::vector<Tree> atoms;  // dispatch condition, a CONJUNCTION of atoms :
                                  // V1 saturating entries carry one (sel<=0 / sel==k /
                                  // sel>=N-1) ; the V1.2 eq-chain default carries the
                                  // negations (sel!=k0, sel!=k1, ...)
    };
    struct SelectNInfo {
        Tree                     selEff;  // effective INTEGER selector (cast built in real mode)
        std::vector<SelectNLeaf> leaves;  // index order 0..N-1, repeated leaves allowed
    };
    std::map<Tree, SelectNInfo> fSelectNInfo;
    void                        computeSelectNInfo(Tree L);
    std::string                 generateSelectN(Tree sig, const SelectNInfo& info);

    bool fHasEnableControl  = false;  // program uses enable/control : the dup
                                      // inline cache stays off (dying
                                      // primitives, dcond interactions not
                                      // worth debugging -- ondemand replaces)
    bool fMainCompilePhase = false;  // true after prepare : the lazy inline
                                     // duplication must never register strings
                                     // built during prepare's condition-atom
                                     // compilation (names not yet final)
    std::map<Tree, std::set<int>, treeorder> fAdjDelaySets;
    std::vector<AdjHigh>                     fAdjHighs;
    std::vector<AdjLow>                      fAdjLows;
    void censusAdjacentReads(Tree L);
    void emitAdjacentUpdates();
    // a projection defined by w@k and read only at constant delays d >= 1 reads w@(k + d) in
    // the ring of w, without a line of its own ; censusAdjacentReads records the projections
    // read any other way (at delay 0, by a variable or conditional delay, by a FIR or an IIR)
    std::set<Tree, treeorder> fProjOtherReads;
    void                      censusProjectionReads(Tree Lx);
    bool                      foldedProjection(Tree P, Tree& w, int& k);
    // the settled regime (-st, LE-REGIME-FIGE) : the nodes of the cone are compiled with the cone
    // mode of the class (Klass::addExecCode), the updates of their smoothers apart
    bool                           fSettled = false;
    std::unordered_map<Tree, bool> fConeMemo;
    bool                           inCone(Tree sig);
    std::map<Tree, int, treeorder>                fScheduleOrder;

    // -cut (LA-COUPE-DANS-LE-SCALAIRE) : the per-sample loop of a chunk cut in two loops. Every
    // node computed at every sample has its loop (fCutPart, 0 or 1) ; a value of the first loop
    // read by the second is stored, right after it is computed, in a buffer of the chunk (fCutBuf)
    bool                                         fCutOn  = false;
    int                                          fCutCur = 0;  ///< the loop being written
    Tree                                         fCutAt  = nullptr;  ///< the node of the schedule being compiled
    std::unordered_map<Tree, int>                fCutPart;
    std::unordered_map<Tree, std::string>        fCutBuf;
    std::unordered_map<Tree, int>                fCutCompiledIn;  ///< an input : the loop of its first read
    // the nodes of the loop in the order of emission : each loop in breadth-first order on its own
    // graph, the order on which its register pressure is evaluated (empty : the schedule's order)
    std::vector<Tree>                            fCutOrder;
    bool                                         planCut(Tree Lg, const std::vector<Tree>& S, bool columns);
    // -fircol (LE-FIR-PAR-COLONNES) : the FIR computed by columns between two loops cut around it,
    // its coefficients from delay 0, its input ; the array of its outputs over a slice
    Tree                                         fColumnFir = nullptr;
    tvec                                         fColumnCoefs;
    Tree                                         fColumnX = nullptr;
    std::string                                  fColumnOut;
    bool                                         columnLineRead(Tree sig, int& d);
    void                                         generateColumnFir();
    void                                         cutConeRead(Tree sig, const std::string& buf, const std::string& code);
    void                                         cutSelect(int p);
    std::string                                  cutCS(Tree sig);
    std::string                                  CSplain(Tree sig);
    bool                                         cutAnywhere(Tree sig);

    // -fam (LES-FAMILLES-DE-LA-FORME-DE-CALCUL, compile_fam.cpp) : the sum families, each
    // emitted as one loop at its first host ; its private nodes leave the schedule
    struct FamCtx;
    struct Family {
        FamilyPlan               plan;
        int                      id         = 0;
        bool                     emitted    = false;
        bool                     dismantled = false;
        std::vector<std::string> hostExpr;  ///< per host, the variable of its lanes' sum
        std::vector<int>         fused;     ///< an automaton : the families accumulated in its loop
    };
    Tree                          fFamRoot = nullptr;  ///< every root the emitter compiles
    std::vector<Family>           fFamilies;
    std::unordered_map<Tree, int> fFamHost;   ///< host sum -> its family
    std::unordered_map<Tree, int> fFamGroup;  ///< an automaton's group -> its family
    std::unordered_set<Tree>      fFamPrivate;
    void                          planFamilies();
    void                          famScheduleEdges(digraph<Tree>& G);
    void                          checkFamilyOrder();
    void                          dismantleFamily(Family& f);
    void                          famSetup(FamCtx& g, const Family& f);
    void                          specLoopSetup(FamCtx& g, const SpecLoop& sl, bool dry);
    bool                          famWritable(const Family& f, std::string& why);
    void                          famTables(FamCtx& g);
    void                          emitFamily(Family& f);
    void                          emitAutomaton(Family& f);
    bool                          famAutoRead(Tree exp, const std::string& delayidx, std::string& out);
    std::string                   generateFamilySum(Tree sig);
    std::string                   famExpr(FamCtx& g, Tree t);
    std::string                   famHist(FamCtx& g, Tree x, int k);
    std::string famConstant(FamCtx& g, Tree t);
    std::string famParam(FamCtx& g, int k);
    bool famBinExpr(FamCtx& g, Tree t, const std::function<std::string(Tree)>& operand, std::string& e);

   public:
    ScalarCompiler(const std::string& name, const std::string& super, int numInputs, int numOutputs)
        : Compiler(name, super, numInputs, numOutputs, false),
          fSharingKey(nullptr),
          fOccMarkup(nullptr),
          fMaxIota(-1)
    {
    }

    ScalarCompiler(Klass* k) : Compiler(k), fSharingKey(nullptr), fOccMarkup(nullptr), fMaxIota(-1)
    {
    }

    virtual void compileMultiSignal(Tree lsig);
    void         compileMultiSignalAux(Tree lsig);
    virtual void compileSingleSignal(Tree lsig);

   protected:
    virtual std::string CS(Tree sig);
    virtual std::string generateCode(Tree sig);
    virtual std::string generateCacheCode(Tree sig, const std::string& exp);
    virtual std::string generateIotaCache(const std::string& exp, bool headSafe = false);
    virtual std::string forceCacheCode(Tree sig, const std::string& exp);
    virtual std::string generateVariableStore(Tree sig, const std::string& exp);

    std::string getFreshID(const std::string& prefix);

    void compilePreparedSignalList(Tree lsig);
    Tree prepare(Tree L0);
    Tree prepare2(Tree L0);

    bool        getCompiledExpression(Tree sig, std::string& name);
    std::string setCompiledExpression(Tree sig, const std::string& name);

    void        setVectorNameProperty(Tree sig, const std::string& vecname);
    bool        getVectorNameProperty(Tree sig, std::string& vecname);
    std::string ensureVectorNameProperty(const std::string altname, Tree sig);

    void        conditionAnnotation(Tree l);
    void        conditionAnnotation(Tree t, Tree nc);
    void        conditionStatistics(Tree l);
    std::string getConditionCode(Tree t);
    void        buildZones(Tree L);
    std::string zonePath(Tree zone);
    std::string zoneBlock(Tree zone, const std::string& parent);
    void        addStatePost(const std::string& ccs, const std::string& code);
    void        leaveBlocks(const std::string& path);
    void        enterZone(Tree zone);
    void        compileNode(Tree s);
    void        closeBlock(const std::string& block);
    std::string iotaName(const std::string& guard);
    std::string iotaOf(Tree line) { return iotaName(getConditionCode(line)); }
    std::string generateUp(Tree sig, Tree y);
    std::string generateExit(Tree up);
    std::string generateEntry(Tree key);
    std::string oneOfName(Tree sig);
    void        generateCase(Tree sig, int i);
    std::string generateOneOf(Tree sig);
    // true for a signal computed in a spectral processing (Zones::inSpectral)
    bool inSpectral(Tree sig) const { return fZones && fZones->inSpectral(sig); }
    std::string generateSpecHelper(Tree clk, int n, int r, int d);
    void        generateSpecTables();
    std::string generateConvolveKind(int m);
    size_t      convolveDataBytes(int n, int m) override;
    std::string generateConvolveZone(Tree sig, Tree path, int n, int m);
    std::string generateConvolve(Tree sig);
    void        generateConvolvePrepare();
    bool        fftFirChosen(Tree sig, std::vector<double>& h, int& d);
    std::string generateFFTFir(Tree sig, Tree x, const std::vector<double>& h, int d);
    std::string generateSpecIn(Tree key);
    std::string generateSpecBin(Tree sig);
    std::string generateSpecHoldKey(Tree key);
    std::string generateSpecHold(Tree sig);
    std::string generateSpecOut(Tree sig);
    void        generateSpecExit(Tree out, const std::string& base);
    std::string guardedValue(Tree sig, const std::string& exp);
    void        addLocalValue(Tree sig, const std::string& decl, const std::string& name, const std::string& value);

    // code generation
    std::string         generateXtended(Tree sig);
    virtual std::string generateDelayAccess(Tree sig, Tree arg, Tree size);
    std::string         generateDelayAccessRaw(Tree sig, Tree exp, const std::string& delayidx);
    std::string         generateDelayAccessRaw(Tree sig, Tree exp, int delay);
    std::string         generateFIR(Tree sig, const tvec& coefs);
    std::string         generateIIR(Tree sig, const tvec& coefs);
    bool                fusableFirInput(Tree fir);
    bool                firOccursOnce(Tree fir);
    std::set<Tree>      fStoredFirs;  ///< the FIR filters compiled into a variable or a line
    std::string         generateSum(Tree sig, const tvec& subs);
    std::string         generateProd(Tree sig, const tvec& factors);
    std::string         operandAtRate(Tree x);
    std::string         generatePrefix(Tree sig, Tree x, Tree e);
    std::string         generateBinOp(Tree sig, int opcode, Tree arg1, Tree arg2);
    DefinitionIndex     fDefinitions;  // the subterms of compound definitions the program holds
    std::string         generateNeg(Tree sig, Tree x);
    std::string         compoundOperand(Tree x);
    std::string         compoundSlowStore(int variability, const std::string& exp, bool isInt = false);
    std::string         generateRemainder(Tree sig, Tree x, xtended* round);
    std::string         generateTpt(Tree sig, Tree x);
    std::string         generatePhase(Tree sig, Tree x, Tree p, bool byInverse);
    std::string         generateMix(Tree sig, Tree c, Tree a, Tree b, MixForm form);

    std::string         generateFFun(Tree sig, Tree ff, Tree largs);
    virtual std::string generateWaveform(Tree sig);

    std::string generateInput(Tree sig, const std::string& idx);
    std::string generateOutput(Tree sig, const std::string& idx, const std::string& arg1);

    std::string generateTable(Tree sig, Tree tsize, Tree content);
    std::string generateStaticTable(Tree sig, Tree tsize, Tree content);
    std::string generateWRTbl(Tree sig, Tree size, Tree gen, Tree wi, Tree ws);
    std::string generateRDTbl(Tree sig, Tree tbl, Tree ri);
    std::string generateSigGen(Tree sig, Tree content);
    std::string generateStaticSigGen(Tree sig, Tree content);

    std::string generateSelect2(Tree sig, Tree sel, Tree s1, Tree s2);

    bool        isSigSimpleRec(Tree sig);
    std::string generateRecProj(Tree sig, Tree exp, int i);
    std::string generateIRM(Tree sig, Tree x, Tree p, IrmForm form);
    std::string generateIRMError(Tree sig, Tree x, Tree p);
    std::string generateMemoCall(Tree sig, xtendedCodegen* p, std::vector<std::string>& args, std::vector<Type>& types);


    std::string generateBpf(Tree sig);
    std::string generateBpfTable(Tree sig, Tree x, const struct BpfTable& tb);
    void        generateRec(Tree sig, Tree var, Tree le);

    std::string generateIntCast(Tree sig, Tree x);
    std::string generateBitCast(Tree sig, Tree x);
    std::string generateFloatCast(Tree sig, Tree x);

    std::string generateButton(Tree sig, Tree label);
    std::string generateCheckbox(Tree sig, Tree label);
    std::string generateVSlider(Tree sig, Tree label, Tree cur, Tree min, Tree max, Tree step);
    std::string generateHSlider(Tree sig, Tree label, Tree cur, Tree min, Tree max, Tree step);
    std::string generateNumEntry(Tree sig, Tree label, Tree cur, Tree min, Tree max, Tree step);

    std::string generateVBargraph(Tree sig, Tree label, Tree min, Tree max, const std::string& exp);
    std::string generateHBargraph(Tree sig, Tree label, Tree min, Tree max, const std::string& exp);
    std::string generateSoundfile(Tree sig, Tree path);

    std::string generateNumber(Tree sig, const std::string& exp);
    std::string generateFConst(Tree sig, const std::string& file, const std::string& name);
    std::string generateFVar(Tree sig, const std::string& file, const std::string& name);

    virtual std::string generateDelayVec(Tree sig, const std::string& exp, const std::string& ctype,
                                         const std::string& vname, int mxd, int count);
    std::string generateDelayVecNoTemp(Tree sig, const std::string& exp, const std::string& ctype,
                                       const std::string& vname, int mxd, int count);
    virtual std::string generateDelayLine(DelayType dt, const std::string& ctype,
                                          const std::string& vname, int mxd, int count, bool mono,
                                          const std::string& exp, const std::string& ccs,
                                          bool inObject = false);

    void getTypedNames(::Type t, const std::string& prefix, std::string& ctype, std::string& vname);
    void ensureIotaCode();

    void declareWaveform(Tree sig, std::string& vname, int& size);

    virtual std::string generateControl(Tree sig, Tree x, Tree y);

    std::string cnf2code(Tree cc);
    std::string or2code(Tree oc);

    std::string dnf2code(Tree cc);
    std::string and2code(Tree oc);

    virtual DelayType analyzeDelayType(Tree sig);
    DelayType         analyzeDelayTypeAux(Tree sig);
};

#endif
