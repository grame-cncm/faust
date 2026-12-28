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

#ifndef _CPP_INSTRUCTIONS_H
#define _CPP_INSTRUCTIONS_H

#include "struct_manager.hh"
#include "text_instructions.hh"
#include "type_manager.hh"

/**
 * Implement C++ FIR visitor.
 */

class CPPInstVisitor : public TextInstVisitor {
   private:
    /*
     Global functions names table as a static variable in the visitor
     so that each function prototype is generated at most once in the module.
     */
    static std::map<std::string, bool> gFunctionSymbolTable;

    // Polymorphic math functions
    std::map<std::string, std::string> fPolyMathLibTable;

    std::string cast2FAUSTFLOAT(const std::string& str) { return "FAUSTFLOAT(" + str + ")"; }

   public:
    using TextInstVisitor::visit;

    CPPInstVisitor(std::ostream* out, const std::string& struct_name, int tab = 0)
        : TextInstVisitor(out, "->", new CStringTypeManager(xfloat(), "*", struct_name), tab)
    {
        // Mark all math.h functions as generated...
        gFunctionSymbolTable["abs"] = true;
        gFunctionSymbolTable["faust_wrap_abs"] = true;  // defined by the container

        gFunctionSymbolTable["max_i"] = true;
        gFunctionSymbolTable["min_i"] = true;

        // Float version
        gFunctionSymbolTable["fabsf"]      = true;
        gFunctionSymbolTable["acosf"]      = true;
        gFunctionSymbolTable["asinf"]      = true;
        gFunctionSymbolTable["atanf"]      = true;
        gFunctionSymbolTable["atan2f"]     = true;
        gFunctionSymbolTable["ceilf"]      = true;
        gFunctionSymbolTable["cosf"]       = true;
        gFunctionSymbolTable["expf"]       = true;
        gFunctionSymbolTable["exp10f"]     = true;
        gFunctionSymbolTable["exp2f"]      = true;
        gFunctionSymbolTable["floorf"]     = true;
        gFunctionSymbolTable["fmodf"]      = true;
        gFunctionSymbolTable["logf"]       = true;
        gFunctionSymbolTable["log10f"]     = true;
        gFunctionSymbolTable["powf"]       = true;
        gFunctionSymbolTable["remainderf"] = true;
        gFunctionSymbolTable["rintf"]      = true;
        gFunctionSymbolTable["roundf"]     = true;
        gFunctionSymbolTable["sinf"]       = true;
        gFunctionSymbolTable["sqrtf"]      = true;
        gFunctionSymbolTable["tanf"]       = true;
        gFunctionSymbolTable["sinhf"]      = true;
        gFunctionSymbolTable["coshf"]      = true;
        gFunctionSymbolTable["tanhf"]      = true;
        gFunctionSymbolTable["asinhf"]     = true;
        gFunctionSymbolTable["acoshf"]     = true;
        gFunctionSymbolTable["atanhf"]     = true;

        // Double version
        gFunctionSymbolTable["fabs"]      = true;
        gFunctionSymbolTable["acos"]      = true;
        gFunctionSymbolTable["asin"]      = true;
        gFunctionSymbolTable["atan"]      = true;
        gFunctionSymbolTable["atan2"]     = true;
        gFunctionSymbolTable["ceil"]      = true;
        gFunctionSymbolTable["cos"]       = true;
        gFunctionSymbolTable["exp"]       = true;
        gFunctionSymbolTable["exp10"]     = true;
        gFunctionSymbolTable["exp2"]      = true;
        gFunctionSymbolTable["floor"]     = true;
        gFunctionSymbolTable["fmod"]      = true;
        gFunctionSymbolTable["log"]       = true;
        gFunctionSymbolTable["log10"]     = true;
        gFunctionSymbolTable["pow"]       = true;
        gFunctionSymbolTable["remainder"] = true;
        gFunctionSymbolTable["rint"]      = true;
        gFunctionSymbolTable["round"]     = true;
        gFunctionSymbolTable["sin"]       = true;
        gFunctionSymbolTable["sqrt"]      = true;
        gFunctionSymbolTable["tan"]       = true;
        gFunctionSymbolTable["sinh"]      = true;
        gFunctionSymbolTable["cosh"]      = true;
        gFunctionSymbolTable["tanh"]      = true;
        gFunctionSymbolTable["asinh"]     = true;
        gFunctionSymbolTable["acosh"]     = true;
        gFunctionSymbolTable["atanh"]     = true;

        // Quad version
        gFunctionSymbolTable["fabsl"]      = true;
        gFunctionSymbolTable["acosl"]      = true;
        gFunctionSymbolTable["asinl"]      = true;
        gFunctionSymbolTable["atanl"]      = true;
        gFunctionSymbolTable["atan2l"]     = true;
        gFunctionSymbolTable["ceill"]      = true;
        gFunctionSymbolTable["cosl"]       = true;
        gFunctionSymbolTable["expl"]       = true;
        gFunctionSymbolTable["exp10l"]     = true;
        gFunctionSymbolTable["exp2l"]      = true;
        gFunctionSymbolTable["floorl"]     = true;
        gFunctionSymbolTable["fmodl"]      = true;
        gFunctionSymbolTable["logl"]       = true;
        gFunctionSymbolTable["log10l"]     = true;
        gFunctionSymbolTable["powl"]       = true;
        gFunctionSymbolTable["remainderl"] = true;
        gFunctionSymbolTable["rintl"]      = true;
        gFunctionSymbolTable["roundl"]     = true;
        gFunctionSymbolTable["sinl"]       = true;
        gFunctionSymbolTable["sqrtl"]      = true;
        gFunctionSymbolTable["tanl"]       = true;
        gFunctionSymbolTable["sinhl"]      = true;
        gFunctionSymbolTable["coshl"]      = true;
        gFunctionSymbolTable["tanhl"]      = true;
        gFunctionSymbolTable["asinhl"]     = true;
        gFunctionSymbolTable["acoshl"]     = true;
        gFunctionSymbolTable["atanhl"]     = true;

        // Fx version
        gFunctionSymbolTable["fabsfx"]      = true;
        gFunctionSymbolTable["acosfx"]      = true;
        gFunctionSymbolTable["asinfx"]      = true;
        gFunctionSymbolTable["atanfx"]      = true;
        gFunctionSymbolTable["atan2fx"]     = true;
        gFunctionSymbolTable["ceilfx"]      = true;
        gFunctionSymbolTable["cosfx"]       = true;
        gFunctionSymbolTable["expfx"]       = true;
        gFunctionSymbolTable["exp10fx"]     = true;
        gFunctionSymbolTable["floorfx"]     = true;
        gFunctionSymbolTable["fmodfx"]      = true;
        gFunctionSymbolTable["logfx"]       = true;
        gFunctionSymbolTable["log10fx"]     = true;
        gFunctionSymbolTable["powfx"]       = true;
        gFunctionSymbolTable["remainderfx"] = true;
        gFunctionSymbolTable["rintfx"]      = true;
        gFunctionSymbolTable["roundfx"]     = true;
        gFunctionSymbolTable["sinfx"]       = true;
        gFunctionSymbolTable["sqrtfx"]      = true;
        gFunctionSymbolTable["tanfx"]       = true;

        // Polymath mapping int version
        fPolyMathLibTable["abs"]   = "std::abs";
        fPolyMathLibTable["max_i"] = "std::max<int>";
        fPolyMathLibTable["min_i"] = "std::min<int>";

        // Polymath mapping float version
        fPolyMathLibTable["max_f"] = "std::max<float>";
        fPolyMathLibTable["min_f"] = "std::min<float>";

        fPolyMathLibTable["fabsf"]      = "std::fabs";
        fPolyMathLibTable["acosf"]      = "std::acos";
        fPolyMathLibTable["asinf"]      = "std::asin";
        fPolyMathLibTable["atanf"]      = "std::atan";
        fPolyMathLibTable["atan2f"]     = "std::atan2";
        fPolyMathLibTable["ceilf"]      = "std::ceil";
        fPolyMathLibTable["cosf"]       = "std::cos";
        fPolyMathLibTable["expf"]       = "std::exp";
        fPolyMathLibTable["exp2f"]      = "std::exp2";
        fPolyMathLibTable["exp10f"]     = "exp10f";
        fPolyMathLibTable["floorf"]     = "std::floor";
        fPolyMathLibTable["fmodf"]      = "std::fmod";
        fPolyMathLibTable["logf"]       = "std::log";
        fPolyMathLibTable["log2f"]      = "std::log2";
        fPolyMathLibTable["log10f"]     = "std::log10";
        fPolyMathLibTable["powf"]       = "std::pow";
        fPolyMathLibTable["remainderf"] = "std::remainder";
        fPolyMathLibTable["rintf"]      = "std::rint";
        fPolyMathLibTable["roundf"]     = "std::round";
        fPolyMathLibTable["sinf"]       = "std::sin";
        fPolyMathLibTable["sqrtf"]      = "std::sqrt";
        fPolyMathLibTable["tanf"]       = "std::tan";
        fPolyMathLibTable["sinhf"]      = "std::sinh";
        fPolyMathLibTable["coshf"]      = "std::cosh";
        fPolyMathLibTable["tanhf"]      = "std::tanh";
        fPolyMathLibTable["asinhf"]     = "std::asinh";
        fPolyMathLibTable["acoshf"]     = "std::acosh";
        fPolyMathLibTable["atanhf"]     = "std::atanh";

        fPolyMathLibTable["isnanf"] = "std::isnan";
        fPolyMathLibTable["isinff"] = "std::isinf";

        // Polymath mapping double version
        fPolyMathLibTable["max_"] = "std::max<double>";
        fPolyMathLibTable["min_"] = "std::min<double>";

        fPolyMathLibTable["fabs"]      = "std::fabs";
        fPolyMathLibTable["acos"]      = "std::acos";
        fPolyMathLibTable["asin"]      = "std::asin";
        fPolyMathLibTable["atan"]      = "std::atan";
        fPolyMathLibTable["atan2"]     = "std::atan2";
        fPolyMathLibTable["ceil"]      = "std::ceil";
        fPolyMathLibTable["cos"]       = "std::cos";
        fPolyMathLibTable["exp"]       = "std::exp";
        fPolyMathLibTable["exp2"]      = "std::exp2";
        fPolyMathLibTable["exp10"]     = "exp10";
        fPolyMathLibTable["floor"]     = "std::floor";
        fPolyMathLibTable["fmod"]      = "std::fmod";
        fPolyMathLibTable["log"]       = "std::log";
        fPolyMathLibTable["log2"]      = "std::log2";
        fPolyMathLibTable["log10"]     = "std::log10";
        fPolyMathLibTable["pow"]       = "std::pow";
        fPolyMathLibTable["remainder"] = "std::remainder";
        fPolyMathLibTable["rint"]      = "std::rint";
        fPolyMathLibTable["round"]     = "std::round";
        fPolyMathLibTable["sin"]       = "std::sin";
        fPolyMathLibTable["sqrt"]      = "std::sqrt";
        fPolyMathLibTable["tan"]       = "std::tan";
        fPolyMathLibTable["sinh"]      = "std::sinh";
        fPolyMathLibTable["cosh"]      = "std::cosh";
        fPolyMathLibTable["tanh"]      = "std::tanh";
        fPolyMathLibTable["asinh"]     = "std::asinh";
        fPolyMathLibTable["acosh"]     = "std::acosh";
        fPolyMathLibTable["atanh"]     = "std::atanh";

        fPolyMathLibTable["isnan"] = "std::isnan";
        fPolyMathLibTable["isinf"] = "std::isinf";

        // Polymath mapping quad version
        fPolyMathLibTable["max_l"] = "std::max<quad>";
        fPolyMathLibTable["min_l"] = "std::min<quad>";

        fPolyMathLibTable["fabsl"]      = "std::fabs";
        fPolyMathLibTable["acosl"]      = "std::acos";
        fPolyMathLibTable["asinl"]      = "std::asin";
        fPolyMathLibTable["atanl"]      = "std::atan";
        fPolyMathLibTable["atan2l"]     = "std::atan2";
        fPolyMathLibTable["ceill"]      = "std::ceil";
        fPolyMathLibTable["cosl"]       = "std::cos";
        fPolyMathLibTable["expl"]       = "std::exp";
        fPolyMathLibTable["exp2l"]      = "std::exp2";
        fPolyMathLibTable["exp10l"]     = "exp10";
        fPolyMathLibTable["floorl"]     = "std::floor";
        fPolyMathLibTable["fmodl"]      = "std::fmod";
        fPolyMathLibTable["logl"]       = "std::log";
        fPolyMathLibTable["log2l"]      = "std::log2";
        fPolyMathLibTable["log10l"]     = "std::log10";
        fPolyMathLibTable["powl"]       = "std::pow";
        fPolyMathLibTable["remainderl"] = "std::remainder";
        fPolyMathLibTable["rintl"]      = "std::rint";
        fPolyMathLibTable["roundl"]     = "std::round";
        fPolyMathLibTable["sinl"]       = "std::sin";
        fPolyMathLibTable["sqrtl"]      = "std::sqrt";
        fPolyMathLibTable["tanl"]       = "std::tan";
        fPolyMathLibTable["sinhl"]      = "std::sinh";
        fPolyMathLibTable["coshl"]      = "std::cosh";
        fPolyMathLibTable["tanhl"]      = "std::tanh";
        fPolyMathLibTable["asinhl"]     = "std::asinh";
        fPolyMathLibTable["acoshl"]     = "std::acosh";
        fPolyMathLibTable["atanhl"]     = "std::atanh";

        fPolyMathLibTable["isnanl"] = "std::isnan";
        fPolyMathLibTable["isinfl"] = "std::isinf";

        // Polymath mapping fx version
        fPolyMathLibTable["max_fx"] = "maxfx";
        fPolyMathLibTable["min_fx"] = "minfx";

        fPolyMathLibTable["fabsfx"]      = "fabsfx";
        fPolyMathLibTable["acosfx"]      = "acosfx";
        fPolyMathLibTable["asinfx"]      = "asinfx";
        fPolyMathLibTable["atanfx"]      = "atanfx";
        fPolyMathLibTable["atan2fx"]     = "atan2fx";
        fPolyMathLibTable["ceilfx"]      = "ceilfx";
        fPolyMathLibTable["cosfx"]       = "cosfx";
        fPolyMathLibTable["expfx"]       = "expfx";
        fPolyMathLibTable["exp2fx"]      = "exp2fx";
        fPolyMathLibTable["exp10fx"]     = "exp10fx";
        fPolyMathLibTable["floorfx"]     = "floorfx";
        fPolyMathLibTable["fmodfx"]      = "fmodfx";
        fPolyMathLibTable["logfx"]       = "logfx";
        fPolyMathLibTable["log2fx"]      = "log2fx";
        fPolyMathLibTable["log10fx"]     = "log10fx";
        fPolyMathLibTable["powfx"]       = "powfx";
        fPolyMathLibTable["remainderfx"] = "remainderfx";
        fPolyMathLibTable["rintfx"]      = "rintfx";
        fPolyMathLibTable["roundfx"]     = "roundfx";
        fPolyMathLibTable["sinfx"]       = "sinfx";
        fPolyMathLibTable["sqrtfx"]      = "sqrtfx";
        fPolyMathLibTable["tanfx"]       = "tanfx";
    }

