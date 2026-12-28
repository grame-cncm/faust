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

#include <cmath>

#include "exception.hh"
#include "fir_fft.hh"
#include "floats.hh"
#include "global.hh"

using namespace std;

// written at the end of the tables once they are filled : no twiddle has this value
static const double kFilled = 1234567.0;

FirFFT::FirFFT(int m, const FirArray& tables) : fM(m), fLog(0), fTables(tables)
{
    while ((1 << fLog) < m) {
        fLog++;
    }
    faustassert((1 << fLog) == m);
}

//============================= the tables ==============================

static FirExp firCall(const string& name, FirExp x)
{
    Values args;
    args.push_back(x.fValue);
    return IB::genFunCallInst(name + isuffix(), args);
}

void firDeclareCosSin(function<void(StatementInst*)> declare)
{
    for (const char* name : {"cos", "sin"}) {
        declare(IB::genFunction1(string(name) + isuffix(), itfloat(), "x", itfloat()));
    }
}

void firCosSin(FirBlock& c, FirExp n, FirExp quarter, FirExp& cosine, FirExp& sine)
{
    // n = q quarter + r ; a = r / quarter of a quarter of turn, or its complement
    const FirExp q    = c.let("iQuarter", n / quarter);
    const FirExp r    = c.let("iRest", n - q * quarter);
    const FirExp far  = c.let("iFar", firSelect(r + r > quarter, 1, 0));
    const FirExp near = c.let("iNear", firSelect(far == 1, quarter - r, r));
    const FirExp a    = c.letReal("fAngle", firReal(M_PI / 2) * firToReal(near) / firToReal(quarter));
    const FirExp ca   = c.letReal("fCos", firCall("cos", a));
    const FirExp sa   = c.letReal("fSin", firCall("sin", a));
    const FirExp cq   = c.letReal("fCos", firSelect(far == 1, sa, ca));
    const FirExp sq   = c.letReal("fSin", firSelect(far == 1, ca, sa));
    // the quarter q : (cq, sq), (-sq, cq), (-cq, -sq), (sq, -cq)
    const FirExp zero = firReal(0);
    const FirExp u    = c.letReal("fCos", firSelect((q & 1) == 1, sq, cq));
    const FirExp v    = c.letReal("fSin", firSelect((q & 1) == 1, cq, sq));
    cosine            = c.letReal("fCos", firSelect(((q + 1) & 2) == 0, u, zero - u));
    sine              = c.letReal("fSin", firSelect((q & 2) == 0, v, zero - v));
}

void firCosSin(FirBlock& c, FirExp n, int d, FirExp& cosine, FirExp& sine)
{
    firCosSin(c, n, FirExp(d / 4), cosine, sine);
}

void FirFFT::fill(FirBlock& c) const
{
    // the twiddles of the spans Q, 4Q <= M : the angles 2 pi m k / 4Q
    c.loop(0, max(0, fLog - 1), [&](FirBlock& c, FirExp lq) {
        const FirExp Q = c.let("iSpan", FirExp(1) << lq);
        c.loop(0, Q, [&](FirBlock& c, FirExp k) {
            c.loop(1, 4, [&](FirBlock& c, FirExp m) {
                FirExp cosine(0), sine(0);
                firCosSin(c, m * k, Q, cosine, sine);
                const FirExp at = c.let("iPlace", (m * 2 + 4) * Q + k);
                c.store(fTables, at, cosine);
                c.store(fTables, at + Q, sine);
            });
        });
    });
    // the separation : the bin k at the place rev k
    c.loop(0, fM + 1, [&](FirBlock& c, FirExp p) {
        const FirExp k = c.let("iBin", p & (fM - 1));
        const FirExp r = c.let("iRev", p >> fLog << fLog);  // M at the place M
        c.loop(0, fLog, [&](FirBlock& c, FirExp b) {
            c.set(r, r | (((k >> b) & 1) << (FirExp(fLog - 1) - b)));
        });
        FirExp cosine(0), sine(0);
        firCosSin(c, r, 2 * fM, cosine, sine);
        c.store(fTables, p + (6 * fM + 8), cosine);
        c.store(fTables, p + (7 * fM + 9), sine);
    });
    c.store(fTables, tableSize(fM) - 1, firReal(kFilled));
}

