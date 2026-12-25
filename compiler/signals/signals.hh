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

#ifndef _SIGNALS_
#define _SIGNALS_

#include <vector>

#include "sigs-export.hh"

#include "binop.hh"
#include "tlib-error.hh"
#include "sigs-state.hh"
#include "num.hh"
#include "tlib.hh"
#include "sigclock.hh"

#if defined(_WIN32) && !defined(__GNUC__)
#pragma warning(disable : 4800)
#endif

////////////////////////////////////////////////////////////////////////
/**
 * Signals
 * Block-diagrams are converted into signal expressions via
 * symbolic propagation
 */
///////////////////////////////////////////////////////////////////////

typedef std::vector<Tree> siglist;

// Constant signals : for all t, x(t)=n
SIGS_API Tree sigInt(int n);
SIGS_API Tree sigInt64(int64_t n);
SIGS_API Tree sigReal(double n);

SIGS_API bool isSigInt(Tree t, int* i);
SIGS_API bool isSigInt64(Tree t, int64_t* i);
SIGS_API bool isSigReal(Tree t, double* r);

// Waveforms
// A waveform counts time : it carries its clock as its first branch, before its values
SIGS_API Tree sigWaveform(Tree clk, const tvec& wf);
SIGS_API bool isSigWaveform(Tree s);
SIGS_API bool isSigWaveform(Tree s, tvec& values);
SIGS_API bool isSigWaveform(Tree s, Tree& clk, tvec& values);

// Inputs and outputs
SIGS_API Tree sigInput(int i);
Tree              sigOutput(int i, Tree t);

SIGS_API bool isSigInput(Tree t, int* i);
SIGS_API bool isSigOutput(Tree t, int* i, Tree& t0);

// Delay. An operation that counts time carries its clock (sigclock.hh), on which its
// instants are counted : a constructor always receives it. A matcher without a clock
// accepts any clock, for a reading that does not depend on it ; a rewriting reads the
// clock with the other form, to give it to what it builds.
Tree              sigDelay0(Tree clk, Tree t);
SIGS_API Tree sigDelay1(Tree clk, Tree t);
SIGS_API bool isSigDelay1(Tree t, Tree& t0);
SIGS_API bool isSigDelay1(Tree t, Tree& clk, Tree& t0);

SIGS_API Tree sigDelay(Tree clk, Tree t0, Tree t1);
SIGS_API bool isSigDelay(Tree t, Tree& t0, Tree& t1);
SIGS_API bool isSigDelay(Tree t, Tree& clk, Tree& t0, Tree& t1);

Tree              sigPrefix(Tree clk, Tree t0, Tree t1);
SIGS_API bool isSigPrefix(Tree t, Tree& t0, Tree& t1);
SIGS_API bool isSigPrefix(Tree t, Tree& clk, Tree& t0, Tree& t1);

/// The exit of a clock region : Up(clk, y) is the signal of the parent of clk that is worth
/// y at the current instant of clk, 0 as long as clk has not started. clk is never the root
/// clock, and a region of cadence 1, which is no region, has no exit.
SIGS_API Tree sigUp(Tree clk, Tree y);
SIGS_API bool isSigUp(Tree s);
SIGS_API bool isSigUp(Tree s, Tree& clk, Tree& y);

/// The exit of an interleaved circuit : Braid(clk, phase, ys) is the signal of the parent of clk
/// that is worth, at each of its instants, the exit of the result number phase of the last
/// frame, Up(clk, ys[phase]). The results are read one per instant from one array.
SIGS_API Tree sigBraid(Tree clk, Tree phase, const tvec& ys);

/// The entry of an interleaved circuit : Unbraid(clk, phase, x, j, k) is the signal of clk that is
/// worth, at each of its instants, the sample number j of the frame of k samples of x that
/// ends there. The samples of a frame are written, one per instant of the parent, in one
/// array, at the cell that the phase names.
SIGS_API Tree sigUnbraid(Tree clk, Tree phase, Tree x, int j, int k);
SIGS_API bool isSigUnbraid(Tree s);
SIGS_API bool isSigUnbraid(Tree s, Tree& clk, Tree& phase, Tree& x, int& j, int& k);
SIGS_API bool isSigBraid(Tree s);
SIGS_API bool isSigBraid(Tree s, Tree& clk, Tree& phase, tvec& ys);