    virtual ~CPPInstVisitor() {}

    virtual void visit(AddMetaDeclareInst* inst)
    {
        // Special case
        if (inst->fZone == "0") {
            *fOut << "ui_interface->declare(" << inst->fZone << ", " << quote(inst->fKey) << ", "
                  << quote(inst->fValue) << ")";
        } else if (isStructType(inst->fZone)) {
            *fOut << "ui_interface->declare((FAUSTFLOAT*)&" << inst->fZone << ", " << quote(inst->fKey) << ", "
                  << quote(inst->fValue) << ")";
        } else {
            *fOut << "ui_interface->declare(&" << inst->fZone << ", " << quote(inst->fKey) << ", "
                  << quote(inst->fValue) << ")";
        }
        EndLine();
    }

    virtual void visit(OpenboxInst* inst)
    {
        std::string name;
        switch (inst->fOrient) {
            case OpenboxInst::kVerticalBox:
                name = "ui_interface->openVerticalBox(";
                break;
            case OpenboxInst::kHorizontalBox:
                name = "ui_interface->openHorizontalBox(";
                break;
            case OpenboxInst::kTabBox:
                name = "ui_interface->openTabBox(";
                break;
        }
        *fOut << name << quote(inst->fName) << ")";
        EndLine();
    }

    virtual void visit(CloseboxInst* inst)
    {
        *fOut << "ui_interface->closeBox();";
        tab(fTab, *fOut);
    }

