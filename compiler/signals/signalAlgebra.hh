/************************************************************************
 ************************************************************************
    FAUST signal library
    Copyright (C) 2003-2026 GRAME, Centre National de Creation Musicale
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

#include <string>
#include <unordered_map>
#include <vector>

#include "FaustAlgebra.hh"
#include "binop.hh"
#include "fixpoint.hh"
#include "prim2.hh"
#include "sigOpcode.hh"
#include "sigclock.hh"
#include "signals.hh"
#include "tlib.hh"
#include "xtended.hh"

/**
 * The adapter between signal trees and a semantic algebra.
 *
 * This is the `SignalInterpreter` layer of FAUSTALGEBRA.md: it is the only place that
 * knows both `Tree` and the algebra. It carries THE dense switch over signal
 * constructors -- written once, shared by every interpretation instead of being
 * re-derived as a chain of `isSigXXX` tests in each one.
 *
 * The adapter comes in two layers, because DISPATCH and LATTICE are orthogonal:
 *
 *   - SignalDispatch<V> : FaustAlgebra<V> -- the dense switch alone. This is all a
 *     carrier needs to interpret signal trees; in particular the TREE carrier itself
 *     (TreeAlgebra, the initial algebra) has no lattice: rebuilding is not a fixpoint.
 *   - SignalAlgebra<V> : FixPointDomain<V>, SignalDispatch<V> -- the junction the
 *     fixpoint ITERATORS require: dispatch plus a lattice (bottom, join, widening,
 *     the probe). Every analysis domain (the five exact attributes, the affine
 *     interval) derives from it.
 *
 * The junction lives HERE rather than in FaustAlgebra itself, because FixPointDomain is
 * intrinsically tree-aware (`combine`, `bottom(Tree var)`, `widen(Tree var, ...)`) and
 * lives in tlib. Making FaustAlgebra derive from it would drag tlib into the standalone
 * `interval` library, whose `interval_algebra : FaustAlgebra<interval>` is built without
 * it -- exactly the dependency the migration removed.
 *
 * Concrete algebras derive from one of the two and implement every operation. Nothing
 * is defaulted: a constructor left unhandled is a compile error, not a silent join.
 */
template <typename V>
class SignalDispatch : public FaustAlgebra<V> {
    /// The adapter's only state, hoisted out of the walk : signalOpcode() would
    /// otherwise hit the symbol registry on every node. Captured at construction,
    /// which is inside one TLIB session.
    Signature fSignalSignature;

   protected:
    SignalDispatch() : fSignalSignature(sigs::signalSignature()) {}

    /// The extended primitives, dispatched by NAME. Virtual because the TREE carrier
    /// overrides it wholesale: an xtended node is rebuilt from the xtended itself,
    /// which also disambiguates the operations that several constructors share (the
    /// `%` binop and the `fmod` primitive both interpret as Mod -- the algebras that
    /// tell them apart, the nature among them, answer Fmod instead).
    virtual V xtendedOp(xtended* p, const std::vector<V>& c) const;

   public:
    virtual ~SignalDispatch() = default;

