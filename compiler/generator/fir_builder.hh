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

#pragma once

#include <functional>
#include <string>
#include <vector>

#include "instructions.hh"

/**
 * To write a piece of FIR as the algorithm it is : expressions with the operators of C++, blocks
 * with their variables, their loops and their conditions. The engines of convolve and spectral are
 * written with it (fir_fft.hh, instructions_convolve.cpp) : every backend that prints the FIR has
 * them, without a library to link with.
 *
 * An expression (FirExp) is an integer or a real number of the program ; an int is an integer
 * expression. The expressions may be used several times : a value that is costly, or that a store
 * would change, is kept in a variable by let.
 */
struct FirExp {
    ValueInst* fValue;

    FirExp(ValueInst* v) : fValue(v) {}
    FirExp(int n) : fValue(IB::genInt32NumInst(n)) {}

    bool isInt(int& n) const
    {
        Int32NumInst* num = dynamic_cast<Int32NumInst*>(fValue);
        if (num) {
            n = num->fNum;
        }
        return num != nullptr;
    }
};

/// (the integers of the engines are places and counts : they do not overflow, and the operations need
/// not wrap)
inline FirExp firOp(int code, FirExp a, FirExp b)
{
    return IB::genBinopInst(code, a.fValue, b.fValue, false);
}
inline FirExp operator+(FirExp a, FirExp b)
{
    int  x = 0, y = 0;
    bool ax = a.isInt(x), by = b.isInt(y);
    if (ax && by) {
        return x + y;
    }
    if (by && y < 0) {
        return firOp(kSub, a, -y);
    }
    return (ax && x == 0) ? b : (by && y == 0) ? a : firOp(kAdd, a, b);
}
inline FirExp operator-(FirExp a, FirExp b)
{
    int  x = 0, y = 0;
    bool ax = a.isInt(x), by = b.isInt(y);
    if (ax && by) {
        return x - y;
    }
    return (by && y == 0) ? a : firOp(kSub, a, b);
}
inline FirExp operator*(FirExp a, FirExp b)
{
    int  x = 0, y = 0;
    bool ax = a.isInt(x), by = b.isInt(y);
    if (ax && by) {
        return x * y;
    }
    if ((ax && x == 0) || (by && y == 0)) {
        return 0;
    }
    return (ax && x == 1) ? b : (by && y == 1) ? a : firOp(kMul, a, b);
}
#define FIR_INT_OP(OP, CODE, EVAL)                                                    \
    inline FirExp operator OP(FirExp a, FirExp b)                                     \
    {                                                                                 \
        int x, y;                                                                     \
        return (a.isInt(x) && b.isInt(y)) ? FirExp(EVAL)                              \
                                          : firOp(CODE, a, b);              \
    }
FIR_INT_OP(/, kDiv, x / y)
FIR_INT_OP(%, kRem, x % y)
FIR_INT_OP(&, kAND, x& y)
FIR_INT_OP(|, kOR, x | y)
FIR_INT_OP(<<, kLsh, x << y)
FIR_INT_OP(>>, kARsh, x >> y)
#undef FIR_INT_OP
#define FIR_TEST(OP, CODE) \
    inline FirExp operator OP(FirExp a, FirExp b) { return firOp(CODE, a, b); }
FIR_TEST(<, kLT)
FIR_TEST(<=, kLE)
FIR_TEST(>, kGT)
FIR_TEST(>=, kGE)
FIR_TEST(==, kEQ)
FIR_TEST(!=, kNE)
#undef FIR_TEST

/// A real number of the program
FirExp firReal(double r);
/// An integer as a real number of the program
FirExp firToReal(FirExp n);
/// c ? a : b
inline FirExp firSelect(FirExp c, FirExp a, FirExp b)
{
    return IB::genSelect2Inst(c.fValue, a.fValue, b.fValue);
}

/// An array, from the place fBase on : of the object, of the class, of the stack or given as an argument
struct FirArray {
    std::string         fName;
    Address::AccessType fAccess = Address::kStruct;
    FirExp              fBase   = 0;
    /// more indexes after the place : an array that is a field of a structure given by the architecture
    std::vector<ValueInst*> fMore;

    FirArray() {}
    FirArray(const std::string& name, Address::AccessType access, FirExp base = 0)
        : fName(name), fAccess(access), fBase(base)
    {
    }

    FirExp operator[](FirExp i) const
    {
        std::vector<ValueInst*> indexes = {(fBase + i).fValue};
        indexes.insert(indexes.end(), fMore.begin(), fMore.end());
        return IB::genLoadVarInst(IB::genIndexedAddress(IB::genNamedAddress(fName, fAccess), indexes));
    }
    /// the same array, from the place i on
    FirArray at(FirExp i) const { return FirArray(fName, fAccess, fBase + i); }
};

/// A block of FIR under construction
class FirBlock {
    BlockInst* fBlock;

    void loop(FirExp from, FirExp to, const std::function<void(FirBlock&, FirExp)>& body, int step, bool independent);

   public:
    typedef std::function<void(FirBlock&)>         Body;
    typedef std::function<void(FirBlock&, FirExp)> LoopBody;

    explicit FirBlock(BlockInst* block) : fBlock(block) {}

    BlockInst* block() const { return fBlock; }
    void       push(StatementInst* inst) { fBlock->pushBackInst(inst); }

    /// a variable of the block, of a fresh name : an integer, a real number
    FirExp let(const std::string& prefix, FirExp value);
    FirExp letReal(const std::string& prefix, FirExp value);
    /// a new value for a variable given by let
    void set(FirExp var, FirExp value);

    void store(const FirArray& a, FirExp i, FirExp value)
    {
        push(IB::genStoreArrayVar(a.fName, a.fAccess, (a.fBase + i).fValue, value.fValue));
    }

    /// for (i = from ; i < to ; i += step) : the code is after a test, since the interpreter
    /// computes the body of a loop before its first test
    void loop(FirExp from, FirExp to, const LoopBody& body, int step = 1);
    /// The same loop, whose iterations are independent (ForLoopInst::fIndependent)
    void parallel(FirExp from, FirExp to, const LoopBody& body);
    /// for (i = last ; i >= 0 ; i--), last >= 0
    void loopDown(FirExp last, const LoopBody& body);
    void when(FirExp test, const Body& body);
    void when(FirExp test, const Body& body, const Body& otherwise);
    /// body(v) for the value v of n, one of the values, that are increasing : found by dichotomy
    typedef std::function<void(FirBlock&, int value)> CaseBody;
    void choose(FirExp n, const std::vector<int>& values, const CaseBody& body);
};
