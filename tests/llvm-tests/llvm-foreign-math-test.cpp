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

// Check the foreign functions isnan and isinf in the LLVM JIT, and a foreign function the JIT
// cannot link. isnanf and isinff, the names a program compiled in -single calls, are not
// symbols of the C library of macOS : a call left unresolved went to address 0. The NaN and
// infinities come from instructions that carry the fast-math flags of the generated code,
// which let LLVM fold a test it could see. Each case is printed before it runs, so that a
// crash names it.
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "faust/dsp/llvm-dsp.h"

static void require(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

static const char* kDeclarations =
    "nan = ffunction(int isnanf|isnan|isnanl (float), <math.h>, \"\");\n"
    "inf = ffunction(int isinff|isinf|isinfl (float), <math.h>, \"\");\n";

struct Case {
    const char* fProcess;  // with a zero input
    int         fExpected;
};

static const Case kCases[] = {
    {"-1 - _ : sqrt : nan", 1},           // sqrt(-1)
    {"_ <: _, _' : / : nan", 1},          // 0 / 0
    {"_ <: _', log : * : nan", 1},        // 0 * -inf
    {"_ : 1 / _ : nan", 0},               // inf
    {"_ : 1 + _ : sqrt : nan", 0},        // finite
    {"_ : 1 / _ : inf", 1},               // +inf
    {"_ : -1 / _ : inf", 1},              // -inf
    {"_ : log : inf", 1},                 // log(0)
    {"_ <: _, _' : / : inf", 0},          // NaN
    {"_ : 1 + _ : inf", 0},               // finite
};

static const int kFrames = 16;

// Renders kFrames frames of a zero input; every frame must be 'expected'
template <typename REAL>
static void checkRender(llvm_dsp_factory* factory, int expected, const std::string& label)
{
    dsp* d = factory->createDSPInstance();
    require(d != nullptr, label + ": no instance");
    d->init(48000);
    std::vector<REAL> in(kFrames, REAL(0)), out(kFrames, REAL(-1));
    REAL*             ins[]  = {in.data()};
    REAL*             outs[] = {out.data()};
    d->compute(kFrames, reinterpret_cast<FAUSTFLOAT**>(ins), reinterpret_cast<FAUSTFLOAT**>(outs));
    delete d;
    for (int i = 0; i < kFrames; i++) {
        require(out[i] == REAL(expected), label + ": frame " + std::to_string(i) + " is " +
                                              std::to_string(double(out[i])) + ", not " +
                                              std::to_string(expected));
    }
}

static llvm_dsp_factory* makeFactory(const std::string& process, const char* precision)
{
    std::string source = std::string(kDeclarations) + "process = " + process + ";\n";
    const char* argv[] = {precision};
    std::string error;
    llvm_dsp_factory* factory = createDSPFactoryFromString("foreign-math", source, 1, argv, "",
                                                           error, -1);
    require(factory != nullptr, process + " " + precision + ": " + error);
    return factory;
}

static void checkCase(const Case& c, const char* precision)
{
    std::string label = std::string(c.fProcess) + " " + precision;
    std::cout << "     " << label << std::endl;
    llvm_dsp_factory* factory = makeFactory(c.fProcess, precision);
    if (std::string(precision) == "-double") {
        checkRender<double>(factory, c.fExpected, label);
    } else {
        checkRender<float>(factory, c.fExpected, label);
    }
    deleteDSPFactory(factory);
    std::cout << "PASS " << label << "\n";
}

// The machine code of a factory comes back through readDSPFactoryFromMachine, the JIT path
// that links an object it did not compile
static void checkThroughMachineCode()
{
    const char* process = "_ <: _, _' : / : nan";
    std::cout << "     machine code " << process << std::endl;
    llvm_dsp_factory* factory = makeFactory(process, "-single");
    std::string       machine = writeDSPFactoryToMachine(factory, "");
    deleteDSPFactory(factory);
    require(!machine.empty(), "No machine code");
    std::string       error;
    llvm_dsp_factory* reloaded = readDSPFactoryFromMachine(machine, "", error);
    require(reloaded != nullptr, std::string("Machine code not read back: ") + error);
    checkRender<float>(reloaded, 1, "machine code");
    deleteDSPFactory(reloaded);
    std::cout << "PASS machine code " << process << "\n";
}

// A host function registered as foreign, which the process does not define: the factory is
// refused with the name of the symbol, instead of a call to address 0
static void checkMissingSymbol()
{
    std::cout << "     missing symbol" << std::endl;
    registerForeignFunction("faust_test_missing_function");
    std::string source =
        "process = ffunction(float faust_test_missing_function(float), <math.h>, \"\");\n";
    const char*       argv[] = {"-single"};
    std::string       error;
    llvm_dsp_factory* factory =
        createDSPFactoryFromString("foreign-missing", source, 1, argv, "", error, -1);
    if (factory) {
        deleteDSPFactory(factory);
    }
    require(factory == nullptr, "A factory was created with an unresolved symbol");
    require(error.find("faust_test_missing_function") != std::string::npos,
            "The error does not name the symbol: " + error);
    std::cout << "PASS missing symbol: " << error;
}

int main()
{
    try {
        for (const char* precision : {"-single", "-double"}) {
            for (const Case& c : kCases) {
                checkCase(c, precision);
            }
        }
        checkThroughMachineCode();
        checkMissingSymbol();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
    std::cout << "PASS llvm-foreign-math\n";
    return 0;
}