    virtual void visit(AddButtonInst* inst)
    {
        if (inst->fType == AddButtonInst::kDefaultButton) {
            *fOut << "ui_interface->addButton(" << quote(inst->fLabel) << ", &" << inst->fZone
                  << ")";
        } else {
            *fOut << "ui_interface->addCheckButton(" << quote(inst->fLabel) << ", &" << inst->fZone
                  << ")";
        }
        EndLine();
    }

    virtual void visit(AddSliderInst* inst)
    {
        std::string name;
        switch (inst->fType) {
            case AddSliderInst::kHorizontal:
                name = "ui_interface->addHorizontalSlider";
                break;
            case AddSliderInst::kVertical:
                name = "ui_interface->addVerticalSlider";
                break;
            case AddSliderInst::kNumEntry:
                name = "ui_interface->addNumEntry";
                break;
        }
        *fOut << name << "(" << quote(inst->fLabel) << ", "
              << "&" << inst->fZone << ", " << cast2FAUSTFLOAT(checkReal(inst->fInit)) << ", "
              << cast2FAUSTFLOAT(checkReal(inst->fMin)) << ", "
              << cast2FAUSTFLOAT(checkReal(inst->fMax)) << ", "
              << cast2FAUSTFLOAT(checkReal(inst->fStep)) << ")";
        EndLine();
    }

