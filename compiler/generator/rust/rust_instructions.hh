/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2017 GRAME, Centre National de Creation Musicale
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

#ifndef _RUST_INSTRUCTIONS_H
#define _RUST_INSTRUCTIONS_H

#include <regex>
#include <unordered_set>

#include "Text.hh"
#include "text_instructions.hh"

inline std::string makeNameSingular(const std::string& name)
{
    std::string result = name;
    result             = std::regex_replace(result, std::regex("inputs"), "input");
    result             = std::regex_replace(result, std::regex("outputs"), "output");
    result             = std::regex_replace(result, std::regex("ios"), "io");
    return result;
}

/*
 Soundfiles in Rust.

 The FIR reads a soundfile through C++ pointers: a 'Soundfile*' zone given to the UI, a copy of
 it cached on the stack (or in the struct with -ec), then per access a pointer to one of its
 fields ('fLength', 'fSR', 'fOffset', 'fBuffers') and a pointer to one channel buffer.

 Rust has no such pointers. The zone is an owned 'Soundfile<FaustFloat>' field (the type comes
 from the architecture file), and every cache variable is an alias: it is not declared, and each
 use is replaced by the access path it was initialized with, for instance
 'self.fSoundfile0.fBuffers[(1 % self.fSoundfile0.fChannels) as usize]'. The DSP code never
 writes a soundfile, so evaluating the path at each use reads the same values as the cache.
 Buffers hold 'FaustFloat' samples, converted to the internal real type when read.
*/
class RustSoundfiles : public DispatchVisitor {
   private:
    // A variable set to a value, in declaration or store order
    struct Assignment {
        std::string fName;
        Typed*      fType;
        ValueInst*  fValue;
    };
    std::vector<Assignment> fAssignments;

    std::set<std::string>                 fZones;    // the 'Soundfile' fields of the DSP struct
    std::map<std::string, ValueInst*>     fAliases;  // cache variable => the value it is set to
    std::map<std::string, Typed::VarType> fAliasTypes;

    // Name of the variable a pointer value is read from, through casts, loads and indexing
    static std::string rootName(ValueInst* value)
    {
        while (CastInst* cast = dynamic_cast<CastInst*>(value)) {
            value = cast->fInst;
        }
        LoadVarInst* load = dynamic_cast<LoadVarInst*>(value);
        if (!load) {
            return "";
        }
        Address* address = load->fAddress;
        while (IndexedAddress* indexed = dynamic_cast<IndexedAddress*>(address)) {
            address = indexed->fAddress;
        }
        NamedAddress* named = dynamic_cast<NamedAddress*>(address);
        return (named) ? named->getName() : "";
    }

    void addAssignment(const std::string& name, Typed* type, ValueInst* value)
    {
        if (value && type && isPtrType(type->getType())) {
            fAssignments.push_back({name, type, value});
        }
    }

   public:
    using DispatchVisitor::visit;

    virtual void visit(AddSoundfileInst* inst) { fZones.insert(inst->fSFZone); }

    virtual void visit(DeclareVarInst* inst)
    {
        addAssignment(inst->getName(), inst->fType, inst->fValue);
        DispatchVisitor::visit(inst);
    }

    virtual void visit(StoreVarInst* inst)
    {
        // Only a whole variable can be a cache: a store into an array element
        // ('fZec0[i] = <sample>' in -vec) keeps its target
        if (dynamic_cast<NamedAddress*>(inst->fAddress)) {
            addAssignment(inst->getName(), gGlobal->findVarType(inst->getName()), inst->fValue);
        }
        DispatchVisitor::visit(inst);
    }

    // To be called once all the blocks of the container have been visited
    void resolve()
    {
        // A pointer variable is an alias when it is set from a zone or from another alias.
        // Iterates until no new alias appears, so the result does not depend on block order.
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& it : fAssignments) {
                if (fZones.count(it.fName) || fAliases.count(it.fName)) {
                    continue;
                }
                std::string root = rootName(it.fValue);
                if (fZones.count(root) || fAliases.count(root)) {
                    fAliases[it.fName]    = it.fValue;
                    fAliasTypes[it.fName] = it.fType->getType();
                    changed               = true;
                }
            }
        }
    }

    bool hasZones() const { return !fZones.empty(); }
    bool isZone(const std::string& name) const { return fZones.count(name) > 0; }
    bool isAlias(const std::string& name) const { return fAliases.count(name) > 0; }

    ValueInst* getAlias(const std::string& name) const { return fAliases.at(name); }

    // An alias to one channel buffer: reading it gives a 'FaustFloat' sample
    bool isChannelBuffer(const std::string& name) const
    {
        auto it = fAliasTypes.find(name);
        return (it != fAliasTypes.end()) && isRealPtrType(it->second) &&
               !isRealPtrPtrType(it->second);
    }

    // A pointer value derived from a zone, whose C++ cast has no Rust equivalent
    bool isDerived(ValueInst* value) const
    {
        std::string root = rootName(value);
        return isZone(root) || isAlias(root);
    }
};

