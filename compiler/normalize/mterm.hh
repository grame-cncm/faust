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

#ifndef __MTERM__
#define __MTERM__

#include <stdio.h>
#include <list>
#include <map>

#include "exception.hh"
#include "garbageable.hh"
#include "normalize.hh"
#include "global.hh"
#include "signals.hh"
#include "sigprint.hh"
#include "simplify.hh"
#include "tlib.hh"

/**
 * Implements a multiplicative term, a term of type
 * k*x^n*y^m*... and its arithmetic.
 */

/**
 * The normal-form term order : the SERIAL order (treeorder), i.e. the creation
 * order of the nodes -- the same on every build, the constructors being sequenced.
 * Orthogonal to -eta : if the eta loop never converges the iteration budget stops it.
 */
struct NormalFormTreeLess {
    bool operator()(Tree a, Tree b) const { return treeorder()(a, b); }
};

class mterm : public virtual Garbageable {
    Tree                fCoef;     ///< constant part of the term (usually 1 or -1)
    double              fLo = 0.0;  ///< the error of a real fCoef : the coefficient is fCoef + fLo
    // Canonical order : the normalized product must emit its factors in an order
    // derived from VALUES, never from node serials (construction history).
    std::map<Tree, int, NormalFormTreeLess> fFactors;  ///< non constant terms and their power

   public:
    mterm();                ///< create a 0 mterm
    mterm(int k);           ///< create a simple integer mterm
    mterm(double k);        ///< create a simple float mterm
    mterm(Tree t);          ///< create a mterm from a multiplicative exp
    mterm(const mterm& m);  ///< create a copy of a mterm

    void cleanup();           ///< remove used factors
    bool isNotZero() const;   ///< true if mterm doesn't represent number 0
    bool isNegative() const;  ///< true if mterm has a negative coefficient
    bool isScaledFactor(Tree& coef,
                        Tree& factor) const;  ///< true for coef*factor, one factor of power 1
    Tree coefficient() const { return fCoef; }  ///< the constant part of the term
    double coefLo() const { return fLo; }        ///< the error of a real coefficient : it is fCoef + fLo
    mterm coefficientTerm() const;               ///< the coefficient of this term alone, without its factors
    std::vector<Tree> unitFactors() const;       ///< the factors of power 1
    bool tptFactors(Tree& g, Tree& d) const;     ///< g and d = g + 1, d of negative power
    /// c * x@k, a tap of a FIR : its source, its delay, its coefficient, and the clock of
    /// its delay (nullptr for a tap at delay 0, which has no delay)
    bool tapOf(Tree& clock, Tree& source, int& delay, mterm& coef) const;
    mterm withoutFactorsOf(const mterm& q) const;  ///< this without the factors present in q
    mterm symbols() const;  ///< the factors of this, coefficient 1 : no arithmetic on the coefficient
    const std::map<Tree, int, NormalFormTreeLess>& factors() const { return fFactors; }  ///< factors and powers

    const mterm& operator=(const mterm& m);  ///< replace the content with a copy of m

    const mterm& operator*=(Tree m);  ///< multiply in place by a multiplicative exp
    const mterm& operator/=(Tree m);  ///< divide in place by a multiplicative exp

    const mterm& operator+=(const mterm& m);  ///< add in place an mterm of same signature
    const mterm& operator-=(const mterm& m);  ///< add in place an mterm of same signature

    const mterm& operator*=(const mterm& m);  ///< multiply in place by a mterm
    const mterm& operator/=(const mterm& m);  ///< divide in place by a mterm

    mterm         operator*(const mterm& m) const;  ///< mterms multiplication
    mterm         operator/(const mterm& m) const;  ///< mterms division
    std::ostream& print(std::ostream& dst) const;   ///< print a mterm k*x1**n1*x2**n2...

    int  complexity() const;  ///< return an evaluation of the complexity
    Tree writtenCoef() const;  ///< the coefficient as written into the program, rounded once
    Tree normalizedTree(bool sign = false,
                        bool neg  = false) const;  ///< return the normalized tree of the mterm
    Tree signatureTree() const;                   ///< return a signature (a normalized tree)

    bool         hasDivisor(const mterm& n) const;  ///< return true if this can be divided by n
    bool         hasDivisorUpToReciprocals(const mterm& n) const;  ///< divisible by the factors of n with a positive power
    friend mterm gcd(const mterm& m1, const mterm& m2);  /// greatest common divisor of two mterms
};

inline std::ostream& operator<<(std::ostream& s, const mterm& m)
{
    return m.print(s);
}

#endif
