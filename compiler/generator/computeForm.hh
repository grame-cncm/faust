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

#pragma once

#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "columnFir.hh"
#include "signals.hh"
#include "sumLanes.hh"

/**
 * The translation of a certified program into its computation form (computeSignals.hh,
 * FaustAlgebra/ComputeAlgebra.hh) : the decisions the code generation used to read in the
 * certified intervals are taken here, once, and become data of the nodes. The intervals
 * are read by this translation only.
 *
 * Every other node is rebuilt as it is (a recursive group with a fresh variable, the
 * immutability protocol). A translated node keeps the certified type of its source : the
 * same value, only the way to compute it is decided. A tree built here is newer than its
 * source : an emission that orders its statements by the creation of the trees (ocpp)
 * may order them otherwise, the same computations.
 */
class ComputeForm {
   public:
    /// L : the certified program (typeAnnotation done), a list of roots or a signal. With
    /// lower, the program translated is then lowered (spec LA-FORME-DE-CALCUL, "Le nouvel
    /// ordre", step 2) : shareSums, exactWeights and sumLanes (lanes in the given order),
    /// each under its option, outside the cone of the memory decisions (a delay amount, an
    /// index, an integer conversion), never under -fx (whose fixed-point types are read in
    /// the intervals). With families (-fam, LES-FAMILLES-DE-LA-FORME-DE-CALCUL), the sum
    /// families are found first and frozen through the lowerings, which leave them as they are.
    /// With columns (-nofircol), the FIR to compute by columns is chosen at the same point, before
    /// the lowerings that factor the filters
    explicit ComputeForm(Tree L, bool lower = false, LaneOrder order = LaneOrder::kInterleaved,
                         bool families = false, bool columns = false);

    /// translates t, a part of the program or another root the emitter compiles (a
    /// condition atom, a display signal) : the same translation, shared nodes once
    Tree translate(Tree t);

    /// rebuilds a structure that holds signals of the source program (a condition, a list)
    /// on their translations ; a tree outside the program is left as it is
    Tree remap(Tree t);

    /// the translated program
    Tree program() const { return fProgram; }

    /// the choice of the FIR to compute by columns, on the program before the lowerings
    const ColumnFir& columnFir() const { return fColumnFir; }
    /// its node in the translated program, null when there is none
    Tree columnFirNode() const { return fColumnFirNode; }

   private:
    std::unordered_map<Tree, Tree> fImage;  ///< every source node -> its translation
    Tree                           fSource;     ///< the certified program
    Tree                           fProgram;
    ColumnFir                      fColumnFir;
    Tree                           fColumnFirNode = nullptr;
    void                           annotate();
    void                           lower(LaneOrder order, bool families, bool columns);
    void                           lowerCompounds();
    void                           cutSlowPrefixes();
    /// -fftfir : the FIRs computed by the construction of convolve, frozen through the lowerings
    /// (fFFTFirs, fFFTFirLeaves), their sources added in front of the program, then thawed
    std::vector<Tree>              fFFTFirs;
    std::vector<Tree>              fFFTFirLeaves;
    void                           freezeFFTFirs(std::unordered_map<Tree, Tree>& memo);
    void                           thawFFTFirs(std::unordered_map<Tree, Tree>& memo);
    static void                    markSettlingCalls(Tree L);
    static void                    markPairedCalls(Tree L);
    static void                    censusSettlingCone(Tree L, const std::unordered_set<class xtended*>& costly);
};

/// t is a costly call at the sample rate (pow, exp, log, sin...) whose arguments settle : they depend
/// only on values slower than the sample and on smoothers of a slow target and pole, which reach their
/// target and then stay constant. Its emission calls it again only when an argument changed since the
/// previous sample (-nomc) : the same values, without the calls while the arguments stay constant
bool isSettlingCall(Tree t);

/// t is the sine or the cosine of an argument whose cosine or sine is also computed by the program.
/// Both keep their calls of the libm, which the C++ compiler joins in one that computes the two
/// values on one reduction of the argument (sincosf) : two inline versions would reduce it twice
/// (-im, xtendedCodegen.hh). The generator of a table is not searched : it has a loop of its own
/// and no call to join with those of the program
bool isPairedCall(Tree t);

/// -fftfir : the FIR t is computed by the construction of convolve (LA-CONVOLUTION-PARTITIONNEE,
/// "Un très long FIR"). The computation form chose it and kept it through the lowerings, which
/// would write it as sums of delays : a FIR outside the cone of the decisions and of the bounds of
/// the domains, in a program without clock regions, whose response fftFirResponse accepts
bool isFFTFir(Tree t);

/// -fftfir : the response of the FIR t, FIR[x, c0, ..., cn] with the delay of x written as leading
/// zeros, from its first non-zero coefficient to its last, and the delay d of the first one. The FIR
/// is a real one, its coefficients numbers (a coefficient that depends on the sample rate is not
/// one), rounded to the precision of the program and finite ; at least gFFTFir of them are non-zero,
/// and the model of the partition costs less than the direct form, 2 per non-zero coefficient
/// (FAUST_OPT=FAUST_FFTFIR_NOMODEL : the threshold alone, to measure it)
bool fftFirResponse(Tree t, std::vector<double>& h, int& d);