// Visitor used to initialize fields into the DSP constructor
struct RustInitFieldsVisitor : public DispatchVisitor {
    std::ostream*         fOut;
    int                   fTab;
    const RustSoundfiles* fSoundfiles;

    RustInitFieldsVisitor(std::ostream* out, int tab = 0,
                          const RustSoundfiles* soundfiles = nullptr)
        : fOut(out), fTab(tab), fSoundfiles(soundfiles)
    {
    }

    virtual void visit(DeclareVarInst* inst)
    {
        if (fSoundfiles && fSoundfiles->isAlias(inst->getName())) {
            return;
        }
        tab(fTab, *fOut);
        *fOut << inst->getName() << ": ";
        if (fSoundfiles && fSoundfiles->isZone(inst->getName())) {
            // The architecture file gives the default (silent) soundfile
            *fOut << "Default::default()";
        } else {
            ZeroInitializer(fOut, inst->fType);
        }
        if (inst->fAddress->isStruct()) {
            *fOut << ",";
        }
    }

    // Generate zero initialisation code for simple int/real scalar and arrays types
    static void ZeroInitializer(std::ostream* fOut, Typed* typed)
    {
        Typed::VarType type       = typed->getType();
        ArrayTyped*    array_type = dynamic_cast<ArrayTyped*>(typed);

        if (array_type) {
            if (isIntPtrType(type)) {
                *fOut << "[0;" << array_type->fSize << "]";
            } else if (isRealPtrType(type)) {
                *fOut << "[0.0;" << array_type->fSize << "]";
            }
        } else {
            if (isIntType(type)) {
                *fOut << "0";
            } else if (isRealType(type)) {
                *fOut << "0.0";
            }
        }
    }
};

class RustInstVisitor : public TextInstVisitor {
   private:
    /*
     Global functions names table as a static variable in the visitor
     so that each function prototype is generated as most once in the module.
     */
    static std::map<std::string, bool> gFunctionSymbolTable;
    std::map<std::string, std::string> fMathLibTable;
    // Integer wrapping operators
    std::map<int, std::string>      fWrappingOpTable;
    std::unordered_set<std::string> fVarsRequiringGuards;
    const RustSoundfiles*           fSoundfiles = nullptr;

    // Function returning 'bool', to be casted to 'int'
    inline bool isBoolFun(const std::string& name)
    {
        return (name == "F32::is_nan") || (name == "F64::is_nan") || (name == "F32::is_infinite") ||
               (name == "F64::is_infinite");
    }

   public:
    // Rust has no INFINITY: its own constants
    virtual NonFiniteNames nonFiniteNames(bool single) const
    {
        return single ? NonFiniteNames{"f32::INFINITY", "f32::NEG_INFINITY", "f32::NAN"}
                      : NonFiniteNames{"f64::INFINITY", "f64::NEG_INFINITY", "f64::NAN"};
    }

    using TextInstVisitor::visit;