    virtual void visit(AddBargraphInst* inst)
    {
        std::string name;
        switch (inst->fType) {
            case AddBargraphInst::kHorizontal:
                name = "ui_interface->addHorizontalBargraph";
                break;
            case AddBargraphInst::kVertical:
                name = "ui_interface->addVerticalBargraph";
                break;
        }
        *fOut << name << "(" << quote(inst->fLabel) << ", &" << inst->fZone << ", "
              << cast2FAUSTFLOAT(checkReal(inst->fMin)) << ", "
              << cast2FAUSTFLOAT(checkReal(inst->fMax)) << ")";
        EndLine();
    }

    virtual void visit(AddSoundfileInst* inst)
    {
        *fOut << "ui_interface->addSoundfile(" << quote(inst->fLabel) << ", " << quote(inst->fURL)
              << ", &" << inst->fSFZone << ")";
        EndLine();
    }

    virtual void visit(AddConvolveInst* inst)
    {
        *fOut << "ui_interface->addConvolve(" << quote(inst->fLabel) << ", " << quote(inst->fURL) << ", "
              << inst->fChannels << ", " << inst->fLength << ", " << inst->fBytes << ", &" << inst->fZone << ")";
        EndLine();
    }

    virtual void visit(NewDSPInst* inst) { *fOut << "new " << inst->fName << "()"; }

