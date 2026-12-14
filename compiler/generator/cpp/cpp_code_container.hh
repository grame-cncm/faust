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

#ifndef _CPP_CODE_CONTAINER_H
#define _CPP_CODE_CONTAINER_H

#include "code_container.hh"
#include "cpp_instructions.hh"
#include "dsp_factory.hh"
#include "omp_code_container.hh"
#include "opencl_instructions.hh"
#include "vec_code_container.hh"
#include "wss_code_container.hh"

#ifdef _WIN32
#pragma warning(disable : 4250)
#endif

/**
 * Implement C++ FIR base container.
 */

class CPPCodeContainer : public virtual CodeContainer {
   protected:
    CPPInstVisitor* fCodeProducer;
    std::ostream*   fOut;
    std::string     fSuperKlassName;

    // A complete two-bus switch has no computation other than routing its inputs.
    int fBusSelector = -1;
    int fBusA        = 0;
    int fBusB        = 0;

    void detectBusSelect(Tree signals);
    void generateBusSelect(int n);
    void produceMetadata(int tabs);
    void produceInit(int tabs);

    std::string genVirtual();
    std::string genFinal();

    inline bool isPtr(const std::string& type)
    {
        return (type == "kFloat_ptr" || type == "kDouble_ptr" || type == "kQuad_ptr" ||
                type == "kInt32_ptr" || type == "kObj_ptr");
    }

    void generateHeader(int n)
    {
        tab(n, *fOut);
        *fOut << "#ifndef FAUSTCLASS " << std::endl;
        *fOut << "#define FAUSTCLASS " << fKlassName << std::endl;
        *fOut << "#endif" << std::endl;
        tab(n, *fOut);

        *fOut << "#ifdef __APPLE__ " << std::endl;
        *fOut << "#define exp10f __exp10f" << std::endl;
        *fOut << "#define exp10 __exp10" << std::endl;
        *fOut << "#endif" << std::endl;
        tab(n, *fOut);

        *fOut << "#if defined(_WIN32)" << std::endl;
        *fOut << "#define RESTRICT __restrict" << std::endl;
        *fOut << "#else" << std::endl;
        *fOut << "#define RESTRICT __restrict__" << std::endl;
        *fOut << "#endif" << std::endl;
    }

    void generateAllocateFun(int n)
    {
        if (fAllocateInstructions->fCode.size() > 0) {
            tab(n + 1, *fOut);
            *fOut << "void allocate() {";
            tab(n + 2, *fOut);
            fCodeProducer->Tab(n + 2);
            generateAllocate(fCodeProducer);
            back(1, *fOut);
            *fOut << "}";
            tab(n + 1, *fOut);
        }
    }

    void printMathHeader()
    {
        // For mathematical functions
        if (gGlobal->gFastMathLib != "") {
            includeFastMath();
        } else {
            addIncludeFile("<cmath>");
            addIncludeFile("<algorithm>");
            // For int64_t type
            addIncludeFile("<cstdint>");
        }
    }

    void generateDestroyFun(int n)
    {
        if (fDestroyInstructions->fCode.size() > 0) {
            tab(n + 1, *fOut);
            *fOut << "void destroy() {";
            tab(n + 2, *fOut);
            fCodeProducer->Tab(n + 2);
            generateDestroy(fCodeProducer);
            back(1, *fOut);
            *fOut << "}";
            tab(n + 1, *fOut);
        }
    }

    void generateConstructor(const std::string& fun_proto, int n)
    {
        if (fAllocateInstructions->fCode.size() > 0) {
            tab(n + 1, *fOut);
            *fOut << fun_proto << " {";
            tab(n + 2, *fOut);
            *fOut << "allocate();";
        } else {
            tab(n + 1, *fOut);
            *fOut << fun_proto << " {";
        }
    }

    void generateDestructor(int n)
    {
        if (fDestroyInstructions->fCode.size() > 0) {
            tab(n + 1, *fOut);
            *fOut << "virtual ~" << fKlassName << "() {";
            tab(n + 2, *fOut);
            *fOut << "destroy();";
            tab(n + 1, *fOut);
            *fOut << "}" << std::endl;
        }
    }

   public:
    CPPCodeContainer() {}
    CPPCodeContainer(const std::string& name, const std::string& super, int numInputs,
                     int numOutputs, std::ostream* out)
        : fSuperKlassName(super)
    {
        initialize(numInputs, numOutputs);
        fKlassName = name;
        fOut       = out;

        printMathHeader();

        fCodeProducer = new CPPInstVisitor(out, "");
    }

    virtual ~CPPCodeContainer()
    {
        // fCodeProducer is a 'Garbageable'
    }

    virtual void produceClass();
    virtual void generateCompute(int tab) = 0;
    virtual void produceInternal();

    virtual dsp_factory_base* produceFactory();

    virtual void printHeader()
    {
        CodeContainer::printHeader(*fOut);

        tab(0, *fOut);
        *fOut << "#ifndef  __" << gGlobal->gClassName << "_H__";
        tab(0, *fOut);
        *fOut << "#define  __" << gGlobal->gClassName << "_H__" << std::endl << std::endl;
    }

    virtual void printFloatDef() { printfloatdef(*fOut); }

    virtual void printFooter()
    {
        tab(0, *fOut);
        *fOut << "#endif" << std::endl;
    }

    CodeContainer*           createScalarContainer(const std::string& name, int sub_container_type);
    static CPPCodeContainer* createScalarContainer(const std::string& name,
                                                   const std::string& super, int numInputs,
                                                   int numOutputs, std::ostream* dst,
                                                   int sub_container_type);

    static CodeContainer* createContainer(const std::string& name, const std::string& super,
                                          int numInputs, int numOutputs,
                                          std::ostream* dst     = new std::stringstream(),
                                          Tree          signals = nullptr);
};

/**
 * Implement C++ FIR scalar container.
 */

class CPPScalarCodeContainer : public CPPCodeContainer {
   protected:
   public:
    CPPScalarCodeContainer() {}
    CPPScalarCodeContainer(const std::string& name, const std::string& super, int numInputs,
                           int numOutputs, std::ostream* out, int sub_container_type);
    virtual ~CPPScalarCodeContainer() {}

    void generateCompute(int tab);
};

/**
 Implement C++ FIR vector container.
 */

class CPPVectorCodeContainer : public VectorCodeContainer, public CPPCodeContainer {
   protected:
   public:
    CPPVectorCodeContainer(const std::string& name, const std::string& super, int numInputs,
                           int numOutputs, std::ostream* out);
    virtual ~CPPVectorCodeContainer() {}

    void generateCompute(int tab);
};

/**
 Implement C++ FIR OpenMP container.
 */

class CPPOpenMPCodeContainer : public OpenMPCodeContainer, public CPPCodeContainer {
   protected:
   public:
    CPPOpenMPCodeContainer(const std::string& name, const std::string& super, int numInputs,
                           int numOutputs, std::ostream* out);
    virtual ~CPPOpenMPCodeContainer() {}

    void generateCompute(int tab);
};

/**
 Implement C++ FIR Work Stealing container.
 */

class CPPWorkStealingCodeContainer : public WSSCodeContainer, public CPPCodeContainer {
   protected:
   public:
    CPPWorkStealingCodeContainer(const std::string& name, const std::string& super, int numInputs,
                                 int numOutputs, std::ostream* out);
    virtual ~CPPWorkStealingCodeContainer() {}

    void produceClass();
    void generateCompute(int tab);
};

#endif
