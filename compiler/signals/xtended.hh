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

#ifndef __XTENDED__
#define __XTENDED__

#include <cfloat>
#include <cmath>
#include <string>
#include <vector>

#include "garbageable.hh"
#include "sigtype.hh"
#include "tlib.hh"

/*
 Base class for math primitives, signal-level interface: identity (symbol,
 box), arity, type and order inference, symbolic computation. The code
 generation layer of these primitives lives in the compiler, in the derived
 class xtendedCodegen (extended/xtendedCodegen.hh).
 - most of them have same args and result type, except 'pow' which can have different value and
 exponent types
 - max/min, abs/fabs have polymorphic kInt/kReal versions
 - some of them have optimized versions for specific arguments (like 'pow') or with gMathApprox
 (experimental)
 */

class xtended : public virtual Garbageable {
   private:
    Sym fSymbol;  ///< the symbol the xtended is attached to

   public:
    xtended(const char* name) : fSymbol(::symbol(name)) { setUserData(fSymbol, (void*)this); }
    virtual ~xtended() {}

    Sym         symbol() { return fSymbol; }
    const char* name() { return ::name(fSymbol); }
    std::string sname() { return std::string(::name(fSymbol)); }

    // Create the box
    Tree box()
    {
        Tree b = tree(fSymbol);
        TLIB_ASSERT(getUserData(b) != nullptr);
        return b;
    }

    // virtual method to be implemented by subclasses
    virtual unsigned int arity() = 0;

    virtual Tree   computeSigOutput(const std::vector<Tree>& args) = 0;
    virtual bool   needCache()                                     = 0;

    virtual double compute(const std::vector<Node>& args) { return -1.; };

    virtual bool isSpecialInfix()
    {
        return false;
    }  ///< generally false, but true for binary op # such that #(x) == _#x
};

// The angles k*pi/m whose sine, cosine or tangent is exact (0, +-1/2, +-1), recognized when a
// constant is folded. A constant written from ma.PI or M_PI by a few correctly rounded operations
// (2*ma.PI*k/n...) lies within a few ulps of k*pi/m : the test is relative to x, so an angle that
// is only small (0.000005) is never taken for 0. Returns k when x is such an angle ; false for 0
// (the function of 0 is exact already), for a non finite x, and for a multiple too large for its
// k to be known.
inline bool isMultipleOfPiOver(double x, int m, long long& k)
{
    if (x == 0 || !std::isfinite(x)) {
        return false;
    }
    double q = x / M_PI * m;
    if (std::fabs(q) > 0x1p40) {
        return false;
    }
    double r = std::nearbyint(q);
    if (r == 0 || std::fabs(q - r) > 8 * DBL_EPSILON * std::fabs(q)) {
        return false;
    }
    k = (long long)r;
    return true;
}

// k modulo n, in [0, n)
inline int positiveModulo(long long k, int n)
{
    return int(((k % n) + n) % n);
}

// The exact sine of x when x is a multiple of pi/6 whose sine is representable. A zero is +0.
inline bool exactSin(double x, double& v)
{
    long long k;
    if (!isMultipleOfPiOver(x, 6, k)) {
        return false;
    }
    switch (positiveModulo(k, 12)) {
        case 0:
        case 6:
            v = 0.0;
            return true;
        case 1:
        case 5:
            v = 0.5;
            return true;
        case 3:
            v = 1.0;
            return true;
        case 7:
        case 11:
            v = -0.5;
            return true;
        case 9:
            v = -1.0;
            return true;
        default:  // +-sqrt(3)/2 is not representable
            return false;
    }
}

// The exact cosine of x when x is a multiple of pi/6 whose cosine is representable. A zero is +0.
inline bool exactCos(double x, double& v)
{
    long long k;
    if (!isMultipleOfPiOver(x, 6, k)) {
        return false;
    }
    switch (positiveModulo(k, 12)) {
        case 0:
            v = 1.0;
            return true;
        case 2:
        case 10:
            v = 0.5;
            return true;
        case 3:
        case 9:
            v = 0.0;
            return true;
        case 4:
        case 8:
            v = -0.5;
            return true;
        case 6:
            v = -1.0;
            return true;
        default:  // +-sqrt(3)/2 is not representable
            return false;
    }
}

// The exact tangent of x when x is a multiple of pi/4 other than a pole. A zero is +0.
inline bool exactTan(double x, double& v)
{
    long long k;
    if (!isMultipleOfPiOver(x, 4, k)) {
        return false;
    }
    switch (positiveModulo(k, 4)) {
        case 0:
            v = 0.0;
            return true;
        case 1:
            v = 1.0;
            return true;
        case 3:
            v = -1.0;
            return true;
        default:  // a pole, pi/2 + k*pi : left to the library function
            return false;
    }
}

#endif