    virtual void visit(DeclareVarInst* inst)
    {
        if (inst->getAccess() & Address::kConst) {
            *fOut << "const ";
        }

        if (inst->fAddress->isStaticStruct()) {
            *fOut << "static ";
        }

        if (inst->getAccess() & Address::kVolatile) {
            *fOut << "volatile ";
        }

        *fOut << fTypeManager->generateType(inst->fType, inst->getName());
        if (inst->fValue) {
            *fOut << " = ";
            inst->fValue->accept(this);
        } else if (inst->fType->getType() == Typed::kConvolve) {
            *fOut << " = {0, 0, nullptr}";  // no response until the architecture gives them
        }
        EndLine();
    }

    virtual void visit(DeclareFunInst* inst)
    {
        // Already generated
        if (gFunctionSymbolTable.find(inst->fName) != gFunctionSymbolTable.end()) {
            return;
        } else {
            gFunctionSymbolTable[inst->fName] = true;
        }

        // Defined as macro in the architecture file, or a helper of the real max and min
        if (checkMinMax(inst->fName) || isFaustMinMaxHelper(inst->fName)) {
            return;
        }

        // Prototype arguments
        if (inst->fType->fAttribute & FunTyped::kInline) {
            *fOut << "inline ";
        }

        if (inst->fType->fAttribute & FunTyped::kVirtual) {
            *fOut << "virtual ";
        }

        if (inst->fType->fAttribute & FunTyped::kLocal ||
            inst->fType->fAttribute & FunTyped::kStatic) {
            *fOut << "static ";
        }

        if (inst->fType->fAttribute & FunTyped::kStaticConstExpr) {
            *fOut << "static constexpr ";
        }

        // Prototype
        *fOut << fTypeManager->generateType(inst->fType->fResult, generateFunName(inst->fName));
        generateFunDefArgs(inst);
        generateFunDefBody(inst);
    }