/// An output of a selection of n circuits, n >= 2 : OneOf(sel, clks, ys) is the signal of the
/// parent p of the clocks clks that is worth, at each of its instants, ys[sel]. The selector sel
/// is an integer signal of p in [0, n-1]. The circuit number i is computed on the clock clks[i],
/// of cadence sel == i : one circuit runs at each instant of p, the others are frozen, and the
/// value read has always just been computed. The clocks of a selection have one occurrence. The
/// outputs of one selection have the same selector and the same clocks.
/// A circuit that is proved never chosen, its cadence being the constant 0, has the result 0.
SIGS_API Tree sigOneOf(Tree sel, const tvec& clks, const tvec& ys);
SIGS_API bool isSigOneOf(Tree s);
SIGS_API bool isSigOneOf(Tree s, Tree& sel, tvec& clks, tvec& ys);

/// The entry of a spectral processing : SpecBin(clk, time, x, n, r, d, b) is the signal of clk,
/// the clock of the frames, that is worth, at each of its instants, the part b of the real FFT of
/// a frame of n samples of x, windowed : b = 2k is the real part of the bin k, b = 2k + 1 its
/// imaginary part, 0 <= k <= n/2. A frame ends every n/r instants of the parent of clk, dp
/// instants before the instant of clk that reads it (spectralLayout(n, r, d)). time is the
/// signal of the parent that counts its instants, (t + 1) modulo a power of 2.
SIGS_API Tree sigSpecBin(Tree clk, Tree time, Tree x, int n, int r, int d, int b);
SIGS_API bool isSigSpecBin(Tree s);
SIGS_API bool isSigSpecBin(Tree s, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d, int& b);

/// The exit of a spectral processing : SpecOut(clk, time, n, r, d, ys) is the signal of the
/// parent of clk that adds the frames of one output channel : at each instant of clk, the n + 2
/// signals ys are the bins of a frame, in the order of SpecBin ; the frame is transformed back,
/// windowed, and its sample j is added to the output d + j instants after the end of the frame.
SIGS_API Tree sigSpecOut(Tree clk, Tree time, int n, int r, int d, const tvec& ys);
SIGS_API bool isSigSpecOut(Tree s);
SIGS_API bool isSigSpecOut(Tree s, Tree& clk, Tree& time, int& n, int& r, int& d, tvec& ys);

/// A control read by a spectral processing : SpecHold(clk, time, x, n, r, d) is the signal of
/// clk, the clock of the frames, that is worth, at each of its instants, the value of x at the end
/// of the frame that P computes there. x is a signal of the parent of clk, a user interface
/// element, written at each end of a frame, the instants where time = 0 modulo n/r : P reads
/// the controls of the instant that ends its frame, whatever the instant where it computes.
SIGS_API Tree sigSpecHold(Tree clk, Tree time, Tree x, int n, int r, int d);
SIGS_API bool isSigSpecHold(Tree s);
SIGS_API bool isSigSpecHold(Tree s, Tree& clk, Tree& time, Tree& x, int& n, int& r, int& d);

/// A partitioned convolution : Convolve(clk, path, c, n, m, ratio, x) is channel c of convolve(label, n, m)
/// applied to x, y(t) = sum_{k < m} h_c[k] x(t - k), where h_c is channel c of the response that
/// the user interface element at path selects at the start of each block. The n channels of one
/// element share its path and its zone. t counts the instants of clk, as it does for FIR.
/// ratio is the sampling rate seen where the convolution is written, as a factor of the rate of the
/// host : N in an upsampling by N, 1/N in a downsampling by N, 1 elsewhere. The architecture, that
/// gives the coefficients, adapts them to that rate.
SIGS_API Tree sigConvolve(Tree clk, Tree path, int c, int n, int m, double ratio, Tree x);
SIGS_API bool isSigConvolve(Tree s);
SIGS_API double sigConvolveRatio(Tree s);
SIGS_API bool isSigConvolve(Tree s, Tree& path, int& c, int& n, int& m, Tree& x);
SIGS_API bool isSigConvolve(Tree s, Tree& clk, Tree& path, int& c, int& n, int& m, Tree& x);

