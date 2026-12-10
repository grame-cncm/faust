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

#ifndef __ATERM__
#define __ATERM__

#include <stdio.h>
#include <list>
#include <map>

#include "exception.hh"
#include "garbageable.hh"
#include "mterm.hh"
#include "normalize.hh"
#include "signals.hh"
#include "sigprint.hh"
#include "simplify.hh"
#include "tlib.hh"

/**
 * Implements a additive term, a set of mterms added together
 * m1 + m2 + m3 + ...
 */

class aterm : public virtual Garbageable {
    // Canonical order : the normalized sum must emit its terms in an order derived
    // from VALUES, never from node serials (construction history).
    std::map<Tree, mterm, NormalFormTreeLess> fSig2MTerms;  ///< signatures to mterms
    // The exact roots r of the affine sums a*m + b distributed into this sum, by the signature
    // of their monomial m : the root decided on the coefficients of the sum before the
    // distribution, which the rounded products no longer give exactly
    // (LA-RACINE-DES-SOMMES-AFFINES). Read only by lookup : their order makes no output.
    std::map<Tree, double, NormalFormTreeLess> fRoots;

    void forgetRoots(const mterm& m);                                  ///< m changes the sum : the roots it may change
    bool affineTerms(const mterm*& a, const mterm*& b, Tree& msig) const;  ///< a*m + b, b possibly absent
    bool exactRoot(Tree& msig, double& r) const;                       ///< the root of an affine sum, exactly
    Tree rootWriting() const;                                          ///< a*(m - r) when the root r is exact

   public:
    aterm();        ///< create an empty aterm (equivalent to 0)
    aterm(Tree t);  ///< create a aterm from an additive exp
    // aterm (const aterm& a);						///< create a copy of an aterm

    const aterm& operator+=(Tree t);  ///< add in place an additive expression tree
    const aterm& operator-=(Tree t);  ///< add in place an additive expression tree

    const aterm& operator+=(const mterm& m);  ///< add in place an mterm
    const aterm& operator-=(const mterm& m);  ///< add in place an mterm
    Tree         normalizedTree() const;  ///< return the corresponding normalized expression tree
    bool         comparisonThreshold(Tree c, Tree& m, Tree& t, bool& negative) const;  ///< a*m + b op c as m op' t

    std::ostream& print(std::ostream& dst) const;  ///< print a aterm m1 + m2 + m3 +...
    mterm         greatestDivisor() const;    ///< return the greatest divisor of any two mterms
    void          expandCancellations();      ///< (f+4c)^2 - 16c^2 -> f^2 + 8fc
    void          extractRemainders();        ///< k*S - k*floor(S) -> k*frac(S), same for cfrac
    void          extractSelects();           ///< A*[c] + B*[not c] -> select2(c, B, A)
    void          extractLerps();             ///< A + g*(B - A) -> mix(g, A, B)
    void          extractMixSteps();          ///< mix(c, A, B) + k*c*(B - A) -> mix((1+k)*c, A, B)
    void          extractMixes();             ///< k*(1-c)*A + k*c*B -> k*mix(c, A, B)
    void          extractSymmetricMixes();    ///< k*x + k*y - k*x*y -> k*mix(x, y, 1)
    void          extractTpts();              ///< g*(g+1)^-1 -> tpt(g) in every term
    aterm         factorize(const mterm& d);  ///< reorganize the aterm by factorizing d
};

inline std::ostream& operator<<(std::ostream& s, const aterm& a)
{
    return a.print(s);
}

Tree simplifyingAdd(Tree t1, Tree t2);


#endif