    virtual void generateFunDefArgs(DeclareFunInst* inst)
    {
        *fOut << "(";

        size_t size = inst->fType->fArgsTypes.size(), i = 0;
        for (const auto& it : inst->fType->fArgsTypes) {
            // Pointers are set with 'noalias' for non paired arguments, which are garantied to be
            // unique
            // TODO: better associate a proper kNoalias atribute at FIR creation time
            if (isPtrType(it->getType()) && !inst->fType->isPairedFunArg(it->fName)) {
                *fOut << fTypeManager->generateType(it, NamedTyped::kNoalias);
            } else {
                *fOut << fTypeManager->generateType(it);
            }
            if (i++ < size - 1) {
                *fOut << ", ";
            }
        }
    }

    virtual void visit(LoadVarAddressInst* inst)
    {
        *fOut << "&";
        inst->fAddress->accept(this);
    }

    virtual void visit(BinopInst* inst)
    {
        // An Int32 shift that the operands do not prove defined (fWrap, sumLayout.hh) : the
        // faust_wrap_* helpers the container defines
        if ((inst->fOpcode == kLsh || inst->fOpcode == kARsh || inst->fOpcode == kLRsh) && inst->fWrap &&
            isInt32Type(TypingVisitor::getType(inst->fInst1))) {
            *fOut << ((inst->fOpcode == kLsh)    ? "faust_wrap_shl("
                      : (inst->fOpcode == kARsh) ? "faust_wrap_shr("
                                                 : "faust_wrap_ushr(");
            inst->fInst1->accept(this);
            *fOut << ", ";
            inst->fInst2->accept(this);
            *fOut << ")";
            return;
        }
        // Special case for 'logical right-shift'
        if (strcmp(gBinOpTable[inst->fOpcode]->fName, ">>>") == 0) {
            Typed::VarType type = TypingVisitor::getType(inst->fInst1);
            if (isInt64Type(type)) {
                *fOut << "(int64_t(uint64_t(";
            } else if (isInt32Type(type)) {
                *fOut << "(int32_t(uint32_t(";
            } else {
                faustassert(false);
            }
            inst->fInst1->accept(this);
            *fOut << ") >> ";
            inst->fInst2->accept(this);
            *fOut << "))";
        } else if ((inst->fOpcode == kAdd || inst->fOpcode == kSub || inst->fOpcode == kMul) &&
                   isInt32Type(TypingVisitor::getType(inst)) && !fLoopIncrement && inst->fWrap) {
            // Int32 add/sub/mul must wrap in two's complement (the integer
            // noise LCG relies on it) but signed overflow is UB in C++, so
            // they render as the faust_wrap_* helpers the container defines.
            // The type of the result decides : a comparison (a bool) minus an
            // int is an Int32 operation. Int64 arithmetic keeps the plain infix
            // rendering, and so does an operation whose operands are proved not to
            // overflow (fWrap false, sumLayout.hh).
            *fOut << ((inst->fOpcode == kAdd)   ? "faust_wrap_add("
                      : (inst->fOpcode == kSub) ? "faust_wrap_sub("
                                                : "faust_wrap_mul(");
            inst->fInst1->accept(this);
            *fOut << ", ";
            inst->fInst2->accept(this);
            *fOut << ")";
        } else {
            TextInstVisitor::visit(inst);
        }
    }