/// The layout of spectral(n, r, d, P) in time. The work of the transforms is done at the ends of
/// grains, the instants g - 1 modulo g, g = min(64, h) with h = n/r the hop. P runs dp instants
/// after the end of its frame, dp = min(d/2 rounded down to a multiple of g, h - g) : the end of the
/// transform of a frame, released by its last samples, is spread before P, the beginning of the
/// inverse transform after P. The frames of an input are kept from their first sample to the end of
/// the loop of P, h - g instants after P, those of an output from P to their last sample : inFrames
/// and outFrames buffers, powers of 2. The time, (t + 1) mod span, numbers the instants ; span is a
/// power of 2, a multiple of both numbers of frames times h.
struct SpectralLayout {
    int grain;
    int hop;
    int dp;
    int inFrames;
    int outFrames;
    int span;
};
SIGS_API SpectralLayout spectralLayout(int n, int r, int d);

/// The delays of the box primitives ' @ and prefix : written on the clock of the samples,
/// until the propagation gives them its current clock
SIGS_API Tree primDelay1(Tree t);
SIGS_API Tree primDelay(Tree t0, Tree t1);
SIGS_API Tree primPrefix(Tree t0, Tree t1);

/// The clock that an operation carries (a delay, a prefix, a kernel that reads the past, a
/// waveform, a table that is written, and the exit of a region, whose result is on the
/// parent of that clock), nullptr for any other signal
SIGS_API Tree sigClock(Tree t);

// Int, Bitcast and Double casting
SIGS_API Tree sigIntCast(Tree t);
Tree              sigBitCast(Tree t);
SIGS_API Tree sigFloatCast(Tree t);

bool isSigIntCast(Tree t);
bool isSigBitCast(Tree t);
bool isSigFloatCast(Tree t);

SIGS_API bool isSigIntCast(Tree t, Tree& x);
bool              isSigBitCast(Tree t, Tree& x);
SIGS_API bool isSigFloatCast(Tree t, Tree& x);

// Tables
Tree sigRDTbl(Tree tbl, Tree ri);
// for rwtable and rdtable (with wi and ws = ::nil())
// A read-only table has no clock. A table that is written is a memory on a clock, its
// first branch ; its matcher gives nullptr as the clock of a read-only table.
Tree sigWRTbl(Tree size, Tree gen);
Tree sigWRTbl(Tree clk, Tree size, Tree gen, Tree wi, Tree ws);
SIGS_API bool isSigWRTbl(Tree u, Tree& clk, Tree& size, Tree& gen, Tree& wi, Tree& ws);
Tree sigGen(Tree content);

SIGS_API bool isSigRDTbl(Tree s, Tree& tbl, Tree& ri);
// for rwtable
SIGS_API bool isSigWRTbl(Tree u, Tree& size, Tree& gen, Tree& wi, Tree& ws);
// for rdtable
SIGS_API bool isSigWRTbl(Tree u, Tree& size, Tree& gen);
SIGS_API bool isSigGen(Tree t, Tree& content);
bool              isSigGen(Tree t);

SIGS_API Tree sigWriteReadTable(Tree n, Tree init, Tree widx, Tree wsig, Tree ridx);
SIGS_API Tree sigReadOnlyTable(Tree n, Tree init, Tree ridx);

// Tables for documentator
// used to replace real tables for documentation purposes only
Tree sigDocConstantTbl(Tree n, Tree init);
Tree sigDocWriteTbl(Tree n, Tree init, Tree widx, Tree wsig);
Tree sigDocAccessTbl(Tree doctbl, Tree ridx);