    RustInstVisitor(std::ostream* out, const std::string& structname, int tab = 0)
        : TextInstVisitor(out, ".", new RustStringTypeManager(xfloat(), "&"), tab)
    {
        fTypeManager->fTypeDirectTable[Typed::kObj]     = "";
        fTypeManager->fTypeDirectTable[Typed::kObj_ptr] = "";

        // Integer version
        fMathLibTable["abs"]   = "i32::abs";
        fMathLibTable["min_i"] = "core::cmp::min";
        fMathLibTable["max_i"] = "core::cmp::max";

        // Float version
        fMathLibTable["fabsf"]  = "F32::abs";
        fMathLibTable["acosf"]  = "F32::acos";
        fMathLibTable["asinf"]  = "F32::asin";
        fMathLibTable["atanf"]  = "F32::atan";
        fMathLibTable["atan2f"] = "F32::atan2";
        fMathLibTable["ceilf"]  = "F32::ceil";
        fMathLibTable["cosf"]   = "F32::cos";
        fMathLibTable["expf"]   = "F32::exp";
        fMathLibTable["floorf"] = "F32::floor";
        fMathLibTable["fmodf"]  = "F32::rem";
        fMathLibTable["logf"]   = "F32::log";
        fMathLibTable["log10f"] = "F32::log10";
        fMathLibTable["max_f"]  = "F32::max";
        fMathLibTable["min_f"]  = "F32::min";
        fMathLibTable["powf"]   = "F32::powf";

        // Add 2 missing math functions
        fMathLibTable["remainderf"] = "remainderf";
        fMathLibTable["rintf"]      = "rintf";

        fMathLibTable["roundf"] = "F32::round";
        fMathLibTable["sinf"]   = "F32::sin";
        fMathLibTable["sqrtf"]  = "F32::sqrt";
        fMathLibTable["tanf"]   = "F32::tan";

        // Additional hyperbolic math functions
        fMathLibTable["acoshf"] = "F32::acosh";
        fMathLibTable["asinhf"] = "F32::asinh";
        fMathLibTable["atanhf"] = "F32::atanh";
        fMathLibTable["coshf"]  = "F32::cosh";
        fMathLibTable["sinhf"]  = "F32::sinh";
        fMathLibTable["tanhf"]  = "F32::tanh";

        fMathLibTable["isnanf"]    = "F32::is_nan";
        fMathLibTable["isinff"]    = "F32::is_infinite";
        fMathLibTable["copysignf"] = "F32::copysign";

        // Double version
        fMathLibTable["fabs"]  = "F64::abs";
        fMathLibTable["acos"]  = "F64::acos";
        fMathLibTable["asin"]  = "F64::asin";
        fMathLibTable["atan"]  = "F64::atan";
        fMathLibTable["atan2"] = "F64::atan2";
        fMathLibTable["ceil"]  = "F64::ceil";
        fMathLibTable["cos"]   = "F64::cos";
        fMathLibTable["exp"]   = "F64::exp";
        fMathLibTable["floor"] = "F64::floor";
        fMathLibTable["fmod"]  = "F64::rem";
        fMathLibTable["log"]   = "F64::log";
        fMathLibTable["log10"] = "F64::log10";
        fMathLibTable["max_"]  = "F64::max";
        fMathLibTable["min_"]  = "F64::min";
        fMathLibTable["pow"]   = "F64::powf";

        // Add 2 missing math functions
        fMathLibTable["remainder"] = "remainder";
        fMathLibTable["rint"]      = "rint";

        fMathLibTable["round"] = "F64::round";
        fMathLibTable["sin"]   = "F64::sin";
        fMathLibTable["sqrt"]  = "F64::sqrt";
        fMathLibTable["tan"]   = "F64::tan";

        // Additional hyperbolic math functions
        fMathLibTable["acosh"] = "F64::acosh";
        fMathLibTable["asinh"] = "F64::asinh";
        fMathLibTable["atanh"] = "F64::atanh";
        fMathLibTable["cosh"]  = "F64::cosh";
        fMathLibTable["sinh"]  = "F64::sinh";
        fMathLibTable["tanh"]  = "F64::tanh";

        fMathLibTable["isnan"]    = "F64::is_nan";
        fMathLibTable["isinf"]    = "F64::is_infinite";
        fMathLibTable["copysign"] = "F64::copysign";

        // Operations with a wrapping overflow behavior
        fWrappingOpTable[kAdd] = "wrapping_add";
        fWrappingOpTable[kSub] = "wrapping_sub";
        fWrappingOpTable[kMul] = "wrapping_mul";
    }

    virtual ~RustInstVisitor() {}

    void setVarsRequiringGuards(const std::unordered_set<std::string> vars_requiring_guards)
    {
        fVarsRequiringGuards = vars_requiring_guards;
    }

    void setSoundfiles(const RustSoundfiles* soundfiles) { fSoundfiles = soundfiles; }

    bool isSoundfileZone(const std::string& name) const
    {
        return fSoundfiles && fSoundfiles->isZone(name);
    }

    bool isSoundfileAlias(const std::string& name) const
    {
        return fSoundfiles && fSoundfiles->isAlias(name);
    }

    virtual void visit(DeclareVarInst* inst)
    {
        // A soundfile cache is not declared: its uses are replaced by its value
        if (isSoundfileAlias(inst->getName())) {
            return;
        }
        // The soundfile zone is an owned value, provided by the architecture file
        if (isSoundfileZone(inst->getName()) && inst->fAddress->isStruct()) {
            *fOut << inst->getName() << ": Soundfile<FaustFloat>";
            EndLine(',');
            return;
        }

        if (inst->fAddress->isStaticStruct() && (inst->getAccess() & Address::kConst)) {
            *fOut << "static ";
        } else if (inst->fAddress->isStaticStruct()) {
            *fOut << "static ";  // uses interior mutability via RwLock
        } else if (inst->getAccess() & Address::kStack || inst->getAccess() & Address::kLoop) {
            *fOut << "let mut ";
        } else if (inst->getAccess() & Address::kConst) {
            *fOut << "const ";
        }

        // If type is kNoType, only generate the name, otherwise a typed expression
        if (inst->fType->getType() == Typed::kNoType) {
            *fOut << inst->getName();
        } else if (inst->fAddress->isStaticStruct() && !(inst->getAccess() & Address::kConst)) {
            *fOut << inst->getName() << ": " << "std::sync::RwLock<"
                  << fTypeManager->generateType(inst->fType) << "> ";
        } else {
            *fOut << fTypeManager->generateType(inst->fType, inst->getName());
        }

        if (inst->fValue) {
            *fOut << " = ";
            inst->fValue->accept(this);
        } else if (inst->fAddress->isStaticStruct()) {
            *fOut << " = std::sync::RwLock::new(";
            RustInitFieldsVisitor::ZeroInitializer(fOut, inst->fType);
            *fOut << ")";
        } else if (inst->getAccess() == Address::kStack && dynamic_cast<ArrayTyped*>(inst->fType)) {
            // Initialize stack arrays to zero
            *fOut << " = ";
            RustInitFieldsVisitor::ZeroInitializer(fOut, inst->fType);
        }

        EndLine((inst->fAddress->isStruct()) ? ',' : ';');
    }

