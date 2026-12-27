/* Copyright 2020-2026 Yann Orlarey, Agathe Herrou, Stéphane Letz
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
#pragma once

#include <initializer_list>

#include <algorithm>
#include <cmath>

#include "interval_def.hh"
#include "directed_rounding.hh"

/**
 * Affine-in-time intervals: x(t) ∈ [a0 + a1·t, b0 + b1·t] for t ∈ [0, T].
 *
 * An ordinary interval is the case a1 = b1 = 0 (a horizontal corridor); an accumulator
 * is a corridor whose ceiling climbs at its rate. The type is the smallest useful
 * fragment of the polyhedral domain (Cousot–Halbwachs 1978) — a trapezoid in the
 * (t, value) plane, four doubles, every operation O(1), fixpoints in closed form.
 *
 * The ordinary interval domain lives inside this one twice over: as the rate-0
 * subdomain (fromItv / toItv), and as the semantic oracle of the nonlinear operations,
 * which collapse their operands to the hull over [0, T] and delegate to
 * interval_algebra (see affine_ops.hh).
 *
 * Numeric emptiness follows the interval convention: NaN intercepts. A separate
 * invalidity flag survives empty results and participates in fixpoint ordering.
 */

namespace itv {

struct AffItv {
    // Numeric coefficients and nature are independent of execution validity.
    double a0 = NAN, a1 = 0;  ///< lo(t) = a0 + a1·t
    double b0 = NAN, b1 = 0;  ///< hi(t) = b0 + b1·t
    int    lsb = 0;           ///< precision, as in itv::interval
    bool   mayBeInvalid = false;  ///< a possible NaN or undefined operation
    bool   mayOverflow  = false;  ///< the int32 operation may wrap (interval::mayOverflow)
    // A bound that keeps moving past the horizon although its rate is 0 : the corridor of
    // a nonlinear operation whose operands move, reduced to its hull over [0, T].
    bool   loDrifts = false;  ///< the lower bound may go on decreasing past T
    bool   hiDrifts = false;  ///< the upper bound may go on increasing past T

    // Public API: monotonically add invalidity without changing the corridor.
    AffItv withInvalid(bool possible = true) const
    {
        AffItv result = *this;
        result.mayBeInvalid = mayBeInvalid || possible;
        return result;
    }
    // Public API: monotonically add a possible overflow. An int32 value that may wrap may
    // hold any int32 value once it has wrapped : both its bounds move past the horizon.
    AffItv withOverflow(bool possible = true) const
    {
        AffItv result = *this;
        result.mayOverflow = mayOverflow || possible;
        return result.wrapDrift();
    }
    // Public API: an int32 value that may wrap drifts on both sides.
    AffItv wrapDrift() const
    {
        AffItv result = *this;
        if (result.lsb >= 0 && result.mayOverflow) result.loDrifts = result.hiDrifts = true;
        return result;
    }