SIGS_API bool isSigDocConstantTbl(Tree s, Tree& n, Tree& init);
SIGS_API bool isSigDocWriteTbl(Tree s, Tree& n, Tree& init, Tree& widx, Tree& wsig);
SIGS_API bool isSigDocAccessTbl(Tree s, Tree& doctbl, Tree& ridx);

// Selectors
SIGS_API Tree sigSelect2(Tree selector, Tree s1, Tree s2);
SIGS_API Tree sigSelect3(Tree selector, Tree s1, Tree s2, Tree s3);

SIGS_API bool isSigSelect2(Tree t, Tree& selector, Tree& s1, Tree& s2);

// Interval annotation
Tree sigAssertBounds(Tree s1, Tree s2, Tree s3);
Tree sigLowest(Tree s);
Tree sigHighest(Tree s);

SIGS_API bool isSigAssertBounds(Tree t, Tree& s1, Tree& s2, Tree& s3);
SIGS_API bool isSigLowest(Tree t, Tree& s);
SIGS_API bool isSigHighest(Tree t, Tree& s);

// Arithmetical operations
SIGS_API Tree sigBinOp(SOperator op, Tree x, Tree y);
SIGS_API Tree sigBinOp(int op, Tree x, Tree y);
SIGS_API bool isSigBinOp(Tree s, int* op, Tree& x, Tree& y);

// Extended primitives (exp, cos, pow...) : the xtended* (opaque here) heading an
// application, nullptr otherwise. An xtended is attached to the ordinary symbol of its
// name, which every string leaf of the same name shares -- a label "exp", "cos"... (issue
// #323) -- so getUserData alone mistakes such a leaf for the primitive. In a signal only a
// node with branches is an application.
inline void* sigXtendedData(Tree sig)
{
    return (sig->arity() > 0) ? getUserData(sig) : nullptr;
}

// Foreign functions
Tree              sigFFun(Tree ff, Tree largs);
SIGS_API bool isSigFFun(Tree s, Tree& ff, Tree& largs);

// Foreign constants
SIGS_API Tree sigFConst(Tree type, Tree name, Tree file);
bool              isSigFConst(Tree s);
SIGS_API bool isSigFConst(Tree s, Tree& type, Tree& name, Tree& file);

// Foreign variables
SIGS_API Tree sigFVar(Tree type, Tree name, Tree file);
bool              isSigFVar(Tree s);
SIGS_API bool isSigFVar(Tree s, Tree& type, Tree& name, Tree& file);

// Emulation of all fonctions
typedef Tree (*sigFun)(Tree, Tree);

SIGS_API Tree sigAdd(Tree x, Tree y);
SIGS_API Tree sigSub(Tree x, Tree y);
SIGS_API Tree sigMul(Tree x, Tree y);
SIGS_API Tree sigDiv(Tree x, Tree y);
SIGS_API Tree sigRem(Tree x, Tree y);

SIGS_API Tree sigAND(Tree x, Tree y);
SIGS_API Tree sigOR(Tree x, Tree y);
SIGS_API Tree sigXOR(Tree x, Tree y);
SIGS_API Tree sigLeftShift(Tree x, Tree y);
SIGS_API Tree sigLRightShift(Tree x, Tree y);
SIGS_API Tree sigARightShift(Tree x, Tree y);
SIGS_API Tree sigGT(Tree x, Tree y);
SIGS_API Tree sigLT(Tree x, Tree y);
SIGS_API Tree sigGE(Tree x, Tree y);
SIGS_API Tree sigLE(Tree x, Tree y);
SIGS_API Tree sigEQ(Tree x, Tree y);
SIGS_API Tree sigNE(Tree x, Tree y);

