/* Copyright 2023-2026 Yann Orlarey
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef FAUSTALGEBRA_HH
#define FAUSTALGEBRA_HH

#include <cmath>
#include <vector>

#include "Clock.hh"
#include "FaustCoreAlgebra.hh"

//=====================================================================================================================
// A Faust Algebra is a class grouping the set of primitive operations available
// on Faust signals in the normal form. Derived algebras specify the carrier type T and
// implement each primitive operation for that type. Examples include interval, type
// inference, expression tree and compiler algebras.
//=====================================================================================================================

template <typename T>
class FaustAlgebra : public FaustCoreAlgebra<T>
{
   public:
    //--------------------------------------------------------------------------------
    // The operations of the normal form beyond the common base (FaustCoreAlgebra.hh) :
    // the arithmetic, generic in nature, and the operations whose code the certification
    // decides, here without their decision. The computation form (ComputeAlgebra.hh)
    // has its own.
    //--------------------------------------------------------------------------------

    // Numerical Operations
    virtual T Abs(const T& x) const = 0;
    virtual T Add(const T& x, const T& y) const = 0;
    virtual T Sub(const T& x, const T& y) const = 0;
    virtual T Mul(const T& x, const T& y) const = 0;
    virtual T Div(const T& x, const T& y) const = 0;
    virtual T Inv(const T& x) const = 0;
    virtual T Neg(const T& x) const = 0;
    virtual T Mod(const T& x, const T& y) const = 0;
    virtual T Ceil(const T& x) const = 0;
    virtual T Floor(const T& x) const = 0;
    virtual T Lsh(const T& x, const T& y) const = 0;
    // Signed and logical right shifts have different semantics for negative
    // operands and therefore cannot share one algebra operation.
    virtual T ARsh(const T& x, const T& y) const = 0;
    virtual T LRsh(const T& x, const T& y) const = 0;

    // Compound operations (see FaustCoreAlgebra.hh)
    virtual T Frac(const T& x) const                        = 0;  // x - floor(x)
    virtual T Mix(const T& c, const T& a, const T& b) const = 0;  // (1 - c) * a + c * b
    virtual T Phase(const T& x, const T& p) const           = 0;  // (x % p) / p

    // The kernels of the signal language : an n-ary sum and product, a finite impulse
    // response filter, the infinite recursive mix (Iir and Bpf are in the common base).
    // A sum and a product associate from left to right : the order of their operands is
    // their association, for an analysis as for the code. No default, as above.
    //   Sum(t)    = ((t[0] + t[1]) + ...) + t[n]
    //   Prod(f)   = ((f[0] * f[1]) * ...) * f[n]
    //   Fir(x, c) = sum_k c[k] * x(n - k)
    //   Irm(x, c) = y, where y(n) = mix(c(n), x(n), y(n - 1)) and y(n < 0) = 0, the
    //               infinite recursive mix : a smoother of x whose pole is c
    virtual T Sum(const std::vector<T>& terms) const             = 0;
    virtual T Prod(const std::vector<T>& factors) const          = 0;
    // A kernel that reads the past of a signal carries its clock, as a delay does.
    virtual T Fir(const Clock<T>& clk, const T& x, const std::vector<T>& coefs) const = 0;
    virtual T Irm(const Clock<T>& clk, const T& x, const T& c) const                  = 0;

    // Delays. An operation that counts time carries its clock : the clock on which its
    // instants are counted, that does not follow from its operands (a constant delayed in a
    // region is on the clock of the region, not on the root clock of the constant).
    //   Mem(clk, x)      = x(n - 1), n an instant of clk
    //   Delay(clk, x, y) = x(n - y(n))
    virtual T Mem(const Clock<T>& clk, const T& x) const               = 0;
    virtual T Delay(const Clock<T>& clk, const T& x, const T& y) const = 0;
    // The entry of an interleaved circuit : clk is the clock of the frames, of k instants of its
    // parent, x a signal of that parent, and the signal is worth, at each instant of clk, the
    // sample number j of the frame that ends there : x delayed by k-1-j instants of the
    // parent, seen from clk. phase is the signal of the parent that numbers the instants of
    // a frame. Its meaning is the one of its definition, a delay of x on the parent : an
    // algebra that builds terms overrides it.
    virtual T Unbraid(const Clock<T>& clk, const T& phase, const T& x, int j, int k) const
    {
        (void)phase;
        (void)j;
        (void)k;
        return Mem(clk.parent(), x);
    }

    // The windows of a spectral processing of n points and r frames in flight : none for r = 1 ;
    // for r >= 2, the square root of the periodic Hann window, times sqrt(2 / r), for the analysis
    // and the synthesis, so that the products of the two windows shifted by n/r add up to 1.
    static double spectralWindow(int n, int r, int i)
    {
        if (r == 1) {
            return 1.0;
        }
        const double pi = 3.14159265358979323846;
        return std::sqrt(0.5 - 0.5 * std::cos(2.0 * pi * double(i) / double(n))) * std::sqrt(2.0 / double(r));
    }
    // The margin of the bounds of a transform for its roundings : the error of a real FFT of n
    // points, n <= 2^20, is below (log2(n) + 2) 2^-24 of the sum of the absolute values of its
    // terms in float, 2^-16 being above it
    static double spectralMargin() { return 1.0 + 1.0 / 65536.0; }
    // The sum of the analysis window, a bound of a part of a bin for an input bounded by 1 :
    // n for r = 1 ; sqrt(2/r) sum sin(pi i / n) = sqrt(2/r) cot(pi / (2n)) otherwise
    static double spectralBinBound(int n, int r)
    {
        if (r == 1) {
            return double(n) * spectralMargin();
        }
        const double pi = 3.14159265358979323846;
        return std::sqrt(2.0 / double(r)) / std::tan(pi / (2.0 * double(n))) * spectralMargin();
    }

    // The entry of a spectral processing : the part b of a bin of the frame of x, a weighted sum of
    // the n last samples of x. Its meaning for an analysis : a value of the past of x on the
    // parent, of either sign, times the sum of the analysis window. An algebra that builds terms
    // overrides it.
    virtual T SpecBin(const Clock<T>& clk, const T& time, const T& x, int n, int r, int d, int b) const
    {
        (void)d;
        (void)b;
        const T m    = this->Mem(clk.parent(), x);
        const T a    = this->Mul(this->FloatNum(spectralBinBound(n, r)), this->Abs(m));
        const T sel  = this->Gt(time, this->IntNum(0));
        const T na   = this->Neg(a);
        return this->Select2(sel, a, na);
    }

    // The exit of a spectral processing : the sum of the r frames in flight, each the inverse
    // transform of its bins ys, windowed. Its meaning for an analysis : the exit of a bound of the
    // inverse transform, (|Y0| + 2 sum |Yk| + |Yn/2|) / n, times r and the largest value of the
    // synthesis window, of either sign. An algebra that builds terms overrides it.
    virtual T SpecOut(const Clock<T>& clk, const T& time, int n, int r, int d, const std::vector<T>& ys) const
    {
        (void)d;
        const double   w = double(r) * spectralWindow(n, r, n / 2) / double(n) * spectralMargin();
        std::vector<T> terms;
        terms.reserve(ys.size());
        for (int b = 0; b < int(ys.size()); b++) {
            const int k = b / 2;
            if ((k == 0 || k == n / 2) && (b & 1)) {
                continue;  // the imaginary parts of the bins 0 and n/2 are ignored
            }
            const double f = (k == 0 || k == n / 2) ? w : 2.0 * w;
            terms.push_back(this->Mul(this->FloatNum(f), this->Abs(ys[b])));
        }
        const T bound = this->Sum(terms);
        const T u     = this->Up(clk, bound);
        const T sel   = this->Gt(time, this->IntNum(0));
        const T nu    = this->Neg(u);
        return this->Select2(sel, u, nu);
    }

    // A control read by a spectral processing : the value of x at the end of the last frame,
    // held until the end of the next one. Its meaning for an analysis : a past value of x on the
    // parent, x itself before the first frame (P never reads it there). An algebra that builds
    // terms overrides it.
    // A partitioned convolution, channel c of a response of m samples chosen through the user
    // interface element at path, on the instants of clk. Its meaning for an analysis : a real signal
    // of the rate of the samples, without a bound, as an input is : the response is not known at
    // compilation. An algebra that builds terms overrides it.
    virtual T Convolve(const Clock<T>& clk, const T& path, int c, int n, int m, double ratio, const T& x) const
    {
        (void)clk;
        (void)path;
        (void)c;
        (void)n;
        (void)m;
        (void)ratio;
        (void)x;
        return this->Input(this->IntNum(0));
    }

    virtual T SpecHold(const Clock<T>& clk, const T& time, const T& x, int n, int r, int d) const
    {
        (void)time;
        (void)n;
        (void)r;
        (void)d;
        return this->Prefix(clk.parent(), x, x);
    }

   protected:
    //--------------------------------------------------------------------------------
    // Copy and move operations are protected: derived algebras keep theirs, but
    // copying through a FaustAlgebra& (which would slice) is not allowed.
    //--------------------------------------------------------------------------------
    FaustAlgebra()                                   = default;
    FaustAlgebra(const FaustAlgebra&)                = default;
    FaustAlgebra& operator=(const FaustAlgebra&)     = default;
    FaustAlgebra(FaustAlgebra&&) noexcept            = default;
    FaustAlgebra& operator=(FaustAlgebra&&) noexcept = default;
};

#endif