void FirFFT::fillOnce(FirBlock& c) const
{
    c.when(fTables[tableSize(fM) - 1] != firReal(kFilled), [&](FirBlock& c) { fill(c); });
}

//============================= the stages ==============================

// the butterfly k of a block that starts at the place a - k
void FirFFT::fwd4(FirBlock& c, int Q, const FirArray& R, const FirArray& I, FirExp a, FirExp k) const
{
    auto w = [&](int j) { return fTables[k + (6 + j) * Q]; };
    const FirExp a1 = a + Q, a2 = a + 2 * Q, a3 = a + 3 * Q;
    const FirExp r0 = c.letReal("fR", R[a]), r1 = c.letReal("fR", R[a1]);
    const FirExp r2 = c.letReal("fR", R[a2]), r3 = c.letReal("fR", R[a3]);
    const FirExp i0 = c.letReal("fI", I[a]), i1 = c.letReal("fI", I[a1]);
    const FirExp i2 = c.letReal("fI", I[a2]), i3 = c.letReal("fI", I[a3]);
    const FirExp ar = c.letReal("fA", r0 + r2), ai = c.letReal("fA", i0 + i2);
    const FirExp br = c.letReal("fB", r0 - r2), bi = c.letReal("fB", i0 - i2);
    const FirExp cr = c.letReal("fC", r1 + r3), ci = c.letReal("fC", i1 + i3);
    const FirExp dr = c.letReal("fD", r1 - r3), di = c.letReal("fD", i1 - i3);
    c.store(R, a, ar + cr);
    c.store(I, a, ai + ci);
    if (Q == 1) {
        c.store(R, a1, ar - cr);
        c.store(I, a1, ai - ci);
        c.store(R, a2, br + di);
        c.store(I, a2, bi - dr);
        c.store(R, a3, br - di);
        c.store(I, a3, bi + dr);
        return;
    }
    const FirExp c1 = c.letReal("fW", w(0)), s1 = c.letReal("fW", w(1));
    const FirExp c2 = c.letReal("fW", w(2)), s2 = c.letReal("fW", w(3));
    const FirExp c3 = c.letReal("fW", w(4)), s3 = c.letReal("fW", w(5));
    const FirExp y1r = c.letReal("fY", ar - cr), y1i = c.letReal("fY", ai - ci);
    const FirExp y2r = c.letReal("fY", br + di), y2i = c.letReal("fY", bi - dr);
    const FirExp y3r = c.letReal("fY", br - di), y3i = c.letReal("fY", bi + dr);
    c.store(R, a1, y1r * c2 + y1i * s2);
    c.store(I, a1, y1i * c2 - y1r * s2);
    c.store(R, a2, y2r * c1 + y2i * s1);
    c.store(I, a2, y2i * c1 - y2r * s1);
    c.store(R, a3, y3r * c3 + y3i * s3);
    c.store(I, a3, y3i * c3 - y3r * s3);
}