// Extended math functions
SIGS_API Tree sigAbs(Tree x);
SIGS_API Tree sigAcos(Tree x);
SIGS_API Tree sigTan(Tree x);
SIGS_API Tree sigSqrt(Tree x);
SIGS_API Tree sigSin(Tree x);
SIGS_API Tree sigRint(Tree x);
SIGS_API Tree sigRemainder(Tree x, Tree y);
SIGS_API Tree sigPow(Tree x, Tree y);
SIGS_API Tree sigMin(Tree x, Tree y);
SIGS_API Tree sigMax(Tree x, Tree y);
SIGS_API Tree sigLog(Tree x);
SIGS_API Tree sigLog10(Tree x);
SIGS_API Tree sigFmod(Tree x, Tree y);
SIGS_API Tree sigFloor(Tree x);
SIGS_API Tree sigExp(Tree x);
SIGS_API Tree sigExp10(Tree x);
SIGS_API Tree sigCos(Tree x);
SIGS_API Tree sigCeil(Tree x);
SIGS_API Tree sigAtan(Tree x);
SIGS_API Tree sigAtan2(Tree x, Tree y);
SIGS_API Tree sigAsin(Tree x);

// Pattern matching for old fonctions
bool isSigAdd(Tree a, Tree& x, Tree& y);
bool isSigMul(Tree a, Tree& x, Tree& y);
bool isSigSub(Tree a, Tree& x, Tree& y);
bool isSigDiv(Tree a, Tree& x, Tree& y);

// Operations on tree representing numbers
bool sameMagnitude(Tree a, Tree b);

Tree addNums(Tree a, Tree b);
Tree subNums(Tree a, Tree b);
Tree mulNums(Tree a, Tree b);
Tree divExtendedNums(Tree a, Tree b);
Tree minusNum(Tree a);
Tree inverseNum(Tree a);

// Tests on constant signals
inline bool isNum(Tree a)
{
    TLIB_ASSERT(a);
    return isNum(a->node());
}
inline bool isZero(Tree a)
{
    TLIB_ASSERT(a);
    return isZero(a->node());
}
inline bool isGTZero(Tree a)
{
    TLIB_ASSERT(a);
    return isGTZero(a->node());
}
inline bool isGEZero(Tree a)
{
    TLIB_ASSERT(a);
    return isGEZero(a->node());
}
inline bool isOne(Tree a)
{
    TLIB_ASSERT(a);
    return isOne(a->node());
}
inline bool isMinusOne(Tree a)
{
    TLIB_ASSERT(a);
    return isMinusOne(a->node());
}

// Projection for recursive groups
Tree              sigProj(int i, Tree rgroup);
SIGS_API bool isProj(Tree t, int* i, Tree& rgroup);

inline bool isNum(const Tree& t, num& n)
{
    double f;
    int    i;

    if (isDouble(t->node(), &f)) {
        n = f;
        return true;
    }
    if (isInt(t->node(), &i)) {
        n = i;
        return true;
    }
    return false;
}

/*****************************************************************************
                             User Interface Elements
*****************************************************************************/

SIGS_API Tree sigButton(Tree label);
bool              isSigButton(Tree s);
SIGS_API bool isSigButton(Tree s, Tree& label);

SIGS_API Tree sigCheckbox(Tree label);
bool              isSigCheckbox(Tree s);
SIGS_API bool isSigCheckbox(Tree s, Tree& label);

SIGS_API Tree sigVSlider(Tree label, Tree init, Tree min, Tree max, Tree step);
bool              isSigVSlider(Tree s);
SIGS_API bool isSigVSlider(Tree s, Tree& label, Tree& init, Tree& min, Tree& max, Tree& step);

SIGS_API Tree sigHSlider(Tree label, Tree init, Tree min, Tree max, Tree step);
bool              isSigHSlider(Tree s);
SIGS_API bool isSigHSlider(Tree s, Tree& label, Tree& init, Tree& min, Tree& max, Tree& step);

SIGS_API Tree sigNumEntry(Tree label, Tree init, Tree min, Tree max, Tree step);
bool              isSigNumEntry(Tree s);
SIGS_API bool isSigNumEntry(Tree s, Tree& label, Tree& init, Tree& min, Tree& max, Tree& step);