    /// The definitions of the kernels, for the algebras whose value of a kernel IS its
    /// definition (the exact attributes) : not defaults -- an algebra calls them by
    /// choice, in its own Sum, Prod, Fir and Iir.
    V sumDefinition(const std::vector<V>& t) const
    {
        if (t.empty()) return this->IntNum(0);
        V acc = t[0];
        for (size_t k = 1; k < t.size(); k++) acc = this->Add(acc, t[k]);
        return acc;
    }
    V prodDefinition(const std::vector<V>& t) const
    {
        if (t.empty()) return this->IntNum(1);
        V acc = t[0];
        for (size_t k = 1; k < t.size(); k++) acc = this->Mul(acc, t[k]);
        return acc;
    }
    V firDefinition(const Clock<V>& clk, const V& x, const std::vector<V>& c) const
    {
        if (c.empty()) return this->IntNum(0);
        V acc = this->Mul(c[0], x);
        for (size_t k = 1; k < c.size(); k++) {
            acc = this->Add(acc, this->Mul(c[k], this->Delay(clk, x, this->IntNum(int(k)))));
        }
        return acc;
    }
    /// y = X + sum c[k] y@(k+1), y replaced by X in the feedback reads : exact for the
    /// exact attributes -- y introduces no generator beyond X and the coefficients, and
    /// Delay forces the sample variability
    V iirFeedforward(const Clock<V>& clk, const V& x, const std::vector<V>& c) const
    {
        V acc = x;
        for (size_t k = 0; k < c.size(); k++) {
            acc = this->Add(acc, this->Mul(c[k], this->Delay(clk, x, this->IntNum(int(k) + 1))));
        }
        return acc;
    }
    /// y = mix(c, x, y@1), y replaced by x in the feedback read, as for the IIR
    V irmFeedforward(const Clock<V>& clk, const V& x, const V& c) const
    {
        return this->Mix(c, x, this->Delay(clk, x, this->IntNum(1)));
    }
    /// Bpf as its chain of selections : x < t1 ? r0 : (x < t2 ? r1 : ... rn)
    V bpfDefinition(const V& x, const std::vector<V>& t, const std::vector<V>& r) const
    {
        V acc = r.back();
        for (size_t i = t.size(); i-- > 0;) acc = this->Select2(this->Lt(x, t[i]), acc, r[i]);
        return acc;
    }


    virtual V combine(Tree sig, const std::vector<V>& c, FixPointEvaluator<V>& ev) const;

    /// The clock that a node carries as a branch, its cadences interpreted in V : the
    /// evaluator gives the value of each cadence, from the clock up to the root clock.
    static Clock<V> clockOf(Tree clk, FixPointEvaluator<V>& ev)
    {
        std::vector<V>   cadences;
        std::vector<int> occurrences;
        Tree             p, r;
        while (isClkDerive(clk, p, r)) {
            cadences.push_back(ev.eval(r));
            occurrences.push_back(clkOccurrence(clk));
            clk = p;
        }
        return Clock<V>(std::move(cadences), std::move(occurrences));
    }

    //----------------------------------------------------------------------------------
    // Constructors of the SIGNAL language that FaustAlgebra does not name.
    //
    // FaustAlgebra is the numeric/semantic core shared with interval_algebra; these have
    // no meaning there. Documentation tables belong to the documentation generator, and
    // registers and tuples are compiler-internal.
    //----------------------------------------------------------------------------------
    /// A READ-ONLY table: `sigWRTbl` whose write index is nil. FaustAlgebra names only
    /// the writable form, but the two are distinct constructors -- and the difference is
    /// structural, legible in the tree and not in any value, so it is resolved here
    /// rather than pushed onto the algebra as a flag to re-derive.
    virtual V Table(const V& size, const V& content) const = 0;

    virtual V DocConstantTbl(const V& n, const V& sig) const = 0;
    virtual V DocWriteTbl(const V& n, const V& sig, const V& widx, const V& wsig) const = 0;
    virtual V DocAccessTbl(const V& tbl, const V& ridx) const = 0;
    virtual V Register(int n, const V& s) const = 0;

   private:
    V unreachable(const char* what) const
    {
        tlib::error(std::string("ASSERT : SignalDispatch never calls FaustAlgebra::") + what +
                    " (see the payload-carrying variant)\n");
        return V{};
    }

    V binaryOp(int op, const V& x, const V& y) const;
};

/**
 * Dispatch plus lattice: what the fixpoint iterators require. Analysis domains derive
 * from this; the TREE carrier derives from SignalDispatch alone.
 */
template <typename V>
class SignalAlgebra : public FixPointDomain<V>, public SignalDispatch<V> {
   protected:
    SignalAlgebra() = default;

   public:
    V combine(Tree sig, const std::vector<V>& c, FixPointEvaluator<V>& ev) const override
    {
        return SignalDispatch<V>::combine(sig, c, ev);
    }
};

