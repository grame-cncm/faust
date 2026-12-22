/************************************************************************
 ************************************************************************
 FAUST compiler
 Copyright (C) 2003-2022 GRAME, Centre National de Creation Musicale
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

#ifndef __FAUST_GLOBAL__
#define __FAUST_GLOBAL__

#include <stdio.h>
#include <string.h>
#include <chrono>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <stack>
#include <unordered_map>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "exception.hh"
#include "instructions_type.hh"
#include "loopDetector.hh"
#include "property.hh"
#include "smartpointer.hh"
#include "sigs-state.hh"
#include "sourcereader.hh"


class AudioType;
typedef P<AudioType> Type;

class CTree;
typedef CTree* Tree;

class Symbol;
typedef Symbol* Sym;

class xtended;
class AudioType;

class Garbageable;

struct DispatchVisitor;
class WASTInstVisitor;
class WASMInstVisitor;
class NNXInstVisitor;
class LinenInstVisitor;
class JuliaInstVisitor;
class JSFXInstVisitor;
class AssemblyScriptInstVisitor;
class TemplateInstVisitor;
class CodeboxInstVisitor;
struct TableSizeVisitor;
struct DeclareStructTypeInst;

struct Typed;
struct BasicTyped;

struct dsp_factory_base;

struct ControlArray;
struct ZoneArray;

struct comp_str {
    bool operator()(Tree s1, Tree s2) const { return (strcmp(tree2str(s1), tree2str(s2)) < 0); }
};

typedef std::map<Tree, std::set<Tree, treeorder>, comp_str> MetaDataSet;
typedef std::map<Tree, std::set<Tree, treeorder>, treeorder>           FunMDSet;  // foo -> {(file/foo/key,value)...}

// Global outside of the global context
extern std::vector<std::string> gWarningMessages;
extern bool                     gAllWarning;

#ifdef FIR_BUILD
#define FAUST_STATS_DO(stmt)                            \
    do {                                                \
        if (gGlobal && gGlobal->gOutputLang == "fir") { \
            stmt;                                       \
        }                                               \
    } while (0)

// Compiler statistics for performance analysis (FIR backend only)
struct CompilerStats {
    // Evaluation phase
    size_t fEvalCalls;           // Total calls to eval()
    size_t fEvalCacheHits;       // Cache hits in eval()
    size_t fEvalCacheMisses;     // Cache misses (actual evaluations)
    size_t fLoopDetectorCalls;   // Calls to loop detector
    size_t fStackDetectorCalls;  // Calls to stack overflow detector

    // Propagation phase
    size_t fPropagateCalls;        // Total calls to propagate()
    size_t fPropagateCacheHits;    // Cache hits in propagate()
    size_t fPropagateCacheMisses;  // Cache misses (actual propagations)

    // Box type computation
    size_t fGetBoxTypeCalls;      // Total calls to getBoxType()
    size_t fGetBoxTypeCacheHits;  // Cache hits in getBoxType()
    size_t fGetBoxTypeComputed;   // Types actually computed (cache misses)

    // Environment operations
    size_t fEnvLookups;           // Total environment lookups
    size_t fEnvLookupTotalDepth;  // Sum of lookup depths (for average)
    size_t fEnvLayersPushed;      // New environment layers created

    // Tree operations
    size_t fTreesCreated;  // New Tree nodes created
    size_t fTreesReused;   // Trees found via hash-consing
    size_t fPropertySets;  // Property set operations
    size_t fPropertyGets;  // Property get operations

    // Iteration constructs
    size_t fParIterations;   // Total par() iterations
    size_t fSeqIterations;   // Total seq() iterations
    size_t fSumIterations;   // Total sum() iterations
    size_t fProdIterations;  // Total prod() iterations

    // Pattern matching
    size_t fPatternMatcherBuildCalls;
    double fPatternMatcherBuildTimeMs;
    size_t fPatternMatcherApplyCalls;
    double fPatternMatcherApplyTimeMs;

    CompilerStats() { reset(); }

    void reset()
    {
        fEvalCalls = fEvalCacheHits = fEvalCacheMisses = 0;
        fLoopDetectorCalls = fStackDetectorCalls = 0;
        fPropagateCalls = fPropagateCacheHits = fPropagateCacheMisses = 0;
        fGetBoxTypeCalls = fGetBoxTypeCacheHits = fGetBoxTypeComputed = 0;
        fEnvLookups = fEnvLookupTotalDepth = fEnvLayersPushed = 0;
        fTreesCreated = fTreesReused = fPropertySets = fPropertyGets = 0;
        fParIterations = fSeqIterations = fSumIterations = fProdIterations = 0;
        fPatternMatcherBuildCalls = fPatternMatcherApplyCalls = 0;
        fPatternMatcherBuildTimeMs = fPatternMatcherApplyTimeMs = 0.0;
    }

    void print(std::ostream& out) const;
};

struct StatsTimer {
    using clock = std::chrono::steady_clock;
    clock::time_point fStart;
    size_t*           fCalls;
    double*           fTotalMs;

    StatsTimer(size_t* calls, double* total_ms)
        : fStart(clock::now()), fCalls(calls), fTotalMs(total_ms)
    {
    }

    ~StatsTimer()
    {
        (*fCalls)++;
        *fTotalMs += std::chrono::duration<double, std::milli>(clock::now() - fStart).count();
    }
};

#define FAUST_STATS_BUILD_TIMER()                                \
    StatsTimer timer(&gGlobal->gStats.fPatternMatcherBuildCalls, \
                     &gGlobal->gStats.fPatternMatcherBuildTimeMs)
#define FAUST_STATS_APPLY_TIMER()                                \
    StatsTimer timer(&gGlobal->gStats.fPatternMatcherApplyCalls, \
                     &gGlobal->gStats.fPatternMatcherApplyTimeMs)

#else
#define FAUST_STATS_DO(stmt)
#define FAUST_STATS_BUILD_TIMER()
#define FAUST_STATS_APPLY_TIMER()
#endif

// Global singleton like compiler state
class Occur;

struct global {
    // Parsing
    SourceReader           gReader;
    Tree                   gExpandedDefList;
    std::string            gInputString;
    std::list<std::string> gInputFiles;
    tvec gWaveForm;  // used in the parser to keep values parsed for a given waveform
    Tree gResult;

    // Metadata handling
    MetaDataSet gMetaDataSet;
    FunMDSet    gFunMDSet;

    // File handling
    std::string gFaustSuperSuperDirectory;
    std::string gFaustSuperDirectory;
    std::string gFaustDirectory;
    std::string gFaustExeDir;
    std::string gFaustRootDir;  // abs path to Faust root directory
    std::string gMasterDocument;
    std::string gMasterDirectory;
    std::string gMasterName;
    std::vector<std::string>
        gImportDirList;  // dir list enrobage.cpp/fopensearch() searches for imports, etc.
    std::vector<std::string> gArchitectureDirList;  // dir list enrobage.cpp/fopensearch() searches
                                                    // for architecture files
    std::vector<std::string> gLibraryList;
    std::string              gOutputDir;
    std::string              gImportFilename;
    std::string              gOutputFile;
    std::string              gArchFile;         // -a option
    std::set<std::string>    gAlreadyIncluded;  // to keep track of already injected files

    // compilation options
    bool        gDetailsSwitch;   // -d option
    bool        gDrawSignals;     // -sg option
    bool        gDrawSuperNodes;  // -sng option (super-node DAG of -ls)
    int         gSchedulingStrategy;  // -ss <n> classic emission order (0=df 1=bf 2=sp 3=rb 4=dfcycles 5=bfcycles)
    bool        gDrawRetiming;    // -rg option
    bool        gDrawRouteFrame;  // -drf option
    bool        gShadowBlur;      // -blur option, note: svg2pdf doesn't like the blur filter
    bool        gScaledSVG;       // -sc option, to draw scaled SVG files
    int         gSVGStepSamples;  // -sst <n> option, number of samples shown in steppable SVG
    std::string gSVGStepInput;    // -ssi <expr> option, Faust expression of the test signal
    std::vector<std::string> gSVGStepControls;  // -ssc <label=value[@n]> options, control changes
    int         gSVGStepOffset;   // -sso <s> option, first sample shown in steppable SVG
    std::string gStyleFile;
    bool        gStripDocSwitch;  // -stripmdoc option, Strip <mdoc> content from doc listings
    int         gFoldThreshold;  // -f option, global complexity threshold before activating folding
    int         gFoldComplexity;       // -fc option, individual complexity threshold before folding
    int         gMaxNameSize;          // -mns option
    bool        gSimpleNames;          // -sn option
    bool        gSimplifyDiagrams;     // -sd option
    bool        gPrintFileListSwitch;  // -flist option
    bool        gInlineArchSwitch;     // -i option
    bool        gUIMacroSwitch;        // -uim option
    bool        gRustNoTraitSwitch;    // -rnt option
    bool        gRustNoLibm;           // -rnlm option
    int         gDumpNorm;             // -norm option
    bool        gMathExceptions;       // -me option, whether to check math functions domains
    bool gLocalCausalityCheck;  // -lcc option, when true trigs local causality errors (negative
                                // delay)
    bool gGraphSwitch;          // -tg option
    bool gDrawPSSwitch;         // -ps option
    bool gDrawSVGSwitch;        // -svg option
    int  gFPGAMemory;           // -fpga-mem option: FPGA block RAM max size
    int  gFPGAMemoryThreshold;  // -fpga-mem-threshold option: FPGA array size threshold, used in
                                // -mem1/-mem2
    bool gPrintXMLSwitch;       // -xml option
    bool gPrintJSONSwitch;      // -json option
    bool gPrintDocSwitch;       // -mdoc option
    bool gExportDSP;            // -e option

    // code generation options
    bool gVectorSwitch;       // -vec option
    bool gDeepFirstSwitch;    // -dfs option
    int  gVecSize;            // -vs option
    bool gVecSizeSet;         // -vs given on the command line
    int  gVectorLoopVariant;  // -lv [0|1] option
    bool gOpenMPSwitch;       // -omp option
    bool gOpenMPLoop;         // -pl option
    bool gSchedulerSwitch;    // -sch option
    bool gOpenCLSwitch;       // -ocl option
    bool gCUDASwitch;         // -cuda option
    bool gGroupTaskSwitch;    // -g option
    bool gFunTaskSwitch;      // -fun option
    int  gMaxCopyDelay;       // -mcd threshold
    int  gMaxDenseDelay;      // -mdd threshold
    int  gMinDensity;         // -mdy threshold
    bool& gNoCert = sigs::g.gNoCertification;  // -nocert option, see sigs-state.hh
    int& gFloatSize = sigs::g.gFloatSize;  // -single/double/quad/fx option (1 for 'float', 2 for 'double', 3 for 'quad',
                      // 4 for 'fixed-point')
    int  gFixedPointSize;          // -fx-size (-1 by default = not used)
    int  gFixedPointMSB;           // max value of MSB in -fx mode
    int  gFixedPointLSB;           // min value of LSB in -fx mode
    int  gMaskDelayLineThreshold;  // -dlt <num> power-of-two and mask delay-lines treshold
    bool gEnableFlag;              // -es option (0/1: 0 by default)
    bool gNoVirtual;  // -nvi option, when compiled with the C++ backend, does not add the 'virtual'
                      // keyword
    int  gMemoryManager;  // -memX options
    bool gRangeUI;   // vslider/hslider/nentry limited to their range, buttons and checkboxes read as 0 or 1 (default, -norui)
                     // in [min..max] range
    bool gFreezeUI;  // -fui option, whether to freeze vslider/hslider/nentry to a given value (init
                     // value by default)
    bool gEtaHarvest;     // -eta option, normalization loop with the eta harvest (a projection
                          // whose definition no longer references its group is replaced by the
                          // definition: the recursion and its state disappear)
    int  gEtaIterations;  // -etai option, iteration budget of the normalization loop (default 1;
                          // the AC judge may stop earlier)
    bool gEtaRegroup;     // -etar option, re-partition the letrecs along the projection SCCs
                          // inside the normalization loop (implies -eta)
    int  gStagingOps;     // -stage <n> option, ocpp emission : a single-use expression of n
                          // operations or more gains a temporary (0 = inline whatever the size)
    int  gTempOps;        // -temp <n> option, structural staging : sigTemp barriers placed at
                          // normalization on single-use expressions of n operations or more
                          // (1 = every operation, the SSA form ; 0 = off)
    bool        gCut;        // -cut : the classic scalar loop cut in loops by minimum cuts (ocpp)
    int         gCutMin;     // -cut-min <W> : no cut below W operations per sample
    bool        gColumnFir;  // the longest FIR admitted computed by columns (ocpp, default, -nofircol)
    int         gFFTFir;     // -fftfir <n> : a FIR of constant coefficients, n of them non-zero or more,
                             // computed by the partitioned convolution (ocpp ; 0 = off)
    bool gReassoc;        // -reassoc option : late state-join reassociation of the sums inside
                          // single-definition recursive groups (off-path terms first and flat,
                          // state-dependent terms joined last -- minimal recurrence chain)
    bool gRingPreload;    // -rp option : ring reads leave as a burst at the head of the loop
                          // body, a register move stays at the original slot
    bool gPrintSignature;  // -sig option : print the program's static signature (one line)
    bool gLazySelect;
    bool gSelectN;     // -lazyselect option : select2 branches generate per-node conditions
    bool gGateEquiv;      // -gatequiv : canonical form of the gated signal -- c*y and
                          // select2(c,0,y) are two spellings of one object, the exclusive
                          // stateless crown weight picks the form (spec LA-PAIRE-CANONIQUE)
                          // (stopped at state boundaries), so the emitter's guarded statements
                          // skip the STATELESS crowns of unselected branches -- the stateful
                          // parts keep Faust's strict semantics (state ticks unconditionally)
    bool gLoopSplit;  // -ls option (ocpp, experimental): emit the materialized-signal DAG as
                      // separate loops (one per recursive group / delayed / shared signal /
                      // output) instead of one big sample loop
    bool gLowerSums;  // -lsum : butterfly lowering of the revealed sums
    bool gMatrixRows;  // -mxr : matrix-row regime for dense coefficient
                       // families (spec LA-FORME-MATRICE) -- spares them
                       // from the sum lowering and, under -ls, emits
                       // recurrence-carried rows as table dot products
    bool gIIRTransposed;  // -iirt : transposed all-pole emission of the IIRs
    int  gLSSched;         // -ls-sched option: intra-loop op scheduling strategy,
                           // 0 = df (depth-first, the control), 1 = bf (breadth-first levels),
                           // 2 = model (pressure-aware list scheduler under R/U)
    int  gLSRegisters;     // -ls-R option: register budget for the model scheduler (default 20)
    int  gLSWidth;         // -ls-U option: superscalar width for the model scheduler (default 4)
    bool gLSFuse;          // -ls-fuse option: greedy single-consumer fusion of the super-node
                           // partition before emission
    bool gLSAdopt;         // -ls-adopt option: outputs join their producing block's loop
                           // (opt-in : measured x1.26-1.83 against on ten fusion lanes)
    int  gLSFuseOps;       // -ls-fuse-ops option: compile-time guard on fused-block op count
    int  gMinDelay;        // -mindelay option (ocpp, experimental): SEMANTIC delay floor --
                           // large variable delays (certified dmin < K, dmax >= 32*K) get a real
                           // max(d, K) so their certified minimum reaches K; with K >= gVecSize
                           // the d<N freedom then cuts their feedback cycles (proof carried by
                           // the interval system). Changes the sound of sub-K settings: opt-in.
    int  gLSCl;            // -ls-cl option: per-loop per-chunk overhead in the fusion cost
                           // oracle (default 20 cycles)
    int  gLSSpillW;        // -ls-spill option: cycles charged per register-cycle above R in the
                           // oracle (the spill proxy, default 4)
    int  gLSLoadW;         // -ls-load option: issue slots charged per buffer load in the oracle
                           // (0 = loads free, default 1)
    int  gFTZMode;   // -ftz option, 0 = no (default), 1 = fabs based, 2 = mask based (fastest)
    double gHashLoadFactor;  // -hlf option, tlib CTree/Symbol hash table growth threshold
                              // (0.7 by default, see TLIB.md §1) : purely an internal
                              // compiler performance knob, never affects generated code
    bool gInPlace;   // -inpl option, add cache to input for correct in-place computations
    bool gStrictSelect;  // -sts option, generate strict code for 'selectX' even for stateless
                         // branches (both are computed)

    bool gDSPStruct;  // to control method generation in -fun mode
    bool gLightMode;  // -light option, do not generate the entire DSP API (to be used with
                      // Emscripten to generate a light DSP module for JavaScript)
    bool gClang;      // -clang option, when compiled with clang/clang++, adds specific #pragma for
                      // auto-vectorization
    bool gFullParentheses;  // -fp option, generate less parenthesis in some textual backends:
                            // C/C++, Cmajor, Dlang, Rust
    bool gCheckIntRange;    // -cir option, check float to integer range conversion
    bool gReprC;            // (Rust) Force dsp struct layout to follow C ABI

    std::string gClassName;       // -cn option, name of the generated dsp class, by default 'mydsp'
    std::string gProcessName;     // -pn option, name of the entry point of the Faust program, by
                                  // default 'process'
    std::string gSuperClassName;  // -scn option, name of the root class the generated dsp class
                                  // inherits from, by default 'dsp'

    // Debug option
    bool gCheckTable;  // -ct to check rtable/rwtable index range and generate safe access code
                       // (0/1: 1 by default)

    // Backend configuration
    std::string gOutputLang;            // Chosen backend

    // The NNX and Linen backends share the Python/JAX code generators
    bool isPythonBackend() const { return (gOutputLang == "nnx") || (gOutputLang == "linen"); }

    bool        gAllowForeignFunction;  // Can use foreign functions
    bool        gAllowForeignConstant;  // Can use foreign constant
    bool        gAllowForeignVar;       // Can use foreign variable
    bool        gComputeIOTA;           // Cache some computation done with IOTA variable
    bool        gFAUSTFLOAT2Internal;   // FAUSTFLOAT type (= kFloatMacro) forced to internal real
    bool        gHasExp10;              // -exp10, if the 'exp10' math function is available
    bool gLoopVarInBytes;  // If the 'i' variable used in the scalar loop moves by bytes instead of
                           // frames
    bool gUseMemmove;      // Use 'memmove' function to shift arrays
    bool gWaveformInDSP;   // If waveform are allocated in the DSP and not as global data
    bool
        gUseDefaultSound;  // If default global variable is used in 'soundfile' primitive generation
    bool        gHasTeeLocal;  // For wast/wasm backends
    std::string gFastMathLib;  // -fm faster version of some mathematical functions (pow/exp/log),
                               // the fastmath code mapping file
    bool gMathApprox;  // -mapp option, simpler/faster versions of 'floor/fmod/remainder' functions
    bool gShareSums;   // the dense sums factored and their common sub-sums shared (default, -noshs)
    bool gExactWeights;  // -xw option, (1 + w) * y written w * y + y, w read exactly
    bool gScaleInPower;  // -sip option, 2^(j*k) * pow(t, k) written pow(2^j * t, k), exactly
    bool gCallMemo;      // the costly calls whose arguments settle, called again only when one changed (default, -nomc)
    bool gInlineMath;    // the mathematical functions written without a call where the interval of the argument allows (default, -noim)
    bool gSettledRegime; // the cone of the smoothers computed once per block when they have all settled (default, -nost)
    bool gIntNarrowing;  // the conversions to int of reals computed from integers, written in integers (default, -noin)
    bool gReciprocals;   // the divisions by a slow or shared divisor by its reciprocal (default, -norcp)
    bool gGuardedTemps;  // the temporaries read in one branch of a slow select2 computed under it (default, -nogt)
    double gMinCertifiedSeconds;  // -mcs option, the shortest certified duration accepted (10 s)
    bool gSumLanes;      // the long sums in interleaved partial sums (default, -nosl)
    bool gLateTaps;      // the late term of a real filter added last (default, -nolt)
    bool gFamilies;      // the sum families emitted as loops (ocpp, default, -nofam)
    int  gFamilySplit;   // -fam-split option, the nodes of a member from which its loop is split (24)
    bool gNeedManualPow;     // If manual pow(x, y) generation when y is an integer is needed
    bool gRemoveVarAddress;  // If use of variable addresses (like &foo or &foo[n]) have to be
                             // removed
    bool gOneSample;         // -os option, generate one sample computation
    bool gOneSampleIO;       // generate one sample computation inputs/outputs access
    int  gExtControl;        // separated 'control' and 'compute' functions
    bool gInlineTable;  // -it option, only in -cpp backend, to inline rdtable/rwtable code in the
                        // main class.
    bool        gComputeMix;         // -cm option, mix in outputs buffers
    bool        gBool2Int;           // Cast bool binary operations (comparison operations) to int
    std::string gNamespace;          // Wrapping namespace used with the C++ backend
    bool        gVHDLTrace;          // -vhdl-trace option
    bool        gVHDLFloatEncoding;  // -vhdl-float, floating point encoding for real numbers
    std::string
        gVHDLComponentsFile;  // -vhdl-operators, a config file to replace specific operators

    std::map<std::string, std::string> gFastMathLibTable;  // Mapping table for fastmath functions
    std::map<std::string, bool>        gMathForeignFunctions;  // Map of math foreign functions

    dsp_factory_base* gDSPFactory;  // compiled factory

    bool gLstDependenciesSwitch;  // mdoc listing management
    bool gLstMdocTagsSwitch;      // mdoc listing management
    bool gLstDistributedSwitch;   // mdoc listing management

    std::unordered_map<Tree, std::set<Tree, treeorder>> gDependencies;


    // Automatic documentation
    std::string                        gDocLang;
    std::string                        gDocName;
    std::map<std::string, std::string> gDocMetadatasStringMap;
    std::set<std::string>              gDocMetadatasKeySet;
    std::map<std::string, std::string> gDocAutodocStringMap;
    std::set<std::string>              gDocAutodocKeySet;
    std::map<std::string, bool>        gDocNoticeFlagMap;
    std::map<std::string, std::string> gDocMathStringMap;
    std::vector<Tree> gDocVector;  //< Contains <mdoc> parsed trees: DOCTXT, DOCEQN, DOCDGM
    std::map<std::string, std::string> gDocNoticeStringMap;
    std::set<std::string>              gDocNoticeKeySet;
    std::set<std::string>              gDocMathKeySet;
    const char* gDocDevSuffix;  //< ".tex" (or .??? - used to choose output device)
    std::string gCurrentDir;    //< Room to save current directory name
    std::string gLatexheaderfilename;
    struct tm   gCompilationDate;
    int         gFileNum;
    bool        gLatexDocSwitch;  // Only LaTeX outformat is handled for the moment
    std::string gDocTextsDefaultFile;

    // Error handling
    int         gErrorCount;
    std::string gErrorMessage;
    Tabber& TABBER = sigs::g.TABBER;

    // ------------
    // boxppShared
    // ------------
    // Tree is used to identify the same nodes during Box tree traversal,
    // but gBoxCounter is then used to generate unique IDs

    std::map<Tree, std::pair<int, std::string>, treeorder> gBoxTable;
    int                                         gBoxCounter;
    // To keep the box tree traversing trace
    std::vector<std::string> gBoxTrace;

    // ------------
    // ppsigShared
    // ------------
    // Tree is used to identify the same nodes during Signal tree traversal,
    // but gSignalCounter is then used to generate unique IDs
    std::map<Tree, std::pair<int, std::string>, treeorder>& gSignalTable = sigs::g.gSignalTable;
    int& gSignalCounter = sigs::g.gSignalCounter;
    // To keep the signal tree traversing trace
    std::vector<std::string>& gSignalTrace = sigs::g.gSignalTrace;

    // Typing
    int& gAllocationCount = sigs::g.gAllocationCount;  // Internal signal types counter

    // Compiler statistics for performance analysis (FIR backend only)
#ifdef FIR_BUILD
    CompilerStats gStats;  // Accumulated statistics
#endif

    // Used in propagation
    int gDummyInput;

    // Used in eval
    int gBoxSlotNumber;  // counter for unique slot number

    bool& gCausality = sigs::g.gCausality;  // FIXME: global used as a parameter of typeAnnotation when true trigs
                      // causality errors (negative delay)
    int gSTEP;        // counter for unique compilation step number

    // Properties
    Tree BOXTYPEPROP;
    Tree NUMERICPROPERTY;
    Tree DEFLINEPROP;
    Tree USELINEPROP;
    Tree SIMPLIFIED;
    // Cross-call memo of simplify (a pure-function cache: original -> simplified).
    // Lives and dies with gGlobal, so one compilation never sees another's trees.
    std::unordered_map<Tree, Tree> gSimplifiedMemo;
    // The normal forms computed by the current compilation (simplifyToNormalForm), emptied
    // by reset() : a compilation never reuses the normal form, its options and its
    // certificates, of another one in the same context.
    std::unordered_map<Tree, Tree> gNormalForms;
    Tree DOCTABLES;
    Tree NULLENV;
    Tree COLORPROPERTY;
    Tree& RECURSIVNESS = sigs::g.RECURSIVNESS;
    Tree DEFNAMEPROPERTY;
    Tree NICKNAMEPROPERTY;
    Tree BCOMPLEXITY;  // Node used for memoization purposes
    Tree LETRECBODY;
    // Extended math
    xtended*& gAbsPrim = sigs::g.gAbsPrim;
    xtended*& gAcosPrim = sigs::g.gAcosPrim;
    xtended*& gTanPrim = sigs::g.gTanPrim;
    xtended*& gSqrtPrim = sigs::g.gSqrtPrim;
    xtended*& gSinPrim = sigs::g.gSinPrim;
    xtended*& gRintPrim = sigs::g.gRintPrim;
    xtended* gRoundPrim;
    xtended*& gRemainderPrim = sigs::g.gRemainderPrim;
    xtended*& gPowPrim = sigs::g.gPowPrim;
    xtended*& gMinPrim = sigs::g.gMinPrim;
    xtended*& gMaxPrim = sigs::g.gMaxPrim;
    xtended*& gLogPrim = sigs::g.gLogPrim;
    xtended*& gLog10Prim = sigs::g.gLog10Prim;
    xtended*& gFmodPrim = sigs::g.gFmodPrim;
    xtended*& gFloorPrim = sigs::g.gFloorPrim;
    xtended*& gFloorApproxPrim = sigs::g.gFloorApproxPrim;
    xtended*& gExpPrim = sigs::g.gExpPrim;
    xtended*& gExp10Prim = sigs::g.gExp10Prim;
    xtended*& gCosPrim = sigs::g.gCosPrim;
    xtended*& gCeilPrim = sigs::g.gCeilPrim;
    xtended*& gCeilApproxPrim = sigs::g.gCeilApproxPrim;
    xtended*& gAtanPrim = sigs::g.gAtanPrim;
    xtended*& gAtan2Prim = sigs::g.gAtan2Prim;
    xtended*& gAsinPrim = sigs::g.gAsinPrim;
    // The hyperbolic functions : no word of the language names them
    xtended* gSinhPrim;
    xtended* gCoshPrim;
    xtended* gTanhPrim;
    xtended* gAsinhPrim;
    xtended* gAcoshPrim;
    xtended* gAtanhPrim;

    // Signals
    Sym BOXIDENT;
    Sym BOXCUT;
    Sym BOXWAVEFORM;
    Sym BOXROUTE;
    Sym BOXONDEMAND;
    Sym BOXUPSAMPLING;
    Sym BOXDOWNSAMPLING;
    Sym BOXINTERLEAVED;
    Sym BOXONEOF;
    Sym BOXSPECTRAL;
    Sym BOXWIRE;
    Sym BOXSLOT;
    Sym BOXSYMBOLIC;
    Sym BOXSEQ;
    Sym BOXPAR;
    Sym BOXREC;
    Sym BOXSPLIT;
    Sym BOXMERGE;
    Sym BOXIPAR;
    Sym BOXISEQ;
    Sym BOXISUM;
    Sym BOXIPROD;
    Sym BOXABSTR;
    Sym BOXMODULATION;
    Sym BOXAPPL;
    Sym CLOSURE;
    Sym BOXERROR;
    Sym BOXACCESS;
    Sym BOXWITHLOCALDEF;
    Sym BOXMODIFLOCALDEF;
    Sym BOXENVIRONMENT;
    Sym BOXCOMPONENT;
    Sym BOXLIBRARY;
    Sym IMPORTFILE;
    Sym BOXPRIM0;
    Sym BOXPRIM1;
    Sym BOXPRIM2;
    Sym BOXPRIM3;
    Sym BOXPRIM4;
    Sym BOXPRIM5;
    Sym BOXFFUN;
    Sym BOXFCONST;
    Sym BOXFVAR;
    Sym BOXBUTTON;
    Sym BOXCHECKBOX;
    Sym BOXHSLIDER;
    Sym BOXVSLIDER;
    Sym BOXNUMENTRY;
    Sym BOXHGROUP;
    Sym BOXVGROUP;
    Sym BOXTGROUP;
    Sym BOXHBARGRAPH;
    Sym BOXVBARGRAPH;
    Sym BOXCASE;
    Sym BOXPATMATCHER;
    Sym BOXPATVAR;
    Sym BOXINPUTS;
    Sym BOXOUTPUTS;
    Sym BOXSOUNDFILE;
    Sym BOXCONVOLVE;
    Sym BOXMETADATA;
    Sym DOCEQN;
    Sym DOCDGM;
    Sym DOCNTC;
    Sym DOCLST;
    Sym DOCMTD;
    Sym DOCTXT;
    // Used in environment layering
    Sym BARRIER;

    property<bool>* gPureRoutingProperty;
    property<Tree>* gSymbolicBoxProperty;
    property2<Tree>* gEvalMemo;
    property2<Tree>* gPMMemo;
    property2<Tree>* gApplyMemo;

    // Node has no default constructor (a node IS its content, see tlib/node.hh), and these
    // two cannot be interned in the member init list either : global::global() calls
    // tlib::init(), which resets the symbol table, only in its BODY. So hold a placeholder
    // until the real symbols are interned right after that call.
    Node EVALPROPERTY{0};
    Node PMPROPERTYNODE{0};

    property<Tree>* gSimplifiedBoxProperty;

    // The property used to memoize the results
    property<Tree>*& gSymListProp = sigs::g.gSymListProp;

    // Memoized type contruction
    std::unordered_map<SimpleTypeKey, AudioType*, SimpleTypeKeyHash>& gMemoizedTypes =
        sigs::g.gMemoizedTypes;

    // Symbols
    Sym UIFOLDER;
    Sym UIWIDGET;
    Sym PATHROOT;
    Sym PATHPARENT;
    Sym PATHCURRENT;
    Sym& FFUN = sigs::g.FFUN;
    Sym& SIGINPUT = sigs::g.SIGINPUT;
    Sym& SIGOUTPUT = sigs::g.SIGOUTPUT;
    Sym& SIGDELAY1 = sigs::g.SIGDELAY1;
    Sym& SIGDELAY = sigs::g.SIGDELAY;
    Sym& SIGPREFIX = sigs::g.SIGPREFIX;
    Sym& SIGRDTBL = sigs::g.SIGRDTBL;
    Sym& SIGWRTBL = sigs::g.SIGWRTBL;
    Sym& SIGGEN = sigs::g.SIGGEN;
    Sym& SIGDOCONSTANTTBL = sigs::g.SIGDOCONSTANTTBL;
    Sym& SIGDOCWRITETBL = sigs::g.SIGDOCWRITETBL;
    Sym& SIGDOCACCESSTBL = sigs::g.SIGDOCACCESSTBL;
    Sym& SIGSELECT2 = sigs::g.SIGSELECT2;
    Sym& SIGASSERTBOUNDS = sigs::g.SIGASSERTBOUNDS;
    Sym& SIGHIGHEST = sigs::g.SIGHIGHEST;
    Sym& SIGLOWEST = sigs::g.SIGLOWEST;
    Sym& SIGBINOP = sigs::g.SIGBINOP;
    Sym& SIGFFUN = sigs::g.SIGFFUN;
    Sym& SIGFCONST = sigs::g.SIGFCONST;
    Sym& SIGFVAR = sigs::g.SIGFVAR;
    // SIGPROJ removed : projection is now a tlib primitive (proj/isProj).
    Sym& SIGINTCAST = sigs::g.SIGINTCAST;
    Sym& SIGBITCAST = sigs::g.SIGBITCAST;
    Sym& SIGFLOATCAST = sigs::g.SIGFLOATCAST;
    Sym& SIGBUTTON = sigs::g.SIGBUTTON;
    Sym& SIGCHECKBOX = sigs::g.SIGCHECKBOX;
    Sym& SIGWAVEFORM = sigs::g.SIGWAVEFORM;
    Sym& SIGHSLIDER = sigs::g.SIGHSLIDER;
    Sym& SIGVSLIDER = sigs::g.SIGVSLIDER;
    Sym& SIGNUMENTRY = sigs::g.SIGNUMENTRY;
    Sym& SIGHBARGRAPH = sigs::g.SIGHBARGRAPH;
    Sym& SIGVBARGRAPH = sigs::g.SIGVBARGRAPH;
    Sym& SIGATTACH = sigs::g.SIGATTACH;
    Sym& SIGENABLE = sigs::g.SIGENABLE;
    Sym& SIGCONTROL = sigs::g.SIGCONTROL;
    Sym& SIGSOUNDFILE = sigs::g.SIGSOUNDFILE;
    Sym& SIGSOUNDFILELENGTH = sigs::g.SIGSOUNDFILELENGTH;
    Sym& SIGSOUNDFILERATE = sigs::g.SIGSOUNDFILERATE;
    Sym& SIGSOUNDFILEBUFFER = sigs::g.SIGSOUNDFILEBUFFER;
    Sym& SIGREGISTER = sigs::g.SIGREGISTER;  // for FPGA Retiming

    // Types

    // The map of types and associated Structured types
    std::map<Typed::VarType, DeclareStructTypeInst*> gExternalStructTypes;

    // Essential predefined types

    // Trying to accelerate type convergence

    // Predefined symbols CONS and NIL
    Sym  CONS;
    Sym  NIL;
    Tree nil;

    Sym PROCESS;

    // Evaluation overflow
    loopDetector          gLoopDetector;
    stackOverflowDetector gStackOverflowDetector;

    int gMachineFloatSize;
    int gMachineInt32Size;
    int gMachineInt64Size;
    int gMachineDoubleSize;
    int gMachineQuadSize;
    int gMachineFixedPointSize;
    int gMachineBoolSize;
    int gMachinePtrSize;

    int gMachineMaxStackSize;

    // To generate unique identifiers
    std::map<std::string, int> gIDCounters;

    // Internal state during drawing
    bool                        gFoldingFlag;     // true with complex block-diagrams
    Occur*                      gOccurrences;     // parent counts of the drawn diagram (-svg folding)
    std::stack<Tree>            gPendingExp;      // Expressions that need to be drawn
    std::set<Tree, treeorder>              gDrawnExp;        // Expressions drawn or scheduled so far
    const char*                 gDevSuffix;       // .svg or .ps used to choose output device
    std::string                 gSchemaFileName;  // name of schema file beeing generated
    Tree                        gInverter[6];
    std::map<Tree, std::string, treeorder> gBackLink;  // link to enclosing file for sub schema

    // FIR
    std::map<Typed::VarType, BasicTyped*>
        gTypeTable;  // To share a unique BasicTyped* object for a given type

    std::map<std::string, Typed*> gVarTypeTable;  // Types of variables or functions

    std::map<Typed::VarType, int> gTypeSizeMap;  // Size of types in bytes
    std::map<std::string, std::pair<std::string, int>>
        gTablesSize;  // Global tables size in bytes: class name, <table name, size>

    // Colorize
    std::map<Tree, int, treeorder> gColorMap;
    int                 gNextFreeColor;

    // To keep current local
    char* gCurrentLocal;

#ifdef WASM_BUILD
    // One single global visitor for WebAssembly, so that sub-containers and the global container
    // use the same heap
    WASMInstVisitor* gWASMVisitor;
    WASTInstVisitor* gWASTVisitor;
#endif

#if defined(INTERP_BUILD) || defined(INTERP_COMP_BUILD)
    // One single global visitor Interpreter backend, so that sub-containers and the global
    // container use the same heap
    DispatchVisitor* gInterpreterVisitor;
#endif

#ifdef JULIA_BUILD
    // One single global visitor Julia backend, so that sub-containers and the global container use
    // the same heap
    JuliaInstVisitor* gJuliaVisitor;
#endif

#ifdef JSFX_BUILD
    // One single global visitor JSFX backend, so that sub-containers and the global container use
    // the same heap
    JSFXInstVisitor* gJSFXVisitor;
#endif

#ifdef CMAJOR_BUILD
    TableSizeVisitor* gTableSizeVisitor;
#endif

#ifdef NNX_BUILD
    NNXInstVisitor* gNNXVisitor;
#endif

#ifdef ASSEMBLYSCRIPT_BUILD
    AssemblyScriptInstVisitor* gAssemblyScriptVisitor;
#endif

#ifdef LINEN_BUILD
    LinenInstVisitor* gLinenVisitor;
#endif

#ifdef TEMPLATE_BUILD
    TemplateInstVisitor* gTemplateVisitor;
#endif

#ifdef CODEBOX_BUILD
    CodeboxInstVisitor* gCodeboxVisitor;
#endif

    // Info on the compiler
    bool gHelpSwitch;
    bool gVersionSwitch;
    bool gLibDirSwitch;
    bool gIncludeDirSwitch;
    bool gArchDirSwitch;
    bool gDspDirSwitch;
    bool gPathListSwitch;

    // Source file injection
    bool        gInjectFlag;
    std::string gInjectFile;

    int gTimeout;  // Time out to abort compiler (in seconds)

    ZoneArray* gIntZone;   // array of 'int32' intermediate zone values
    ZoneArray* gRealZone;  // array of 'real' intermediate zone values

    global();
    ~global();

    // Done after contructor since part of the following allocations need the "global" object to be
    // fully built
    void init();

    // Part of the state that needs to be initialized between consecutive calls to Box/Signal API
    void reset();

    // For box/sig generation
    void clear();

    static void allocate();
    static void destroy();

    std::string printFloat();

    std::string getFreshID(const std::string& prefix);

    std::string makeDrawPath();
    std::string makeDrawPathNoExt();

    std::string getMathFunction(const std::string& name)
    {
        if (gFastMathLib != "" && (gFastMathLibTable.find(name) != gFastMathLibTable.end())) {
            return gFastMathLibTable[name];
        } else {
            return name;
        }
    }

    bool hasVarType(const std::string& name) const
    {
        return gVarTypeTable.find(name) != gVarTypeTable.end();
    }

    void   clearVarTypeTable();
    Typed* findVarType(const std::string& name) const;
    void   registerVarType(const std::string& name, Typed* type);

    BasicTyped* genBasicTyped(Typed::VarType type);

    Typed::VarType getVarType(const std::string& name);

    void setVarType(const std::string& name, Typed::VarType type);

    inline bool startWith(const std::string& str, const std::string& prefix)
    {
        return (str.substr(0, prefix.size()) == prefix);
    }

    // Some backends have an internal implementation of foreign functions like acos, asinh...
    bool hasForeignFunction(const std::string& name, const std::string& inc_file);

    void        printCompilationOptions(std::stringstream& dst, bool backend = true);
    std::string printCompilationOptions1();

    // The options that only some backends apply, or only under some other options. The matrix
    // kScopedOptions (global.cpp) gives, for each one, the backends that apply it and what each
    // generator needs besides. A generator applies such an option only when optionApplies says
    // so, and printCompilationOptions names it only then : compile_options lists the options
    // that shape the code, not those asked and ignored by this backend.
    enum class ScopedOption {
        kCallMemo,       // -mc
        kInlineMath,     // -im
        kSettledRegime,  // -st
        kGuardedTemps,   // -gt
        kFamilies,       // -fam, -fam-split
        kLazySelect,     // -lazyselect
        kSelectN,        // -selectn
        kIIRTransposed,  // -iirt
        kLoopSplit,      // -ls and its parameters
        kStaging,        // -stage
        kTemps,          // -temp
        kReassoc,        // -reassoc
        kRingPreload,    // -rp
        kGateEquiv,      // -gatequiv
        kMinDelay,       // -mindelay
        kLowerSums,      // -lsum
        kMatrixRows,     // -mxr
        kFPGAMemThresh,  // -fpga-mem-th
        kCut,            // -cut and its parameters
        kColumnFir,      // -fircol
        kFFTFir,         // -fftfir
        kCount
    };
    // Whether this compilation applies the option : on, in a backend that applies it, under the
    // other options its generator needs ; the generators and compile_options both ask it
    // (global.cpp, which documents the answer and its contract)
    bool optionApplies(ScopedOption option) const;

    void initTypeSizeMap();

    int audioSampleSize();

    // Allows to test if a debug environment variable is set
    static bool isDebug(const std::string& debug_val);

    // Get the value of a debug environment variable
    static int getDebug(const std::string& debug_var, int def_val);

    // Allows to test if an optimisation environment variable is set
    static bool isOpt(const std::string& opt_val);

    bool processCmdline(int argc, const char* argv[]);
    void initDocumentNames();
    void initDirectories(int argc, const char* argv[]);
    void printDeclareHeader(std::ostream& dst);
    void parseSourceFiles();

    static std::string printVersion();
    static std::string printHelp();

    std::string printLibDir();
    std::string printIncludeDir();
    std::string printArchDir();
    std::string printDspDir();
    std::string printPaths();

    void printDirectories();
};

// Unique shared global pointer
extern global* gGlobal;

#define FAUST_LIB_PATH "FAUST_LIB_PATH"
#define MAX_MACHINE_STACK_SIZE 65536 * 16
#define MAX_SOUNDFILE_PARTS 256

#define MAX_ERROR_SIZE 192

// Threaded calls API
typedef void* (*threaded_fun)(void* arg);
void callFun(threaded_fun fun, void* arg);
void callFunWithStackSize(threaded_fun fun, void* arg, size_t stack_size);

// Used to pass parameters and possibly return a result
struct CallContext {
    std::string  fNameApp    = "";
    std::string  fDSPContent = "";
    int          fArgc       = 0;
    const char** fArgv       = nullptr;
    bool         fGenerate   = false;
    int          fNumInputs  = -1;
    int          fNumOutputs = -1;
    Tree         fTree       = nullptr;  // Used for in/out
    std::string  fRes        = "";       // Used for out
};

#endif