// Output elements
SIGS_API Tree sigVBargraph(Tree label, Tree min, Tree max, Tree t0);
bool              isSigVBargraph(Tree s);
SIGS_API bool isSigVBargraph(Tree s, Tree& label, Tree& min, Tree& max, Tree& t0);

SIGS_API Tree sigHBargraph(Tree label, Tree min, Tree max, Tree t0);
bool              isSigHBargraph(Tree s);
SIGS_API bool isSigHBargraph(Tree s, Tree& label, Tree& min, Tree& max, Tree& t0);

SIGS_API Tree sigAttach(Tree x, Tree y);
SIGS_API bool isSigAttach(Tree s, Tree& x, Tree& y);

Tree              sigEnable(Tree x, Tree y);
SIGS_API bool isSigEnable(Tree s, Tree& x, Tree& y);

Tree              sigControl(Tree x, Tree y);
SIGS_API bool isSigControl(Tree s, Tree& x, Tree& y);

bool isUIInputItem(Tree x);
bool isUIOutputItem(Tree x);

/*****************************************************************************
                             Soundfiles (also UI elements)
*****************************************************************************/
/*
A boxSounfile(label,c) has 2 inputs and c+3 outputs:
    0   sigSoundfileLength(label, part):  the number of frames of the soundfile part (NK)
    1   sigSoundfileRate(label): the sampling rate encoded in the file (NK)
    2.. sigSoundfileBuffer(label, c, part, ridx): the cth channel content (RK or RS)
*/

SIGS_API Tree sigSoundfile(Tree label);
SIGS_API Tree sigSoundfileLength(Tree sf, Tree part);
SIGS_API Tree sigSoundfileRate(Tree sf, Tree part);
SIGS_API Tree sigSoundfileBuffer(Tree sf, Tree chan, Tree part, Tree ridx);

SIGS_API bool isSigSoundfile(Tree s, Tree& label);
SIGS_API bool isSigSoundfileLength(Tree s, Tree& sf, Tree& part);
SIGS_API bool isSigSoundfileRate(Tree s, Tree& sf, Tree& part);
SIGS_API bool isSigSoundfileBuffer(Tree s, Tree& sf, Tree& chan, Tree& part, Tree& ridx);

// for FPGA Retiming
SIGS_API Tree sigRegister(int n, Tree s);
SIGS_API bool isSigRegister(Tree s, int* n, Tree& x);

/*****************************************************************************
                             Matrix extension
*****************************************************************************/

// A tuple of signals is basically a list of signals.
// mode = 0 means normal, mode = 1 means blocked

// Access the components of a tuple.
// ts is tuple of signals, idx is a scalar signal between 0..n

// Create a tuple of signals

/*****************************************************************************
                             Access to sub signals of a signal
*****************************************************************************/

int getSubSignals(Tree sig, tvec& vsigs, bool visitgen = true);

/**
 * Test if exp is very simple that is it
 * can't be considered a real component
 * @param exp the signal we want to test
 * @return true if it a very simple signal
 */
bool verySimple(Tree exp);

/**
 * Convert a list of signals (representing numbers) into a vector of ints
 * the result is true if the conversion was possible.
 */
bool sigList2vecInt(Tree ls, std::vector<int>& v);

/**
 * Convert an stl vector of signals into a tree list of signals
 */
Tree listConvert(const siglist& a);

/**
 * Convert a Tree in stl vector of signals
 */
siglist treeConvert(Tree t);


/*****************************************************************************
                             FIR and IIR
*****************************************************************************/
// A kernel that reads the past of a signal carries its clock, as a delay does : its first
// branch. A constructor receives the clock beside the operands [x, c0, ...] ; a matcher
// gives back these operands, the source at index 0, and the clock when it is asked.
SIGS_API Tree sigFIR(Tree clk, const tvec& sigcoefs);
SIGS_API bool isSigFIR(Tree s);
SIGS_API Tree sigTemp(Tree x);
SIGS_API bool isSigTemp(Tree s, Tree& x);
SIGS_API bool isSigTemp(Tree s);
SIGS_API bool isSigFIR(Tree s, Tree c0);  // true if s is a FIR on signal c0
SIGS_API bool isSigFIR(Tree s, tvec& sigcoefs);
SIGS_API bool isSigFIR(Tree s, Tree& clk, tvec& sigcoefs);

