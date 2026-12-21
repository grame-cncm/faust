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

#ifndef _COMPILE_
#define _COMPILE_

#include <list>
#include <map>
#include <stack>
#include <string>
#include "Text.hh"
#include "klass.hh"
#include "signals.hh"
#include "uitree.hh"

#include "description.hh"
#include "faust/gui/JSONUI.h"

////////////////////////////////////////////////////////////////////////
/**
 * compileSignals : listOfSignal -> klass
 *
 * Compile a list of FAUST signals into a C++ class
 */
///////////////////////////////////////////////////////////////////////

#define kMaxHeight 1024

enum class DelayType {
    kNotADelay = 0,
    kZeroDelay,    // delay = 0
    kMonoDelay,    // 1 sample delay where 1 single variable can be used (the delay appears once in
                   // the expression)
    kSingleDelay,  // 1 sample delay where the delay appears several times in the expression, so a
                   // buffer of size 2 is used
    kCopyDelay,    // longer delay with a cache
    kDenseDelay,   // longer delay with a cache, only when the read density is high enough
    kMaskRingDelay,   // sparse delay without cache, using wrapping index (based on a power-of-two
                      // size and a mask)
    kSelectRingDelay  // sparse delay without cache, using wrapping index (based on an if/select)
};
std::string nameDelayType(DelayType dt);

/// The duration a certificate of the interval analysis covers, n samples, written at
/// 48000 Hz and at the largest sampling rate, 192000 Hz : "30 seconds at 48000 Hz (7.5
/// seconds at 192000 Hz)"
std::string certifiedDuration(double samples);

/// The warnings of the certification (the duration a program is certified for, -fm),
/// recorded with the other warnings (getWarningMessages) ; the command line prints them
/// even without -wall
bool isCertificationWarning(const std::string& warning);

/// FAUST_CHECK_LIGHT_TYPES=1 : the attributes of the certified typing (nature,
/// variability, computability, vectorability, booleanity) compared, signal by signal,
/// with those of the exact attribute algebras alone (no interval) ; the differences are
/// reported on stderr. The light typing of the computation form rests on this equality.
void checkLightTypes(Tree L);

/// A program bounded only for a limited time is refused under -mcs seconds at 48000 Hz (10
/// by default, 480000 samples) ; the developer is told the duration otherwise (main)
void checkCertificates();

/// The refusals that no run-time guard can replace, on the certified types of the program
/// reached from roots (its outputs and the bargraphs it computes) : a signal without any
/// valid value (always NaN or an undefined operation), even when a conversion, a comparison
/// or a selection keeps it away from the outputs, and an integer remainder that may stop
/// the execution (a divisor that may be 0, or -2147483648 % -1) without the defined form
/// the normal form gives it. -nocert does not waive them.
void checkValidity(Tree roots);

/// -wall : the numeric certificate (no NaN, no infinity on any signal) checked by a second
/// analysis of the program checkValidity last saw, with the audio inputs within [-1, 1] ;
/// the sources of NaN and infinity, the foreign functions and the recursions the analysis
/// does not prove contracting are reported in one warning. Run after the generation of the
/// code, which it does not change.
void reportNumericCertificate();

/// -norm : the equations of L printed with the types the typing gives them, then the
/// compilation stopped ; the checks that refuse a program are left out, so that a refused
/// program is printed too
[[noreturn]] void dumpEquations(Tree L);

class Compiler : public virtual Garbageable {
   protected:
    Klass*       fClass;
    bool         fNeedToDeleteClass;
    Tree         fUIRoot;
    Description* fDescription;
    JSONUI       fJSON;
    UITree       fUITree;

   public:
    Compiler(const std::string& name, const std::string& super, int numInputs, int numOutputs,
             bool vec);
    Compiler(Klass* k);

    virtual ~Compiler();

    virtual void compileMultiSignal(Tree lsig)  = 0;
    virtual void compileSingleSignal(Tree lsig) = 0;

    Klass* getClass() { return (Klass*)fClass; }

    void         setDescription(Description* descr) { fDescription = descr; }
    Description* getDescription() { return fDescription; }

   protected:
    virtual Tree prepare(Tree L0)  = 0;
    virtual Tree prepare2(Tree L0) = 0;

    // management of includes and libraries
    void addIncludeFile(const std::string& str) { fClass->addIncludeFile(str); }
    void addLibrary(const std::string& str) { fClass->addLibrary(str); }

    // management of the tree-like description of the UI
    void generateWidgetCode(Tree fulllabel, Tree varname, Tree sig);
    void generateMetaData();
    void generateUserInterfaceTree(Tree t, bool root = false);
    void generateUserInterfaceElements(Tree elements);
    void generateMacroInterfaceTree(const std::string& pathname, Tree t);
    void generateMacroInterfaceElements(const std::string& pathname, Tree elements);
    void generateWidgetMacro(const std::string& pathname, Tree fulllabel, Tree varname, Tree sig);

    // Analyze delay type
    virtual DelayType analyzeDelayType(Tree sig) = 0;

    // the bytes of one prepared response of a convolve of n channels of m coefficients, for the
    // description of its element (0 for a compiler that does not emit the construction)
    virtual size_t convolveDataBytes(int n, int m) { return 0; }
};

#define generateEquivRecGroup generateRecGroup

void compileSignals(const std::string& name, const std::string& super, int numInputs,
                    int numOutputs, Tree lsig);

#endif
