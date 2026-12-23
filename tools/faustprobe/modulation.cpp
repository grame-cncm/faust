/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "modulation.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "pitch.h"

namespace modulation {

static const double     kNaN  = std::numeric_limits<double>::quiet_NaN();
static const double     kPi   = 3.1415926535897932384626433832795;
static const double     kTau  = 6.283185307179586476925286766559;
static const Modulation kNone = {kNaN, kNaN};
// The rates, Hz.
static const double kSlowest = 0.5;
static const double kFastest = 20.0;
// The most of a cycle in a window: it smooths a whole one away.
static const double kSmoothed = 0.75;
// The fewest cycles in a stretch.
static const double kCycles = 2.0;
// The shortest stretch, and the window of the level, seconds.
static const double kShortest     = 0.5;
static const double kLevelSeconds = 0.02;
// The lowest level against the loudest, as a mean square (-60 dB).
static const double kLowest = 1e-6;
// The depths from which there is a rate.
static const double kLeastCents = 1.0;
static const double kLeastDb    = 0.1;

static size_t hopOf(double sr)
{
    return std::max<size_t>(static_cast<size_t>(round(pitch::kHopSeconds * sr)), 1);
}

size_t shortest(double sr)
{
    return static_cast<size_t>(round((kShortest + kLevelSeconds) * sr));
}

Optional<size_t> shortestVibrato(const std::vector<double>& asked, double sr)
{
    Optional<size_t> reach = pitch::shortest(asked, sr);
    if (reach) {
        reach = static_cast<size_t>(round(kShortest * sr)) + *reach;
    }
    return reach;
}

// sin(pi x) / (pi x).
static double sinc(double x)
{
    double y = kPi * x;
    return fabs(y) < 1e-9 ? 1.0 : sin(y) / y;
}

namespace {

struct Point {
    double time;
    double value;
    double weight;
};

}  // namespace

// The amplitude of the sinusoid of a rate in the points, whose weights sum to 'weight'.
static double amplitude(const std::vector<Point>& points, double weight, double rate)
{
    double re = 0.0, im = 0.0;
    for (const Point& p : points) {
        double angle = kTau * rate * p.time;
        re += p.weight * p.value * cos(angle);
        im += p.weight * p.value * sin(angle);
    }
    return 2.0 * sqrt(re * re + im * im) / weight;
}

// Whether that amplitude grows with the rate.
static bool rises(const std::vector<Point>& points, double rate)
{
    double re = 0.0, im = 0.0, dre = 0.0, dim = 0.0;
    for (const Point& p : points) {
        double angle = kTau * rate * p.time;
        re += p.weight * p.value * cos(angle);
        im += p.weight * p.value * sin(angle);
        dre -= p.weight * p.value * p.time * sin(angle);
        dim += p.weight * p.value * p.time * cos(angle);
    }
    return re * dre + im * dim > 0.0;
}

// The sinusoid that explains the most of the values, one every 'step' seconds, each read
// over 'width' seconds, NaN where there is none.
static Modulation fit(const std::vector<double>& values, double step, double width)
{
    double             count = double(values.size());
    std::vector<Point> points;
    for (size_t i = 0; i < values.size(); i++) {
        if (!std::isnan(values[i])) {
            double half = sin(kPi * (double(i) + 0.5) / count);
            points.push_back({(double(i) + 0.5 - 0.5 * count) * step, values[i], half * half});
        }
    }
    if (points.empty() || 2 * points.size() < values.size()) {
        return kNone;
    }
    // the line, under the same window
    double weight = 0.0, st = 0.0, sv = 0.0, stv = 0.0, stt = 0.0;
    for (const Point& p : points) {
        weight += p.weight;
        st += p.weight * p.time;
        sv += p.weight * p.value;
    }
    double mt = st / weight, mv = sv / weight;
    for (const Point& p : points) {
        stv += p.weight * (p.time - mt) * (p.value - mv);
        stt += p.weight * (p.time - mt) * (p.time - mt);
    }
    double slope = stv / stt;
    for (Point& p : points) {
        p.value -= mv + slope * (p.time - mt);
    }
    double seconds = count * step;
    double slowest = std::max(kSlowest, kCycles / seconds);
    double between = 0.25 / seconds;
    double fastest = std::min(kFastest, kSmoothed / width);
    // one rate beyond each end, so that the ends can be the largest
    size_t rates  = static_cast<size_t>(std::max((fastest - slowest) / between, 0.0)) + 3;
    auto   rateOf = [&](size_t k) { return slowest + (double(k) - 1.0) * between; };
    std::vector<double> found;
    for (size_t k = 0; k < rates; k++) {
        found.push_back(amplitude(points, weight, rateOf(k)));
    }
    size_t best = 0;  // 0, which is never one, for none
    for (size_t k = 1; k + 1 < rates; k++) {
        if (found[k] > found[k - 1] && found[k] >= found[k + 1] && (best == 0 || found[k] > found[best])) {
            best = k;
        }
    }
    if (best == 0) {
        return kNone;
    }
    // the top is where the slope of the amplitude changes sign: a value there is as flat
    // as rounding, its slope is not
    double low = rateOf(best - 1), high = rateOf(best + 1);
    for (int i = 0; i < 50; i++) {
        double middle = 0.5 * (low + high);
        if (rises(points, middle)) {
            low = middle;
        } else {
            high = middle;
        }
    }
    double rate = 0.5 * (low + high);
    return {amplitude(points, weight, rate), rate};
}

// Without what the windows smooth, and without a rate under 'least'.
static Modulation corrected(const Modulation& found, double kept, double least)
{
    double depth = found.depth / kept;
    return {depth, depth >= least ? found.rate : kNaN};
}

Modulation vibrato(const double* signal, const double* asked, size_t size, double sr)
{
    size_t           hop   = hopOf(sr);
    Optional<size_t> reach = pitch::shortest(std::vector<double>(asked, asked + size), sr);
    if (!reach || *reach > size) {
        return kNone;
    }
    std::vector<double> cents((size - *reach) / hop + 1, kNaN);
    for (const pitch::Frame& frame : pitch::track(signal, asked, size, sr)) {
        if (frame.start / hop < cents.size() && frame.isNear()) {
            cents[frame.start / hop] = frame.cents;
        }
    }
    // a window compares 'width' samples with those a lag later: it averages the
    // pitch over both
    double                    hz    = *std::find_if(asked, asked + size, pitch::isFollowed);
    std::pair<double, double> spans = pitch::spans(hz, sr);
    Modulation                found = fit(cents, double(hop) / sr, spans.first);
    return corrected(found, sinc(found.rate * spans.first) * sinc(found.rate * spans.second), kLeastCents);
}

Modulation tremolo(const double* signal, size_t size, double sr)
{
    size_t hop   = hopOf(sr);
    size_t width = static_cast<size_t>(std::max(round(kLevelSeconds * sr), 1.0));
    if (size < width) {
        return kNone;
    }
    std::vector<double> window(width), levels;
    for (size_t i = 0; i < width; i++) {
        double half = sin(kPi * (double(i) + 0.5) / double(width));
        window[i]   = half * half;
    }
    double loudest = 0.0;
    for (size_t start = 0; start + width <= size; start += hop) {
        double level = 0.0;
        for (size_t i = 0; i < width; i++) {
            level += window[i] * signal[start + i] * signal[start + i];
        }
        levels.push_back(level);
        loudest = std::max(loudest, level);
    }
    if (loudest <= 0.0) {
        return kNone;
    }
    for (double& level : levels) {
        level = 10.0 * log10(std::max(level / loudest, kLowest));
    }
    double     seconds = double(width) / sr;
    Modulation found   = fit(levels, double(hop) / sr, seconds);
    double     x       = found.rate * seconds;
    return corrected(found, sinc(x) / (1.0 - x * x), kLeastDb);
}

}  // namespace modulation