    virtual void visit(DeclareBufferIterators* inst)
    {
        /* Generates an expression like:
        let [outputs0, outputs1, ..] = outputs.as_mut() else { panic!(\"wrong number of outputs\");
        };"; let outputs0 = outputs0.as_mut[..count].iter_mut(); let outputs1 =
        outputs1.as_mut[..count].iter_mut();
        */

        // Don't generate if no channels or onesample mode
        if (inst->fChannels == 0 || gGlobal->gOneSample) {
            return;
        }

        std::string name = inst->fBufferName2;

        *fOut << "let [";
        for (int i = 0; i < inst->fChannels; ++i) {
            *fOut << name << i << ", ";
        }
        *fOut << ".. ] = " << name;
        if (inst->fMutable) {
            if (gGlobal->gInPlace) {
                *fOut << ".as_mut() else { panic!(\"wrong number of IO buffers\"); };";
            } else {
                *fOut << ".as_mut() else { panic!(\"wrong number of output buffers\"); };";
            }
        } else {
            *fOut << ".as_ref() else { panic!(\"wrong number of input buffers\"); };";
        }

        // Build fixed size iterator variables
        for (int i = 0; i < inst->fChannels; ++i) {
            tab(fTab, *fOut);
            *fOut << "let " << name << i << " = " << name << i;
            ;
            if (inst->fMutable) {
                if (inst->fChunk) {
                    *fOut << ".as_mut()[..count].chunks_mut(vsize as usize);";
                } else {
                    *fOut << ".as_mut()[..count].iter_mut();";
                }
            } else {
                if (inst->fChunk) {
                    *fOut << ".as_ref()[..count].chunks(vsize as usize);";
                } else {
                    *fOut << ".as_ref()[..count].iter();";
                }
            }
        }
        tab(fTab, *fOut);
    }

    virtual void visit(DeclareFunInst* inst)
    {
        // Already generated
        if (gFunctionSymbolTable.find(inst->fName) != gFunctionSymbolTable.end()) {
            return;
        } else {
            gFunctionSymbolTable[inst->fName] = true;
        }

        // Only generates additional functions
        if (fMathLibTable.find(inst->fName) == fMathLibTable.end()) {
            *fOut << "fn " << inst->fName;
            generateFunDefArgs(inst);
            generateFunDefBody(inst);
        }
    }

    virtual void generateFunDefBody(DeclareFunInst* inst)
    {
        *fOut << ") -> " << fTypeManager->generateType(inst->fType->fResult);
        if (inst->fCode->fCode.size() == 0) {
            *fOut << ";" << std::endl;  // Pure prototype
        } else {
            // Function body
            *fOut << " {";
            fTab++;
            tab(fTab, *fOut);
            inst->fCode->accept(this);
            fTab--;
            back(1, *fOut);
            *fOut << "}";
            tab(fTab, *fOut);
        }
    }

    virtual void visit(RetInst* inst)
    {
        if (inst->fResult) {
            inst->fResult->accept(this);
        } else {
            *fOut << "return";
            EndLine();
        }
    }

    virtual void visit(StoreVarInst* inst)
    {
        // Setting a soundfile cache, or copying it back to the zone after compute: the zone is
        // never written by the DSP code, and caches are aliases
        std::string name = inst->getName();
        if (dynamic_cast<NamedAddress*>(inst->fAddress) &&
            (isSoundfileAlias(name) || isSoundfileZone(name))) {
            return;
        }
        TextInstVisitor::visit(inst);
    }

    virtual void visit(NamedAddress* named)
    {
        if (isSoundfileAlias(named->getName())) {
            fSoundfiles->getAlias(named->getName())->accept(this);
            return;
        }
        if (named->isStruct()) {
            if (named->getAccess() & Address::kReference &&
                named->getAccess() & Address::kMutable) {
                *fOut << "&mut self.";
            } else {
                *fOut << "self.";
            }
        }
        *fOut << named->getName();
        if (named->isStaticStruct()) {
            if (fVarsRequiringGuards.find(named->getName()) != fVarsRequiringGuards.end()) {
                *fOut << "_guard";
            }
            if (named->getAccess() & Address::kReference &&
                named->getAccess() & Address::kMutable) {
                *fOut << ".as_mut()";
            }
        }
    }

    virtual void visit(IndexedAddress* indexed)
    {
        indexed->fAddress->accept(this);
        // A field of a soundfile: the index is the field number in the 'Soundfile' struct type
        DeclareStructTypeInst* struct_type =
            (fSoundfiles && fSoundfiles->hasZones()) ? isStructType(indexed->getName()) : nullptr;
        if (struct_type) {
            Int32NumInst* field_index = static_cast<Int32NumInst*>(indexed->getIndex());
            *fOut << "." << struct_type->fType->getName(field_index->fNum);
        } else if (isInt32Num(indexed->getIndex())) {
            *fOut << "[";
            indexed->getIndex()->accept(this);
            *fOut << "]";
        } else {
            // Array index expression casted to 'usize' type
            *fOut << "[";
            if (!indexed->getIndex()->isSimpleValue()) {
                *fOut << "(";
            }
            indexed->getIndex()->accept(this);
            if (!indexed->getIndex()->isSimpleValue()) {
                *fOut << ")";
            }
            *fOut << " as usize]";
        }
    }