//--------------------------------------------------------------------------------------
// The 17 binary operators of the signal language.
//--------------------------------------------------------------------------------------
template <typename V>
V SignalDispatch<V>::binaryOp(int op, const V& x, const V& y) const
{
    switch (op) {
        case kAdd: return this->Add(x, y);
        case kSub: return this->Sub(x, y);
        case kMul: return this->Mul(x, y);
        case kDiv: return this->Div(x, y);
        case kRem: return this->Mod(x, y);
        case kLsh: return this->Lsh(x, y);
        case kARsh: return this->ARsh(x, y);
        case kLRsh: return this->LRsh(x, y);
        case kGT: return this->Gt(x, y);
        case kLT: return this->Lt(x, y);
        case kGE: return this->Ge(x, y);
        case kLE: return this->Le(x, y);
        case kEQ: return this->Eq(x, y);
        case kNE: return this->Ne(x, y);
        case kAND: return this->And(x, y);
        case kOR: return this->Or(x, y);
        case kXOR: return this->Xor(x, y);
        default: return unreachable("binaryOp (unknown SOperator)");
    }
}

//--------------------------------------------------------------------------------------
// The extended primitives.
//
// They live outside every signature -- an xtended attaches itself to an ordinary symbol
// through user data -- so they are dispatched by NAME, which is the Faust primitive name
// and therefore part of the language rather than of any one build. The 28 names below
// are the complete set registered by the compiler ; the six hyperbolic functions have no
// word in the language, the compiler reaches them through the declaration of the C function.
//--------------------------------------------------------------------------------------
template <typename V>
V SignalDispatch<V>::xtendedOp(xtended* p, const std::vector<V>& c) const
{
    enum class XOp {
        Abs, Acos, Asin, Atan, Atan2, Ceil, Cos, Exp, Exp10, Floor, Fmod, Log, Log10,
        Max, Min, Pow, Remainder, Rint, Round, Sin, Sqrt, Tan,
        Sinh, Cosh, Tanh, Asinh, Acosh, Atanh
    };
    static const std::unordered_map<std::string, XOp> kTable = {
        {"abs", XOp::Abs},         {"acos", XOp::Acos},   {"asin", XOp::Asin},
        {"atan", XOp::Atan},       {"atan2", XOp::Atan2}, {"ceil", XOp::Ceil},
        {"cos", XOp::Cos},         {"exp", XOp::Exp},     {"exp10", XOp::Exp10},
        {"floor", XOp::Floor},     {"fmod", XOp::Fmod},   {"log", XOp::Log},
        {"log10", XOp::Log10},     {"max", XOp::Max},     {"min", XOp::Min},
        {"pow", XOp::Pow},         {"remainder", XOp::Remainder},
        {"rint", XOp::Rint},       {"round", XOp::Round}, {"sin", XOp::Sin},
        {"sqrt", XOp::Sqrt},       {"tan", XOp::Tan},
        {"sinh", XOp::Sinh},       {"cosh", XOp::Cosh},   {"tanh", XOp::Tanh},
        {"asinh", XOp::Asinh},     {"acosh", XOp::Acosh}, {"atanh", XOp::Atanh},
    };

    auto it = kTable.find(p->sname());
    if (it == kTable.end()) {
        return unreachable((std::string("xtendedOp : unknown primitive ") + p->name()).c_str());
    }
    switch (it->second) {
        case XOp::Abs: return this->Abs(c[0]);
        case XOp::Acos: return this->Acos(c[0]);
        case XOp::Asin: return this->Asin(c[0]);
        case XOp::Atan: return this->Atan(c[0]);
        case XOp::Atan2: return this->Atan2(c[0], c[1]);
        case XOp::Ceil: return this->Ceil(c[0]);
        case XOp::Cos: return this->Cos(c[0]);
        case XOp::Exp: return this->Exp(c[0]);
        case XOp::Exp10: return this->Exp10(c[0]);
        case XOp::Floor: return this->Floor(c[0]);
        case XOp::Fmod: return this->Fmod(c[0], c[1]);
        case XOp::Log: return this->Log(c[0]);
        case XOp::Log10: return this->Log10(c[0]);
        case XOp::Max: return this->Max(c[0], c[1]);
        case XOp::Min: return this->Min(c[0], c[1]);
        case XOp::Pow: return this->Pow(c[0], c[1]);
        case XOp::Remainder: return this->Remainder(c[0], c[1]);
        case XOp::Rint: return this->Rint(c[0]);
        case XOp::Round: return this->Round(c[0]);
        case XOp::Sin: return this->Sin(c[0]);
        case XOp::Sqrt: return this->Sqrt(c[0]);
        case XOp::Tan: return this->Tan(c[0]);
        case XOp::Sinh: return this->Sinh(c[0]);
        case XOp::Cosh: return this->Cosh(c[0]);
        case XOp::Tanh: return this->Tanh(c[0]);
        case XOp::Asinh: return this->Asinh(c[0]);
        case XOp::Acosh: return this->Acosh(c[0]);
        case XOp::Atanh: return this->Atanh(c[0]);
    }
    return unreachable("xtendedOp");
}