// IIR[x, c1, ..., cn] : y(n) = x(n) + c1 y(n-1) + ... + cn y(n-n), the node reading its own past
SIGS_API Tree sigIIR(Tree clk, const tvec& sigcoefs);
SIGS_API bool isSigIIR(Tree s);
SIGS_API bool isSigIIR(Tree s, Tree c0);  // true if s is a IIR on input signal c0
SIGS_API bool isSigIIR(Tree s, tvec& sigcoefs);
SIGS_API bool isSigIIR(Tree s, Tree& clk, tvec& sigcoefs);

SIGS_API Tree sigSum(const tvec& sigsubs);
SIGS_API bool isSigSum(Tree s);
SIGS_API bool isSigSum(Tree s, tvec& sigsubs);
SIGS_API Tree sigProd(const tvec& sigsubs);
SIGS_API bool isSigProd(Tree s);
SIGS_API bool isSigProd(Tree s, tvec& sigsubs);

/*****************************************************************************
                             Compound operations
    Each one is its definition, written once so that its repeated operand
    appears once : frac(x) = x - floor(x), cfrac(x) = x - rint(x),
    mix(c, a, b) = (1 - c) * a + c * b, tpt(x) = x / (x + 1) (FaustAlgebra).

    The node's children are the operation's arguments ; a code generator
    writes the definition, as it writes a sum or a FIR.
*****************************************************************************/
SIGS_API Tree sigFrac(Tree x);
SIGS_API bool isSigFrac(Tree s, Tree& x);
SIGS_API Tree sigCfrac(Tree x);
SIGS_API bool isSigCfrac(Tree s, Tree& x);
SIGS_API Tree sigMix(Tree c, Tree a, Tree b);
SIGS_API bool isSigMix(Tree s, Tree& c, Tree& a, Tree& b);
SIGS_API Tree sigPhase(Tree x, Tree p);
SIGS_API bool isSigPhase(Tree s, Tree& x, Tree& p);
SIGS_API Tree sigTpt(Tree x);
SIGS_API bool isSigTpt(Tree s, Tree& x);

/*****************************************************************************
                       The infinite recursive mix
    IRM(x; c) is the signal y with y = mix(c, x, y@1) and y = 0 before the first
    sample : a smoother of x whose pole is c (FaustAlgebra's Irm). The node reads
    its own past without a branch, as an IIR does ; its children are x and c.
*****************************************************************************/
SIGS_API Tree sigIRM(Tree clk, Tree x, Tree c);
SIGS_API bool isSigIRM(Tree s);
SIGS_API bool isSigIRM(Tree s, Tree& x, Tree& c);
SIGS_API bool isSigIRM(Tree s, Tree& clk, Tree& x, Tree& c);

/*****************************************************************************
                       The break-point function
    Bpf(x; t1, ..., tn; r0, ..., rn) is r0 for x < t1, ri for ti <= x < t(i+1), rn for
    x >= tn and for a NaN x (every comparison false) : a selection by the position of x
    among increasing constant thresholds (FaustAlgebra's Bpf). The children are x, the
    thresholds, then the regions.
*****************************************************************************/
SIGS_API Tree sigBpf(Tree x, const tvec& t, const tvec& r);
SIGS_API bool isSigBpf(Tree s);
SIGS_API bool isSigBpf(Tree s, Tree& x, tvec& t, tvec& r);

/*****************************************************************************
                             Negation
    neg(x) = -x, the operation Neg of FaustAlgebra : the normal form writes a
    negation with it, instead of a product by -1.
*****************************************************************************/
SIGS_API Tree sigNeg(Tree x);
SIGS_API bool isSigNeg(Tree s, Tree& x);

#endif