void FirFFT::inv4(FirBlock& c, int Q, const FirArray& R, const FirArray& I, FirExp a, FirExp k) const
{
    auto w = [&](int j) { return fTables[k + (6 + j) * Q]; };
    const FirExp a1 = a + Q, a2 = a + 2 * Q, a3 = a + 3 * Q;
    const FirExp r0 = c.letReal("fR", R[a]), r1 = c.letReal("fR", R[a1]);
    const FirExp r2 = c.letReal("fR", R[a2]), r3 = c.letReal("fR", R[a3]);
    const FirExp i0 = c.letReal("fI", I[a]), i1 = c.letReal("fI", I[a1]);
    const FirExp i2 = c.letReal("fI", I[a2]), i3 = c.letReal("fI", I[a3]);
    FirExp       x1r = r1, x1i = i1, x2r = r2, x2i = i2, x3r = r3, x3i = i3;
    if (Q > 1) {
        const FirExp c1 = c.letReal("fW", w(0)), s1 = c.letReal("fW", w(1));
        const FirExp c2 = c.letReal("fW", w(2)), s2 = c.letReal("fW", w(3));
        const FirExp c3 = c.letReal("fW", w(4)), s3 = c.letReal("fW", w(5));
        x1r = c.letReal("fX", r1 * c2 - i1 * s2);
        x1i = c.letReal("fX", i1 * c2 + r1 * s2);
        x2r = c.letReal("fX", r2 * c1 - i2 * s1);
        x2i = c.letReal("fX", i2 * c1 + r2 * s1);
        x3r = c.letReal("fX", r3 * c3 - i3 * s3);
        x3i = c.letReal("fX", i3 * c3 + r3 * s3);
    }
    const FirExp ar = c.letReal("fA", r0 + x1r), ai = c.letReal("fA", i0 + x1i);
    const FirExp br = c.letReal("fB", r0 - x1r), bi = c.letReal("fB", i0 - x1i);
    const FirExp cr = c.letReal("fC", x2r + x3r), ci = c.letReal("fC", x2i + x3i);
    const FirExp dr = c.letReal("fD", x2r - x3r), di = c.letReal("fD", x2i - x3i);
    c.store(R, a, ar + cr);
    c.store(I, a, ai + ci);
    c.store(R, a2, ar - cr);
    c.store(I, a2, ai - ci);
    c.store(R, a1, br - di);
    c.store(I, a1, bi + dr);
    c.store(R, a3, br + di);
    c.store(I, a3, bi - dr);
}

// the separation : X[k] at the place p, from Z[k] = (zr, zi) and Z[M - k] = (yr, yi)
void FirFFT::split(FirBlock& c, FirExp zr, FirExp zi, FirExp yr, FirExp yi, FirExp p, const FirArray& R,
                   const FirArray& I) const
{
    const FirExp half = firReal(0.5);
    const FirExp er = c.letReal("fE", half * (zr + yr)), ei = c.letReal("fE", half * (zi - yi));
    const FirExp or_ = c.letReal("fO", half * (zi + yi)), oi = c.letReal("fO", half * (yr - zr));
    const FirExp cp = c.letReal("fW", wc(p)), sp = c.letReal("fW", ws(p));
    c.store(R, p, er + (or_ * cp + oi * sp));
    c.store(I, p, ei + (oi * cp - or_ * sp));
}

// the merge : Z'[k] at the place p, from X[k] = (ar, ai) and X[M - k] = (br, bi)
void FirFFT::merge(FirBlock& c, FirExp ar, FirExp ai, FirExp br, FirExp bi, FirExp p, const FirArray& R,
                   const FirArray& I) const
{
    const FirExp er = c.letReal("fE", ar + br), ei = c.letReal("fE", ai - bi);
    const FirExp dr = c.letReal("fD", ar - br), di = c.letReal("fD", ai + bi);
    const FirExp cp = c.letReal("fW", wc(p)), sp = c.letReal("fW", ws(p));
    const FirExp or_ = c.letReal("fO", dr * cp - di * sp), oi = c.letReal("fO", di * cp + dr * sp);
    c.store(R, p, er - oi);
    c.store(I, p, ei + or_);
}