    virtual void visit(LoadVarInst* inst)
    {
        // A soundfile sample is a 'FaustFloat', converted to the internal real type
        IndexedAddress* indexed = dynamic_cast<IndexedAddress*>(inst->fAddress);
        if (fSoundfiles && indexed && fSoundfiles->isChannelBuffer(indexed->getName())) {
            *fOut << "(";
            inst->fAddress->accept(this);
            *fOut << " as " << fTypeManager->generateType(IB::genItFloatTyped()) << ")";
        } else {
            inst->fAddress->accept(this);
        }
    }

    virtual void visit(LoadVarAddressInst* inst)
    {
        *fOut << "&";
        inst->fAddress->accept(this);
    }

    virtual void visit(FloatArrayNumInst* inst)
    {
        char sep = '[';
        for (size_t i = 0; i < inst->fNumTable.size(); i++) {
            *fOut << sep << floatLiteral(inst->fNumTable[i]);
            sep = ',';
        }
        *fOut << ']';
    }

    virtual void visit(Int32ArrayNumInst* inst)
    {
        char sep = '[';
        for (size_t i = 0; i < inst->fNumTable.size(); i++) {
            *fOut << sep << inst->fNumTable[i];
            sep = ',';
        }
        *fOut << ']';
    }

    virtual void visit(DoubleArrayNumInst* inst)
    {
        char sep = '[';
        for (size_t i = 0; i < inst->fNumTable.size(); i++) {
            *fOut << sep << doubleLiteral(inst->fNumTable[i]);
            sep = ',';
        }
        *fOut << ']';
    }

    virtual void visit(BinopInst* inst)
    {
        auto type1 = TypingVisitor::getType(inst->fInst1);

        // Special case for 'logical right-shift'
        if (inst->fOpcode == kLRsh) {
            *fOut << "(((";
            inst->fInst1->accept(this);
            if (isInt64Type(type1)) {
                *fOut << " as u64)";
            } else if (isInt32Type(type1)) {
                *fOut << " as u32)";
            } else {
                faustassert(false);
            }
            *fOut << " >> ";
            inst->fInst2->accept(this);
            *fOut << ")";
            if (isInt64Type(type1)) {
                *fOut << " as i64)";
            } else if (isInt32Type(type1)) {
                *fOut << " as i32)";
            } else {
                faustassert(false);
            }
        } else if (isBoolOpcode(inst->fOpcode)) {
            // Force cast to Int32
            *fOut << "(";
            TextInstVisitor::visit(inst);
            *fOut << ") as " << fTypeManager->generateType(IB::genInt32Typed());
        } else if (isIntType(TypingVisitor::getType(inst)) &&
                   fWrappingOpTable.find(inst->fOpcode) != fWrappingOpTable.end()) {
            // Special case for integer add, sub and mul:
            // Overflowing is an error by default in Rust, but should wrap in Faust
            // Use their wrapping equivalent instead. The type of the result decides :
            // a comparison (cast to i32) minus an int is an i32 operation.
            auto type = TypingVisitor::getType(inst);
            if (isInt32Type(type)) {
                *fOut << "i32::";
            } else if (isInt64Type(type)) {
                *fOut << "i64::";
            } else {
                faustassert(false);
            }
            *fOut << fWrappingOpTable[inst->fOpcode];
            *fOut << "(";
            inst->fInst1->accept(this);
            *fOut << ", ";
            inst->fInst2->accept(this);
            *fOut << ")";
        } else {
            TextInstVisitor::visit(inst);
        }
    }

    // An integer negation wraps too : -MIN is MIN, an overflow being an error by default
    // in Rust
    virtual void visit(NegInst* inst)
    {
        Typed::VarType type = TypingVisitor::getType(inst->fInst);
        if (isInt32Type(type) || isInt64Type(type)) {
            *fOut << (isInt32Type(type) ? "i32::wrapping_neg(" : "i64::wrapping_neg(");
            inst->fInst->accept(this);
            *fOut << ")";
        } else {
            TextInstVisitor::visit(inst);
        }
    }

