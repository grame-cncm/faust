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

#include "fir_builder.hh"
#include "exception.hh"
#include "floats.hh"
#include "global.hh"
#include "xtendedCodegen.hh"

using namespace std;

FirExp firReal(double r)
{
    return IB::genRealNumInst(itfloat(), r);
}

FirExp firToReal(FirExp n)
{
    int k;
    return n.isInt(k) ? firReal(k) : FirExp(IB::genCastRealInst(n.fValue));
}

// a number, or a variable that no statement changes, is its own variable
static bool isPlain(FirExp value)
{
    int n;
    return value.isInt(n);
}

FirExp FirBlock::let(const string& prefix, FirExp value)
{
    if (isPlain(value)) {
        return value;
    }
    const string name = gGlobal->getFreshID(prefix);
    push(IB::genDecStackVar(name, IB::genInt32Typed(), value.fValue));
    return IB::genLoadStackVar(name);
}

FirExp FirBlock::letReal(const string& prefix, FirExp value)
{
    const string name = gGlobal->getFreshID(prefix);
    push(IB::genDecStackVar(name, itfloat(), value.fValue));
    return IB::genLoadStackVar(name);
}

void FirBlock::set(FirExp var, FirExp value)
{
    LoadVarInst* load = dynamic_cast<LoadVarInst*>(var.fValue);
    faustassert(load);
    push(IB::genStoreStackVar(load->getName(), value.fValue));
}

void FirBlock::loop(FirExp from, FirExp to, const LoopBody& body, int step)
{
    loop(from, to, body, step, false);
}

void FirBlock::parallel(FirExp from, FirExp to, const LoopBody& body)
{
    xtendedCodegen::fNeedIndependentLoops = true;
    loop(from, to, body, 1, true);
}

void FirBlock::loop(FirExp from, FirExp to, const LoopBody& body, int step, bool independent)
{
    int        lo, hi;
    const bool known = from.isInt(lo) && to.isInt(hi);
    if (known && hi <= lo) {
        return;
    }
    DeclareVarInst* dec = IB::genDecLoopVar(gGlobal->getFreshID("n"), IB::genInt32Typed(), from.fValue);
    ValueInst*      end = IB::genLessThan(dec->load(), to.fValue);
    StoreVarInst*   inc = dec->store(IB::genAdd(dec->load(), step));
    BlockInst*      code = IB::genBlockInst();
    FirBlock        inner(code);
    body(inner, FirExp(dec->load()));
    ForLoopInst* res = new ForLoopInst(dec, end, inc, code, false, independent);
    if (known) {
        push(res);
    } else {
        BlockInst* guarded = IB::genBlockInst();
        guarded->pushBackInst(res);
        push(IB::genIfInst((from < to).fValue, guarded));
    }
}

void FirBlock::loopDown(FirExp last, const LoopBody& body)
{
    DeclareVarInst* dec = IB::genDecLoopVar(gGlobal->getFreshID("n"), IB::genInt32Typed(), last.fValue);
    ValueInst*      end = IB::genGreaterEqual(dec->load(), IB::genInt32NumInst(0));
    StoreVarInst*   inc = dec->store(IB::genAdd(dec->load(), -1));
    BlockInst*      code = IB::genBlockInst();
    FirBlock        inner(code);
    body(inner, FirExp(dec->load()));
    push(IB::genForLoopInst(dec, end, inc, code));
}

void FirBlock::when(FirExp test, const Body& body)
{
    BlockInst* code = IB::genBlockInst();
    FirBlock   inner(code);
    body(inner);
    push(IB::genIfInst(test.fValue, code));
}

void FirBlock::when(FirExp test, const Body& body, const Body& otherwise)
{
    BlockInst* code1 = IB::genBlockInst();
    FirBlock   inner1(code1);
    body(inner1);
    BlockInst* code2 = IB::genBlockInst();
    FirBlock   inner2(code2);
    otherwise(inner2);
    push(IB::genIfInst(test.fValue, code1, code2));
}

void FirBlock::choose(FirExp n, const vector<int>& values, const CaseBody& body)
{
    if (values.size() == 1) {
        body(*this, values[0]);
    } else if (!values.empty()) {
        const auto        mid = values.begin() + long(values.size() / 2);
        const vector<int> low(values.begin(), mid), high(mid, values.end());
        when(n < *mid, [&](FirBlock& c) { c.choose(n, low, body); }, [&](FirBlock& c) { c.choose(n, high, body); });
    }
}