// the pairs u in [u0, u1) : u = 0, the places 0 and M ; u = 1, the place 1 ; then the mirror places p
// and q of each octave [h, 2h) of places, p in its first half : u in [h/2 + 1, h + 1)
void FirFFT::pairs(FirBlock& c, bool inverse, const FirArray& R, const FirArray& I, FirExp u0, FirExp u1) const
{
    c.when(u0 == 0, [&](FirBlock& c) {
        const FirExp zr = c.letReal("fR", R[0]), zi = c.letReal("fI", I[0]);
        if (inverse) {
            const FirExp yr = c.letReal("fR", R[fM]), yi = c.letReal("fI", I[fM]);
            merge(c, zr, zi, yr, yi, 0, R, I);
        } else {
            split(c, zr, zi, zr, zi, 0, R, I);
            split(c, zr, zi, zr, zi, fM, R, I);
        }
    });
    if (fM == 1) {
        return;
    }
    c.when((u0 <= 1) & (u1 > 1), [&](FirBlock& c) {
        const FirExp zr = c.letReal("fR", R[1]), zi = c.letReal("fI", I[1]);
        inverse ? merge(c, zr, zi, zr, zi, 1, R, I) : split(c, zr, zi, zr, zi, 1, R, I);
    });
    c.loop(1, fLog, [&](FirBlock& c, FirExp j) {
        const FirExp h  = c.let("iOctave", FirExp(1) << j);
        const FirExp h2 = c.let("iHalf", h >> 1);
        const FirExp lo = c.let("iLow", firSelect(u0 > h2 + 1, u0, h2 + 1));
        const FirExp hi = c.let("iHigh", firSelect(u1 < h + 1, u1, h + 1));
        c.parallel(lo, hi, [&](FirBlock& c, FirExp u) {
            const FirExp p  = c.let("iPlace", u + h2 - 1);
            const FirExp q  = c.let("iMirror", h * 3 - 1 - p);
            const FirExp zr = c.letReal("fR", R[p]), zi = c.letReal("fI", I[p]);
            const FirExp yr = c.letReal("fR", R[q]), yi = c.letReal("fI", I[q]);
            if (inverse) {
                merge(c, zr, zi, yr, yi, p, R, I);
                merge(c, yr, yi, zr, zi, q, R, I);
            } else {
                split(c, zr, zi, yr, yi, p, R, I);
                split(c, yr, yi, zr, zi, q, R, I);
            }
        });
    });
}

void FirFFT::unit(FirBlock& c, int stage, int Q, const FirArray& R, const FirArray& I, FirExp b0, FirExp b1,
                  FirExp k0, FirExp k1) const
{
    switch (stage) {
        case kFwd4:
        case kInv4:
            c.loop(b0, b1, [&](FirBlock& c, FirExp b) {
                const FirExp a = c.let("iBlock", b * (4 * Q));
                c.parallel(k0, k1, [&](FirBlock& c, FirExp k) {
                    const FirExp at = c.let("iPlace", a + k);
                    (stage == kFwd4) ? fwd4(c, Q, R, I, at, k) : inv4(c, Q, R, I, at, k);
                });
            });
            break;
        case kFwd4Q1:
        case kInv4Q1:
            c.parallel(b0, b1, [&](FirBlock& c, FirExp b) {
                const FirExp a = c.let("iBlock", b * 4);
                (stage == kFwd4Q1) ? fwd4(c, 1, R, I, a, 0) : inv4(c, 1, R, I, a, 0);
            });
            break;
        case kR2:
            c.parallel(b0, b1, [&](FirBlock& c, FirExp b) {
                const FirExp a  = c.let("iBlock", b * 2);
                const FirExp xr = c.letReal("fR", R[a]), xi = c.letReal("fI", I[a]);
                const FirExp yr = c.letReal("fR", R[a + 1]), yi = c.letReal("fI", I[a + 1]);
                c.store(R, a + 1, xr - yr);
                c.store(I, a + 1, xi - yi);
                c.store(R, a, xr + yr);
                c.store(I, a, xi + yi);
            });
            break;
        case kSplit:
            pairs(c, false, R, I, k0, k1);
            break;
        case kMerge:
            pairs(c, true, R, I, k0, k1);
            break;
        default:
            faustassert(false);
    }
}
