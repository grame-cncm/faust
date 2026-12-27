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

#include <limits.h>
#include <algorithm>
#include <cfenv>
#include <cstdint>

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && (_M_IX86_FP >= 1))
#include <xmmintrin.h>
#endif

// callFunWithStackSize uses pthreads: include them here rather than rely on a
// standard library header that happens to pull them in (libc++ outside Apple's
// SDK does not).
#if !defined(EMCC) && !defined(_WIN32)
#include <pthread.h>
#endif

#include "propagate.hh"
#include "absprim.hh"
#include "acosprim.hh"
#include "acoshprim.hh"
#include "asinhprim.hh"
#include "asinprim.hh"
#include "atan2prim.hh"
#include "atanhprim.hh"
#include "atanprim.hh"
#include "binop.hh"
#include "ceilprim.hh"
#include "coshprim.hh"
#include "cosprim.hh"
#include "enrobage.hh"
#include "exepath.hh"
#include "exp10prim.hh"
#include "expprim.hh"
#include "floats.hh"
#include "floorprim.hh"
#include "fmodprim.hh"
#include "global.hh"
#include "instructions.hh"
#include "interval_def.hh"
#include "log10prim.hh"
#include "logprim.hh"
#include "maxprim.hh"
#include "minprim.hh"
#include "powprim.hh"
#include "remainderprim.hh"
#include "rintprim.hh"
#include "roundprim.hh"
#include "sigs-config.hh"
#include "sinhprim.hh"
#include "sinprim.hh"
#include "sourcereader.hh"
#include "sqrtprim.hh"
#include "tanhprim.hh"
#include "tanprim.hh"
#include "timing.hh"
#include "tlib.hh"
#include "tree.hh"

#ifdef _WIN32
#pragma warning(disable : 4996)
#endif

#ifdef C_BUILD
#include "c_code_container.hh"
#endif

#ifdef CODEBOX_BUILD
#include "codebox_code_container.hh"
#endif

#ifdef CPP_BUILD
#include "cpp_code_container.hh"
#include "cpp_gpu_code_container.hh"
#endif

#ifdef CSHARP_BUILD
#include "csharp_code_container.hh"
#endif

#ifdef FIR_BUILD
#include "fir_code_container.hh"
#endif

#ifdef LLVM_BUILD
#include "llvm_dsp_aux.hh"
#endif

#ifdef INTERP_BUILD
#include "interpreter_instructions.hh"
#endif

#ifdef JAVA_BUILD
#include "java_code_container.hh"
#endif

#ifdef RUST_BUILD
#include "rust_code_container.hh"
#endif

#ifdef DLANG_BUILD
#include "dlang_code_container.hh"
#endif

#ifdef JULIA_BUILD
#include "julia_code_container.hh"
#endif

#ifdef JSFX_BUILD
#include "jsfx_code_container.hh"
#endif

#ifdef NNX_BUILD
#include "nnx_code_container.hh"
#endif

#ifdef LINEN_BUILD
#include "linen_code_container.hh"
#endif

#ifdef ASSEMBLYSCRIPT_BUILD
#include "assemblyscript_code_container.hh"
#endif

#ifdef TEMPLATE_BUILD
#include "template_code_container.hh"
#endif

// The source commit, generated at build time by build/gitversion.cmake. A
// build that does not go through it -- a source archive without git, another
// build system -- says so rather than claiming a commit it does not know.
#if defined(__has_include)
#if __has_include("faustgitversion.h")
#include "faustgitversion.h"
#endif
#endif
#ifndef FAUSTGITVERSION
#define FAUSTGITVERSION "unknown"
#endif

using namespace std;

#ifndef AP_INT_MAX_W
#define AP_INT_MAX_W 1024
#endif

// Globals for flex/bison parser
extern FILE*       FAUSTin;
extern const char* FAUSTfilename;


// tlib reports its internal errors through this hook : the compiler keeps
// receiving faustexception exactly as before tlib became a standalone library.
[[noreturn]] static void tlibErrorHandler(const std::string& msg)
{
    throw faustexception(msg);
}

// The signal library prints real numbers through this hook: ppsig keeps
// following the -single/-double/-quad and target language conventions.
static std::string sigsRealPrinter(double n)
{
    return T(n);
}

global::global()
    : gLoopDetector(1024, 400), gStackOverflowDetector(MAX_STACK_SIZE), gNextFreeColor(1)
{
    tlib::setErrorHandler(tlibErrorHandler);
    tlib::init();
    // MIGRATION AFFORDANCE (wave A) : the historical transformers still
    // rebuild recursive groups in place ; the immutable contract arrives
    // with the per-definition transformer wave.
    tlib::setMutableRecDefinitions(true);
    sigs::setRealPrinter(sigsRealPrinter);

    // The members of the signal library state (sigs::g) referenced by this
    // class live across sessions: reset here what a fresh 'global' used to
    // reset by construction.
    TABBER = Tabber(1);
    gSignalTable.clear();
    gSignalTrace.clear();

    // Part of the state that needs to be initialized between consecutive calls to Box/Signal API
    reset();

    EVALPROPERTY   = symbol("EvalProperty");
    PMPROPERTYNODE = symbol("PMPROPERTY");

    // Fastmath mapping float version
    gFastMathLibTable["fabsf"]      = "fast_fabsf";
    gFastMathLibTable["acosf"]      = "fast_acosf";
    gFastMathLibTable["asinf"]      = "fast_asinf";
    gFastMathLibTable["atanf"]      = "fast_atanf";
    gFastMathLibTable["atan2f"]     = "fast_atan2f";
    gFastMathLibTable["ceilf"]      = "fast_ceilf";
    gFastMathLibTable["cosf"]       = "fast_cosf";
    gFastMathLibTable["expf"]       = "fast_expf";
    gFastMathLibTable["exp2f"]      = "fast_exp2f";
    gFastMathLibTable["exp10f"]     = "fast_exp10f";
    gFastMathLibTable["floorf"]     = "fast_floorf";
    gFastMathLibTable["fmodf"]      = "fast_fmodf";
    gFastMathLibTable["logf"]       = "fast_logf";
    gFastMathLibTable["log2f"]      = "fast_log2f";
    gFastMathLibTable["log10f"]     = "fast_log10f";
    gFastMathLibTable["powf"]       = "fast_powf";
    gFastMathLibTable["remainderf"] = "fast_remainderf";
    gFastMathLibTable["rintf"]      = "fast_rintf";
    gFastMathLibTable["roundf"]     = "fast_roundf";
    gFastMathLibTable["sinf"]       = "fast_sinf";
    gFastMathLibTable["sqrtf"]      = "fast_sqrtf";
    gFastMathLibTable["tanf"]       = "fast_tanf";

    // Fastmath mapping double version
    gFastMathLibTable["fabs"]      = "fast_fabs";
    gFastMathLibTable["acos"]      = "fast_acos";
    gFastMathLibTable["asin"]      = "fast_asin";
    gFastMathLibTable["atan"]      = "fast_atan";
    gFastMathLibTable["atan2"]     = "fast_atan2";
    gFastMathLibTable["ceil"]      = "fast_ceil";
    gFastMathLibTable["cos"]       = "fast_cos";
    gFastMathLibTable["exp"]       = "fast_exp";
    gFastMathLibTable["exp2"]      = "fast_exp2";
    gFastMathLibTable["exp10"]     = "fast_exp10";
    gFastMathLibTable["floor"]     = "fast_floor";
    gFastMathLibTable["fmod"]      = "fast_fmod";
    gFastMathLibTable["log"]       = "fast_log";
    gFastMathLibTable["log2"]      = "fast_log2";
    gFastMathLibTable["log10"]     = "fast_log10";
    gFastMathLibTable["pow"]       = "fast_pow";
    gFastMathLibTable["remainder"] = "fast_remainder";
    gFastMathLibTable["rint"]      = "fast_rint";
    gFastMathLibTable["round"]     = "fast_round";
    gFastMathLibTable["sin"]       = "fast_sin";
    gFastMathLibTable["sqrt"]      = "fast_sqrt";
    gFastMathLibTable["tan"]       = "fast_tan";

    // Fastmath mapping quad version
    gFastMathLibTable["fabsl"]      = "fast_fabs";
    gFastMathLibTable["acosl"]      = "fast_acos";
    gFastMathLibTable["asinl"]      = "fast_asin";
    gFastMathLibTable["atanl"]      = "fast_atan";
    gFastMathLibTable["atan2l"]     = "fast_atan2";
    gFastMathLibTable["ceill"]      = "fast_ceil";
    gFastMathLibTable["cosl"]       = "fast_cos";
    gFastMathLibTable["expl"]       = "fast_exp";
    gFastMathLibTable["exp2l"]      = "fast_exp2";
    gFastMathLibTable["exp10l"]     = "fast_exp10";
    gFastMathLibTable["floorl"]     = "fast_floor";
    gFastMathLibTable["fmodl"]      = "fast_fmod";
    gFastMathLibTable["logl"]       = "fast_log";
    gFastMathLibTable["log2l"]      = "fast_log2";
    gFastMathLibTable["log10l"]     = "fast_log10";
    gFastMathLibTable["powl"]       = "fast_pow";
    gFastMathLibTable["remainderl"] = "fast_remainder";
    gFastMathLibTable["rintl"]      = "fast_rint";
    gFastMathLibTable["roundl"]     = "fast_round";
    gFastMathLibTable["sinl"]       = "fast_sin";
    gFastMathLibTable["sqrtl"]      = "fast_sqrt";
    gFastMathLibTable["tanl"]       = "fast_tan";

    // Fastmath mapping fx version
    gFastMathLibTable["fabsfx"]      = "fast_fabs";
    gFastMathLibTable["acosfx"]      = "fast_acos";
    gFastMathLibTable["asinfx"]      = "fast_asin";
    gFastMathLibTable["atanfx"]      = "fast_atan";
    gFastMathLibTable["atan2fx"]     = "fast_atan2";
    gFastMathLibTable["ceilfx"]      = "fast_ceil";
    gFastMathLibTable["cosfx"]       = "fast_cos";
    gFastMathLibTable["expfx"]       = "fast_exp";
    gFastMathLibTable["exp2fx"]      = "fast_exp2";
    gFastMathLibTable["exp10fx"]     = "fast_exp10";
    gFastMathLibTable["floorfx"]     = "fast_floor";
    gFastMathLibTable["fmodfx"]      = "fast_fmod";
    gFastMathLibTable["logfx"]       = "fast_log";
    gFastMathLibTable["log2fx"]      = "fast_log2";
    gFastMathLibTable["log10fx"]     = "fast_log10";
    gFastMathLibTable["powfx"]       = "fast_pow";
    gFastMathLibTable["remainderfx"] = "fast_remainder";
    gFastMathLibTable["rintfx"]      = "fast_rint";
    gFastMathLibTable["roundfx"]     = "fast_round";
    gFastMathLibTable["sinfx"]       = "fast_sin";
    gFastMathLibTable["sqrtfx"]      = "fast_sqrt";
    gFastMathLibTable["tanfx"]       = "fast_tan";

    gAbsPrim       = new AbsPrim();
    gAcosPrim      = new AcosPrim();
    gTanPrim       = new TanPrim();
    gSqrtPrim      = new SqrtPrim();
    gSinPrim       = new SinPrim();
    gRintPrim      = new RintPrim();
    gRoundPrim     = new RoundPrim();
    gRemainderPrim = new RemainderPrim();
    gPowPrim       = new PowPrim();
    gMinPrim       = new MinPrim();
    gMaxPrim       = new MaxPrim();
    gLogPrim       = new LogPrim();
    gLog10Prim     = new Log10Prim();
    gFmodPrim      = new FmodPrim();
    gFloorPrim     = new FloorPrim();
    gFloorApproxPrim = new FloorApproxPrim();
    gExpPrim       = new ExpPrim();
    gExp10Prim     = new Exp10Prim();
    gCosPrim       = new CosPrim();
    gCeilPrim      = new CeilPrim();
    gCeilApproxPrim = new CeilApproxPrim();
    gAtanPrim      = new AtanPrim();
    gAtan2Prim     = new Atan2Prim();
    gAsinPrim      = new AsinPrim();
    // the hyperbolic functions : primitives without a word in the language, reached through
    // the declaration of the C function as a foreign function (propagate.cpp)
    gSinhPrim      = new SinhPrim();
    gCoshPrim      = new CoshPrim();
    gTanhPrim      = new TanhPrim();
    gAsinhPrim     = new AsinhPrim();
    gAcoshPrim     = new AcoshPrim();
    gAtanhPrim     = new AtanhPrim();

    BOXIDENT         = symbol("BoxIdent");
    BOXCUT           = symbol("BoxCut");
    BOXWAVEFORM      = symbol("BoxWaveform");
    BOXROUTE         = symbol("BoxRoute");
    BOXONDEMAND      = symbol("BoxOndemand");
    BOXUPSAMPLING    = symbol("BoxUpsampling");
    BOXDOWNSAMPLING  = symbol("BoxDownsampling");
    BOXINTERLEAVED   = symbol("BoxInterleaved");
    BOXONEOF         = symbol("BoxOneOf");
    BOXSPECTRAL      = symbol("BoxSpectral");
    BOXWIRE          = symbol("BoxWire");
    BOXSLOT          = symbol("BoxSlot");
    BOXSYMBOLIC      = symbol("BoxSymbolic");
    BOXSEQ           = symbol("BoxSeq");
    BOXPAR           = symbol("BoxPar");
    BOXREC           = symbol("BoxRec");
    BOXSPLIT         = symbol("BoxSplit");
    BOXMERGE         = symbol("BoxMerge");
    BOXIPAR          = symbol("BoxIPar");
    BOXISEQ          = symbol("BoxISeq");
    BOXISUM          = symbol("BoxISum");
    BOXIPROD         = symbol("BoxIProd");
    BOXABSTR         = symbol("BoxAbstr");
    BOXMODULATION    = symbol("BoxModulation");
    BOXAPPL          = symbol("BoxAppl");
    CLOSURE          = symbol("Closure");
    BOXERROR         = symbol("BoxError");
    BOXACCESS        = symbol("BoxAccess");
    BOXWITHLOCALDEF  = symbol("BoxWithLocalDef");
    BOXMODIFLOCALDEF = symbol("BoxModifLocalDef");
    BOXENVIRONMENT   = symbol("BoxEnvironment");
    BOXCOMPONENT     = symbol("BoxComponent");
    BOXLIBRARY       = symbol("BoxLibrary");
    IMPORTFILE       = symbol("ImportFile");
    BOXPRIM0         = symbol("BoxPrim0");
    BOXPRIM1         = symbol("BoxPrim1");
    BOXPRIM2         = symbol("BoxPrim2");
    BOXPRIM3         = symbol("BoxPrim3");
    BOXPRIM4         = symbol("BoxPrim4");
    BOXPRIM5         = symbol("BoxPrim5");
    BOXFFUN          = symbol("BoxFFun");
    BOXFCONST        = symbol("BoxFConst");
    BOXFVAR          = symbol("BoxFVar");
    BOXBUTTON        = symbol("BoxButton");
    BOXCHECKBOX      = symbol("BoxCheckbox");
    BOXHSLIDER       = symbol("BoxHSlider");
    BOXVSLIDER       = symbol("BoxVSlider");
    BOXNUMENTRY      = symbol("BoxNumEntry");
    BOXHGROUP        = symbol("BoxHGroup");
    BOXVGROUP        = symbol("BoxVGroup");
    BOXTGROUP        = symbol("BoxTGroup");
    BOXHBARGRAPH     = symbol("BoxHBargraph");
    BOXVBARGRAPH     = symbol("BoxVBargraph");
    BOXCASE          = symbol("BoxCase");
    BOXPATMATCHER    = symbol("BoxPatMatcher");
    BOXPATVAR        = symbol("BoxPatVar");
    BOXINPUTS        = symbol("BoxInputs");
    BOXOUTPUTS       = symbol("BoxOutputs");
    BOXSOUNDFILE     = symbol("boxSoundfile");
    BOXCONVOLVE      = symbol("boxConvolve");
    BOXMETADATA      = symbol("boxMetadata");

    DOCEQN      = symbol("DocEqn");
    DOCDGM      = symbol("DocDgm");
    DOCNTC      = symbol("DocNtc");
    DOCLST      = symbol("DocLst");
    DOCMTD      = symbol("DocMtd");
    DOCTXT      = symbol("DocTxt");
    BARRIER     = symbol("BARRIER");
    UIFOLDER    = symbol("uiFolder");
    UIWIDGET    = symbol("uiWidget");
    PATHROOT    = symbol("/");
    PATHPARENT  = symbol("..");
    PATHCURRENT = symbol(".");
    FFUN        = symbol("ForeignFunction");

    // The SIG* constructors are interned AND registered in the Signal
    // signature by the library, so they carry the dense opcodes signal
    // dispatch can use. The members below are references to sigs::g.
    sigs::initSignalSymbols();

    gMachineFloatSize      = sizeof(float);
    gMachineInt32Size      = sizeof(int);
    gMachineInt64Size      = sizeof(long int);
    gMachineDoubleSize     = sizeof(double);
    gMachineQuadSize       = sizeof(long double);
    gMachineFixedPointSize = gMachineFloatSize;
    gMachineBoolSize       = sizeof(bool);

    // Assuming we are compiling for a 64 bits machine
    gMachinePtrSize = sizeof(nullptr);
#if defined(ANDROID) && INTPTR_MAX == INT32_MAX
    // Hack for 32Bit Android Architectures ; sizeof(nullptr) == 4 but LLVM
    // DataLayout.GetPointerSize() == 8
    gMachinePtrSize *= 2;
#endif

    gMachineMaxStackSize = MAX_MACHINE_STACK_SIZE;

    gIntZone  = nullptr;
    gRealZone = nullptr;
}

