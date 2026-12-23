/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "noise.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "analysis.h"
#include "bands.h"
#include "pitch.h"

namespace noise {

static const double kTau = 6.283185307179586476925286766559;
// The fewest periods, and so of bins between two partials.
static const double kPeriods = 16.0;
// Bins of a partial on each side of its strongest.
static const size_t kLobe = 5;
// How many times the mean of the others the strongest bin of a partial is.
static const double kPartial = 5.0;
// The bins that hold a constant.
static const size_t kConstant = 4;

// The transform for a pitch that is followed, and for the band.
static size_t transform(double asked, const Optional<double>& band, double sr)
{
    size_t least = std::max(static_cast<size_t>(ceil(kPeriods * sr / asked)), pitch::shortest({asked}, sr).value);
    size_t n     = 1;
    while (n < least) {
        n *= 2;
    }
    return band ? std::max(n, bands::transform(*band, sr)) : n;
}

Optional<size_t> shortest(const std::vector<double>& asked, const Optional<double>& band, double sr)
{
    Optional<size_t> longest;
    double           last = std::numeric_limits<double>::quiet_NaN();
    for (double hz : asked) {
        // a track repeats its pitch
        if (hz != last && pitch::isFollowed(hz)) {
            longest = std::max(longest.value, transform(hz, band, sr));
        }
        last = hz;
    }
    return longest;
}

// Splits the spectrum of a sound of pitch 'spacing', in bins: what is left in it is
// the noise.
static void removePartials(std::vector<double>& power, double spacing)
{
    size_t search = static_cast<size_t>(spacing / 8.0);
    for (double k = 1.0;; k += 1.0) {
        double place = k * spacing;
        size_t from  = static_cast<size_t>(round(place - 0.5 * spacing));
        size_t to    = std::min(static_cast<size_t>(round(place + 0.5 * spacing)), power.size());
        size_t near  = static_cast<size_t>(round(place));
        if (near >= power.size()) {
            return;
        }
        size_t best = near - search;
        for (size_t i = best; i <= std::min(near + search, power.size() - 1); i++) {
            if (power[i] > power[best]) {
                best = i;
            }
        }
        size_t low  = std::max(best > kLobe ? best - kLobe : 0, from);
        size_t high = std::min(best + kLobe + 1, to);
        // two sums, then theirs
        double below = 0.0, above = 0.0;
        for (size_t i = from; i < low; i++) {
            below += power[i];
        }
        for (size_t i = high; i < to; i++) {
            above += power[i];
        }
        size_t others = to - from - (high - low);
        double mean   = others > 0 ? (below + above) / double(others) : 0.0;
        if (power[best] > kPartial * mean) {
            std::fill(power.begin() + low, power.begin() + high, mean);
        }
    }
}

// The periodic four-term window of Harris, -92 dB.
static std::vector<double> blackmanHarris(size_t n)
{
    std::vector<double> window(n);
    for (size_t i = 0; i < n; i++) {
        double t  = kTau * double(i) / double(n);
        window[i] = 0.35875 - 0.48829 * cos(t) + 0.14128 * cos(2.0 * t) - 0.01168 * cos(3.0 * t);
    }
    return window;
}

static double sum(const std::vector<double>& values)
{
    double total = 0.0;
    for (double value : values) {
        total += value;
    }
    return total;
}

Optional<Noise> split(const double* signal, const double* asked, size_t size, double sr, const Optional<double>& band)
{
    std::vector<double> window;
    double              squares = 0.0, frames = 0.0;
    Noise               total;
    size_t              hop   = static_cast<size_t>(std::max(round(pitch::kHopSeconds * sr), 1.0));
    size_t              start = 0;
    while (start < size) {
        double hz = asked[start];
        size_t n  = pitch::isFollowed(hz) ? transform(hz, band, sr) : 0;
        // a higher pitch after one that has no room may have some
        if (n == 0 || start + n > size) {
            start += hop;
            continue;
        }
        const double *x = signal + start, *want = asked + start;
        start += n / 2;
        if (!pitch::isSteady(want, n)) {
            continue;
        }
        if (window.size() != n) {
            window  = blackmanHarris(n);
            squares = 0.0;
            for (double w : window) {
                squares += w * w;
            }
        }
        std::vector<double> re(n), im(n, 0.0), power(n / 2);
        for (size_t i = 0; i < n; i++) {
            re[i] = x[i] * window[i];
        }
        fft(re, im);
        for (size_t k = kConstant; k < power.size(); k++) {
            power[k] = re[k] * re[k] + im[k] * im[k];
        }
        double scale = 2.0 / (double(n) * squares);
        total.whole += scale * sum(power);
        removePartials(power, pitch::atTheMiddle(x, want, n, sr) * double(n) / sr);
        total.noise += scale * (band ? bands::within(power, n, sr, bands::edges(*band)) : sum(power));
        frames += 1.0;
    }
    Optional<Noise> found;
    if (frames > 0.0) {
        total.noise /= frames;
        total.whole /= frames;
        found = total;
    }
    return found;
}

}  // namespace noise