    // An Int32 negation wraps too : -INT_MIN is INT_MIN, signed overflow being undefined
    // in C/C++, it renders as 0 - x through faust_wrap_sub.
    virtual void visit(NegInst* inst)
    {
        if (isInt32Type(TypingVisitor::getType(inst->fInst)) && inst->fWrap) {
            *fOut << "faust_wrap_sub(0, ";
            inst->fInst->accept(this);
            *fOut << ")";
        } else {
            TextInstVisitor::visit(inst);
        }
    }

    virtual void visit(::CastInst* inst)
    {
        std::string type = fTypeManager->generateType(inst->fType);
        if (inst->fType->getType() == Typed::kUint_ptr) {
            *fOut << "reinterpret_cast<" << type << ">(";
            inst->fInst->accept(this);
            *fOut << ")";
        } else {
            *fOut << "static_cast<" << type << ">(";
            inst->fInst->accept(this);
            *fOut << ")";
        }
    }

    // Only -ftz 2 creates bitcasts: float to int32, or double to int64. Taking
    // the address of the operand fails on an expression (an rvalue) and breaks
    // strict aliasing, so the bits are copied by the faust_float_bits and
    // faust_double_bits helpers that CPPCodeContainer emits in that mode.
    virtual void visit(BitcastInst* inst)
    {
        Typed::VarType type = inst->fType->getType();
        faustassert(type == Typed::kInt32 || type == Typed::kInt64);
        *fOut << ((type == Typed::kInt32) ? "faust_float_bits(" : "faust_double_bits(");
        inst->fInst->accept(this);
        *fOut << ")";
    }

    virtual void visit(FunCallInst* inst)
    {
        std::string name = gGlobal->getMathFunction(inst->fName);
        name = (fPolyMathLibTable.find(name) != fPolyMathLibTable.end()) ? fPolyMathLibTable[name]
                                                                         : name;
        generateFunCall(inst, name);
    }

    virtual void visit(ForLoopInst* inst)
    {
        // Don't generate empty loops...
        if (inst->fCode->size() == 0) {
            return;
        }

        if (inst->fIndependent) {
            *fOut << "FAUST_INDEPENDENT_LOOP";
            tab(fTab, *fOut);
        } else if (gGlobal->gClang && !inst->fIsRecursive) {
            *fOut << "#pragma clang loop vectorize(enable) interleave(enable)";
            tab(fTab, *fOut);
        }
        TextInstVisitor::visit(inst);
    }

    virtual void visit(ModuleInst* inst)
    {
        // Print header
        tab(fTab, *fOut);
        *fOut << "#ifndef FAUSTCLASS " << std::endl;
        *fOut << "#define FAUSTCLASS " << inst->fName << std::endl;
        *fOut << "#endif" << std::endl;
        tab(fTab, *fOut);

        *fOut << "#ifdef __APPLE__ " << std::endl;
        *fOut << "#define exp10f __exp10f" << std::endl;
        *fOut << "#define exp10 __exp10" << std::endl;
        *fOut << "#endif" << std::endl;
        tab(fTab, *fOut);

        *fOut << "#if defined(_WIN32)" << std::endl;
        *fOut << "#define RESTRICT __restrict" << std::endl;
        *fOut << "#else" << std::endl;
        *fOut << "#define RESTRICT __restrict__" << std::endl;
        *fOut << "#endif" << std::endl;
        tab(fTab, *fOut);

        // Print C++ class
        *fOut << "class " << inst->fName << " : public dsp {";
        fTab++;
        tab(fTab, *fOut);
        tab(fTab, *fOut);
        inst->fDSPStruct->accept(this);
        tab(fTab, *fOut);
        inst->fGlobals->accept(this);
        for (const auto& it : inst->fFunctions) {
            tab(fTab, *fOut);
            it->accept(this);
        }
        fTab--;
        back(1, *fOut);
        tab(fTab, *fOut);
        *fOut << "};";
        tab(fTab, *fOut);
    }

    static void cleanup() { gFunctionSymbolTable.clear(); }
};

class CPPVecInstVisitor : public CPPInstVisitor {
   public:
    CPPVecInstVisitor(std::ostream* out, const std::string& struct_name, int tab = 0)
        : CPPInstVisitor(out, struct_name, tab)
    {
    }
};

#endif