// Part of the state that needs to be initialized between consecutive calls to Box/Signal API
// The tables of the code generators : the functions already declared in the generated
// code (getNumInputs, the math functions...). One compilation must not inherit them.
static void cleanupCodeGenerators()
{
#ifdef C_BUILD
    CInstVisitor::cleanup();
#endif
#ifdef CPP_BUILD
    CPPInstVisitor::cleanup();
#endif
#ifdef CODEBOX_BUILD
    CodeboxInstVisitor::cleanup();
#endif
#ifdef CSHARP_BUILD
    CSharpInstVisitor::cleanup();
#endif
#ifdef DLANG_BUILD
    DLangInstVisitor::cleanup();
#endif
#ifdef FIR_BUILD
    FIRInstVisitor::cleanup();
#endif
#ifdef JAVA_BUILD
    JAVAInstVisitor::cleanup();
#endif
#ifdef JULIA_BUILD
    JuliaInstVisitor::cleanup();
#endif
#ifdef JSFX_BUILD
    JSFXInstVisitor::cleanup();
#endif
#ifdef NNX_BUILD
    NNXInstVisitor::cleanup();
#endif
#ifdef LINEN_BUILD
    // LinenInstVisitor shares NNXBaseInstVisitor::gFunctionSymbolTable; clear it
    // for build configs where LINEN is enabled but NNX is not.
    LinenInstVisitor::cleanup();
#endif
#ifdef ASSEMBLYSCRIPT_BUILD
    AssemblyScriptInstVisitor::cleanup();
#endif
#ifdef TEMPLATE_BUILD
    TemplateInstVisitor::cleanup();
#endif
#ifdef RUST_BUILD
    RustInstVisitor::cleanup();
#endif
}

void global::reset()
{
    gAllWarning = false;
    gWarningMessages.clear();
    // the validity certificates of the previous compilation (the signal library state
    // lives across the calls of the Box/Signal API), and its normal forms
    sigs::g.gCertifiedSamples.clear();
    sigs::g.gCertificationWaivers.clear();
    gNormalForms.clear();
    // the names, the variable types and the declared functions of the previous generated code
    gIDCounters.clear();
    clearVarTypeTable();  // what DeclareVarInst::cleanup does, without gGlobal (set after the constructor)
    cleanupCodeGenerators();

    gResult          = nullptr;
    gExpandedDefList = nullptr;

    gDetailsSwitch    = false;
    gDrawSignals      = false;
    gDrawSuperNodes   = false;
    gSchedulingStrategy = 0;
    gDrawRetiming     = false;
    gDrawRouteFrame   = false;
    gShadowBlur       = false;  // note: svg2pdf doesn't like the blur filter
    gScaledSVG        = false;
    gSVGStepSamples   = 0;
    gSVGStepInput     = "1-1'";  // an impulse
    gSVGStepControls.clear();
    gSVGStepOffset = 0;
    gStripDocSwitch   = false;  // Strip <mdoc> content from doc listings.
    gFoldThreshold    = 25;
    gFoldComplexity   = 2;
    gMaxNameSize      = 40;
    gSimpleNames      = false;
    gSimplifyDiagrams = false;
    gMaxCopyDelay     = 16;    // Maximal delay too choose a copy representation
    gMaxDenseDelay    = 1024;  // Maximal delay too choose a dense representation
    gMinDensity       = 33;    // Minimal density d/100 to choose a dense representation

    gVectorSwitch      = false;
    gDeepFirstSwitch   = false;
    gVecSize           = 32;
    gVecSizeSet        = false;
    gVectorLoopVariant = 0;

    gOpenMPSwitch    = false;
    gOpenMPLoop      = false;
    gSchedulerSwitch = false;
    gOpenCLSwitch    = false;
    gCUDASwitch      = false;
    gGroupTaskSwitch = false;
    gFunTaskSwitch   = false;

    gUIMacroSwitch     = false;
    gRustNoTraitSwitch = false;
    gRustNoLibm        = false;

    gDumpNorm       = -1;
    gFTZMode        = 0;
    gHashLoadFactor = 0.7;
    tlib::setHashLoadFactor(gHashLoadFactor);
    gRangeUI        = true;
    gFreezeUI       = false;
    gEtaHarvest     = false;
    gEtaRegroup     = false;
    gStagingOps     = 0;
    gTempOps        = 0;
    gReassoc        = false;
    gCut            = false;
    gCutMin         = 200;
    gColumnFir      = true;
    gFFTFir         = 0;
    gRingPreload    = false;
    gPrintSignature = false;
    gLazySelect     = false;
    gSelectN        = false;
    gGateEquiv      = false;
    gEtaIterations  = 1;
    gLoopSplit      = false;
    gLowerSums          = false;
    gMatrixRows         = false;
    gIIRTransposed      = false;
    gLSSched        = 0;
    gLSRegisters    = 20;
    gLSWidth        = 4;
    gLSFuse         = false;
    gLSAdopt        = false;
    gLSFuseOps      = 1024;
    gMinDelay       = 0;
    gLSCl           = 20;
    gLSSpillW       = 4;
    gLSLoadW        = 1;

    gFloatSize      = 1;             // -single by default
    itv::programPrecision() = gFloatSize;  // the precision of the intervals follows it
    itv::minMaxNumber()     = false;       // the rule of every backend, set by processCmdline
    gFixedPointSize = AP_INT_MAX_W;  // Special -1 value will be used to generate fixpoint_t type
    gFixedPointMSB  = 0;
    gFixedPointLSB  = 0;

    gPrintFileListSwitch = false;
    gInlineArchSwitch    = false;

    gDSPStruct  = false;
    gLightMode  = false;
    gClang      = false;
    gNoVirtual  = false;
    gCheckTable = true;

    gMathExceptions = false;

    gClassName      = "mydsp";
    gSuperClassName = "dsp";
    gProcessName    = "process";

    gDSPFactory = nullptr;

    gInputString = "";
    gInputFiles.clear();

    // Backend configuration : default values
    gAllowForeignFunction = true;
    gAllowForeignConstant = true;
    gAllowForeignVar      = true;
    gComputeIOTA          = false;
    gFAUSTFLOAT2Internal  = false;
    gInPlace              = false;
    gStrictSelect         = false;
    gHasExp10             = false;
    gLoopVarInBytes       = false;
    gUseMemmove           = false;
    gWaveformInDSP        = false;
    gUseDefaultSound      = true;
    gHasTeeLocal          = false;
    gMathApprox           = false;
    gShareSums            = true;
    gExactWeights         = true;
    gScaleInPower         = true;
    gIntNarrowing         = true;
    gCallMemo             = true;
    gInlineMath           = true;
    gSettledRegime        = true;
    gReciprocals          = true;
    gGuardedTemps         = true;
    gMinCertifiedSeconds  = 10;
    gNoCert               = false;
    gSumLanes             = true;
    gLateTaps             = true;
    gFamilies             = true;
    gFamilySplit          = 24;
    gNeedManualPow        = true;
    gRemoveVarAddress     = false;
    gOneSample            = false;
    gOneSampleIO          = false;
    gExtControl           = false;
    gInlineTable          = false;
    gComputeMix           = false;
    gBool2Int             = false;
    gFastMathLib          = "";
    gNamespace            = "";
    gFullParentheses      = false;
    gCheckIntRange        = false;
    gReprC                = true;


    gLstDependenciesSwitch = true;  // mdoc listing management.
    gLstMdocTagsSwitch     = true;  // mdoc listing management.
    gLstDistributedSwitch  = true;  // mdoc listing management.


    gLatexDocSwitch = true;  // Only LaTeX outformat is handled for the moment.

    gFileNum = 0;

    gBoxCounter    = 0;
    gSignalCounter = 0;

#ifdef FIR_BUILD
    gStats.reset();  // Reset compiler statistics
#endif

    gDummyInput = 10000;

    gBoxSlotNumber = 0;
    gMemoryManager = -1;

    gLocalCausalityCheck = false;
    gCausality           = false;

    gFoldingFlag = false;
    gOccurrences = nullptr;
    gDevSuffix   = nullptr;

    gSTEP = 1;  // unique compilation step number

    gOutputLang = "";

#ifdef WASM_BUILD
    gWASMVisitor = nullptr;  // Will be (possibly) allocated in WebAssembly backend
    gWASTVisitor = nullptr;  // Will be (possibly) allocated in WebAssembly backend
#endif

#if defined(INTERP_BUILD) || defined(INTERP_COMP_BUILD)
    gInterpreterVisitor = nullptr;  // Will be (possibly) allocated in Interp backend
#endif

#ifdef JULIA_BUILD
    gJuliaVisitor = nullptr;  // Will be (possibly) allocated in Julia backend
#endif

#ifdef JSFX_BUILD
    gJSFXVisitor = nullptr;  // Will be (possibly) allocated in JSFX backend
#endif

#ifdef CMAJOR_BUILD
    gTableSizeVisitor = nullptr;  // Will be (possibly) allocated in Cmajor backend
#endif

#ifdef NNX_BUILD
    gNNXVisitor = nullptr;  // Will be (possibly) allocated in NNX backend
#endif

#ifdef ASSEMBLYSCRIPT_BUILD
    gAssemblyScriptVisitor = nullptr;  // Will be (possibly) allocated in AssemblyScript backend
#endif

#ifdef LINEN_BUILD
    gLinenVisitor = nullptr;  // Will be (possibly) allocated in Linen backend
#endif

#ifdef TEMPLATE_BUILD
    gTemplateVisitor = nullptr;  // Will be (possibly) allocated in Template backend
#endif

#ifdef CODEBOX_BUILD
    gCodeboxVisitor = nullptr;  // Will be (possibly) allocated in Codebox backend
#endif

    gHelpSwitch          = false;
    gVersionSwitch       = false;
    gLibDirSwitch        = false;
    gIncludeDirSwitch    = false;
    gArchDirSwitch       = false;
    gDspDirSwitch        = false;
    gPathListSwitch      = false;
    gGraphSwitch         = false;
    gDrawPSSwitch        = false;
    gDrawSVGSwitch       = false;
    gVHDLTrace           = false;
    gVHDLFloatEncoding   = false;
    gFPGAMemory          = 0;
    gFPGAMemoryThreshold = 4;
    gPrintXMLSwitch      = false;
    gPrintJSONSwitch     = false;
    gPrintDocSwitch      = false;
    gArchFile            = "";
    gExportDSP           = false;

    gTimeout = 120;  // Time out to abort compiler (in seconds)

    gErrorCount   = 0;
    gErrorMessage = "";

    // By default use "cpp" output
    gOutputLang =
        (getenv("FAUST_DEFAULT_BACKEND")) ? string(getenv("FAUST_DEFAULT_BACKEND")) : "cpp";
}

// Done after contructor since part of the following allocations need the "global" object to be
// fully built
void global::init()
{
    // Default init
    initFaustFloat();

    // the propagation memo of a previous compilation points to deleted trees
    clearPropagateMemo();

    gPureRoutingProperty   = new property<bool>();
    gSymbolicBoxProperty   = new property<Tree>();
    gEvalMemo              = new property2<Tree>();
    gPMMemo                = new property2<Tree>();
    gApplyMemo             = new property2<Tree>();
    gSimplifiedBoxProperty = new property<Tree>();
    gSymListProp           = new property<Tree>();

    // Essential predefined types
    gMemoizedTypes.clear();
    gAllocationCount        = 0;
    gMaskDelayLineThreshold = INT_MAX;

    // True by default but only usable with -lang ocpp backend
    gEnableFlag = true;

    // Predefined symbols CONS and NIL
    CONS = symbol("cons");
    NIL  = symbol("nil");
    // Predefined nil tree
    nil = tree(NIL);

    PROCESS = symbol("process");

    BOXTYPEPROP      = tree(symbol("boxTypeProp"));
    NUMERICPROPERTY  = tree(symbol("NUMERICPROPERTY"));
    DEFLINEPROP      = tree(symbol("DefLineProp"));
    USELINEPROP      = tree(symbol("UseLineProp"));
    SIMPLIFIED       = tree(symbol("sigSimplifiedProp"));
    DOCTABLES        = tree(symbol("DocTablesProp"));
    NULLENV          = tree(symbol("NullRenameEnv"));
    COLORPROPERTY    = tree(symbol("ColorProperty"));
    RECURSIVNESS     = tree(symbol("RecursivnessProp"));
    DEFNAMEPROPERTY  = tree(symbol("DEFNAMEPROPERTY"));
    NICKNAMEPROPERTY = tree(symbol("NICKNAMEPROPERTY"));
    BCOMPLEXITY      = tree("BCOMPLEXITY");
    LETRECBODY       = boxIdent("RECURSIVEBODY");

    // FAUSTfilename is defined in errormsg.cpp but must be redefined at each compilation.
    FAUSTfilename = "";
    FAUSTin       = nullptr;

    gLatexheaderfilename = "latexheader.tex";
    gDocTextsDefaultFile = "mathdoctexts-default.txt";

    gCurrentLocal = setlocale(LC_ALL, NULL);
    if (gCurrentLocal != NULL) {
        gCurrentLocal = strdup(gCurrentLocal);
    }

    // Setup standard "C" local
    // (workaround for a bug in bitcode generation :
    // http://lists.cs.uiuc.edu/pipermail/llvmbugs/2012-May/023530.html)
    setlocale(LC_ALL, "C");

    // Source file injection
    gInjectFlag = false;  // inject an external source file into the architecture file
    gInjectFile = "";     // instead of a compiled dsp file

    // Create type declaration for external 'soundfile' type
    // (fields order has to match the Soundfile::kBuffers... enum in dsp_aux.hh)
    vector<NamedTyped*> sf_type_fields;
    sf_type_fields.push_back(IB::genNamedTyped("fBuffers", IB::genBasicTyped(Typed::kVoid_ptr)));
    sf_type_fields.push_back(IB::genNamedTyped("fLength", IB::genBasicTyped(Typed::kInt32_ptr)));
    sf_type_fields.push_back(IB::genNamedTyped("fSR", IB::genBasicTyped(Typed::kInt32_ptr)));
    sf_type_fields.push_back(IB::genNamedTyped("fOffset", IB::genBasicTyped(Typed::kInt32_ptr)));
    sf_type_fields.push_back(IB::genNamedTyped("fChannels", IB::genInt32Typed()));
    sf_type_fields.push_back(IB::genNamedTyped("fParts", IB::genInt32Typed()));
    sf_type_fields.push_back(IB::genNamedTyped("fIsDouble", IB::genInt32Typed()));
    gExternalStructTypes[Typed::kSound] =
        IB::genDeclareStructTypeInst(IB::genStructTyped("Soundfile", sf_type_fields));

    // The structure of the responses of a convolve element (fields order as in Typed::ConvolveField)
    vector<NamedTyped*> conv_type_fields;
    conv_type_fields.push_back(IB::genNamedTyped("fCurrent", IB::genInt32Typed()));
    conv_type_fields.push_back(IB::genNamedTyped("fCount", IB::genInt32Typed()));
    conv_type_fields.push_back(IB::genNamedTyped("fData", IB::genBasicTyped(Typed::kVoid_ptr)));
    gExternalStructTypes[Typed::kConvolve] =
        IB::genDeclareStructTypeInst(IB::genStructTyped("Convolve", conv_type_fields));

    // Foreign math functions supported by the Interp, Cmajor, codebox, wasm/wast backends
    gMathForeignFunctions["acoshf"] = true;
    gMathForeignFunctions["acosh"]  = true;
    gMathForeignFunctions["acoshl"] = true;

    gMathForeignFunctions["asinhf"] = true;
    gMathForeignFunctions["asinh"]  = true;
    gMathForeignFunctions["asinhl"] = true;

    gMathForeignFunctions["atanhf"] = true;
    gMathForeignFunctions["atanh"]  = true;
    gMathForeignFunctions["atanhl"] = true;

    gMathForeignFunctions["coshf"] = true;
    gMathForeignFunctions["cosh"]  = true;
    gMathForeignFunctions["coshl"] = true;

    gMathForeignFunctions["sinhf"] = true;
    gMathForeignFunctions["sinh"]  = true;
    gMathForeignFunctions["sinhl"] = true;

    gMathForeignFunctions["tanhf"] = true;
    gMathForeignFunctions["tanh"]  = true;
    gMathForeignFunctions["tanhl"] = true;

    gMathForeignFunctions["isnanf"] = true;
    gMathForeignFunctions["isnan"]  = true;
    gMathForeignFunctions["isnanl"] = true;

    gMathForeignFunctions["isinff"] = true;
    gMathForeignFunctions["isinf"]  = true;
    gMathForeignFunctions["isinfl"] = true;

    gMathForeignFunctions["copysignf"] = true;
    gMathForeignFunctions["copysign"]  = true;
    gMathForeignFunctions["copysignl"] = true;

    // internal state during drawing.
    // These are the first trees built, before any program, and hash-consing
    // reuses them in every program : the node -1, for one, keeps forever the
    // serial it receives here. Two node-creating arguments in one call are
    // evaluated in the order the C++ compiler picks, so they are sequenced,
    // left to right, one creation per statement.
    {
        Tree wire = boxWire();
        Tree m1i  = boxInt(-1);
        Tree p0   = boxPar(wire, m1i);
        Tree mul  = boxPrim2(sigMul);
        gInverter[0] = boxSeq(p0, mul);
        Tree p1      = boxPar(m1i, wire);
        gInverter[1] = boxSeq(p1, mul);
        Tree m1f     = boxReal(-1.0);
        Tree p2      = boxPar(wire, m1f);
        gInverter[2] = boxSeq(p2, mul);
        Tree p3      = boxPar(m1f, wire);
        gInverter[3] = boxSeq(p3, mul);
        Tree z0i     = boxInt(0);
        Tree p4      = boxPar(z0i, wire);
        Tree sub     = boxPrim2(sigSub);
        gInverter[4] = boxSeq(p4, sub);
        Tree z0f     = boxReal(0.0);
        Tree p5      = boxPar(z0f, wire);
        gInverter[5] = boxSeq(p5, sub);
    }
}

string global::printFloat()
{
    switch (gFloatSize) {
        case 1:
            return "-single ";
        case 2:
            return "-double ";
        case 3:
            return "-quad ";
        case 4:
            return "-fx -fx-size " + std::to_string(gFixedPointSize) + " ";
        default:
            faustassert(false);
            return "";
    }
}