//--------------------------------------------------------------------------------------
// THE dense switch.
//
// The iterator handles rec / ref / proj itself, so combine never sees them. Everything
// else a walk of a signal term meets is routed here.
//--------------------------------------------------------------------------------------
template <typename V>
V SignalDispatch<V>::combine(Tree sig, const std::vector<V>& c,
                            FixPointEvaluator<V>& ev) const
{
    int     i;
    int64_t i64;
    double  r;
    Tree    x, y, z, u, label, cur, lo, hi, step, type, name, file, ff, ls;

    // Extended primitives first: they head ordinary symbols, outside every signature.
    if (void* ud = sigXtendedData(sig)) {
        return xtendedOp(static_cast<xtended*>(ud), c);
    }

    // Numeric leaves. A signal constant IS a bare numeric tree, so this also covers the
    // non-signal integer leaves a walk meets (a binop's opcode, a register's index).
    if (isSigInt(sig, &i)) return this->IntNum(i);
    if (isSigInt64(sig, &i64)) return this->Int64Num(i64);
    if (isSigReal(sig, &r)) return this->FloatNum(r);

    sigs::SignalOpcode op;
    if (sigs::signalOpcode(sig, fSignalSignature, op)) {
        switch (op) {
            case sigs::SignalOpcode::Input: return this->Input(c[0]);
            case sigs::SignalOpcode::Output: return this->Output(c[0], c[1]);
            // an operation that counts time : branch 0 is its clock, not a signal
            case sigs::SignalOpcode::Delay1:
                return this->Mem(clockOf(sig->branch(0), ev), c[1]);
            case sigs::SignalOpcode::Delay:
                return this->Delay(clockOf(sig->branch(0), ev), c[1], c[2]);
            case sigs::SignalOpcode::Prefix:
                return this->Prefix(clockOf(sig->branch(0), ev), c[1], c[2]);
            case sigs::SignalOpcode::ReadTable: return this->RDTbl(c[0], c[1]);
            case sigs::SignalOpcode::WriteTable:
                isSigWRTbl(sig, x, y, z, u);
                // a table that is written carries its clock as its first branch ; a
                // read-only one has no clock
                return (z == ::nil()) ? this->Table(c[0], c[1])
                                      : this->WRTbl(clockOf(sig->branch(0), ev), c[1], c[2], c[3], c[4]);
            case sigs::SignalOpcode::Generator: return this->Gen(c[0]);
            case sigs::SignalOpcode::DocConstantTable: return this->DocConstantTbl(c[0], c[1]);
            case sigs::SignalOpcode::DocWriteTable:
                return this->DocWriteTbl(c[0], c[1], c[2], c[3]);
            case sigs::SignalOpcode::DocAccessTable: return this->DocAccessTbl(c[0], c[1]);
            case sigs::SignalOpcode::Select2: return this->Select2(c[0], c[1], c[2]);
            case sigs::SignalOpcode::AssertBounds:
                return this->AssertBounds(c[0], c[1], c[2]);
            case sigs::SignalOpcode::Highest: return this->Highest(c[0]);
            case sigs::SignalOpcode::Lowest: return this->Lowest(c[0]);

            case sigs::SignalOpcode::BinOp:
                // branch 0 is the opcode leaf, not a signal
                isSigBinOp(sig, &i, x, y);
                return binaryOp(i, c[1], c[2]);

            case sigs::SignalOpcode::ForeignFunction: {
                isSigFFun(sig, ff, ls);
                std::vector<V> args;
                for (Tree l = ls; isList(l); l = tl(l)) {
                    args.push_back(ev.eval(hd(l)));
                }
                return this->ForeignFunction(ffrestype(ff), args);
            }
            case sigs::SignalOpcode::ForeignConstant:
                isSigFConst(sig, type, name, file);
                return this->ForeignConst(tree2int(type), c[1], c[2]);
            case sigs::SignalOpcode::ForeignVariable:
                isSigFVar(sig, type, name, file);
                return this->ForeignVar(tree2int(type), c[1], c[2]);

            case sigs::SignalOpcode::IntCast: return this->IntCast(c[0]);
            case sigs::SignalOpcode::BitCast: return this->BitCast(c[0]);
            case sigs::SignalOpcode::FloatCast: return this->FloatCast(c[0]);
            case sigs::SignalOpcode::Button: return this->Button(c[0]);
            case sigs::SignalOpcode::Checkbox: return this->Checkbox(c[0]);
            case sigs::SignalOpcode::Waveform:  // branch 0 is the clock
                return this->Waveform(clockOf(sig->branch(0), ev), std::vector<V>(c.begin() + 1, c.end()));

            // The three range widgets keep their four range signals in a NESTED list, so
            // the node has two branches while the operation takes five arguments. This is
            // what the evaluator is for.
            case sigs::SignalOpcode::HSlider:
                isSigHSlider(sig, label, cur, lo, hi, step);
                return this->HSlider(c[0], ev.eval(cur), ev.eval(lo), ev.eval(hi),
                                     ev.eval(step));
            case sigs::SignalOpcode::VSlider:
                isSigVSlider(sig, label, cur, lo, hi, step);
                return this->VSlider(c[0], ev.eval(cur), ev.eval(lo), ev.eval(hi),
                                     ev.eval(step));
            case sigs::SignalOpcode::NumEntry:
                isSigNumEntry(sig, label, cur, lo, hi, step);
                return this->NumEntry(c[0], ev.eval(cur), ev.eval(lo), ev.eval(hi),
                                      ev.eval(step));

            case sigs::SignalOpcode::HBargraph:
                return this->HBargraph(c[0], c[1], c[2], c[3]);
            case sigs::SignalOpcode::VBargraph:
                return this->VBargraph(c[0], c[1], c[2], c[3]);
            case sigs::SignalOpcode::Attach: return this->Attach(c[0], c[1]);
            case sigs::SignalOpcode::Enable: return this->Enable(c[0], c[1]);
            case sigs::SignalOpcode::Control: return this->Control(c[0], c[1]);
            case sigs::SignalOpcode::Soundfile: return this->SoundFile(c[0]);
            case sigs::SignalOpcode::SoundfileLength:
                return this->SoundFileLength(c[0], c[1]);
            case sigs::SignalOpcode::SoundfileRate: return this->SoundFileRate(c[0], c[1]);
            case sigs::SignalOpcode::SoundfileBuffer:
                return this->SoundFileBuffer(c[0], c[1], c[2], c[3]);

            case sigs::SignalOpcode::Register:
                isSigRegister(sig, &i, x);
                return this->Register(i, c[1]);

            // FIR[X, c0..cN] = c0*X + c1*X@1 + ... : expressed through the
            // existing operations, so EVERY interpretation (nature,
            // intervals, all five attributes) gets the rule for free. The
            // interval this yields is the L1 bound (sum |ci|*|X|) -- the
            // sound worst-case for arbitrary bounded inputs ; the tighter
            // frequency-domain gain (max |H|) is a later refinement.
            // the kernels, operations of FaustAlgebra : FIR[x, c0, c1, ...] is
            // Fir(x, [c0, c1, ...]) ; IIR[nil, x, C0 = 0, C1, ..., Cn] is
            // Iir(x, [C1, ..., Cn]), its branch 0 a placeholder for the recursive
            // reference and C0 the null coefficient of y itself
            // branch 0 of a kernel is its clock, as for a delay
            case sigs::SignalOpcode::Fir: {
                std::vector<V> coefs(c.begin() + 2, c.end());
                return this->Fir(clockOf(sig->branch(0), ev), c[1], coefs);
            }
            case sigs::SignalOpcode::Iir: {
                std::vector<V> coefs(c.begin() + 2, c.end());
                return this->Iir(clockOf(sig->branch(0), ev), c[1], coefs);
            }

            // temp(x) = x : a staging barrier for the emitter, transparent
            // to every interpretation (types, intervals, attributes)
            case sigs::SignalOpcode::Temp:
                return c[0];
            case sigs::SignalOpcode::Sum: return this->Sum(c);

            // the compound operations of FaustAlgebra
            case sigs::SignalOpcode::Frac: return this->Frac(c[0]);
            case sigs::SignalOpcode::Cfrac: return this->Cfrac(c[0]);
            case sigs::SignalOpcode::Mix: return this->Mix(c[0], c[1], c[2]);
            case sigs::SignalOpcode::Tpt: return this->Tpt(c[0]);
            case sigs::SignalOpcode::Neg: return this->Neg(c[0]);
            case sigs::SignalOpcode::Prod: return this->Prod(c);
            case sigs::SignalOpcode::Phase: return this->Phase(c[0], c[1]);
            case sigs::SignalOpcode::Irm:
                return this->Irm(clockOf(sig->branch(0), ev), c[1], c[2]);
            case sigs::SignalOpcode::Bpf: {
                const size_t   n = (c.size() - 2) / 2;
                std::vector<V> t(c.begin() + 1, c.begin() + 1 + n), r(c.begin() + 1 + n, c.end());
                return this->Bpf(c[0], t, r);
            }

            case sigs::SignalOpcode::Up:  // branch 0 is the clock
                return this->Up(clockOf(sig->branch(0), ev), c[1]);
            case sigs::SignalOpcode::Unbraid:  // the clock, the phase, the input, j and k
                return this->Unbraid(clockOf(sig->branch(0), ev), c[1], c[2], tree2int(sig->branch(3)),
                                     tree2int(sig->branch(4)));
            case sigs::SignalOpcode::Braid: {  // the clock, the phase, the results of a frame
                std::vector<V> ys(c.begin() + 2, c.end());
                return this->Braid(clockOf(sig->branch(0), ev), c[1], ys);
            }
            case sigs::SignalOpcode::SpecBin:  // the clock, the time, the input, n, r, d and b
                return this->SpecBin(clockOf(sig->branch(0), ev), c[1], c[2], tree2int(sig->branch(3)),
                                     tree2int(sig->branch(4)), tree2int(sig->branch(5)), tree2int(sig->branch(6)));
            case sigs::SignalOpcode::SpecOut: {  // the clock, the time, n, r, d, the bins of a frame
                std::vector<V> ys(c.begin() + 5, c.end());
                return this->SpecOut(clockOf(sig->branch(0), ev), c[1], tree2int(sig->branch(2)),
                                     tree2int(sig->branch(3)), tree2int(sig->branch(4)), ys);
            }
            case sigs::SignalOpcode::Convolve:  // the clock, the path, c, n, m, the input, the ratio
                return this->Convolve(clockOf(sig->branch(0), ev), c[1], tree2int(sig->branch(2)),
                                      tree2int(sig->branch(3)), tree2int(sig->branch(4)),
                                      tree2double(sig->branch(6)), c[5]);
            case sigs::SignalOpcode::SpecHold:  // the clock, the time, the control, n, r, d
                return this->SpecHold(clockOf(sig->branch(0), ev), c[1], c[2], tree2int(sig->branch(3)),
                                      tree2int(sig->branch(4)), tree2int(sig->branch(5)));

            case sigs::SignalOpcode::OneOf: {  // the selector, then the clock and the result of each circuit
                std::vector<Clock<V>> clks;
                std::vector<V>        ys;
                for (int k = 1; k < sig->arity(); k += 2) {
                    clks.push_back(clockOf(sig->branch(k), ev));
                    ys.push_back(c[k + 1]);
                }
                return this->OneOf(c[0], clks, ys);
            }

            case sigs::SignalOpcode::Count: break;  // not a constructor
        }
        return unreachable("combine (signal opcode out of range)");
    }

    // Everything left is STRUCTURE rather than signal: list spines (cons/nil), labels,
    // identifiers, foreign-function signatures. Lists never cross the algebra boundary
    // -- constructors whose arguments are list-packed unpack them
    // through the evaluator and hand the algebra a std::vector. The walk still reaches
    // these nodes, so they take the domain's inert default value, never consumed.
    return V{};
}