    virtual void visit(::CastInst* inst)
    {
        // 'fBuffers' is a 'void*' casted to the internal buffer type in C++: Rust buffers are typed
        if (fSoundfiles && isPtrType(inst->fType->getType()) && fSoundfiles->isDerived(inst)) {
            inst->fInst->accept(this);
            return;
        }
        bool needParentheses = dynamic_cast<CastInst*>(inst->fInst) == nullptr;
        if (needParentheses) {
            *fOut << "(";
        }
        inst->fInst->accept(this);
        if (needParentheses) {
            *fOut << ")";
        }

        // Cannot cast a boolean to a float directly, we must transition by an int
        auto binop = dynamic_cast<BinopInst*>(inst->fInst);
        if (binop && isBoolOpcode(binop->fOpcode) && inst->fType->getType() == Typed::kFloat) {
            *fOut << " as u32 as " << fTypeManager->generateType(inst->fType);
        } else if (binop && isBoolOpcode(binop->fOpcode) &&
                   inst->fType->getType() == Typed::kDouble) {
            *fOut << " as u64 as " << fTypeManager->generateType(inst->fType);
        } else {
            *fOut << " as " << fTypeManager->generateType(inst->fType);
        }
    }

    virtual void visit(BitcastInst* inst)
    {
        // The operand may be an expression: a method call binds tighter than
        // unary minus in Rust, so -x.to_bits() would negate the bits of x.
        *fOut << "((";
        inst->fInst->accept(this);
        *fOut << ").to_bits().cast_signed())";
    }

    virtual void visit(FunCallInst* inst)
    {
        if (inst->fName == "fmodf" || inst->fName == "fmod") {
            // Preserve function-call precedence when lowering to Rust's % operator.
            *fOut << "(";
            IB::genRem(inst->fArgs.front(), inst->fArgs.back())->accept(this);
            *fOut << ")";
        } else if (fMathLibTable.find(inst->fName) != fMathLibTable.end()) {
            generateFunCall(inst, fMathLibTable[inst->fName]);
        } else {
            generateFunCall(inst, inst->fName);
        }
    }

    virtual void generateFunCall(FunCallInst* inst, const std::string& fun_name)
    {
        if (inst->fMethod) {
            ValuesIt it = inst->fArgs.begin();
            // Compile object arg
            (*it)->accept(this);
            // Compile parameters
            *fOut << fObjectAccess;
            // Hack for 1 FIR generated names
            if (startWith(fun_name, "instanceInit")) {
                *fOut << "instance_init" << fun_name.substr(12) << "(";
            } else {
                *fOut << fun_name << "(";
            }
            generateFunCallArgs(++it, inst->fArgs.end(), int(inst->fArgs.size()) - 1);
            *fOut << ")";
        } else {
            if (isBoolFun(fun_name)) {
                *fOut << "(";
            }
            *fOut << fun_name << "(";
            // Compile parameters
            generateFunCallArgs(inst->fArgs.begin(), inst->fArgs.end(), int(inst->fArgs.size()));
            // Hack for 'log' function that needs a base
            if (fun_name == "F32::log") {
                *fOut << ", std::f32::consts::E";
            } else if (fun_name == "F64::log") {
                *fOut << ", std::f64::consts::E";
            }
            *fOut << ")";
            if (isBoolFun(fun_name)) {
                *fOut << " as i32)";
            }
        }
    }

    virtual void visit(Select2Inst* inst)
    {
        *fOut << "(if ";
        inst->fCond->accept(this);
        *fOut << " != 0 {";
        inst->fThen->accept(this);
        *fOut << "} else {";
        inst->fElse->accept(this);
        *fOut << "})";
    }

    virtual void visit(IfInst* inst)
    {
        *fOut << "if ";
        inst->fCond->accept(this);
        *fOut << " != 0 {";
        tab(++fTab, *fOut);
        inst->fThen->accept(this);
        back(1, *fOut);
        if (!inst->fElse->fCode.empty()) {
            *fOut << "} else {";
            tab(++fTab, *fOut);
            inst->fElse->accept(this);
            fTab -= 1;
            back(1, *fOut);
            *fOut << "}";
        } else {
            *fOut << "}";
        }
        tab(fTab, *fOut);
    }

    virtual void visit(ForLoopInst* inst)
    {
        // Don't generate empty loops...
        if (inst->fCode->size() == 0) {
            return;
        }

        auto        init1 = dynamic_cast<DeclareVarInst*>(inst->fInit);
        auto        init2 = dynamic_cast<StoreVarInst*>(inst->fInit);
        std::string name;
        ValueInst*  value = nullptr;
        if (init1) {
            name  = init1->getName();
            value = init1->fValue;
        } else if (init2) {
            name  = init2->getName();
            value = init2->fValue;
        } else {
            faustassert(false);
        }

        auto increment =
            dynamic_cast<BinopInst*>(dynamic_cast<StoreVarInst*>(inst->fIncrement)->fValue)->fInst2;
        bool increment_by_1 = false;
        if (auto num = dynamic_cast<Int32NumInst*>(increment)) {
            increment_by_1 = num->fNum == 1;
        }

        auto end = dynamic_cast<BinopInst*>(inst->fEnd);

        *fOut << "for " << name << " in ";
        if (!increment_by_1) {
            *fOut << "(";
        }
        value->accept(this);
        if (end->fOpcode == kLT) {
            *fOut << "..";
        } else if (end->fOpcode == kLE) {
            *fOut << "..=";
        } else {
            faustassert(false);
        }
        end->fInst2->accept(this);

        // Increment
        if (!increment_by_1) {
            *fOut << ").step_by(";
            increment->accept(this);
            *fOut << ")";
        }

        *fOut << " {";
        tab(++fTab, *fOut);
        inst->fCode->accept(this);
        back(1, *fOut);
        *fOut << "}";
        tab(--fTab, *fOut);
    }