namespace {

// The backends, as the matrix of the scoped options tells them apart (the field 'backends' of
// a row is a union of these bits). ocpp is compiled by the old generator (ScalarCompiler,
// compileOCPP), every other backend by the FIR generator (InstructionsCompiler, or
// DAGInstructionsCompiler under -vec, -sch and -omp). kOtherBackend stands for every FIR backend
// but C and C++ : no row has it today, a row that gives it applies its option in all of them.
enum : unsigned {
    kCppBackend   = 1u << 0,
    kCBackend     = 1u << 1,
    kOcppBackend  = 1u << 2,
    kOtherBackend = 1u << 3  // every other FIR backend
};

unsigned backendOf(const string& lang)
{
    if (lang == "cpp") {
        return kCppBackend;
    } else if (lang == "c") {
        return kCBackend;
    } else if (lang == "ocpp") {
        return kOcppBackend;
    } else {
        return kOtherBackend;
    }
}

// real numbers in float, double or quad, not in fixed point
bool floatingReals(const global& g)
{
    return (g.gFloatSize >= 1) && (g.gFloatSize <= 3);
}

// the scalar loop of the FIR generator : neither -vec, nor the scheduler, nor OpenMP
bool firScalarLoop(const global& g)
{
    return !g.gVectorSwitch && !g.gSchedulerSwitch && !g.gOpenMPSwitch;
}

// ocpp splits its loops under -ls, and under -vec, which compileOCPP routes to -ls : read from
// the options themselves, the answer is the same before and after compileOCPP
bool ocppSplits(const global& g)
{
    return g.gLoopSplit || g.gVectorSwitch;
}

// one at least of the functions that -im writes without a call of the libm (kInlineMathNames,
// xtendedCodegen.cpp) is left to it by -fm, which replaces the others by the choice of the user
bool someInlineMathFunction(const global& g)
{
    for (const char* fun : {"sinf", "cosf", "tanhf"}) {
        if ((g.gFastMathLib == "") || (g.gFastMathLibTable.find(fun) == g.gFastMathLibTable.end())) {
            return true;
        }
    }
    return false;
}

// A predicate on the options of the compilation : a pure function of gGlobal, which keeps no
// state, so a generator that asks early (in prepare) and printCompilationOptions, which writes
// the options once the code is compiled, get the same answer.
using Needs = bool (*)(const global&);
using SO    = global::ScopedOption;

// One row of the matrix : one scoped option, six fields.
struct ScopedOptionRow {
    SO          option;     // the option of the row, the same as its index in kScopedOptions
    const char* flag;       // its name in compile_options ; printCompilationOptions writes its
                            // parameter after it, if it has one (-stage N, -temp N, -mindelay N,
                            // the -ls-... of -ls, -fam-split N after -fam)
    Needs       asked;      // the option is on : given on the command line, or on by default
    unsigned    backends;   // the backends that apply it (kCppBackend...) ; the others ignore it
    Needs       firNeeds;   // what the FIR generator needs besides, for the bits kCppBackend,
                            // kCBackend and kOtherBackend (nullptr : nothing)
    Needs       ocppNeeds;  // what the old generator needs besides, for the bit kOcppBackend
                            // (nullptr : nothing)
};

// The matrix of the scoped options : the options that only some backends apply, or only under
// some other options.
//
// Shape : one row per enumerator of global::ScopedOption, in its order, so that the row of an
// option is kScopedOptions[size_t(option)]. The static_assert below checks the number of rows,
// optionApplies checks at each call that the row found is the row of the option asked.
//
// Reading : for the backend of the compilation (backendOf(gOutputLang)), the option applies when
//     asked(g) && (backends & backend) && needs(g)
// where needs is ocppNeeds in ocpp, firNeeds in any other backend, and a nullptr needs nothing.
// The three columns of a row thus read : is it on, in which backends, under which other options
// of the generator of this backend.
//
// Who reads it :
// - global::optionApplies is the only reader ; the generators call it before they apply a scoped
//   option, printCompilationOptions before it names one in compile_options. What is applied and
//   what is named cannot diverge.
// - Every scoped option goes through optionApplies at each place that decides it :
//     -mc   generateXtended of both generators (the call memo) ;
//     -im   xtendedCodegen::inlineMathVersion, shared ;
//     -st   compileMultiSignal of InstructionsCompiler, compileMultiSignalAux of ScalarCompiler ;
//     -gt   the prepare of both generators (selectGuards) ;
//     -fam  ScalarCompiler::prepare (ComputeForm) and planFamilies (compile_fam.cpp) ;
//     -selectn, -iirt, -lazyselect, -stage, -temp, -reassoc, -rp, -gatequiv, -mindelay, -lsum,
//     -mxr  ScalarCompiler ;
//     -fpga-mem-th  the code container, which reads the threshold under -mem1 to -mem3 ;
//     -ls   ScalarCompiler and Klass (the loop-split emission), and irmErrorFormApplies
//           (irmErrorForm.hh), shared, for the error form of the smoothers.
//   The thresholds of -stage, -temp, -mindelay, -fam-split and -fpga-mem-th are read for their
//   value, once optionApplies said yes. Two reads remain, which decide nothing : the markings
//   of the shared compute form (markSettlingCalls, markPairedCalls) follow the flags and only
//   set properties, the emission follows the matrix ; compileOCPP turns -ls on under -vec.
//   tests/compile-tests/scoped-options.py refuses any other read of these flags in the sources.
//
// Adding a scoped option : an enumerator in global::ScopedOption, its row here at the same
// place, optionApplies at every place that applies it, scoped(...) in printCompilationOptions,
// and in tests/compile-tests/scoped-options.py its flag in SCOPED_FLAGS (or VALUE_FLAGS) and a
// row in ROWS with a program whose code it changes. That test checks
// the matrix against the code of every backend : the code changes exactly when compile_options
// names the option, and each option applies where APPLIES_AT says it must.
const ScopedOptionRow kScopedOptions[] = {
    {SO::kCallMemo, "-mc", [](const global& g) { return g.gCallMemo; },
     kCppBackend | kCBackend | kOcppBackend,
     [](const global& g) { return firScalarLoop(g) && floatingReals(g); },
     [](const global& g) { return !ocppSplits(g) && floatingReals(g); }},
    {SO::kInlineMath, "-im", [](const global& g) { return g.gInlineMath; },
     kCppBackend | kCBackend | kOcppBackend,
     [](const global& g) { return (g.gFloatSize == 1) && someInlineMathFunction(g); },
     [](const global& g) { return (g.gFloatSize == 1) && someInlineMathFunction(g); }},
    {SO::kSettledRegime, "-st", [](const global& g) { return g.gSettledRegime; },
     kCppBackend | kCBackend | kOcppBackend,
     [](const global& g) {
         return firScalarLoop(g) && !g.gOneSample && !g.gOneSampleIO && floatingReals(g);
     },
     [](const global& g) {
         return !ocppSplits(g) && !g.gSchedulerSwitch && !g.gOpenMPSwitch && floatingReals(g);
     }},
    // a temporary is guarded where the scalar loop stores it (generateVariableStore) : not in
    // the vectors of -vec, -sch and -omp. In ocpp, under -ls as well : its loops do not guard,
    // but -ls falls back to the classic emission on many programs (a waveform, a table read
    // and written...), which guards ; -lazyselect guards the branches themselves
    {SO::kGuardedTemps, "-gt", [](const global& g) { return g.gGuardedTemps; },
     kCppBackend | kCBackend | kOcppBackend,
     [](const global& g) { return !g.gStrictSelect && firScalarLoop(g); },
     [](const global& g) { return !g.gLazySelect && !g.gStrictSelect; }},
    {SO::kFamilies, "-fam", [](const global& g) { return g.gFamilies; }, kOcppBackend, nullptr,
     [](const global& g) { return !ocppSplits(g); }},
    {SO::kLazySelect, "-lazyselect", [](const global& g) { return g.gLazySelect; }, kOcppBackend,
     nullptr, nullptr},
    // a dispatch is rebuilt where the classic emission stores a sample-rate root : under -ls as
    // well, for the programs where -ls falls back to the classic emission
    {SO::kSelectN, "-selectn", [](const global& g) { return g.gSelectN; }, kOcppBackend, nullptr,
     nullptr},
    // the emitter of -ls knows only the direct form
    {SO::kIIRTransposed, "-iirt", [](const global& g) { return g.gIIRTransposed; }, kOcppBackend,
     nullptr, [](const global& g) { return !ocppSplits(g); }},
    // -vec in ocpp is -ls (compileOCPP)
    {SO::kLoopSplit, "-ls", [](const global& g) { return ocppSplits(g); }, kOcppBackend, nullptr,
     nullptr},
    {SO::kStaging, "-stage", [](const global& g) { return g.gStagingOps > 0; }, kOcppBackend,
     nullptr, nullptr},
    {SO::kTemps, "-temp", [](const global& g) { return g.gTempOps > 0; }, kOcppBackend, nullptr,
     nullptr},
    {SO::kReassoc, "-reassoc", [](const global& g) { return g.gReassoc; }, kOcppBackend, nullptr,
     nullptr},
    {SO::kRingPreload, "-rp", [](const global& g) { return g.gRingPreload; }, kOcppBackend,
     nullptr, nullptr},
    {SO::kGateEquiv, "-gatequiv", [](const global& g) { return g.gGateEquiv; }, kOcppBackend,
     nullptr, nullptr},
    {SO::kMinDelay, "-mindelay", [](const global& g) { return g.gMinDelay > 0; }, kOcppBackend,
     nullptr, nullptr},
    {SO::kLowerSums, "-lsum", [](const global& g) { return g.gLowerSums; }, kOcppBackend, nullptr,
     nullptr},
    // the matrix rows stay whole through the lowering of -lsum, for the row regime of -ls
    {SO::kMatrixRows, "-mxr", [](const global& g) { return g.gMatrixRows; }, kOcppBackend, nullptr,
     [](const global& g) { return g.gLowerSums || ocppSplits(g); }},
    // the threshold of the arrays moved to iZone and fZone by the memory manager (code_container)
    {SO::kFPGAMemThresh, "-fpga-mem-th", [](const global& g) { return g.gFPGAMemoryThreshold > 0; },
     kCppBackend | kCBackend | kOtherBackend, [](const global& g) { return g.gMemoryManager >= 1; },
     nullptr},
    // the classic scalar loop of ocpp cut in two loops per chunk (LA-COUPE-DANS-LE-SCALAIRE) :
    // not under -ls, whose emission builds its own loops, nor under -sch or -omp
    {SO::kCut, "-cut", [](const global& g) { return g.gCut; }, kOcppBackend,
     nullptr,
     [](const global& g) { return !ocppSplits(g) && !g.gSchedulerSwitch && !g.gOpenMPSwitch; }},
    // the classic scalar loop of ocpp around a FIR computed by columns (LE-FIR-PAR-COLONNES) :
    // not under the emissions that build their own loops ; vectors of float or double only ; not
    // under -inpl, where an output written by the first loop is the input the last one would read
    {SO::kColumnFir, "-fircol", [](const global& g) { return g.gColumnFir; }, kOcppBackend,
     nullptr,
     [](const global& g) {
         return !ocppSplits(g) && !g.gSchedulerSwitch && !g.gOpenMPSwitch &&
                (g.gFloatSize == 1 || g.gFloatSize == 2) && !g.gInPlace;
      }},
    // a long FIR of constant coefficients computed by the construction of convolve
    // (LA-CONVOLUTION-PARTITIONNEE, "Un très long FIR") : in the classic scalar loop, which alone
    // emits the construction, in single or double precision, with static tables in the class
    {SO::kFFTFir, "-fftfir", [](const global& g) { return g.gFFTFir > 0; }, kOcppBackend, nullptr,
     [](const global& g) {
         return !ocppSplits(g) && !g.gVectorSwitch && !g.gSchedulerSwitch && !g.gOpenMPSwitch && !g.gCut &&
                g.gMemoryManager < 0 && (g.gFloatSize == 1 || g.gFloatSize == 2);
     }},
};

static_assert(sizeof(kScopedOptions) / sizeof(kScopedOptions[0]) == size_t(SO::kCount),
              "one row of kScopedOptions per scoped option");

}  // namespace

/**
 * Whether this compilation applies a scoped option : the option is on, the backend of the
 * compilation is one of those that apply it, and the other options give its generator what it
 * needs. The answer reads the row of the option in kScopedOptions.
 *
 * @param option the scoped option asked about
 * @return true when the generator of this compilation applies the option, and then only :
 *         false for an option that is off, for a backend that ignores it (-fam in cpp, -mc in
 *         Rust...), and for a context that excludes it (-st under -vec, -im in double, -gt
 *         under -ls...)
 *
 * The answer, in three steps :
 * 1. the row : kScopedOptions[option], whose field 'option' must be the option itself (the rows
 *    follow the order of ScopedOption ; a row out of place stops the compiler here) ;
 * 2. the option is on (row.asked) and the backend of the compilation, backendOf(gOutputLang),
 *    is one of the backends of the row : if not, false ;
 * 3. what the generator of this backend needs besides : ocppNeeds in ocpp, compiled by the old
 *    generator, firNeeds in any other backend, compiled by the FIR generator. A null predicate
 *    needs nothing : true.
 *
 * Properties the callers rely on :
 * - It is pure : it reads gOutputLang and the options of gGlobal, writes nothing and keeps
 *   nothing between calls, so libfaust may run compilations one after the other.
 * - It gives one answer for the whole compilation, once global::processCmdline has parsed the
 *   options and adjusted the related ones : the prepare of a generator, its emission and
 *   printCompilationOptions, called once the code is compiled, agree. The one option that the
 *   compilation changes, -ls, which compileOCPP turns on under -vec, is read with -vec by
 *   ocppSplits, so the answer does not move.
 * - It is cheap (an array access and at most three calls), which matters at the places that
 *   ask for every signal (generateXtended, conditionAnnotation, generateCode).
 *
 * The contract it makes : a generator applies a scoped option only where optionApplies says so,
 * and printCompilationOptions names the option only then. So every place that decides a scoped
 * option asks optionApplies, never the flag alone. tests/compile-tests/scoped-options.py checks
 * the contract twice : in the sources, where no other read of these flags may decide an option,
 * and on the code of every backend.
 */
bool global::optionApplies(ScopedOption option) const
{
    // 1. the row of the option
    const ScopedOptionRow& row = kScopedOptions[size_t(option)];
    faustassert(row.option == option);
    // 2. on, and in one of the backends of the row
    const unsigned backend = backendOf(gOutputLang);
    if (!row.asked(*this) || !(row.backends & backend)) {
        return false;
    }
    // 3. what the generator of this backend needs besides
    const Needs needs = (backend == kOcppBackend) ? row.ocppNeeds : row.firNeeds;
    return (needs == nullptr) || needs(*this);
}

void global::printCompilationOptions(stringstream& dst, bool backend)
{
    // a scoped option is named only when this backend applies it (kScopedOptions)
    auto scoped = [&](ScopedOption option) {
        if (!optionApplies(option)) {
            return false;
        }
        dst << kScopedOptions[size_t(option)].flag << " ";
        return true;
    };
    if (gArchFile != "") {
        dst << "-a " << gArchFile << " ";
    }
    if (backend) {
#ifdef LLVM_BUILD
        if (gOutputLang == "llvm") {
            dst << "-lang " << gOutputLang << " " << LLVM_VERSION << " ";
        } else {
            dst << "-lang " << gOutputLang << " ";
        }
#else
        dst << "-lang " << gOutputLang << " ";
#endif
    }
    if (gInlineArchSwitch) {
        dst << "-i ";
    }
    if (gInPlace) {
        dst << "-inpl ";
    }
    if (gStrictSelect) {
        dst << "-sts ";
    }
    if (gFPGAMemory > 0) {
        dst << "-fpga-mem " << gFPGAMemory << " ";
    }
    if (scoped(SO::kFPGAMemThresh)) {
        dst << gFPGAMemoryThreshold << " ";
    }
    if (gOneSample) {
        dst << "-os ";
    }
    if (gLightMode) {
        dst << "-light ";
    }
    if (gMemoryManager >= 0) {
        dst << "-mem" << gMemoryManager << " ";
    }
    if (gComputeMix) {
        dst << "-cm ";
    }
    if (gInlineTable) {
        dst << "-it ";
    }
    if (gRangeUI) {
        dst << "-rui ";
    }
    if (gEtaRegroup) {
        dst << "-etar ";
    }
    if (scoped(SO::kStaging)) {
        dst << gStagingOps << " ";
    }
    if (scoped(SO::kTemps)) {
        dst << gTempOps << " ";
    }
    scoped(SO::kReassoc);
    if (scoped(SO::kCut)) {
        dst << "-cut-min " << gCutMin << " ";
        if (gVecSizeSet && !gVectorSwitch) {
            dst << "-vs " << gVecSize << " ";
        }
    }
    scoped(SO::kColumnFir);
    if (scoped(SO::kFFTFir)) {
        dst << gFFTFir << " ";
    }
    scoped(SO::kRingPreload);
    scoped(SO::kGateEquiv);
    scoped(SO::kLazySelect);
    scoped(SO::kSelectN);
    scoped(SO::kIIRTransposed);
    scoped(SO::kLowerSums);
    scoped(SO::kMatrixRows);
    if (gEtaHarvest) {
        dst << "-etai " << gEtaIterations << " ";
    }
    if (scoped(SO::kMinDelay)) {
        dst << gMinDelay << " ";
    }
    if (scoped(SO::kLoopSplit)) {
        static const char* schedNames[] = {"df", "bf", "model", "layers", "cs2", "cs2b"};
        dst << "-ls-sched " << schedNames[gLSSched] << " -ls-R " << gLSRegisters << " -ls-U "
            << gLSWidth << " ";
        if (gLSFuse) {
            dst << "-ls-fuse -ls-fuse-ops " << gLSFuseOps << " -ls-cl " << gLSCl
                << " -ls-spill " << gLSSpillW << " -ls-load " << gLSLoadW << " ";
        }
    }
    if (gNoVirtual) {
        dst << "-nvi ";
    }
    if (gFullParentheses) {
        dst << "-fp ";
    }
    if (gCheckIntRange) {
        dst << "-cir ";
    }
    if (gExtControl) {
        dst << "-ec ";
    }
    dst << "-ct " << gCheckTable << " ";
    if (gMathApprox) {
        dst << "-mapp ";
    }
    if (gShareSums) {
        dst << "-shs ";
    }
    if (gExactWeights) {
        dst << "-xw ";
    }
    if (gScaleInPower) {
        dst << "-sip ";
    }
    if (gIntNarrowing) {
        dst << "-in ";
    }
    scoped(SO::kCallMemo);
    scoped(SO::kInlineMath);
    scoped(SO::kSettledRegime);
    if (gReciprocals) {
        dst << "-rcp ";
    }
    scoped(SO::kGuardedTemps);
    if (gMinCertifiedSeconds != 10) {
        dst << "-mcs " << gMinCertifiedSeconds << " ";
    }
    if (gNoCert) {
        dst << "-nocert ";
    }
    if (gSumLanes) {
        dst << "-sl ";
    }
    if (gLateTaps) {
        dst << "-lt ";
    }
    if (scoped(SO::kFamilies)) {
        dst << "-fam-split " << gFamilySplit << " ";
    }
    if (gMathExceptions) {
        dst << "-me ";
    }
    if (gFastMathLib != "") {
        dst << "-fm " << gFastMathLib << " ";
    }
    if (gVHDLTrace) {
        dst << "-vhdl-trace";
    }
    if (gVHDLFloatEncoding) {
        dst << "-vhdl-float";
    }
    if (gClassName != "mydsp") {
        dst << "-cn " << gClassName << " ";
    }
    if (gSuperClassName != "dsp") {
        dst << "-scn " << gSuperClassName << " ";
    }
    if (gProcessName != "process") {
        dst << "-pn " << gProcessName << " ";
    }
    if (gMaskDelayLineThreshold != INT_MAX) {
        dst << "-dtl " << gMaskDelayLineThreshold << " ";
    }
    dst << "-es " << gEnableFlag << " ";
    if (gHasExp10) {
        dst << "-exp10 ";
    }
    if (gSchedulerSwitch) {
        dst << "-sch ";
    }
    if (gOpenMPSwitch) {
        dst << "-omp " << ((gOpenMPLoop) ? "-pl " : "");
    }
    dst << "-mcd " << gMaxCopyDelay << " ";
    dst << "-mdd " << gMaxDenseDelay << " ";
    dst << "-mdy " << gMinDensity << " ";
    if (gUIMacroSwitch) {
        dst << "-uim ";
    }
    dst << printFloat();
    dst << "-ftz " << gFTZMode << " ";
    if (gVectorSwitch) {
        dst << "-vec "
            << "-lv " << gVectorLoopVariant << " "
            << "-vs " << gVecSize << " " << ((gFunTaskSwitch) ? "-fun " : "")
            << ((gGroupTaskSwitch) ? "-g " : "") << ((gDeepFirstSwitch) ? "-dfs " : "");
    }

    // Add 'compile_options' metadata : the options of this compilation only. A
    // metadata string is copied as is into the string literals of the generated
    // code, which is why the lexer refuses a backslash in a source string. The -a
    // path is the part of this line that can bring one, as the separator of a
    // Windows path, where "\s" or "\o" would then be read as escape sequences.
    // Windows accepts '/' as well.
    string res = dst.str();
    std::replace(res.begin(), res.end(), '\\', '/');
    gMetaDataSet[tree("compile_options")].clear();
    gMetaDataSet[tree("compile_options")].insert(tree("\"" + res.substr(0, res.size() - 1) + "\""));
}