    bool   isEmpty() const { return std::isnan(a0) || std::isnan(b0); }
    bool   isConst() const { return a1 == 0 && b1 == 0; }
    // A corridor that does not move bounds its values for all time ; a moving one only up
    // to the horizon.
    bool   moving() const { return a1 != 0 || b1 != 0 || loDrifts || hiDrifts; }
    // Public API: enclose evaluation of the lower/upper affine line. In float/double
    // mode both product and sum round outward; t=0 avoids an inf*0 corner.
    // A line that reaches 0 at t (a0 + a1 t = 0, an exact cancellation) bounds a value the
    // program may compute as either zero, -(t - T) = -0 at t = T : a lower bound 0 is -0, an
    // upper bound 0 is +0.
    double lo(double t) const
    {
        if (a1 == 0 || t == 0) return a0;
        if (!detail::usesNativeBounds()) {
            const double r = a0 + a1 * t;
            return (r == 0) ? -0.0 : r;
        }
        const double result = detail::directedBinary(detail::BinaryOp::Add, a0,
            detail::directedBinary(detail::BinaryOp::Mul, a1, t, detail::Direction::Down),
            detail::Direction::Down);
        // An indeterminate extended-real expression must not remove other
        // numeric states from a corridor used as an analysis bound.
        if (result == 0) return -0.0;
        return std::isnan(result) ? -HUGE_VAL : result;
    }
    double hi(double t) const
    {
        if (b1 == 0 || t == 0) return b0;
        if (!detail::usesNativeBounds()) {
            const double r = b0 + b1 * t;
            return (r == 0) ? 0.0 : r;
        }
        const double result = detail::directedBinary(detail::BinaryOp::Add, b0,
            detail::directedBinary(detail::BinaryOp::Mul, b1, t, detail::Direction::Up),
            detail::Direction::Up);
        if (result == 0) return 0.0;
        return std::isnan(result) ? HUGE_VAL : result;
    }
};

/// A bound of the rounding error of one double operation of the program whose result is at
/// most m in magnitude : a power of two at least half an ulp of m (2^(e-53) for m < 2^e),
/// plus the smallest subnormal. A power of two does not move when m moves by little, so
/// that the corridor of a recursion that carries it can be stationary.
inline double roundingQuantum(double m)
{
    if (!std::isfinite(m)) return HUGE_VAL;
    int e = 0;
    std::frexp(m, &e);  // m < 2^e
    return std::ldexp(1.0, std::max(e - 53, -1074)) + std::ldexp(1.0, -1074);
}

/// The largest magnitude that x reaches over [0, T]
inline double magnitude(const AffItv& x, double T)
{
    return std::max({std::abs(x.lo(0)), std::abs(x.lo(T)), std::abs(x.hi(0)), std::abs(x.hi(T))});
}

/// x, its bounds drifting as well where those of y drift (a join, a widening)
inline AffItv adrift(AffItv x, const AffItv& y)
{
    x.loDrifts = x.loDrifts || y.loDrifts;
    x.hiDrifts = x.hiDrifts || y.hiDrifts;
    return x;
}

/// x with its bounds exchanged for the drifts : the bound of -x or of z - x that x's
/// upper bound makes is a lower one
inline AffItv flipped(AffItv x)
{
    std::swap(x.loDrifts, x.hiDrifts);
    return x;
}

/// Bottom: no values yet. Neutral in every join.
inline AffItv aempty()
{
    return {};
}

/// Public API: lift an ordinary interval to a horizontal corridor, preserving
/// numeric emptiness, nature and possible invalid execution.
inline AffItv fromItv(const interval& i)
{
    // Empty numeric bounds can still carry invalid execution and its nature. An interval built
    // outside the algebra enters the corridors flushed (a subnormal bound may be zero, FTZ/DAZ).
    const interval x = flushedToZero(i);
    return AffItv{x.lo(), 0, x.hi(), 0, x.lsb(), x.mayBeInvalid(), x.mayOverflow()}.wrapDrift();
}

/// Collapse to the ordinary interval hull over [0, T] — THE bridge from affine claims
/// to interval facts. An INTEGER chain's claim is only valid while its value fits
/// int32: past that date the real counter has wrapped and the form no longer bounds
/// it, so the collapse caps to the int32 range (constant forms included: an integer
/// interval beyond int32 describes no real int32 value). A float chain stays bounded
/// past absorption — the value freezes, the form keeps over-approximating it.
inline interval toItv(const AffItv& x, double T)
{
    if (x.isEmpty()) return empty(x.lsb).withInvalid(x.mayBeInvalid).withOverflow(x.mayOverflow);
    const double lo = minTotal(x.lo(0), x.lo(T));
    const double hi = maxTotal(x.hi(0), x.hi(T));
    if (x.lsb >= 0 && (hi > 2147483647.0 || lo < -2147483648.0)) {
        return interval(-2147483648.0, 2147483647.0, x.lsb, x.mayBeInvalid)
            .withOverflow(x.mayOverflow);
    }
    return interval(lo, hi, x.lsb, x.mayBeInvalid).withOverflow(x.mayOverflow);
}

/// The values of x for all time : its hull over [0, T], each moving bound pushed to the
/// limit of its nature (the int32 range for an integer, infinity for a float). An integer
/// does not leave the int32 range without an operation that may wrap, flagged on its own.
inline interval forever(const AffItv& x, double T)
{
    const interval h = toItv(x, T);
    if (h.isEmpty() || !x.moving()) return h;
    const bool   integer = x.lsb >= 0;
    const double lo      = (x.a1 != 0 || x.loDrifts) ? (integer ? -2147483648.0 : -HUGE_VAL) : h.lo();
    const double hi      = (x.b1 != 0 || x.hiDrifts) ? (integer ? 2147483647.0 : HUGE_VAL) : h.hi();
    return interval(lo, hi, h.lsb(), h.mayBeInvalid()).withOverflow(h.mayOverflow());
}

/// The hull of x over [0, T] with the motion of its bounds : a bound moves where the value
/// of x for all time goes beyond it (a rate, a drift, a possible wrap of an integer).
/// An operation of interval_algebra on a moving interval gives a result whose bound moves
/// where the operation on the values for all time passes it (withMotionFrom) ; reunion and
/// intersection carry the motion bound by bound.
inline interval hullWithMotion(const AffItv& x, double T)
{
    const interval h = toItv(x, T);
    if (h.isEmpty() || !x.moving()) return h;
    const interval all = forever(x, T);
    return h.withMotion(all.lo() < h.lo(), all.hi() > h.hi());
}

/// r for a program that may flush subnormals to zero (see flushedToZero of an interval), m
/// the smallest normal. A value v of the program at a sample time t (an integer of [0, T])
/// lies above the lower line, lo(t) <= v ; flushed, v becomes a zero of its sign, which the
/// line still bounds unless lo(t) lies strictly between 0 and m. A lower line is kept when
/// that cannot happen :
///   - it is at least m at both ends : the values above it are normal, no flush ;
///   - it is at most 0 at both ends : a flushed value is a zero of its sign, above it ;
///   - its two coefficients are integer multiples of m : lo(t) = a0 + a1 t is one too at an
///     integer t, never strictly between 0 and m (every double of magnitude at least 2^52 m
///     is a multiple of m, and so is 0 : the corridors of ordinary values ; 2^52 m is 2^-970
///     in double, 2^-74 in float, where an anti-denormal constant such as 1e-25 rounds to a
///     multiple of 2^-126).
/// Any other lower line rounds its coefficients down to multiples of m : a line below the
/// first, of the third kind. Symmetrically for the upper line. Idempotent : a rounded line is
/// of the third kind.
inline AffItv flushedToZero(AffItv r, double T)
{
    // a bound line of infinite intercept is infinite everywhere : its slope is 0, so that one
    // bound has one writing (+inf + s t and +inf + s' t would never compare)
    if (!r.isEmpty()) {
        if (std::isinf(r.a0)) r.a1 = 0;
        if (std::isinf(r.b0)) r.b1 = 0;
    }
    if (r.isEmpty() || r.lsb >= 0) return r;
    const double m = modelPrecision() == 1 ? 0x1p-126 : 0x1p-1022;
    // the value of a line at T, rounded in the given direction
    auto at = [T](double c0, double c1, detail::Direction d) {
        if (c1 == 0 || T == 0) return c0;
        if (!detail::usesNativeBounds()) return c0 + c1 * T;
        return detail::directedBinary(detail::BinaryOp::Add, c0, detail::directedBinary(detail::BinaryOp::Mul, c1, T, d), d);
    };
    // c / m is exact below 2^52 m, and every double beyond it is a multiple of m
    auto multiple = [m](double c) { return std::abs(c) >= 0x1p52 * m || (c / m) == std::trunc(c / m); };
    if (std::isfinite(r.a0)) {
        const bool normal    = r.a0 >= m && at(r.a0, r.a1, detail::Direction::Down) >= m;
        const bool nonpos    = r.a0 <= 0 && at(r.a0, r.a1, detail::Direction::Up) <= 0;
        const bool multiples = multiple(r.a0) && multiple(r.a1);
        if (!normal && !nonpos && !multiples) {
            if (!multiple(r.a0)) r.a0 = std::floor(r.a0 / m) * m;
            if (!multiple(r.a1)) r.a1 = std::floor(r.a1 / m) * m;
        }
    }
    if (std::isfinite(r.b0)) {
        const bool normal    = r.b0 <= -m && at(r.b0, r.b1, detail::Direction::Up) <= -m;
        const bool nonneg    = r.b0 >= 0 && at(r.b0, r.b1, detail::Direction::Down) >= 0;
        const bool multiples = multiple(r.b0) && multiple(r.b1);
        if (!normal && !nonneg && !multiples) {
            // ceil(-0.5) is -0 : an upper line of -0 holds -0
            if (!multiple(r.b0)) r.b0 = std::ceil(r.b0 / m) * m;
            if (!multiple(r.b1)) r.b1 = std::ceil(r.b1 / m) * m;
        }
    }
    return r;
}

/// Public API: prove x ⊑ y over [0,T], T>=0, by comparing exact affine lines at
/// both endpoints. In float/double mode an upward enclosure of each difference must
/// be nonpositive; comparing two separately rounded values could give a false proof.
/// An invalid execution in x also requires a corresponding alert in y.
inline bool aleq(const AffItv& x, const AffItv& y, double T)
{
    // An unchanged corridor with a new alert is a new abstract state.
    if (x.mayBeInvalid && !y.mayBeInvalid) return false;
    if (x.mayOverflow && !y.mayOverflow) return false;
    if ((x.loDrifts && !y.loDrifts) || (x.hiDrifts && !y.hiDrifts)) return false;
    if (x.isEmpty()) return true;
    if (y.isEmpty()) return false;
    if (detail::usesNativeBounds()) {
        auto leq = [](double a0, double a1, double b0, double b1, double t) {
            if (a0 == b0 && a1 == b1) return true;
            if (std::isinf(a0) && a0 == b0) return true;  // the same infinite bound, whatever the slopes
            double difference = detail::directedBinary(detail::BinaryOp::Sub, a0, b0,
                                                       detail::Direction::Up);
            if (t != 0) {
                const double rate = detail::directedBinary(detail::BinaryOp::Sub, a1, b1,
                                                           detail::Direction::Up);
                difference = detail::directedBinary(detail::BinaryOp::Add, difference,
                    detail::directedBinary(detail::BinaryOp::Mul, rate, t, detail::Direction::Up),
                    detail::Direction::Up);
            }
            return difference <= 0;
        };
        return leq(y.a0, y.a1, x.a0, x.a1, 0) && leq(y.a0, y.a1, x.a0, x.a1, T) &&
               leq(x.b0, x.b1, y.b0, y.b1, 0) && leq(x.b0, x.b1, y.b0, y.b1, T);
    }
    return y.lo(0) <= x.lo(0) && y.lo(T) <= x.lo(T) && x.hi(0) <= y.hi(0) &&
           x.hi(T) <= y.hi(T);
}

/// x ⊑ y over [0, T] only : what happens past the horizon (the drifts, an overflow on the
/// values for all time) set aside. A probe seed claims a bound over [0, T] only : build it
/// with probeSeed, whose bounds drift, so that its image holds what the recursion may do
/// past the horizon.
inline bool aleqWithin(AffItv x, AffItv y, double T)
{
    x.loDrifts = x.hiDrifts = x.mayOverflow = false;
    y.loDrifts = y.hiDrifts = y.mayOverflow = false;
    return aleq(x, y, T);
}

/// A probe seed : the guess s of a recursion's values, checked by aleqWithin over [0, T]
/// only. Its bounds drift : past the horizon the recursion may leave it, and an image
/// computed from a seed that held for all time would claim bounds for all time (10 - y'
/// computed from y' <= 10 gives a lower bound 0 that a value past T breaks).
inline AffItv probeSeed(const interval& s)
{
    AffItv r   = fromItv(s);
    r.loDrifts = true;
    r.hiDrifts = true;
    return r;
}

/// Public API: write a lower chord (upper when upper=true) over [0,T], T>=0.
/// Directed subtraction and division enclose the slope in float/double mode. A zero
/// horizon or nonfinite endpoints use a constant hull in the requested direction.
inline void achord(double v0, double vT, double T, double& c0, double& c1, bool upper = false)
{
    if (!std::isfinite(v0) || !std::isfinite(vT) || v0 == vT || T <= 0 || !std::isfinite(T)) {
        c0 = upper ? maxTotal(v0, vT) : minTotal(v0, vT);  // -0 == +0 : the order of IEEE 754 decides
        c1 = 0;
        return;
    }
    c0 = v0;
    if (detail::usesNativeBounds()) {
        const auto direction = upper ? detail::Direction::Up : detail::Direction::Down;
        c1 = detail::directedBinary(detail::BinaryOp::Div,
            detail::directedBinary(detail::BinaryOp::Sub, vT, v0, direction), T, direction);
    } else {
        c1 = (vT - v0) / T;
    }
}

/// Join (reunion) of two forms: endpoint hulls, chorded back to affine. Sound by
/// convexity — max of affine functions is convex, so its chord lies above it on
/// [0, T] (and min is concave, chord below). Exact when both are constant.
/// the upper bound of x may rise past the horizon, its lower bound fall
inline bool hiRises(const AffItv& x)
{
    return x.b1 > 0 || x.hiDrifts;
}
inline bool loFalls(const AffItv& x)
{
    return x.a1 < 0 || x.loDrifts;
}

/// r, a constant corridor rebuilt from the hulls over [0, T] of values that hold it between
/// them (a mix, a smoothing) : a bound drifts where one of them moves past the horizon
inline AffItv hullDrift(AffItv r, std::initializer_list<AffItv> xs)
{
    for (const AffItv& x : xs) {
        r.loDrifts = r.loDrifts || loFalls(x);
        r.hiDrifts = r.hiDrifts || hiRises(x);
    }
    return r;
}

/// r, rebuilt as the intersection over [0, T] of two sound bounds a and b of one value : a
/// bound moves past the horizon where the bound that sets it moves (both, when they are
/// equal), as in intersection()
inline AffItv meetDrift(AffItv r, const AffItv& a, const AffItv& b, double T)
{
    const double aLo = std::min(a.lo(0), a.lo(T)), bLo = std::min(b.lo(0), b.lo(T));
    const double aHi = std::max(a.hi(0), a.hi(T)), bHi = std::max(b.hi(0), b.hi(T));
    const bool   lo  = aLo > bLo ? loFalls(a) : bLo > aLo ? loFalls(b) : (loFalls(a) && loFalls(b));
    const bool   hi  = aHi < bHi ? hiRises(a) : bHi < aHi ? hiRises(b) : (hiRises(a) && hiRises(b));
    r.loDrifts = r.loDrifts || lo;
    r.hiDrifts = r.hiDrifts || hi;
    return r;
}

/// r, a chord through the bounds of a result at 0 and T, with a bound that does not rise
/// drifting where all, the result on the values of its operands for all time, goes beyond
/// it : the chord bounds [0, T] only (a bound that rises leaves every value past T anyway).
/// The bounds of all are values of the program's precision, rounded outward ; the
/// coefficients of r are doubles (a limit guessed by the widening is any double). They are
/// compared as intervals of the same precision : in float, the rounding of a bound that
/// holds for all time is no motion.
inline AffItv chordDrift(AffItv r, const interval& all, double T)
{
    if (r.isEmpty() || all.isEmpty()) return r;
    const interval h(std::min(r.lo(0), r.lo(T)), std::max(r.hi(0), r.hi(T)), r.lsb);
    if (r.a1 >= 0 && all.lo() < h.lo()) r.loDrifts = true;
    if (r.b1 <= 0 && all.hi() > h.hi()) r.hiDrifts = true;
    return r;
}

inline AffItv ajoin(const AffItv& x, const AffItv& y, double T)
{
    const bool invalid  = x.mayBeInvalid || y.mayBeInvalid;
    const bool overflow = x.mayOverflow || y.mayOverflow;
    if (x.isEmpty()) return adrift(y.withInvalid(invalid).withOverflow(overflow), x);
    if (y.isEmpty()) return adrift(x.withInvalid(invalid).withOverflow(overflow), y);
    // one corridor within the other, over [0, T] (aleq) and for all time (forever), is the
    // join, at the finer precision of the two : the chords, rounded outward, would move its
    // bounds by an ulp at each join of an iteration
    auto larger = [&](AffItv r) {
        r.lsb = std::min(x.lsb, y.lsb);
        return adrift(adrift(r, x), y).withInvalid(invalid).withOverflow(overflow);
    };
    if (aleq(y, x, T) && forever(y, T) <= forever(x, T)) return larger(x);
    if (aleq(x, y, T) && forever(x, T) <= forever(y, T)) return larger(y);
    AffItv r;
    achord(std::min(x.lo(0), y.lo(0)), std::min(x.lo(T), y.lo(T)), T, r.a0, r.a1);
    achord(std::max(x.hi(0), y.hi(0)), std::max(x.hi(T), y.hi(T)), T, r.b0, r.b1, true);
    r.lsb = std::min(x.lsb, y.lsb);
    r.mayBeInvalid = invalid;
    r.mayOverflow  = overflow;
    return chordDrift(adrift(adrift(r, x), y), reunion(forever(x, T), forever(y, T)), T).wrapDrift();
}

/// The numeric core of widening, in two stages: the first widening of a moving bound
/// PROPOSES a rate — the increment observed over one iteration round — which a genuine
/// affine accumulator then makes stationary; a bound still moving despite a proposed
/// rate is super-linear and escalates to the top of its world (int32 saturation for
/// integer chains, ±inf with a float lsb stamp otherwise). This is what makes the
/// domain information-preserving where interval widening is destructive: growth gets a
/// coefficient to live in instead of being discarded into infinity.
/// (A domain may run a certification stage before this one — e.g. a probe threshold.)
inline AffItv awiden(const AffItv& old, const AffItv& fresh, double T)
{
    const bool invalid  = old.mayBeInvalid || fresh.mayBeInvalid;
    const bool overflow = old.mayOverflow || fresh.mayOverflow;
    if (old.isEmpty() || fresh.isEmpty())
        return adrift(fresh.withInvalid(invalid).withOverflow(overflow), old);
    // an int corridor with a line out of int32 stands for any int32 (its values have wrapped)
    auto leavesInt32 = [T](const AffItv& x) {
        return x.lsb >= 0 && (std::min(x.lo(0), x.lo(T)) < -2147483648.0 || std::max(x.hi(0), x.hi(T)) > 2147483647.0);
    };
    if (leavesInt32(old) || leavesInt32(fresh)) {
        AffItv r = adrift(fromItv(interval(-2147483648.0, 2147483647.0, 0, invalid)), adrift(fresh, old));
        r.mayOverflow = true;
        return r;
    }
    const bool wlo = fresh.lo(0) < old.lo(0) || fresh.lo(T) < old.lo(T);
    const bool whi = fresh.hi(0) > old.hi(0) || fresh.hi(T) > old.hi(T);
    if (!wlo && !whi) return adrift(fresh.withInvalid(invalid).withOverflow(overflow), old);

    // a side that does not widen keeps the bound of old, which holds fresh there : a widening
    // never narrows (the iteration stops on widen(old, fresh) within old, which proves fresh
    // within old only if the widening holds fresh)
    AffItv r = adrift(fresh, old);
    if (!wlo) {
        r.a0 = old.a0;
        r.a1 = old.a1;
    }
    if (!whi) {
        r.b0 = old.b0;
        r.b1 = old.b1;
    }
    r.mayBeInvalid = invalid;
    r.mayOverflow  = overflow;
    // the rounding that the double operations of one round add, absorbed by the rate : an
    // accumulator in double gains at most a few rounding quanta of its magnitude per round
    // (on its intercept, and on its rate through the outward chords of its joins), a growth
    // that its rate, proposed on a smaller magnitude, did not count
    // (over the finite values : an infinite bound on one side leaves the other side's creep)
    double finiteMagnitude = 0;
    for (double v : {fresh.lo(0), fresh.lo(T), fresh.hi(0), fresh.hi(T)}) {
        if (std::isfinite(v)) finiteMagnitude = std::max(finiteMagnitude, std::abs(v));
    }
    const double creep = 4 * roundingQuantum(finiteMagnitude);
    // fresh goes past old by d0 + d1 t : absorbed when that excess stays within the creep over
    // [0, T], whatever the signs of d0 and d1 (a leaky integrator gains on its intercept while
    // its rate decreases)
    auto absorbs = [&](double d1, double d0) {
        return fresh.lsb < 0 && std::isfinite(d0) && std::isfinite(d1) &&
               std::max(d0, d0 + d1 * std::max(T, 1.0)) <= creep;
    };
    if (whi) {
        if (old.b1 == fresh.b1 && old.b1 == 0 && std::isfinite(fresh.b0 - old.b0)) {
            // propose the observed per-round rate, rounded outward : a rate rounded to nearest
            // may fall an ulp or two short of the growth, and miss the absorption after
            r.b1 = detail::directedBinary(detail::BinaryOp::Sub, fresh.b0, old.b0, detail::Direction::Up);
        } else if (old.b1 != 0 && absorbs(fresh.b1 - old.b1, fresh.b0 - old.b0)) {
            r.b0 = std::max(fresh.b0, old.b0);
            r.b1 = detail::directedBinary(detail::BinaryOp::Add, std::max(fresh.b1, old.b1), creep, detail::Direction::Up);
        } else {
            r.b0 = (fresh.lsb >= 0) ? 2147483647.0 : HUGE_VAL;  // escalate
            r.b1 = 0;
            if (fresh.lsb < 0) r.lsb = std::min(fresh.lsb, -24);
        }
    }
    if (wlo) {
        if (old.a1 == fresh.a1 && old.a1 == 0 && std::isfinite(fresh.a0 - old.a0)) {
            r.a1 = detail::directedBinary(detail::BinaryOp::Sub, fresh.a0, old.a0, detail::Direction::Down);
        } else if (old.a1 != 0 && absorbs(old.a1 - fresh.a1, old.a0 - fresh.a0)) {
            r.a0 = std::min(fresh.a0, old.a0);
            r.a1 = detail::directedBinary(detail::BinaryOp::Sub, std::min(fresh.a1, old.a1), creep, detail::Direction::Down);
        } else {
            r.a0 = (fresh.lsb >= 0) ? -2147483648.0 : -HUGE_VAL;
            r.a1 = 0;
            if (fresh.lsb < 0) r.lsb = std::min(fresh.lsb, -24);
        }
    }
    // the result holds old and fresh over [0, T] : a side that does not escalates
    const bool holdsLo = r.lo(0) <= std::min(old.lo(0), fresh.lo(0)) && r.lo(T) <= std::min(old.lo(T), fresh.lo(T));
    const bool holdsHi = r.hi(0) >= std::max(old.hi(0), fresh.hi(0)) && r.hi(T) >= std::max(old.hi(T), fresh.hi(T));
    if (!holdsLo) {
        r.a0 = (fresh.lsb >= 0) ? -2147483648.0 : -HUGE_VAL;
        r.a1 = 0;
    }
    if (!holdsHi) {
        r.b0 = (fresh.lsb >= 0) ? 2147483647.0 : HUGE_VAL;
        r.b1 = 0;
    }
    if ((!holdsLo || !holdsHi) && fresh.lsb < 0) r.lsb = std::min(fresh.lsb, -24);
    return r;
}

}  // namespace itv