    virtual void visit(SimpleForLoopInst* inst)
    {
        // Don't generate empty loops...
        if (inst->fCode->size() == 0) {
            return;
        }

        *fOut << "for " << inst->getName() << " in ";
        if (inst->fReverse) {
            *fOut << "(";
            inst->fLowerBound->accept(this);
            *fOut << "..=";
            inst->fUpperBound->accept(this);
            *fOut << ").rev()";
        } else {
            inst->fLowerBound->accept(this);
            *fOut << "..";
            inst->fUpperBound->accept(this);
        }
        *fOut << " {";
        fTab++;
        tab(fTab, *fOut);
        inst->fCode->accept(this);
        fTab--;
        back(1, *fOut);
        *fOut << "}";
        tab(fTab, *fOut);
    }

    virtual void visit(IteratorForLoopInst* inst)
    {
        // Don't generate empty loops...
        if (inst->fCode->size() == 0) {
            return;
        }

        *fOut << "let zipped_iterators = ";
        for (std::size_t i = 0; i < inst->fIterators.size(); ++i) {
            if (i == 0) {
                inst->fIterators[i]->accept(this);
            } else {
                *fOut << ".zip(";
                inst->fIterators[i]->accept(this);
                *fOut << ")";
            }
        }
        *fOut << ";";
        tab(fTab, *fOut);

        *fOut << "for ";
        for (std::size_t i = 0; i < inst->fIterators.size() - 1; ++i) {
            *fOut << "(";
        }
        *fOut << makeNameSingular(inst->fIterators[0]->getName());
        for (std::size_t i = 1; i < inst->fIterators.size(); ++i) {
            *fOut << ", " << makeNameSingular(inst->fIterators[i]->getName()) << ")";
        }
        *fOut << " in zipped_iterators {";
        fTab++;
        tab(fTab, *fOut);
        inst->fCode->accept(this);
        fTab--;
        back(1, *fOut);
        *fOut << "}";
        tab(fTab, *fOut);
    }

    virtual void visit(::SwitchInst* inst)
    {
        *fOut << "match (";
        inst->fCond->accept(this);
        *fOut << ") {";
        fTab++;
        tab(fTab, *fOut);
        for (const auto& it : inst->fCode) {
            if (it.first == -1) {  // -1 used to code "default" case
                *fOut << "_ => {";
            } else {
                *fOut << it.first << " => {";
            }
            fTab++;
            tab(fTab, *fOut);
            (it.second)->accept(this);
            fTab--;
            back(1, *fOut);
            *fOut << "},";
            tab(fTab, *fOut);
        }
        fTab--;
        back(1, *fOut);
        *fOut << "} ";
        tab(fTab, *fOut);
    }

    static void cleanup() { gFunctionSymbolTable.clear(); }
};

/**
 * Helper visitor that allows to build a parameter lookup table.
 */
class UserInterfaceParameterMapping : public DispatchVisitor {
   private:
    std::map<std::string, int> fParameterLookup;
    std::set<std::string>      fSoundfileZones;
    int                        fParameterIndex;

   public:
    using DispatchVisitor::visit;

    UserInterfaceParameterMapping() : DispatchVisitor(), fParameterLookup{}, fParameterIndex{0} {}

    virtual ~UserInterfaceParameterMapping() {}

    std::map<std::string, int> getParameterLookup() { return fParameterLookup; }

    // Soundfile zones share the index space of the parameters, but are not 'FaustFloat' values
    std::set<std::string> getSoundfileZones() { return fSoundfileZones; }

    virtual void visit(AddMetaDeclareInst* inst)
    {
        // Only store fZone's value if it is not the 0 / nullptr special case
        if (inst->fZone != "0") {
            if (fParameterLookup.find(inst->fZone) == fParameterLookup.end()) {
                fParameterLookup[inst->fZone] = fParameterIndex++;
            }
        }
    }

    virtual void visit(AddButtonInst* inst)
    {
        if (fParameterLookup.find(inst->fZone) == fParameterLookup.end()) {
            fParameterLookup[inst->fZone] = fParameterIndex++;
        }
    }

    virtual void visit(AddSliderInst* inst)
    {
        if (fParameterLookup.find(inst->fZone) == fParameterLookup.end()) {
            fParameterLookup[inst->fZone] = fParameterIndex++;
        }
    }

    virtual void visit(AddBargraphInst* inst)
    {
        if (fParameterLookup.find(inst->fZone) == fParameterLookup.end()) {
            fParameterLookup[inst->fZone] = fParameterIndex++;
        }
    }