string global::printCompilationOptions1()
{
    stringstream dst;
    printCompilationOptions(dst, true);
    string res = dst.str();
    return res.substr(0, res.size() - 1);
}

void global::initTypeSizeMap()
{
    // Init type size table (in bytes)
    gTypeSizeMap[Typed::kFloat]         = gMachineFloatSize;
    gTypeSizeMap[Typed::kFloat_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kFloat_ptr_ptr] = gMachinePtrSize;
    gTypeSizeMap[Typed::kFloat_vec]     = gMachineFloatSize * gVecSize;
    gTypeSizeMap[Typed::kFloat_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kDouble]         = gMachineDoubleSize;
    gTypeSizeMap[Typed::kDouble_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kDouble_ptr_ptr] = gMachinePtrSize;
    gTypeSizeMap[Typed::kDouble_vec]     = gMachineDoubleSize * gVecSize;
    gTypeSizeMap[Typed::kDouble_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kQuad]         = gMachineQuadSize;
    gTypeSizeMap[Typed::kQuad_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kQuad_ptr_ptr] = gMachinePtrSize;
    gTypeSizeMap[Typed::kQuad_vec]     = gMachineQuadSize * gVecSize;
    gTypeSizeMap[Typed::kQuad_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kFixedPoint]         = gMachineFixedPointSize;
    gTypeSizeMap[Typed::kFixedPoint_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kFixedPoint_ptr_ptr] = gMachinePtrSize;
    gTypeSizeMap[Typed::kFixedPoint_vec]     = gMachineFixedPointSize * gVecSize;
    gTypeSizeMap[Typed::kFixedPoint_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kInt32]         = gMachineInt32Size;
    gTypeSizeMap[Typed::kInt32_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kInt32_vec]     = gMachineInt32Size * gVecSize;
    gTypeSizeMap[Typed::kInt32_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kInt64]         = gMachineInt64Size;
    gTypeSizeMap[Typed::kInt64_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kInt64_vec]     = gMachineInt64Size * gVecSize;
    gTypeSizeMap[Typed::kInt64_vec_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kBool]         = gMachineBoolSize;
    gTypeSizeMap[Typed::kBool_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kBool_vec]     = gMachineBoolSize * gVecSize;
    gTypeSizeMap[Typed::kBool_vec_ptr] = gMachinePtrSize;

    // Takes the type of internal real
    gTypeSizeMap[Typed::kFloatMacro]         = gTypeSizeMap[itfloat()];
    gTypeSizeMap[Typed::kFloatMacro_ptr]     = gMachinePtrSize;
    gTypeSizeMap[Typed::kFloatMacro_ptr_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kVoid_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kObj_ptr]   = gMachinePtrSize;
    gTypeSizeMap[Typed::kSound_ptr] = gMachinePtrSize;

    // two integers and a pointer
    gTypeSizeMap[Typed::kConvolve]     = 2 * gMachineInt32Size + gMachinePtrSize;
    gTypeSizeMap[Typed::kConvolve_ptr] = gMachinePtrSize;

    gTypeSizeMap[Typed::kUint_ptr]  = gMachinePtrSize;
}

int global::audioSampleSize()
{
    return int(pow(2.f, float(gFloatSize + 1)));
}

#ifdef LLVM_BUILD
// The LLVM backend links a foreign function by its name alone, among the symbols of the host
// process : a program must not reach the functions that act on the host (exit, abort, kill...).
// The check is therefore on the name of the function, never on the header file, which the
// program writes itself. Only functions whose parameters are all numbers are listed : a Faust
// argument is an int or a real, and passed to a pointer parameter (frexp, modf, remquo, nan...)
// it would let the function read or write at an address chosen by the program.
static bool isLinkableLibcFunction(const string& name)
{
    // C99 <math.h>, also with the 'f' (float) and 'l' (long double) suffixes
    static const set<string> math = {
        "acos",   "asin",      "atan",   "atan2",     "cos",      "sin",       "tan",
        "acosh",  "asinh",     "atanh",  "cosh",      "sinh",     "tanh",      "exp",
        "exp2",   "expm1",     "log",    "log10",     "log1p",    "log2",      "logb",
        "ilogb",  "ldexp",     "scalbn", "scalbln",   "pow",      "sqrt",      "cbrt",
        "hypot",  "fabs",      "erf",    "erfc",      "lgamma",   "tgamma",    "ceil",
        "floor",  "trunc",     "round",  "lround",    "llround",  "rint",      "lrint",
        "llrint", "nearbyint", "fmod",   "remainder", "copysign", "nextafter", "nexttoward",
        "fdim",   "fmax",      "fmin",   "fma"};
    // POSIX Bessel functions, in double only
    static const set<string> bessel = {"j0", "j1", "jn", "y0", "y1", "yn"};
    // <stdlib.h> : absolute values, and pseudo-random generators that change only their own state
    static const set<string> stdlib = {"abs", "labs", "llabs", "rand", "random", "arc4random"};

    if (math.count(name) || bessel.count(name) || stdlib.count(name)) {
        return true;
    }
    char last = name.empty() ? 0 : name.back();
    return (last == 'f' || last == 'l') && math.count(name.substr(0, name.size() - 1)) > 0;
}
#endif

bool global::hasForeignFunction(const string& name, const string& inc_file)
{
#ifdef LLVM_BUILD
    // LLVM backend links the C library functions of isLinkableLibcFunction, whatever header file
    // the program names, and the functions the host registered with registerForeignFunction
    bool is_ff       = llvm_dsp_factory_aux::gForeignFunctions.count(name) > 0;
    bool is_linkable = (gOutputLang == "llvm") && (isLinkableLibcFunction(name) || is_ff);
#else
    bool is_linkable = false;
#endif
    bool internal_math_ff =
        ((gOutputLang == "llvm") || startWith(gOutputLang, "wast") ||
         startWith(gOutputLang, "wasm") || (gOutputLang == "interp") ||
         startWith(gOutputLang, "cmajor") || startWith(gOutputLang, "codebox") ||
         (gOutputLang == "dlang") || (gOutputLang == "csharp") || (gOutputLang == "rust") ||
         (gOutputLang == "julia") || startWith(gOutputLang, "jsfx") || isPythonBackend() ||
         (gOutputLang == "asc") || (gOutputLang == "java"));

    return (internal_math_ff &&
            (gMathForeignFunctions.find(name) != gMathForeignFunctions.end())) ||
           is_linkable;
}

BasicTyped* global::genBasicTyped(Typed::VarType type)
{
    // Possibly force FAUSTFLOAT type (= kFloatMacro) to internal real
    Typed::VarType new_type =
        ((type == Typed::kFloatMacro) && gFAUSTFLOAT2Internal) ? itfloat() : type;

    // If not defined, add the type in the table
    if (gTypeTable.find(new_type) == gTypeTable.end()) {
        gTypeTable[new_type] = new BasicTyped(new_type);
    }
    return gTypeTable[new_type];
}

void global::clearVarTypeTable()
{
    gVarTypeTable.clear();
}

Typed* global::findVarType(const string& name) const
{
    auto it = gVarTypeTable.find(name);
    return (it != gVarTypeTable.end()) ? it->second : nullptr;
}

void global::registerVarType(const string& name, Typed* type)
{
    gVarTypeTable[name] = type;
}

void global::setVarType(const string& name, Typed::VarType type)
{
    registerVarType(name, genBasicTyped(type));
}

Typed::VarType global::getVarType(const string& name)
{
    Typed* var_type = findVarType(name);
    faustassert(var_type);
    return var_type->getType();
}

global::~global()
{
    // Release the memoized types of the signal library state while the
    // AudioType objects are still alive (destroyed by tlib::cleanup below);
    // the static sigs::g must not keep stale pointers.
    gMemoizedTypes.clear();
    gSymListProp   = nullptr;

    // the propagation memo points to the trees that tlib::cleanup deletes
    clearPropagateMemo();

    tlib::cleanup();
    BasicTyped::cleanup();
    DeclareVarInst::cleanup();
    setlocale(LC_ALL, gCurrentLocal);
    free(gCurrentLocal);

    cleanupCodeGenerators();
}

void global::allocate()
{
    gGlobal = new global();
    gGlobal->init();
}

void global::destroy()
{
#ifdef EMCC
    if (faustexception::gJSExceptionMsg) {
        free((void*)faustexception::gJSExceptionMsg);
        faustexception::gJSExceptionMsg = nullptr;
    }
#endif
    delete gGlobal;
    gGlobal = nullptr;
}

string global::makeDrawPath()
{
    if (gOutputDir != "") {
        return gOutputDir + "/" + gMasterName + ".dsp";
    } else {
        return gMasterDocument;
    }
}

string global::makeDrawPathNoExt()
{
    if (gOutputDir != "") {
        return gOutputDir + "/" + gMasterName;
    } else if (gMasterDocument.length() >= 4 &&
               gMasterDocument.substr(gMasterDocument.length() - 4) == ".dsp") {
        return gMasterDocument.substr(0, gMasterDocument.length() - 4);
    } else {
        return gMasterDocument;
    }
}

/*****************************************************************************
                        getFreshID
*****************************************************************************/

string global::getFreshID(const string& prefix)
{
    if (gIDCounters.find(prefix) == gIDCounters.end()) {
        gIDCounters[prefix] = 0;
    }
    int n               = gIDCounters[prefix];
    gIDCounters[prefix] = n + 1;
    return subst("$0$1", prefix, T(n));
}

bool global::isDebug(const string& debug_val)
{
    string debug_var = (getenv("FAUST_DEBUG")) ? string(getenv("FAUST_DEBUG")) : "";
    return debug_var == debug_val;
}

int global::getDebug(const string& debug_var, int def_val)
{
    if (getenv(debug_var.c_str())) {
        return std::stoi(getenv(debug_var.c_str()));
    } else {
        return def_val;
    }
}

bool global::isOpt(const string& opt_val)
{
    string opt_var = (getenv("FAUST_OPT")) ? string(getenv("FAUST_OPT")) : "";
    return opt_var == opt_val;
}

/****************************************************************
 Command line tools and arguments
 *****************************************************************/

// Timing can be used outside of the scope of 'gGlobal'
extern bool gTimingSwitch;

static bool isCmd(const char* cmd, const char* kw1)
{
    return (strcmp(cmd, kw1) == 0);
}

static bool isCmd(const char* cmd, const char* kw1, const char* kw2)
{
    return (strcmp(cmd, kw1) == 0) || (strcmp(cmd, kw2) == 0);
}

// Keep the scheduled-emitter options out of processCmdline's already large
// conditional chain. Besides making this group self-contained, this avoids
// exceeding MSVC's nesting limit while preserving the existing syntax.
static bool processScheduledEmitterOption(global& state, const char* arg, const char* value, int& i)
{
    if (isCmd(arg, "-ls", "--loop-split")) {
        state.gLoopSplit = true;
        i += 1;
    } else if (isCmd(arg, "-ls-R", "--loop-split-registers")) {
        state.gLSRegisters = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-U", "--loop-split-width")) {
        state.gLSWidth = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-fuse", "--loop-split-fuse")) {
        state.gLSFuse = true;
        state.gLoopSplit = true;
        i += 1;
    } else if (isCmd(arg, "-ls-fuse-ops", "--loop-split-fuse-ops")) {
        state.gLSFuseOps = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-sched", "--loop-split-scheduling")) {
        if (strcmp(value, "df") == 0) {
            state.gLSSched = 0;
        } else if (strcmp(value, "bf") == 0) {
            state.gLSSched = 1;
        } else if (strcmp(value, "model") == 0) {
            state.gLSSched = 2;
        } else if (strcmp(value, "layers") == 0) {
            state.gLSSched = 3;
        } else if (strcmp(value, "cs2") == 0) {
            state.gLSSched = 4;
        } else if (strcmp(value, "cs2b") == 0) {
            state.gLSSched = 5;
        } else {
            throw faustexception("ERROR : -ls-sched expects df, bf, model, layers, cs2 or cs2b\n");
        }
        i += 2;
    } else if (isCmd(arg, "-ls-load", "--loop-split-load-weight")) {
        state.gLSLoadW = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-spill", "--loop-split-spill-weight")) {
        state.gLSSpillW = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-cl", "--loop-split-cl")) {
        state.gLSCl = std::atoi(value);
        i += 2;
    } else if (isCmd(arg, "-ls-adopt", "--loop-split-adopt-outputs")) {
        state.gLSAdopt = true;
        i += 1;
    } else {
        return false;
    }
    return true;
}

bool global::processCmdline(int argc, const char* argv[])
{
    int          i   = 1;
    int          err = 0;
    stringstream parse_error;
    bool         float_size = false;

    /*
        for (int i = 0; i < argc; i++) {
        cerr << "processCmdline i = " << i << " cmd = " << argv[i] << "\n";
     }
    */

    while (i < argc) {
        const int option_index = i;
        if (isCmd(argv[i], "-h", "--help")) {
            gHelpSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-lang", "--language") && (i + 1 < argc)) {
            gOutputLang = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-v", "--version")) {
            gVersionSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-libdir", "--libdir")) {
            gLibDirSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-includedir", "--includedir")) {
            gIncludeDirSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-archdir", "--archdir")) {
            gArchDirSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-dspdir", "--dspdir")) {
            gDspDirSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-pathslist", "--pathslist")) {
            gPathListSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-d", "--details")) {
            gDetailsSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-a", "--architecture") && (i + 1 < argc)) {
            gArchFile = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-inj", "--inject") && (i + 1 < argc)) {
            gInjectFlag = true;
            gInjectFile = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-o") && (i + 1 < argc)) {
            gOutputFile = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-ps", "--postscript")) {
            gDrawPSSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-xml", "--xml")) {
            gPrintXMLSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-json", "--json")) {
            gPrintJSONSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-tg", "--task-graph")) {
            gGraphSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-sg", "--signal-graph")) {
            gDrawSignals = true;
            i += 1;

        } else if (isCmd(argv[i], "-rg", "--retiming-graph")) {
            gDrawRetiming = true;
            i += 1;

        } else if (isCmd(argv[i], "-drf", "--draw-route-frame")) {
            gDrawRouteFrame = true;
            i += 1;

        } else if (isCmd(argv[i], "-blur", "--shadow-blur")) {
            gShadowBlur = true;
            i += 1;

        } else if (isCmd(argv[i], "-sc", "--scaled-svg")) {
            gScaledSVG = true;
            i += 1;

        } else if (isCmd(argv[i], "-svg", "--svg")) {
            gDrawSVGSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-sst", "--svg-step") && (i + 1 < argc)) {
            gSVGStepSamples = std::atoi(argv[i + 1]);
            if (gSVGStepSamples <= 0) {
                stringstream error;
                error << "ERROR : -sst (--svg-step) expects a positive number of samples, got '"
                      << argv[i + 1] << "'" << endl;
                throw faustexception(error.str());
            }
            gDrawSVGSwitch = true;
            i += 2;

        } else if (isCmd(argv[i], "-ssi", "--svg-step-input") && (i + 1 < argc)) {
            gSVGStepInput = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-ssc", "--svg-step-control") && (i + 1 < argc)) {
            gSVGStepControls.push_back(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-sso", "--svg-step-offset") && (i + 1 < argc)) {
            gSVGStepOffset = std::atoi(argv[i + 1]);
            if (gSVGStepOffset < 0) {
                stringstream error;
                error << "ERROR : -sso (--svg-step-offset) expects a sample number >= 0, got '"
                      << argv[i + 1] << "'" << endl;
                throw faustexception(error.str());
            }
            i += 2;

        } else if (isCmd(argv[i], "-vhdl-trace", "--vhdl-trace")) {
            gVHDLTrace = true;
            i += 1;

        } else if (isCmd(argv[i], "-vhdl-float", "--vhdl-float")) {
            gVHDLFloatEncoding = true;
            i += 1;

        } else if (isCmd(argv[i], "-vhdl-components", "--vhdl-components") && (i + 1 < argc)) {
            gVHDLComponentsFile = std::string(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-fpga-mem", "--fpga-mem") && (i + 1 < argc)) {
            gFPGAMemory = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-fpga-mem-th", "--fpga-mem-th") && (i + 1 < argc)) {
            gFPGAMemoryThreshold = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-style", "--svgstyle")) {
            gStyleFile = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-f", "--fold") && (i + 1 < argc)) {
            gFoldThreshold = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-fc", "--fold-complexity") && (i + 1 < argc)) {
            gFoldComplexity = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mns", "--max-name-size") && (i + 1 < argc)) {
            gMaxNameSize = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-sn", "--simple-names")) {
            gSimpleNames = true;
            i += 1;

        } else if (isCmd(argv[i], "-mcd", "--max-copy-delay") && (i + 1 < argc)) {
            gMaxCopyDelay = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mdd", "--max-dense-delay") && (i + 1 < argc)) {
            gMaxDenseDelay = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mdy", "--min-density") && (i + 1 < argc)) {
            gMinDensity = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-dlt", "-delay-line-threshold") && (i + 1 < argc)) {
            gMaskDelayLineThreshold = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mem", "--memory-manager") ||
                   isCmd(argv[i], "-mem0", "--memory-manager0")) {
            gMemoryManager = 0;
            i += 1;

        } else if (isCmd(argv[i], "-mem1", "--memory-manager1")) {
            gMemoryManager = 1;
            i += 1;

        } else if (isCmd(argv[i], "-mem2", "--memory-manager2")) {
            gMemoryManager = 2;
            i += 1;

        } else if (isCmd(argv[i], "-mem3", "--memory-manager3")) {
            gMemoryManager = 3;
            i += 1;

        } else if (isCmd(argv[i], "-sd", "--simplify-diagrams")) {
            gSimplifyDiagrams = true;
            i += 1;

        } else if (isCmd(argv[i], "-vec", "--vectorize")) {
            gVectorSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-scal", "--scalar")) {
            gVectorSwitch = false;
            i += 1;

        } else if (isCmd(argv[i], "-dfs", "--deepFirstScheduling")) {
            gDeepFirstSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-vs", "--vec-size") && (i + 1 < argc)) {
            gVecSize    = std::atoi(argv[i + 1]);
            gVecSizeSet = true;
            i += 2;

        } else if (isCmd(argv[i], "-lv", "--loop-variant") && (i + 1 < argc)) {
            gVectorLoopVariant = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-omp", "--openmp")) {
            gOpenMPSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-pl", "--par-loop")) {
            gOpenMPLoop = true;
            i += 1;

        } else if (isCmd(argv[i], "-sch", "--scheduler")) {
            gSchedulerSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-ocl", "--openCL")) {
            gOpenCLSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-cuda", "--CUDA")) {
            gCUDASwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-g", "--groupTasks")) {
            gGroupTaskSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-fun", "--funTasks")) {
            gFunTaskSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-uim", "--user-interface-macros")) {
            gUIMacroSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-rnt", "--rust-no-faustdsp-trait")) {
            gRustNoTraitSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-rnlm", "--rust-no-libm")) {
            gRustNoLibm = true;
            i += 1;

        } else if (isCmd(argv[i], "-t", "--timeout") && (i + 1 < argc)) {
            gTimeout = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-time", "--compilation-time")) {
            gTimingSwitch = true;
            i += 1;

            // 'real' options
        } else if (isCmd(argv[i], "-single", "--single-precision-floats")) {
            if (float_size && gFloatSize != 1) {
                throw faustexception(
                    "ERROR : cannot using -single, -double, -quad or -fx at the same time\n");
            } else {
                float_size = true;
            }
            gFloatSize = 1;
            i += 1;

        } else if (isCmd(argv[i], "-double", "--double-precision-floats")) {
            if (float_size && gFloatSize != 2) {
                throw faustexception(
                    "ERROR : cannot using -single, -double, -quad or -fx at the same time\n");
            } else {
                float_size = true;
            }
            gFloatSize = 2;
            i += 1;

        } else if (isCmd(argv[i], "-quad", "--quad-precision-floats")) {
            if (float_size && gFloatSize != 3) {
                throw faustexception(
                    "ERROR : cannot using -single, -double, -quad or -fx at the same time\n");
            } else {
                float_size = true;
            }
            gFloatSize = 3;
            i += 1;

        } else if (isCmd(argv[i], "-fx", "--fixed-point")) {
            if (float_size && gFloatSize != 4) {
                throw faustexception(
                    "ERROR : cannot using -single, -double, -quad or -fx at the same time\n");
            } else {
                float_size = true;
            }
            gFloatSize = 4;
            i += 1;

        } else if (isCmd(argv[i], "-fx-size", "--fixed-point-size")) {
            gFixedPointSize = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mdoc", "--mathdoc")) {
            gPrintDocSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-mdlang", "--mathdoc-lang") && (i + 1 < argc)) {
            gDocLang = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-stripmdoc", "--strip-mdoc-tags")) {
            gStripDocSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-flist", "--file-list")) {
            gPrintFileListSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-norm", "--normalized-form")) {
            gDumpNorm = 0;
            i += 1;




        } else if (isCmd(argv[i], "-cn", "--class-name") && (i + 1 < argc)) {
            vector<char> rep = {'@', ' ', '(', ')', '/', '\\', '.'};
            gClassName       = replaceCharList(argv[i + 1], rep, '_');
            i += 2;

        }

        // Keep this as a separate chain: MSVC represents an else-if chain
        // as nested blocks and rejects the historical monolithic parser.
        if (i == option_index) {
            if (isCmd(argv[i], "-scn", "--super-class-name") && (i + 1 < argc)) {
            gSuperClassName = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-pn", "--process-name") && (i + 1 < argc)) {
            gProcessName = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-i", "--inline-architecture-files")) {
            gInlineArchSwitch = true;
            i += 1;

        } else if (isCmd(argv[i], "-e", "--export-dsp")) {
            gExportDSP = true;
            i += 1;

        } else if (isCmd(argv[i], "-exp10", "--generate-exp10")) {
            gHasExp10 = true;
            i += 1;

        } else if (isCmd(argv[i], "-os", "--one-sample")) {
            gOneSample = true;
            i += 1;

        } else if (isCmd(argv[i], "-ec", "--external-control")) {
            gExtControl = true;
            i += 1;

        } else if (isCmd(argv[i], "-it", "--inline-table")) {
            gInlineTable = true;
            i += 1;

        } else if (isCmd(argv[i], "-cm", "--compute-mix")) {
            gComputeMix = true;
            i += 1;

        } else if (isCmd(argv[i], "-ftz", "--flush-to-zero")) {
            gFTZMode = std::atoi(argv[i + 1]);
            if ((gFTZMode > 2) || (gFTZMode < 0)) {
                stringstream error;
                error << "ERROR : invalid -ftz option: " << gFTZMode << endl;
                throw faustexception(error.str());
            }
            i += 2;

        } else if (isCmd(argv[i], "-hlf", "--hash-load-factor") && (i + 1 < argc)) {
            gHashLoadFactor = std::atof(argv[i + 1]);
            if ((gHashLoadFactor <= 0.0) || (gHashLoadFactor > 10.0)) {
                stringstream error;
                error << "ERROR : invalid -hlf option: " << gHashLoadFactor << endl;
                throw faustexception(error.str());
            }
            tlib::setHashLoadFactor(gHashLoadFactor);
            i += 2;

        } else if (isCmd(argv[i], "-rui", "--range-ui")) {
            gRangeUI = true;
            i += 1;

        } else if (isCmd(argv[i], "-norui", "--no-range-ui")) {
            gRangeUI = false;
            i += 1;

        } else if (isCmd(argv[i], "-fui", "--freeze-ui")) {
            gFreezeUI = true;
            i += 1;

        } else if (isCmd(argv[i], "-eta", "--eta-normalization")) {
            gEtaHarvest = true;
            i += 1;

        } else if (isCmd(argv[i], "-etai", "--eta-iterations")) {
            gEtaHarvest    = true;
            gEtaIterations = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-etar", "--eta-regroup")) {
            gEtaHarvest = true;
            gEtaRegroup = true;
            i += 1;


        } else if (isCmd(argv[i], "-fm", "--fast-math")) {
            gFastMathLib = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-mapp", "--math-approximation")) {
            gMathApprox = true;
            i += 1;

        } else if (isCmd(argv[i], "-shs", "--share-sums")) {
            gShareSums = true;
            i += 1;

        } else if (isCmd(argv[i], "-noshs", "--no-share-sums")) {
            gShareSums = false;
            i += 1;

        } else if (isCmd(argv[i], "-xw", "--exact-weights")) {
            gExactWeights = true;
            i += 1;

        } else if (isCmd(argv[i], "-noxw", "--no-exact-weights")) {
            gExactWeights = false;
            i += 1;

        } else if (isCmd(argv[i], "-sip", "--scale-in-power")) {
            gScaleInPower = true;
            i += 1;

        } else if (isCmd(argv[i], "-nosip", "--no-scale-in-power")) {
            gScaleInPower = false;
            i += 1;

        } else if (isCmd(argv[i], "-in", "--integer-narrowing")) {
            gIntNarrowing = true;
            i += 1;

        } else if (isCmd(argv[i], "-noin", "--no-integer-narrowing")) {
            gIntNarrowing = false;
            i += 1;

        } else if (isCmd(argv[i], "-mc", "--call-memo")) {
            gCallMemo = true;
            i += 1;

        } else if (isCmd(argv[i], "-nomc", "--no-call-memo")) {
            gCallMemo = false;
            i += 1;

        } else if (isCmd(argv[i], "-im", "--inline-math")) {
            gInlineMath = true;
            i += 1;

        } else if (isCmd(argv[i], "-noim", "--no-inline-math")) {
            gInlineMath = false;
            i += 1;

        } else if (isCmd(argv[i], "-st", "--settled-regime")) {
            gSettledRegime = true;
            i += 1;

        } else if (isCmd(argv[i], "-nost", "--no-settled-regime")) {
            gSettledRegime = false;
            i += 1;

        } else if (isCmd(argv[i], "-rcp", "--reciprocals")) {
            gReciprocals = true;
            i += 1;

        } else if (isCmd(argv[i], "-norcp", "--no-reciprocals")) {
            gReciprocals = false;
            i += 1;

        } else if (isCmd(argv[i], "-gt", "--guarded-temps")) {
            gGuardedTemps = true;
            i += 1;

        } else if (isCmd(argv[i], "-nogt", "--no-guarded-temps")) {
            gGuardedTemps = false;
            i += 1;

        } else if (isCmd(argv[i], "-sl", "--sum-lanes")) {
            gSumLanes = true;
            i += 1;

        } else if (isCmd(argv[i], "-nosl", "--no-sum-lanes")) {
            gSumLanes = false;
            i += 1;

        } else if (isCmd(argv[i], "-lt", "--late-taps")) {
            gLateTaps = true;
            i += 1;

        } else if (isCmd(argv[i], "-nolt", "--no-late-taps")) {
            gLateTaps = false;
            i += 1;

        } else if (isCmd(argv[i], "-fam", "--families")) {
            gFamilies = true;
            i += 1;

        } else if (isCmd(argv[i], "-nofam", "--no-families")) {
            gFamilies = false;
            i += 1;

        } else if (isCmd(argv[i], "-fam-split", "--family-split") && (i + 1 < argc)) {
            gFamilySplit = std::max(0, std::atoi(argv[i + 1]));
            i += 2;

        } else if (isCmd(argv[i], "-ns", "--namespace")) {
            gNamespace = argv[i + 1];
            i += 2;

        } else if (isCmd(argv[i], "-fp", "--full-parentheses")) {
            gFullParentheses = true;
            i += 1;

        } else if (isCmd(argv[i], "-cir", "--check-integer-range")) {
            gCheckIntRange = true;
            i += 1;
        } else if (isCmd(argv[i], "-noreprc", "--no-reprc")) {
            gReprC = false;
            i += 1;
        } else if (isCmd(argv[i], "-I", "--import-dir") && (i + 1 < argc)) {
            if ((strstr(argv[i + 1], "http://") != 0) || (strstr(argv[i + 1], "https://") != 0)) {
                // We want to search user given directories *before* the standard ones, so insert at
                // the beginning
                gImportDirList.insert(gImportDirList.begin(), argv[i + 1]);
            } else {
                char  temp[PATH_MAX + 1];
                char* path = realpath(argv[i + 1], temp);
                if (path) {
                    // We want to search user given directories *before* the standard ones, so
                    // insert at the beginning
                    gImportDirList.insert(gImportDirList.begin(), path);
                } else {
                    // Dropping the directory without a trace makes the resulting 'unable to
                    // open file' error very hard to relate to the faulty option.
                    stringstream error;
                    error << "WARNING : cannot resolve import directory '" << argv[i + 1]
                          << "', option ignored" << endl;
                    gWarningMessages.push_back(error.str());
                }
            }
            i += 2;

        } else if (isCmd(argv[i], "-A", "--architecture-dir") && (i + 1 < argc)) {
            if ((strstr(argv[i + 1], "http://") != 0) || (strstr(argv[i + 1], "https://") != 0)) {
                // As with -I, search user given directories *before* the standard ones, so that
                // they can override installed architecture files and the headers -i inlines
                gArchitectureDirList.insert(gArchitectureDirList.begin(), argv[i + 1]);
            } else {
                char  temp[PATH_MAX + 1];
                char* path = realpath(argv[i + 1], temp);
                if (path) {
                    // As with -I, search user given directories *before* the standard ones
                    gArchitectureDirList.insert(gArchitectureDirList.begin(), path);
                } else {
                    stringstream error;
                    error << "WARNING : cannot resolve architecture directory '" << argv[i + 1]
                          << "', option ignored" << endl;
                    gWarningMessages.push_back(error.str());
                }
            }
            i += 2;

        } else if (isCmd(argv[i], "-L", "--library") && (i + 1 < argc)) {
            gLibraryList.push_back(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-O", "--output-dir") && (i + 1 < argc)) {
            char  temp[PATH_MAX + 1];
            char* path = realpath(argv[i + 1], temp);
            if (path == 0) {
                stringstream error;
                error << "ERROR : invalid directory path " << argv[i + 1] << endl;
                throw faustexception(error.str());
            } else {
                gOutputDir = path;
            }
            i += 2;

        } else if (isCmd(argv[i], "-inpl", "--in-place")) {
            gInPlace = true;
            i += 1;

        } else if (isCmd(argv[i], "-sts", "--strict-select")) {
            gStrictSelect = true;
            i += 1;

        } else if (isCmd(argv[i], "-es", "--enable-semantics")) {
            gEnableFlag = (std::atoi(argv[i + 1]) == 1);
            i += 2;

        } else if (isCmd(argv[i], "-lcc", "--local-causality-check")) {
            gLocalCausalityCheck = true;
            i += 1;

        } else if (isCmd(argv[i], "-light", "--light-mode")) {
            gLightMode = true;
            i += 1;

        } else if (isCmd(argv[i], "-clang", "--clang")) {
            gClang = true;
            i += 1;

        } else if (isCmd(argv[i], "-nvi", "--no-virtual")) {
            gNoVirtual = true;
            i += 1;

        } else if (isCmd(argv[i], "-nocert", "--no-certification")) {
            gNoCert = true;
            i += 1;

        } else if (isCmd(argv[i], "-mcs", "--min-certified-seconds") && (i + 1 < argc)) {
            gMinCertifiedSeconds = std::atof(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-ct", "--check-table")) {
            gCheckTable = (std::atoi(argv[i + 1]) == 1);
            i += 2;

        } else if (isCmd(argv[i], "-wall", "--warning-all")) {
            gAllWarning = true;
            i += 1;

        } else if (isCmd(argv[i], "-me", "--math-exceptions")) {
            gMathExceptions = true;
            i += 1;

        } else if (isCmd(argv[i], "-iirt", "--iir-transposed")) {
            gIIRTransposed = true;
            i += 1;

        } else if (isCmd(argv[i], "-lsum", "--lower-sums")) {
            gLowerSums = true;
            i += 1;

        } else if (isCmd(argv[i], "-temp", "--temp-threshold")) {
            gTempOps = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-stage", "--staging-threshold")) {
            gStagingOps = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mindelay", "--min-delay")) {
            gMinDelay = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-cut", "--scalar-cut")) {
            gCut = true;
            i += 1;

        } else if (isCmd(argv[i], "-fftfir", "--fft-fir") && (i + 1 < argc)) {
            gFFTFir = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-cut-min", "--scalar-cut-min") && (i + 1 < argc)) {
            gCutMin = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-fircol", "--fir-columns")) {
            gColumnFir = true;
            i += 1;

        } else if (isCmd(argv[i], "-nofircol", "--no-fir-columns")) {
            gColumnFir = false;
            i += 1;

        } else if (isCmd(argv[i], "-reassoc", "--reassociate")) {
            gReassoc = true;
            i += 1;

        } else if (isCmd(argv[i], "-rp", "--ring-preload")) {
            gRingPreload = true;
            i += 1;
        } else if (isCmd(argv[i], "-sig", "--signature")) {
            gPrintSignature = true;
            i += 1;

        } else if (isCmd(argv[i], "-selectn", "--select-n")) {
            // spec LE-SELECTN : reconstruct N-way selections from their
            // select2 spellings ; the object is lazy dispatch, so the
            // lazyselect plumbing (guarded statements, condition atoms)
            // comes with it
            gSelectN    = true;
            gLazySelect = true;
            i += 1;

        } else if (isCmd(argv[i], "-lazyselect", "--lazy-select")) {
            gLazySelect = true;
            i += 1;
        } else if (isCmd(argv[i], "-gatequiv", "--gate-equivalence")) {
            gGateEquiv = true;
            i += 1;
        } else if (processScheduledEmitterOption(*this, argv[i],
                                                  (i + 1 < argc) ? argv[i + 1] : "", i)) {

        } else if (isCmd(argv[i], "-ss", "--scheduling-strategy") && (i + 1 < argc)) {
            gSchedulingStrategy = std::atoi(argv[i + 1]);
            i += 2;

        } else if (isCmd(argv[i], "-mxr", "--matrix-rows")) {
            gMatrixRows = true;
            i += 1;

        } else if (isCmd(argv[i], "-sng", "--super-node-graph")) {
            gDrawSuperNodes = true;
            i += 1;

        } else if (isCmd(argv[i], "-lm", "--local-machine") ||
                   isCmd(argv[i], "-rm", "--remote-machine") ||
                   isCmd(argv[i], "-poly", "--polyphonic-mode") ||
                   isCmd(argv[i], "-voices", "--polyphonic-voices") ||
                   isCmd(argv[i], "-group", "--polyphonic-group")) {
            // Ignore arg
            i += 2;

        } else if (argv[i][0] != '-') {
            const char* url = argv[i];
            if (checkURL(url)) {
                gInputFiles.push_back(url);
            }
            i++;

        } else {
            if (err == 0) {
                parse_error << "unrecognized option(s) : \"" << argv[i] << "\"";
            } else {
                parse_error << ",\"" << argv[i] << "\"";
            }
            i++;
            err++;
            }
        }
    }

    // ========================
    // Adjust related options
    // ========================

    if (gOpenMPSwitch || gSchedulerSwitch) {
        gVectorSwitch = true;
    }

    if (gMemoryManager >= 1) {
        gWaveformInDSP = true;
    }

    // ========================
    // Check options coherency
    // ========================

    if (gRustNoTraitSwitch && gOutputLang != "rust") {
        throw faustexception("ERROR : '-rnt' option can only be used with 'rust' backend\n");
    }

    if (gRustNoLibm && gOutputLang != "rust") {
        throw faustexception("ERROR : '-rnlm' option can only be used with 'rust' backend\n");
    }
    if (!gRustNoTraitSwitch && gInPlace && gOutputLang == "rust") {
        throw faustexception(
            "ERROR : for 'rust' the '-inpl' flag must be combined with '-rnt' flag\n");
    }

    if (gInPlace && gVectorSwitch) {
        throw faustexception("ERROR : '-inpl' option can only be used in scalar mode\n");
    }

#if 0
    if (gOutputLang == "ocpp" && gVectorSwitch) {
        throw faustexception("ERROR : 'ocpp' backend can only be used in scalar mode\n");
    }
#endif
    // The old backend's scheduler emission is a deliberate dead end (its
    // generateRec starts with faustassert(false)) : refuse cleanly instead
    // of asserting on the first recursive program. Its OpenMP emission is
    // refused as well : printed around the loops of -ls, it declares the
    // block buffers inside an 'omp single' block and uses them after it, so
    // the C++ does not compile, and without a work-sharing construct every
    // thread would run the whole block on the same buffers. -vec stays
    // allowed : it routes to the super-node graph of -ls.
    if (gOutputLang == "ocpp" && gSchedulerSwitch) {
        throw faustexception(
            "ERROR : the scheduler (-sch) mode is not supported by the 'ocpp' backend\n");
    }
    if (gOutputLang == "ocpp" && gOpenMPSwitch) {
        throw faustexception(
            "ERROR : the OpenMP (-omp) mode is not supported by the 'ocpp' backend\n");
    }
    if (gOneSample && gOutputLang != "cpp" && gOutputLang != "c" && gOutputLang != "dlang" &&
        !startWith(gOutputLang, "cmajor") && gOutputLang != "fir" && gOutputLang != "rust") {
        throw faustexception(
            "ERROR : '-os' option can only be used with 'cpp', 'c', 'cmajor', 'dlang', 'fir' or "
            "'rust' backends\n");
    }

    if (gExtControl && gOutputLang != "cpp" && gOutputLang != "c" && gOutputLang != "cmajor" &&
        gOutputLang != "rust") {
        throw faustexception(
            "ERROR : '-ec' option can only be used with 'cpp', 'c', 'cmajor' or 'rust' "
            "backends\n");
    }

    if (gOneSample && gVectorSwitch) {
        throw faustexception("ERROR : '-os' option can only be used in scalar mode\n");
    }

    if (gVectorLoopVariant < 0 || gVectorLoopVariant > 2) {
        stringstream error;
        error << "ERROR : invalid loop variant [-lv = " << gVectorLoopVariant
              << "] should be 0 or 1" << endl;
        throw faustexception(error.str());
    }

    if (gVecSize < 4) {
        stringstream error;
        error << "ERROR : invalid vector size [-vs = " << gVecSize << "] should be at least 4"
              << endl;
        throw faustexception(error.str());
    }

    if (gFunTaskSwitch) {
        if (!(gOutputLang == "c" || gOutputLang == "cpp" || gOutputLang == "llvm" ||
              gOutputLang == "fir")) {
            throw faustexception(
                "ERROR : -fun can only be used with 'c', 'cpp', 'llvm' or 'fir' "
                "backends\n");
        }
    }

    if (gFastMathLib != "") {
        if (!(gOutputLang == "c" || gOutputLang == "cpp" || gOutputLang == "llvm" ||
              startWith(gOutputLang, "wast") || startWith(gOutputLang, "wasm"))) {
            throw faustexception(
                "ERROR : -fm can only be used with 'c', 'cpp', 'llvm' or 'wast/wast' backends\n");
        }
    }

    if (gNamespace != "" && gOutputLang != "cpp" && gOutputLang != "dlang") {
        throw faustexception("ERROR : -ns can only be used with the 'cpp' or 'dlang' backend\n");
    }

    if (gMaskDelayLineThreshold < INT_MAX && (gVectorSwitch || (gOutputLang == "ocpp"))) {
        throw faustexception(
            "ERROR : '-dlt < INT_MAX' option can only be used in scalar mode and not with the "
            "'ocpp' backend\n");
    }

    // gInlinetable check
    if (gInlineTable && (gOutputLang != "cpp" && gOutputLang != "c" && gOutputLang != "llvm" && gOutputLang != "rust")) {
        throw faustexception("ERROR : -it can only be used with 'cpp', 'c', 'llvm' and 'rust' backends\n");
    }

    // gMemoryManager check
    if (gMemoryManager == 0 && gInlineTable) {
        throw faustexception("ERROR : '-it' and '-mem' cannot be used together\n");
    }

    if ((gMemoryManager >= 1) && !gInlineTable) {
        throw faustexception("ERROR : -mem1/-mem2/-mem3 has to be used with -it\n");
    }

    if ((gMemoryManager == 3) && gOutputLang != "c") {
        throw faustexception("ERROR : -mem3 can only be used with 'c' backend\n");
    }

    if ((gMemoryManager == 3) && !gExtControl) {
        throw faustexception("ERROR : -mem3 has to be used with -ec\n");
    }

    if ((gMemoryManager == 3) && gVectorSwitch && gVectorLoopVariant != 2) {
        throw faustexception("ERROR : -mem3 and -vec has to be used with -lv 2\n");
    }

    if ((gMemoryManager == 0 || gMemoryManager == 1) && (gOutputLang == "c")) {
        throw faustexception("ERROR : -mem0/-mem1 cannot be used with 'c' backend\n");
    }

    // gComputeMix check
    if (gComputeMix && gOutputLang == "ocpp") {
        throw faustexception("ERROR : -cm cannot be used with the 'ocpp' backend\n");
    }

    if (gComputeMix && gOutputLang == "interp") {
        throw faustexception("ERROR : -cm cannot be used with the 'interp' backend\n");
    }

    if (gComputeMix && gOutputLang == "cmajor") {
        throw faustexception("ERROR : -cm cannot be used with the 'cmajor' backend\n");
    }

    // the intervals describe the program : float-carried bounds at its precision
    itv::programPrecision() = gFloatSize;
    // and its min and max : a NaN operand gives the other one, in the C and C++ generators
    // (maximumNumber and minimumNumber) and in the other FIR backends (their max and min guarded
    // by a NaN test, generateMinMaxNumber) ; vhdl and sdf3 do not generate them this way
    itv::minMaxNumber() = (gOutputLang != "vhdl" && gOutputLang != "sdf3");

    if (gFloatSize == 4 && gOutputLang != "cpp" && gOutputLang != "ocpp" && gOutputLang != "c" &&
        gOutputLang != "fir") {
        throw faustexception(
            "ERROR : -fx can only be used with 'c', 'cpp', 'ocpp' or 'fir' backends\n");
    }

    // -ftz 2 bitcasts real values to integers: only these backends implement
    // the bitcast, and the interpreter only from float to int32.
    bool ftz2_backend = (gOutputLang == "cpp") || (gOutputLang == "ocpp") ||
                        (gOutputLang == "c") || (gOutputLang == "llvm") ||
                        (gOutputLang == "rust") || (gOutputLang == "fir") ||
                        (gOutputLang == "asc") ||
                        startWith(gOutputLang, "wast") || startWith(gOutputLang, "wasm") ||
                        ((gOutputLang == "interp") && (gFloatSize == 1));
    if (gFTZMode == 2 && !ftz2_backend) {
        throw faustexception(
            "ERROR : -ftz 2 can only be used with the 'c', 'cpp', 'ocpp', 'llvm', 'rust', 'fir', "
            "'asc' and wast/wasm backends, or 'interp' with -single\n");
    }

    if (gClang && gOutputLang != "cpp" && gOutputLang != "ocpp" && gOutputLang != "c") {
        throw faustexception(
            "ERROR : -clang can only be used with 'c', 'cpp' or 'ocpp' backends\n");
    }

    if (gNoVirtual && gOutputLang != "cpp" && gOutputLang != "ocpp" && gOutputLang != "c") {
        throw faustexception("ERROR : -nvi can only be used with 'c', 'cpp' or 'ocpp' backends\n");
    }

    if (gMemoryManager >= 0 && gOutputLang != "cpp" && gOutputLang != "ocpp" &&
        gOutputLang != "c") {
        throw faustexception("ERROR : -mem can only be used with 'cpp', 'c', or 'ocpp' backends\n");
    }

    if (gArchFile != "" &&
        ((gOutputLang == "wast") || (gOutputLang == "wasm") || (gOutputLang == "interp") ||
         (gOutputLang == "llvm") || (gOutputLang == "fir"))) {
        throw faustexception(
            "ERROR : -a can only be used with 'asc', 'c', 'cpp', 'ocpp', 'rust' and 'cmajor' "
            "backends\n");
    }

    // -cut : chunks of 128 samples unless -vs says otherwise. The two loops and their buffers work
    // chunk by chunk, and what a chunk costs besides its samples (the copies of the states, the cone
    // of the settled regime, the start of two loops) is paid once per 128 samples. Measured on rizen
    // (Zen 5, clang 21 and g++ 15, 83 programs cut, against the scalar loop) : 32 samples 0.801 and
    // 0.864, 64 0.791 and 0.850, 128 0.785 and 0.844, 256 0.781 and 0.841 ; 128 keeps the buffers
    // of a dense cut in the first level cache
    if (optionApplies(ScopedOption::kCut) && !gVecSizeSet) {
        gVecSize = 128;
    }
    if (gClassName == "") {
        throw faustexception("ERROR : -cn used with empty string \n");
    }

    if (err != 0) {
        stringstream error;
        error << "WARNING : " << parse_error.str() << endl;
        gErrorMessage = error.str();
    }

    // When -lang has been set
    initFaustFloat();

    return (err == 0);
}

/**
 * transform a filename "faust/example/noise.dsp" into
 * the corresponding fx name "noise"
 */
static string fxName(const string& filename)
{
    // determine position right after the last '/' or 0
    size_t p1 = 0;
    for (size_t i = 0; i < filename.size(); i++) {
        if (filename[i] == '/') {
            p1 = i + 1;
        }
    }

    // determine position of the last '.'
    size_t p2 = filename.size();
    for (size_t i = p1; i < filename.size(); i++) {
        if (filename[i] == '.') {
            p2 = i;
        }
    }

    return filename.substr(p1, p2 - p1);
}

void global::initDocumentNames()
{
    if (gInputFiles.empty()) {
        gMasterDocument  = "Unknown";
        gMasterDirectory = ".";
        gMasterName      = "faustfx";
        gDocName         = "faustdoc";
    } else {
        gMasterDocument  = *gInputFiles.begin();
        gMasterDirectory = fileDirname(gMasterDocument);
        gMasterName      = fxName(gMasterDocument);
        gDocName         = fxName(gMasterDocument);
    }

    // Add gMasterDirectory in gImportDirList and gArchitectureDirList
    gImportDirList.push_back(gMasterDirectory);
    gArchitectureDirList.push_back(gMasterDirectory);
}

void global::initDirectories(int argc, const char* argv[])
{
#if !defined(FAUST_SELF_CONTAINED_LIB)
    char s[1024];
    getFaustPathname(s, 1024);

    gFaustExeDir              = exepath::get(argv[0]);
    gFaustRootDir             = exepath::dirup(gFaustExeDir);
    gFaustDirectory           = fileDirname(s);
    gFaustSuperDirectory      = fileDirname(gFaustDirectory);
    gFaustSuperSuperDirectory = fileDirname(gFaustSuperDirectory);

    //-------------------------------------------------------------------------------------
    // init gImportDirList : a list of path where to search .lib files
    //-------------------------------------------------------------------------------------
    if (char* envpath = getenv("FAUST_LIB_PATH")) {
        gImportDirList.push_back(envpath);
    }
#ifdef INSTALL_PREFIX
    gImportDirList.push_back(INSTALL_PREFIX "/share/faust");
#endif

    gImportDirList.push_back(exepath::dirup(gFaustExeDir) + "/share/faust");
    // Covers hosts that ship the libraries next to their own binary, which is the
    // usual layout when libfaust is embedded in a third-party application rather
    // than invoked from an installed bin/ + share/ tree.
    gImportDirList.push_back(gFaustExeDir + "/share/faust");
#ifdef _WIN32
    // The exe-relative paths above only resolve for a host binary sitting inside a
    // Faust install. Unix has /usr/local/share/faust and /usr/share/faust as a
    // system-wide safety net; on Windows the equivalent is the installer location.
    if (char* programfiles = getenv("ProgramFiles")) {
        gImportDirList.push_back(string(programfiles) + "\\Faust\\share\\faust");
    }
#endif
    gImportDirList.push_back("/usr/local/share/faust");
    gImportDirList.push_back("/usr/share/faust");

    //-------------------------------------------------------------------------------------
    // init gArchitectureDirList : a list of path where to search architectures files
    //-------------------------------------------------------------------------------------
    if (char* envpath = getenv("FAUST_ARCH_PATH")) {
        gArchitectureDirList.push_back(envpath);
    }
    gArchitectureDirList.push_back(gFaustDirectory + "/architecture");
    gArchitectureDirList.push_back(gFaustSuperDirectory + "/architecture");
    gArchitectureDirList.push_back(gFaustSuperSuperDirectory + "/architecture");
#ifdef INSTALL_PREFIX
    gArchitectureDirList.push_back(INSTALL_PREFIX "/share/faust");
    gArchitectureDirList.push_back(INSTALL_PREFIX "/include");
#endif
    gArchitectureDirList.push_back(exepath::dirup(gFaustExeDir) + "/share/faust");
    gArchitectureDirList.push_back(exepath::dirup(gFaustExeDir) + "/include");
    gArchitectureDirList.push_back("/usr/local/share/faust");
    gArchitectureDirList.push_back("/usr/share/faust");
    gArchitectureDirList.push_back("/usr/local/include");
    gArchitectureDirList.push_back("/usr/include");

    // for debugging purposes
    //    cerr << "gArchitectureDirList:\n";
    //    for (const auto& d : gArchitectureDirList) {
    //        cerr << "\t" << d << "\n";
    //    }
    //    cerr << endl;
#endif
}

void global::printDeclareHeader(ostream& dst)
{
    for (const auto& i : gMetaDataSet) {
        if (i.first != tree("author")) {
            dst << "declare ";
            stringstream key;
            key << *(i.first);
            vector<char> rep{'.', ':', '/'};
            dst << replaceCharList(key.str(), rep, '_');
            dst << " " << **(i.second.begin()) << ";" << endl;
        } else {
            for (set<Tree, treeorder>::iterator j = i.second.begin(); j != i.second.end(); ++j) {
                if (j == i.second.begin()) {
                    dst << "declare " << *(i.first) << " " << **j << ";" << endl;
                } else {
                    dst << "declare contributor " << **j << ";" << endl;
                }
            }
        }
    }
}

void global::parseSourceFiles()
{
    startTiming("parser");
    list<string>::iterator s;
    Tree                   result = nil;
    gReader.init();

    if (!gInjectFlag && gInputFiles.begin() == gInputFiles.end()) {
        throw faustexception("ERROR : no files specified; for help type \"faust --help\"\n");
    }
    for (s = gInputFiles.begin(); s != gInputFiles.end(); s++) {
        if (s == gInputFiles.begin()) {
            gMasterDocument = *s;
        }
        result = cons(importFile(tree(s->c_str())), result);
    }

    gExpandedDefList = gReader.expandList(result);
    endTiming("parser");
}

/****************************************************************
 Faust directories information
 *****************************************************************/
#ifdef _WIN32
#define kPSEP '\\'
#else
#define kPSEP '/'
#endif

#ifndef LIBDIR
#define LIBDIR "lib"
#endif

static void enumBackends(ostream& out)
{
    const char* dspto = "   DSP to ";
    
#ifdef ASSEMBLYSCRIPT_BUILD
    out << dspto << "AssemblyScript" << endl;
#endif
    
#ifdef C_BUILD
    out << dspto << "C" << endl;
#endif

#ifdef CPP_BUILD
    out << dspto << "C++" << endl;
#endif

#ifdef CMAJOR_BUILD
    out << dspto << "Cmajor" << endl;
#endif

#ifdef CODEBOX_BUILD
    out << dspto << "Codebox" << endl;
#endif

#ifdef CSHARP_BUILD
    out << dspto << "CSharp" << endl;
#endif

#ifdef DLANG_BUILD
    out << dspto << "DLang" << endl;
#endif

#ifdef FIR_BUILD
    out << dspto << "FIR" << endl;
#endif

#if defined(INTERP_BUILD) || defined(INTERP_COMP_BUILD)
    out << dspto << "Interpreter" << endl;
#endif

#ifdef JAVA_BUILD
    out << dspto << "Java" << endl;
#endif

#ifdef NNX_BUILD
    out << dspto << "NNX" << endl;
#endif

#ifdef LINEN_BUILD
    out << dspto << "Linen" << endl;
#endif

#ifdef JULIA_BUILD
    out << dspto << "Julia" << endl;
#endif

#ifdef JSFX_BUILD
    out << dspto << "JSFX" << endl;
#endif

#ifdef LLVM_BUILD
    out << dspto << "LLVM IR" << endl;
#endif

#ifdef OCPP_BUILD
    out << dspto << "old C++" << endl;
#endif

#ifdef RUST_BUILD
    out << dspto << "Rust" << endl;
#endif

#ifdef SDF3_BUILD
    out << dspto << "SDF3" << endl;
#endif

#ifdef TEMPLATE_BUILD
    out << dspto << "Template" << endl;
#endif

#ifdef VHDL_BUILD
    out << dspto << "VHDL" << endl;
#endif

#ifdef WASM_BUILD
    out << dspto << "WebAssembly (wast/wasm)" << endl;
#endif
}

/****************************************************************
 Help and Version information
 *****************************************************************/

string global::printVersion()
{
    stringstream sstr;
    // The first line keeps its exact shape : scripts read it to name a
    // directory and packagers parse it. The commit goes on a line of its own.
    sstr << "FAUST Version " << FAUSTVERSION << "\n";
    sstr << "Source commit: " << FAUSTGITVERSION << "\n";
    sstr << "Embedded backends: \n";
    enumBackends(sstr);
#ifdef LLVM_BUILD
    sstr << "Build with LLVM version " << LLVM_VERSION << "\n";
#endif
    sstr << "Copyright (C) 2002-2026, GRAME - Centre National de Creation Musicale. All rights "
            "reserved. \n";
    return sstr.str();
}

string global::printHelp()
{
    stringstream sstr;
    const char*  tab  = "  ";
    const char*  line = "\n---------------------------------------\n";

    sstr << "FAUST compiler version " << FAUSTVERSION << "\n";
    sstr << "usage : faust [options] file1 [file2 ...]." << endl;
#ifndef EMCC
    sstr << "        where options represent zero or more compiler options \n\tand fileN "
            "represents a Faust source "
            "file (.dsp extension)."
         << endl;
#endif
    sstr << endl << "Input options:" << line;
#ifndef EMCC
    sstr << tab << "-a <file>                               wrapper architecture file." << endl;
    sstr << tab << "-i        --inline-architecture-files   inline architecture files." << endl;
    sstr << tab
         << "-A <dir>  --architecture-dir <dir>      add the directory <dir> to the architecture "
            "search path."
         << endl;
    sstr << tab
         << "-I <dir>  --import-dir <dir>            add the directory <dir> to the libraries "
            "search path."
         << endl;
    sstr << tab << "-L <file> --library <file>              link with the LLVM module <file>."
         << endl;
#endif
#ifndef EMCC
    sstr << endl << "Output options:" << line;
    sstr << tab << "-o <file>                               the output file." << endl;
    sstr << tab
         << "-e        --export-dsp                  export expanded DSP (with all included "
            "libraries)."
         << endl;
    sstr << tab
         << "-uim      --user-interface-macros       add user interface macro definitions to the "
            "output code."
         << endl;
    sstr << tab << "-xml                                    generate an XML description file."
         << endl;
    sstr << tab << "-json                                   generate a JSON description file."
         << endl;
    sstr << tab
         << "-O <dir>  --output-dir <dir>            specify the relative directory of the "
            "generated output code and "
            "of additional generated files (SVG, XML...)."
         << endl;
#endif
    sstr << endl << "Code generation options:" << line;
#ifndef EMCC
    sstr << tab << "-lang <lang> --language                 select output language," << endl;
    sstr << tab
         << "                                        'lang' should be asc, c, cpp (default), "
            "cmajor, "
            "codebox, csharp, "
            "dlang, fir, interp, java, jsfx, julia, linen, llvm, nnx, "
            "ocpp, rust, sdf3, vhdl or wast/wasm."
         << endl;
#endif
    sstr << tab
         << "-single     --single-precision-floats   use single precision floats for internal "
            "computations (default)."
         << endl;
    sstr << tab
         << "-double     --double-precision-floats   use double precision floats for internal "
            "computations."
         << endl;
#ifndef EMCC
    sstr << tab
         << "-quad       --quad-precision-floats     use quad precision floats for internal "
            "computations."
         << endl;
#endif
    sstr << tab
         << "-fx         --fixed-point               use fixed-point for internal computations."
         << endl;
    sstr << tab
         << "-fx-size    --fixed-point-size          fixed-point number total size in bits (-1 is "
            "used to generate a unique fixpoint_t type)."
         << endl;
    sstr << tab
         << "-es 1|0     --enable-semantics 1|0      use enable semantics when 1 (default), and "
            "simple multiplication "
            "otherwise."
         << endl;
    sstr << tab << "-lcc        --local-causality-check     check causality also at local level."
         << endl;
#ifndef EMCC
    sstr << tab << "-light      --light-mode                do not generate the entire DSP API."
         << endl;
    sstr << tab
         << "-clang      --clang                     when compiled with clang/clang++, adds "
            "specific #pragma for "
            "auto-vectorization."
         << endl;
    sstr << tab
         << "-nvi        --no-virtual                when compiled with the C++ backend, does not "
            "add the 'virtual' "
            "keyword."
         << endl;
    sstr << tab << "-fp         --full-parentheses          always add parentheses around binops."
         << endl;
    sstr << tab
         << "-cir        --check-integer-range       kept for compatibility, without effect : a float "
            "to integer conversion always saturates."
         << endl;
    sstr
        << tab
        << "-exp10      --generate-exp10            pow(10,x) replaced by possibly faster exp10(x)."
        << endl;
    sstr << tab << "-os         --one-sample                generate one sample computation."
         << endl;
    sstr << tab
         << "-ec         --external-control          separated 'control' and 'compute' functions."
         << endl;
    sstr << tab
         << "-it         --inline-table              inline rdtable/rwtable code in the main class."
         << endl;
    sstr << tab << "-cm         --compute-mix               mix in outputs buffers." << endl;
    sstr << tab
         << "-ct         --check-table               check rtable/rwtable index range and generate "
            "safe access code "
            "[0/1: 1 by default]."
         << endl;
    sstr << tab
         << "-cn <name>  --class-name <name>         specify the name of the dsp class to be used "
            "instead of mydsp."
         << endl;
    sstr << tab
         << "-scn <name> --super-class-name <name>   specify the name of the super class to be "
            "used instead of dsp."
         << endl;
    sstr << tab
         << "-pn <name>  --process-name <name>       specify the name of the dsp entry-point "
            "instead of process."
         << endl;
    sstr << tab
         << "-mcd <n>    --max-copy-delay <n>        use a copy delay up to max delay <n> and a "
            "dense delay above "
            "(ocpp only) "
            "or a ring buffer (defaut 16 samples)."
         << endl;
    sstr << tab
         << "-mdd <n>    --max-dense-delay <n>       use a dense delay up to max delay <n> (if "
            "enough density) and a "
            "ring "
            "buffer delay above (ocpp only, default 1024)."
         << endl;
    sstr << tab
         << "-mdy <n>    --min-density <n>           minimal density (100*number of delays/max "
            "delay) to use a dense "
            "delays "
            "(ocpp only, default 33)."
         << endl;
    sstr << tab
         << "-dlt <n>    --delay-line-threshold <n>  use a mask-based ring buffer delays up to max "
            "delay <n> and a "
            "select based ring buffers above (default INT_MAX samples)."
         << endl;
#endif
#ifndef EMCC
    sstr
        << tab
        << "-mem        --memory-manager            allocations done using a custom memory manager."
        << endl;
    sstr
        << tab
        << "-mem1       --memory-manager1           allocations done using a custom memory manager,"
           " using the iControl/fControl and iZone/fZone model."
        << endl;
    sstr << tab
         << "-mem2       --memory-manager2           use iControl/fControl, iZone/fZone model and "
            "no explicit memory manager."
         << endl;
    sstr << tab
         << "-mem3       --memory-manager3           use iControl/fControl, iZone/fZone model and "
            "no explicit memory manager with access as function parameters."
         << endl;
#endif
    sstr << tab
         << "-ls         --loop-split                (ocpp, experimental) emit the materialized "
            "DAG as separate loops."
         << endl;
    sstr << tab
         << "-ls-sched <s> --loop-split-scheduling <s> intra-loop op order: df (default), bf, "
            "model, layers, cs2, cs2b (implies -ls)."
         << endl;
    sstr << tab
         << "-ls-R <n>   --loop-split-registers <n>  register budget of the model scheduler "
            "(default 20, implies -ls)."
         << endl;
    sstr << tab
         << "-ls-U <n>   --loop-split-width <n>      superscalar width of the model scheduler "
            "(default 4, implies -ls)."
         << endl;
    sstr << tab
         << "-ls-fuse    --loop-split-fuse           greedy single-consumer fusion of the "
            "super-node partition (implies -ls)."
         << endl;
    sstr << tab
         << "-ls-fuse-ops <n> --loop-split-fuse-ops <n> op-count budget of a fused block "
            "(default 1024, compile-time guard; the cost oracle decides, implies -ls-fuse)."
         << endl;
    sstr << tab
         << "-mindelay <n> --min-delay <n>           (ocpp, experimental) semantic floor for "
            "large variable delays: emits max(d, n) when certified dmin < n and dmax >= 32*n; "
            "with n >= vector size, long feedback cycles split legally."
         << endl;
    sstr << tab
         << "-rp         --ring-preload              (ocpp, experimental) ring reads leave as a "
            "burst at the head of the loop body, a register move stays at the original slot."
         << endl;
    sstr << tab
         << "-sig        --signature                 (ocpp) print the program's static signature "
            "on one line (size, recurrence bound, selects, compute/memory nodes, streams, shapes) "
            "before emission -- the material of the option election."
         << endl;
    sstr << tab
         << "-ss <n>     --scheduling-strategy <n>   (ocpp, experimental) instruction order of "
            "the loop body: 0 depth-first (default), 8 aligned, 9 bank-compositional, 11/12 "
            "compositional deep/wide spine."
         << endl;
    sstr << tab
         << "-iirt       --iir-transposed            (ocpp, experimental) transposed emission "
            "for the all-pole IIRs of order 2 or more."
         << endl;
    sstr << tab
         << "-lsum       --lower-sums                (ocpp, experimental) recover the polynomial "
            "form of large sums before emission."
         << endl;
    sstr << tab
         << "-mxr        --matrix-rows               (ocpp, experimental) group families of "
            "parallel rows over a shared vector into matrix-vector emission."
         << endl;
    sstr << tab
         << "-temp <n>   --temp-threshold <n>        (ocpp, experimental) materialize single-use "
            "expressions of n operations or more as temporaries (1 = SSA form, 0 = off)."
         << endl;
    sstr << tab
         << "-stage <n>  --staging-threshold <n>     (ocpp, experimental) stage expressions "
            "nested deeper than n into named temporaries."
         << endl;
    sstr << tab
         << "-cut        --scalar-cut                (ocpp) the scalar loop cut in several loops per chunk, "
            "where a minimum cut finds a balanced cut that stores few values."
         << endl;
    sstr << tab
         << "-cut-min <W> --scalar-cut-min <W>       (ocpp) no cut below W operations per sample "
            "(default 200), and no loop of a cut is cut again below W."
         << endl;
    sstr << tab
         << "-nofircol   --no-fir-columns            (ocpp) compute every FIR one output at a time (by default "
            "the longest FIR of constant coefficients, 80 or more, is computed 16 outputs at once, the scalar "
            "loop cut around it)."
         << endl;
    sstr << tab
         << "-fftfir <n> --fft-fir <n>               (ocpp, experimental) a FIR of constant coefficients, n of "
            "them non-zero or more, computed by the partitioned convolution when its model costs less than "
            "the direct form (scalar loop, single or double precision)."
         << endl;
    sstr << tab
         << "-reassoc    --reassociate               (ocpp, experimental) late reassociation of "
            "the sums inside single-definition recursive groups (minimal recurrence chain)."
         << endl;
    sstr << tab
         << "-lazyselect --lazy-select               (ocpp, experimental) compute the branches "
            "of a selection only when selected."
         << endl;
    sstr << tab
         << "-selectn    --select-n                  (ocpp, experimental) rebuild N-way "
            "dispatches from their select2 chains (implies -lazyselect)."
         << endl;
    sstr << tab
         << "-gatequiv   --gate-equivalence          (ocpp, experimental) one canonical form for "
            "the two spellings of a gated signal, so guards reach further."
         << endl;
    sstr << tab
         << "-ls-cl <n>  --loop-split-cl <n>         oracle: per-loop per-chunk overhead "
            "(default 20 cycles, implies -ls-fuse)."
         << endl;
    sstr << tab
         << "-ls-spill <n> --loop-split-spill-weight <n> oracle: cycles per register-cycle "
            "above R (default 4, implies -ls-fuse)."
         << endl;
    sstr << tab
         << "-ls-load <n> --loop-split-load-weight <n> oracle: issue slots per buffer load "
            "(0 = free, default 1, implies -ls-fuse)."
         << endl;
    sstr << tab
         << "-ftz <n>    --flush-to-zero <n>         code added to recursive signals [0:no "
            "(default), 1:fabs based, "
            "2:mask based (fastest)]."
         << endl;
    sstr << tab
         << "-hlf <n>    --hash-load-factor <n>      load factor that triggers tlib hash table "
            "growth (0.7 by default) ; internal compiler tuning knob, never changes generated "
            "code, see TLIB.md."
         << endl;
#ifndef EMCC
    sstr << tab
         << "-norui      --no-range-ui               do not constrain the vslider/hslider/nentry values "
            "in their [min..max] range, nor read the buttons and checkboxes as 0 or 1 (by default "
            "they are : the certification assumes these values)."
         << endl;
    sstr << tab
         << "-eta        --eta-normalization         normalization loop with the eta harvest: "
            "definitions no longer recursive replace their projections (one pass by default)."
         << endl;
    sstr << tab
         << "-etai <n>   --eta-iterations <n>        iteration budget of the eta normalization "
            "loop (implies -eta; the loop may stop earlier)."
         << endl;
    sstr << tab
         << "-fui        --freeze-ui                 whether to freeze vslider/hslider/nentry to a "
            "given value (init "
            "value by default)."
         << endl;
    sstr << tab
         << "-inj <f>    --inject <f>                inject source file <f> into architecture file "
            "instead of compiling "
            "a dsp file."
         << endl;
    sstr << tab << "-scal       --scalar                    generate non-vectorized code (default)."
         << endl;
    sstr << tab
         << "-inpl       --in-place                  generates code working when input and output "
            "buffers are the same "
            "(scalar mode only)."
         << endl;
    sstr << tab << "-vec        --vectorize                 generate easier to vectorize code."
         << endl;
    sstr << tab
         << "-vs <n>     --vec-size <n>              size of the vector (default 32 samples, 128 under -cut)."
         << endl;
    sstr << tab
         << "-lv <n>     --loop-variant <n>          [0:fastest, fixed vector size and a remaining "
            "loop (default), "
            "1:simple, variable vector size, 2:fixed, fixed vector size]."
         << endl;
    sstr << tab
         << "-omp        --openmp                    generate OpenMP pragmas, activates "
            "--vectorize option."
         << endl;
    sstr << tab
         << "-pl         --par-loop                  generate parallel loops in --openmp mode."
         << endl;
    sstr << tab
         << "-sch        --scheduler                 generate tasks and use a Work Stealing "
            "scheduler, activates "
            "--vectorize option."
         << endl;
    sstr << tab
         << "-ocl        --opencl                    generate tasks with OpenCL (experimental)."
         << endl;
    sstr << tab
         << "-cuda       --cuda                      generate tasks with CUDA (experimental)."
         << endl;
    sstr << tab
         << "-dfs        --deep-first-scheduling     schedule vector loops in deep first order."
         << endl;
    sstr << tab
         << "-g          --group-tasks               group single-threaded sequential tasks "
            "together when -omp or -sch "
            "is used."
         << endl;
    sstr << tab
         << "-fun        --fun-tasks                 separate tasks code as separated functions "
            "(in -vec, -sch, or "
            "-omp mode)."
         << endl;
    sstr << tab
         << "-fm <file>  --fast-math <file>          use optimized versions of mathematical "
            "functions implemented in "
            "<file>, use 'faust/dsp/fastmath.cpp' when file is 'def', assume functions are defined "
            "in the architecture "
            "file when file is 'arch'."
         << endl;
    sstr << tab
         << "-mapp       --math-approximation        simpler/faster versions of "
            "'floor/ceil/fmod/remainder' functions."
         << endl;
    sstr << tab
         << "-noshs      --no-share-sums             keep the dense sums of the normal form (by "
            "default they are factored by coefficient and their common sub-sums shared)."
         << endl;
    sstr << tab
         << "-noxw       --no-exact-weights          keep the products (1 + w) * y of the "
            "normal form (by default, a small w is written w * y + y, read exactly)."
         << endl;
    sstr << tab
         << "-nosip      --no-scale-in-power         keep the products 2^(j*k) * pow(t, k) of the "
            "normal form (by default, at the sample rate, written pow(2^j * t, k), exactly)."
         << endl;
    sstr << tab
         << "-noin       --no-integer-narrowing      keep the conversions to int of the reals computed from "
            "integers (by default, int(min(x, float(n))) is written min(int(x), n), exactly)."
         << endl;
    sstr << tab
         << "-nomc       --no-call-memo              call a costly function at every sample (by default, in C, C++ and ocpp, "
            "a call whose arguments settle, as a smoothed control, is made again only when an argument changed)."
         << endl;
    sstr << tab
         << "-noim       --no-inline-math            call the libm for every mathematical function (by default, in C, C++ and ocpp, "
            "single precision, sin, cos and tanh are written without a call where the interval of the argument allows ; the sine and the cosine of one argument keep their calls)."
         << endl;
    sstr << tab
         << "-nost       --no-settled-regime         compute at every sample what depends only on smoothed controls (by "
            "default, in C, C++ and ocpp, it is computed once per block while every smoother has reached its target)."
         << endl;
    sstr << tab
         << "-norcp      --no-reciprocals            keep the divisions (by default, outside the cone of the "
            "decisions, x / d is written x * (1 / d) when d is slower than the division or divides several signals)."
         << endl;
    sstr << tab
         << "-nogt       --no-guarded-temps          compute every temporary at each sample (by default in cpp, "
            "c and ocpp, a temporary read only in one branch of a select2 with a slow selector is computed under it)."
         << endl;
    sstr << tab
         << "-mcs <n>    --min-certified-seconds <n> refuse a program certified for less than n "
            "seconds at 48000 Hz (default 10, 0 accepts any duration)."
         << endl;
    sstr << tab
         << "-nocert     --no-certification          accept, with a warning, a delay whose lower bound "
            "may be negative and a soundfile part beyond its range, held within their range at run "
            "time, and a program certified for too short a time."
         << endl;
    sstr << tab
         << "-nosl       --no-sum-lanes              keep the long sums as chains (by default their "
            "sample-rate terms are added in 4 interleaved partial sums)."
         << endl;
    sstr << tab
         << "-nolt       --no-late-taps              keep the taps of the filters in their order (by "
            "default a real FIR adds its tap of delay 0 last, and an IIR its input)."
         << endl;
    sstr << tab
         << "-nofam      --no-families               (ocpp) keep the members of a family as scalar code "
            "(by default the identical computations on different data read by a sum are computed in "
            "one loop over arrays, their sum in lanes)."
         << endl;
    sstr << tab
         << "-fam-split <n> --family-split <n>       (ocpp) the loop of a family split in two (its terms, "
            "then their sum) from n nodes per member (default 24)."
         << endl;
    sstr << tab
         << "-noreprc    --no-reprc                  (Rust only) Don't force dsp struct layout to "
            "follow C ABI."
         << endl;
    sstr << tab
         << "-ns <name>  --namespace <name>          generate C++ or D code in a namespace <name>."
         << endl;

    sstr << tab << "-vhdl-trace    --vhdl-trace             activate trace." << endl;
    sstr << tab
         << "-vhdl-float    --vhdl-float             uses IEEE-754 format for samples instead of "
            "fixed point."
         << endl;
    sstr << tab
         << "-vhdl-components <file> --vhdl-components <file>    path to a file describing custom "
            "components for the "
            "VHDL backend."
         << endl;
    sstr << tab
         << "-fpga-mem <n>     --fpga-mem <n>        FPGA block ram max size, used in -mem1/-mem2 "
            "mode."
         << endl;
    sstr << tab
         << "-fpga-mem-th <n>  --fpga-mem-th <n>     FPGA array size threshold (in unit of the "
            "memory type), used in -mem1/-mem2 "
            "mode."
         << endl;

    sstr << tab
         << "-rnt        --rust-no-faustdsp-trait    (Rust only) Don't generate FaustDsp trait "
            "implementation."
         << endl;
    sstr << tab
         << "-rnlm       --rust-no-libm              (Rust only) Don't generate FFI calls to libm."
         << endl;

#endif
#ifndef EMCC
    sstr << endl << "Block diagram options:" << line;
    sstr << tab
         << "-ps        --postscript                 print block-diagram to a postscript file."
         << endl;
    sstr << tab << "-svg       --svg                        print block-diagram to a svg file."
         << endl;
    sstr << tab
         << "                                        the files go into the <name>-svg/ "
            "directory beside the .dsp source (or in the -O directory)."
         << endl;
    sstr << tab
         << "-sd        --simplify-diagrams          try to further simplify diagrams before "
            "drawing."
         << endl;
    sstr << tab
         << "-drf       --draw-route-frame           draw route frames instead of simple cables."
         << endl;
    sstr << tab
         << "-f <n>     --fold <n>                   threshold to activate folding mode during "
            "block-diagram "
            "generation (default 25 elements)."
         << endl;
    sstr << tab
         << "-fc <n>    --fold-complexity <n>        complexity threshold to fold an expression in "
            "folding mode "
            "(default 2)."
         << endl;
    sstr << tab
         << "-mns <n>   --max-name-size <n>          threshold during block-diagram generation "
            "(default 40 char)."
         << endl;
    sstr << tab
         << "-sn        --simple-names               use simple names (without arguments) during "
            "block-diagram "
            "generation."
         << endl;
    sstr << tab << "-blur      --shadow-blur                add a shadow blur to SVG boxes."
         << endl;
    sstr << tab << "-sc        --scaled-svg                 automatic scalable SVG." << endl;
    sstr << tab
         << "-sst <n>   --svg-step <n>               print block-diagram to svg files you can "
            "step through, sample by sample, in a web browser: each wire shows its value for "
            "samples 0 to n-1, computed at 44100 Hz with the controls at their default values "
            "unless -ssc changes them; a folded diagram used at several places holds the values "
            "of each use (implies -svg)."
         << endl;
    sstr << tab
         << "-ssi <expr> --svg-step-input <expr>      Faust expression (0 inputs, 1 or "
            "as many outputs as process has inputs) giving the test signal fed to process "
            "with -sst, evaluated with the definitions of the program (default \"1-1'\", "
            "an impulse)."
         << endl;
    sstr << tab
         << "-ssc <c>   --svg-step-control <c>       with -sst, set a control (button, checkbox, "
            "slider, nentry, by its label) to a value from a sample on: <c> is label=value or "
            "label=value@n (default n = 0), repeatable."
         << endl;
    sstr << tab
         << "-sso <s>   --svg-step-offset <s>        with -sst, show samples s to s+n-1 "
            "instead of 0 to n-1 (default 0); the first s samples are computed too, so a "
            "large offset can reach the -t timeout."
         << endl;

    sstr << endl << "Math doc options:" << line;
    sstr << tab
         << "-mdoc       --mathdoc                   print math documentation of the Faust program "
            "in LaTeX format in "
            "a -mdoc folder."
         << endl;
    sstr
        << tab
        << "-mdlang <l> --mathdoc-lang <l>          if translation file exists (<l> = en, fr, ...)."
        << endl;
    sstr << tab
         << "-stripmdoc  --strip-mdoc-tags           strip mdoc tags when printing Faust -mdoc "
            "listings."
         << endl;

    sstr << endl << "Debug options:" << line;
    sstr << tab << "-d          --details                   print compilation details." << endl;
    sstr << tab
         << "-time       --compilation-time          display compilation phases timing information."
         << endl;
    sstr << tab
         << "-flist      --file-list                 print file list (including libraries) used to "
            "eval process."
         << endl;
    sstr << tab
         << "-tg         --task-graph                print the internal task graph in dot format."
         << endl;
    sstr << tab
         << "-sg         --signal-graph              print the internal signal graph in dot format."
         << endl;
    sstr << tab
         << "-rg         --retiming-graph            print the internal signal graph after "
            "retiming in dot format."
         << endl;
    sstr << tab
         << "-norm       --normalized-form           print signals in normalized form, as equations "
            "with their types, and exit."
         << endl;
    sstr << tab
         << "-me         --math-exceptions           check / for 0 as denominator and remainder, "
            "fmod, sqrt, log10, "
            "log, acos, asin functions domain."
         << endl;
    sstr << tab
         << "-sts        --strict-select             generate strict code for 'selectX' even for "
            "stateless branches "
            "(both are computed)."
         << endl;
    sstr << tab << "-wall       --warning-all               print all warnings." << endl;
    sstr << tab
         << "-t <sec>    --timeout <sec>             abort compilation after <sec> seconds "
            "(default 120)."
         << endl;

    sstr << endl << "Information options:" << line;
    sstr << tab << "-h          --help                      print this help message." << endl;
    sstr << tab
         << "-v          --version                   print version information and embedded "
            "backends list."
         << endl;
    sstr
        << tab
        << "-libdir     --libdir                    print directory containing the Faust libraries."
        << endl;
    sstr << tab
         << "-includedir --includedir                print directory containing the Faust headers."
         << endl;
    sstr << tab
         << "-archdir    --archdir                   print directory containing the Faust "
            "architectures."
         << endl;
    sstr << tab
         << "-dspdir     --dspdir                    print directory containing the Faust dsp "
            "libraries."
         << endl;
    sstr << tab
         << "-pathslist  --pathslist                 print the architectures and dsp library paths."
         << endl;

    sstr << endl << "Certification:" << line;
    sstr << tab << "A program is accepted only when the interval analysis proves that its delays stay "
                   "within their lines. Table indices and soundfile parts are held within their range at "
                   "run time, a conversion to an integer saturates (NaN gives 0), and an integer remainder "
                   "by 0 gives 0 (-2147483648 % -1 its exact value, 0). A signal without any valid value "
                   "(always NaN or an undefined operation) is refused, even when the outputs do not depend "
                   "on it (-norm prints the interval of each equation)."
         << endl;
    sstr << tab << "Under -wall, a second analysis checks that no signal computes NaN or an infinity when "
                   "the audio inputs stay within [-1, 1] and the controls within their ranges : it names the "
                   "sources it finds, the foreign functions, whose domain is unknown, and the recursions it "
                   "does not prove contracting. It does not change the code."
         << endl;
    sstr << tab << "The proof assumes IEEE arithmetic rounded to nearest, the operations computed in the "
                   "order the code is emitted, and the mathematical functions of the C library within 2 ulps. "
                   "A C compiler may contract a product and a sum into a fused multiply-add : the bounds "
                   "hold the contracted values too."
         << endl;
    sstr << tab << "It does not cover code compiled under fast-math : the LLVM backend (unless "
                   "FAUST_DEBUG=FAUST_LLVM_NO_FM), a C++ compiler run with -ffast-math (as faustoptflags "
                   "may do), or the approximations of -fm, which may reassociate or approximate the "
                   "operations and produce values the analysis does not bound."
         << endl;
    sstr << tab << "-mcs <n> sets the shortest certified duration accepted ; -nocert accepts, with a "
                   "warning, what the analysis may only have approximated."
         << endl;

    sstr << endl << "Environment variables:" << line;
    sstr << tab << "FAUST_DEBUG      = FAUST_LLVM1          print LLVM IR before optimisation."
         << endl;
    sstr << tab << "FAUST_DEBUG      = FAUST_LLVM2          print LLVM IR after optimisation."
         << endl;
    sstr << tab << "FAUST_DEBUG      = FIR_PRINTER          print FIR after generation." << endl;
    sstr << tab
         << "FAUST_DEBUG      = FAUST_LLVM_NO_FM     deactivate fast-math optimisation in LLVM IR."
         << endl;
    sstr << tab
         << "FAUST_LLVM_RELOAD = 1                   reload the LLVM module from its bitcode before the JIT."
         << endl;
    sstr << tab << "FAUST_OPT        = FAUST_SIG_NO_NORM    deactivate signal normalisation."
         << endl;

    sstr << endl << "Example:" << line;
    sstr << "faust -a jack-gtk.cpp -o myfx.cpp myfx.dsp" << endl;
#endif
    return sstr.str();
}

string global::printLibDir()
{
    stringstream sstr;
    sstr << gFaustRootDir << kPSEP << LIBDIR << endl;
    return sstr.str();
}
string global::printIncludeDir()
{
    stringstream sstr;
    sstr << gFaustRootDir << kPSEP << "include" << endl;
    return sstr.str();
}
string global::printArchDir()
{
    stringstream sstr;
    sstr << gFaustRootDir << kPSEP << "share" << kPSEP << "faust" << endl;
    return sstr.str();
}
string global::printDspDir()
{
    stringstream sstr;
    sstr << gFaustRootDir << kPSEP << "share" << kPSEP << "faust" << endl;
    return sstr.str();
}
string global::printPaths()
{
    stringstream sstr;
    sstr << "FAUST dsp library paths:" << endl;
    for (const auto& path : gImportDirList) {
        sstr << path << endl;
    }
    sstr << "\nFAUST architectures paths:" << endl;
    for (const auto& path : gArchitectureDirList) {
        sstr << path << endl;
    }
    sstr << endl;
    return sstr.str();
}

void global::printDirectories()
{
    if (gHelpSwitch) {
        cout << printHelp();
        throw faustexception();
    }
    if (gVersionSwitch) {
        cout << printVersion();
        throw faustexception();
    }
    if (gLibDirSwitch) {
        cout << printLibDir();
        throw faustexception();
    }
    if (gIncludeDirSwitch) {
        cout << printIncludeDir();
        throw faustexception();
    }
    if (gArchDirSwitch) {
        cout << printArchDir();
        throw faustexception();
    }
    if (gDspDirSwitch) {
        cout << printDspDir();
        throw faustexception();
    }
    if (gPathListSwitch) {
        cout << printPaths();
        throw faustexception();
    }
}

// For box/sig generation
void global::clear()
{
    gBoxCounter = 0;
    gBoxTable.clear();
    gBoxTrace.clear();

    gSignalCounter = 0;
    gSignalTable.clear();
    gSignalTrace.clear();
}

#ifdef FIR_BUILD

void statsTreeCreated()
{
    gGlobal->gStats.fTreesCreated++;
}

void statsTreeReused()
{
    gGlobal->gStats.fTreesReused++;
}

void statsPropertySet()
{
    gGlobal->gStats.fPropertySets++;
}

void statsPropertyGet()
{
    gGlobal->gStats.fPropertyGets++;
}

// Print compiler statistics for performance analysis
void CompilerStats::print(std::ostream& out) const
{
    out << "\n========== COMPILER STATISTICS ==========\n";

    out << "\n--- Phase 1: Parsing ---\n";
    out << "  (not instrumented)\n";

    out << "\n--- Phase 2: Box Evaluation ---\n";
    out << "  eval() calls:            " << fEvalCalls << "\n";
    out << "  eval() cache hits:       " << fEvalCacheHits;
    if (fEvalCalls > 0) {
        out << " (" << (100.0 * fEvalCacheHits / fEvalCalls) << "%)";
    }
    out << "\n";
    out << "  eval() cache misses:     " << fEvalCacheMisses << "\n";
    out << "  Loop detector calls:     " << fLoopDetectorCalls << "\n";
    out << "  Stack detector calls:    " << fStackDetectorCalls << "\n";

    out << "\n--- Phase 3: Propagation ---\n";
    out << "  propagate() calls:       " << fPropagateCalls << "\n";
    out << "  propagate() cache hits:  " << fPropagateCacheHits;
    if (fPropagateCalls > 0) {
        out << " (" << (100.0 * fPropagateCacheHits / fPropagateCalls) << "%)";
    }
    out << "\n";
    out << "  propagate() cache misses:" << fPropagateCacheMisses << "\n";

    out << "\n--- Box Type Computation ---\n";
    out << "  getBoxType() calls:      " << fGetBoxTypeCalls << "\n";
    out << "  getBoxType() cache hits: " << fGetBoxTypeCacheHits;
    if (fGetBoxTypeCalls > 0) {
        out << " (" << (100.0 * fGetBoxTypeCacheHits / fGetBoxTypeCalls) << "%)";
    }
    out << "\n";
    out << "  getBoxType() computed:   " << fGetBoxTypeComputed << "\n";

    out << "\n--- Environment Operations ---\n";
    out << "  Environment lookups:     " << fEnvLookups << "\n";
    if (fEnvLookups > 0) {
        out << "  Average lookup depth:    " << (1.0 * fEnvLookupTotalDepth / fEnvLookups) << "\n";
    }
    out << "  Env layers pushed:       " << fEnvLayersPushed << "\n";

    out << "\n--- Pattern Matching ---\n";
    out << "  build automaton calls:        " << fPatternMatcherBuildCalls << "\n";
    out << "  build total time (ms):        " << fPatternMatcherBuildTimeMs << "\n";
    if (fPatternMatcherBuildCalls > 0) {
        out << "  build avg time (ms):          "
            << (fPatternMatcherBuildTimeMs / fPatternMatcherBuildCalls) << "\n";
    }
    out << "  apply calls:                  " << fPatternMatcherApplyCalls << "\n";
    out << "  apply total time (ms):        " << fPatternMatcherApplyTimeMs << "\n";
    if (fPatternMatcherApplyCalls > 0) {
        out << "  apply avg time (ms):          "
            << (fPatternMatcherApplyTimeMs / fPatternMatcherApplyCalls) << "\n";
    }

    out << "\n--- Tree Operations ---\n";
    out << "  Trees created:           " << fTreesCreated << "\n";
    out << "  Trees reused (hash):     " << fTreesReused;
    if (fTreesCreated + fTreesReused > 0) {
        out << " (" << (100.0 * fTreesReused / (fTreesCreated + fTreesReused)) << "% reuse rate)";
    }
    out << "\n";
    out << "  Property set ops:        " << fPropertySets << "\n";
    out << "  Property get ops:        " << fPropertyGets << "\n";

    out << "\n--- Iteration Constructs ---\n";
    out << "  par() iterations:        " << fParIterations << "\n";
    out << "  seq() iterations:        " << fSeqIterations << "\n";
    out << "  sum() iterations:        " << fSumIterations << "\n";
    out << "  prod() iterations:       " << fProdIterations << "\n";

    out << "\n==========================================\n";
}
#endif


/*
    Threaded calls API: the compilation code is executed in a separate
    thread so that the stack size can be raised to MAX_STACK_SIZE.
 */

#if !defined(EMCC)
/*
    The compilation needs the default floating-point environment: rounding to
    nearest, subnormal values preserved and exceptions masked. The interval
    analysis takes nexttoward(0.0, 1.0) as a strict positive bound, which
    DAZ (denormals-are-zero) reads as 0. The compilation thread may inherit
    the environment of the calling thread (glibc does), and audio hosts often
    enable DAZ and FTZ (x86) or FZ (AArch64) there. The thread only runs the
    compilation, so the environment is not restored.
 */
static void setDefaultFloatEnv()
{
    std::fesetenv(FE_DFL_ENV);
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && (_M_IX86_FP >= 1))
    // Exceptions masked, rounding to nearest, DAZ and FTZ cleared
    _mm_setcsr(0x1F80);
#elif defined(__aarch64__)
    // Rounding to nearest, FZ, FZ16, DN and AH cleared, traps disabled
    uint64_t fpcr = 0;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
#endif
}

struct ThreadedCall {
    threaded_fun fFun;
    void*        fArg;
};

static void* callWithDefaultFloatEnv(void* arg)
{
    ThreadedCall* call = static_cast<ThreadedCall*>(arg);
    setDefaultFloatEnv();
    return call->fFun(call->fArg);
}
#endif

void callFunWithStackSize(threaded_fun fun, void* arg, size_t stack_size)
{
#if defined(EMCC)
    // No thread support in JavaScript
    fun(arg);
#elif defined(_WIN32)
    ThreadedCall call{fun, arg};
    DWORD        id;
    // reserve, do not commit : the stack is only touched as far as used
    HANDLE thread = CreateThread(NULL, stack_size, LPTHREAD_START_ROUTINE(callWithDefaultFloatEnv),
                                 &call, STACK_SIZE_PARAM_IS_A_RESERVATION, &id);
    faustassert(thread != NULL);
    WaitForSingleObject(thread, INFINITE);
#else
    ThreadedCall   call{fun, arg};
    pthread_t      thread;
    pthread_attr_t attr;
    faustassert(pthread_attr_init(&attr) == 0);
    faustassert(pthread_attr_setstacksize(&attr, stack_size) == 0);
    faustassert(pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE) == 0);
    faustassert(pthread_create(&thread, &attr, callWithDefaultFloatEnv, &call) == 0);
    faustassert(pthread_join(thread, nullptr) == 0);
    faustassert(pthread_attr_destroy(&attr) == 0);
#endif
}

void callFun(threaded_fun fun, void* arg)
{
    callFunWithStackSize(fun, arg, MAX_STACK_SIZE);
}