    virtual void visit(AddSoundfileInst* inst)
    {
        if (fParameterLookup.find(inst->fSFZone) == fParameterLookup.end()) {
            fParameterLookup[inst->fSFZone] = fParameterIndex++;
        }
        fSoundfileZones.insert(inst->fSFZone);
    }
};

/**
 * Visitor for building user interface instructions based on the parameter lookup table.
 */
class RustUIInstVisitor : public TextInstVisitor {
   private:
    std::map<std::string, int> fParameterLookup;

    int getParameterIndex(const std::string& name)
    {
        auto parameterIndex = fParameterLookup.find(name);
        if (parameterIndex == fParameterLookup.end()) {
            throw std::runtime_error("Parameter '" + name + "' is unknown");
        } else {
            return parameterIndex->second;
        }
    }

   public:
    // Rust has no INFINITY: its own constants
    virtual NonFiniteNames nonFiniteNames(bool single) const
    {
        return single ? NonFiniteNames{"f32::INFINITY", "f32::NEG_INFINITY", "f32::NAN"}
                      : NonFiniteNames{"f64::INFINITY", "f64::NEG_INFINITY", "f64::NAN"};
    }

    using TextInstVisitor::visit;

    RustUIInstVisitor(std::ostream* out, const std::string& structname,
                      std::map<std::string, int> parameterLookup, int tab = 0)
        : TextInstVisitor(out, ".", new RustStringTypeManager(xfloat(), "&"), tab),
          fParameterLookup{parameterLookup}
    {
    }

    virtual ~RustUIInstVisitor() {}

    virtual void visit(AddMetaDeclareInst* inst)
    {
        // Special case
        if (inst->fZone == "0") {
            *fOut << "ui_interface.declare(None, " << quote(inst->fKey) << ", "
                  << quote(inst->fValue) << ")";
        } else {
            *fOut << "ui_interface.declare(Some(ParamIndex(" << getParameterIndex(inst->fZone)
                  << ")), " << quote(inst->fKey) << ", " << quote(inst->fValue) << ")";
        }
        EndLine();
    }

    virtual void visit(OpenboxInst* inst)
    {
        std::string name;
        switch (inst->fOrient) {
            case OpenboxInst::kVerticalBox:
                name = "ui_interface.open_vertical_box(";
                break;
            case OpenboxInst::kHorizontalBox:
                name = "ui_interface.open_horizontal_box(";
                break;
            case OpenboxInst::kTabBox:
                name = "ui_interface.open_tab_box(";
                break;
        }
        *fOut << name << quote(inst->fName) << ")";
        EndLine();
    }

    virtual void visit(CloseboxInst* inst)
    {
        *fOut << "ui_interface.close_box();";
        tab(fTab, *fOut);
    }

    virtual void visit(AddButtonInst* inst)
    {
        if (inst->fType == AddButtonInst::kDefaultButton) {
            *fOut << "ui_interface.add_button(" << quote(inst->fLabel) << ", ParamIndex("
                  << getParameterIndex(inst->fZone) << "))";
        } else {
            *fOut << "ui_interface.add_check_button(" << quote(inst->fLabel) << ", ParamIndex("
                  << getParameterIndex(inst->fZone) << "))";
        }
        EndLine();
    }

    virtual void visit(AddSliderInst* inst)
    {
        std::string name;
        switch (inst->fType) {
            case AddSliderInst::kHorizontal:
                name = "ui_interface.add_horizontal_slider";
                break;
            case AddSliderInst::kVertical:
                name = "ui_interface.add_vertical_slider";
                break;
            case AddSliderInst::kNumEntry:
                name = "ui_interface.add_num_entry";
                break;
        }
        *fOut << name << "(" << quote(inst->fLabel) << ", "
              << "ParamIndex(" << getParameterIndex(inst->fZone) << "), "
              << realLiteral(inst->fInit) << ", " << realLiteral(inst->fMin) << ", "
              << realLiteral(inst->fMax) << ", " << realLiteral(inst->fStep) << ")";
        EndLine();
    }

    virtual void visit(AddBargraphInst* inst)
    {
        std::string name;
        switch (inst->fType) {
            case AddBargraphInst::kHorizontal:
                name = "ui_interface.add_horizontal_bargraph";
                break;
            case AddBargraphInst::kVertical:
                name = "ui_interface.add_vertical_bargraph";
                break;
        }
        *fOut << name << "(" << quote(inst->fLabel) << ", ParamIndex("
              << getParameterIndex(inst->fZone) << "), " << realLiteral(inst->fMin) << ", "
              << realLiteral(inst->fMax) << ")";
        EndLine();
    }

    // The UI gets the index to give to 'set_soundfile' with the loaded soundfile
    virtual void visit(AddSoundfileInst* inst)
    {
        *fOut << "ui_interface.add_soundfile(" << quote(inst->fLabel) << ", " << quote(inst->fURL)
              << ", ParamIndex(" << getParameterIndex(inst->fSFZone) << "))";
        EndLine();
    }
};

#endif
