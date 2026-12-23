/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/


#include "pitch.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>

namespace pitch {

static const double kNaN = std::numeric_limits<double>::quiet_NaN();
// The pitches that are followed, Hz.
static const double kLowest  = 20.0;
static const double kHighest = 5000.0;
// How far from the pitch asked the one played is searched, cents.
static const double kSpan = 120.0;
// The shortest window, seconds and periods.
static const double kWindowSeconds = 0.018;
static const double kWindowPeriods = 2.2;
// The shortest lag, seconds, which gives a high note its resolution.
static const double kLagSeconds = 0.0025;
// The harmonics a sound that repeats sooner may play.
static const int kHarmonics[] = {2, 3, 5};
// The most the pitch asked may move within a window, cents.
static const double kSteady = 50.0;
// The variance under which a window is silent (-120 dBFS).
static const double kSilent = 1e-12;
// The clarity from which a pitch is one.
static const double kClear = 0.8;

double ratio(double cents)
{
    return exp2(cents / 1200.0);
}

bool isFollowed(double hz)
{
    return hz >= kLowest && hz <= kHighest;
}

bool isSteady(const double* asked, size_t size)
{
    double steady = ratio(kSteady), first = asked[0];
    for (size_t i = 0; i < size; i++) {
        if (!(asked[i] / first <= steady && first / asked[i] <= steady)) {
            return false;
        }
    }
    return true;
}

bool Frame::isNear() const
{
    return clarity >= kClear && fabs(cents) <= kSpan;
}

namespace {

// What a window at one pitch compares.
struct Shape {
    double periods;
    size_t width;
    size_t reach;  // the samples it reads, the longest lag included
    Shape(double asked, double sr)
    {
        periods        = std::min(std::max(ceil(kLagSeconds * asked), 1.0), 5.0);
        width          = static_cast<size_t>(round(std::max(kWindowSeconds, kWindowPeriods / asked) * sr));
        size_t longest = static_cast<size_t>((periods + 0.5) * sr / asked * ratio(kSpan)) + 3;
        reach          = width + longest;
    }
};

}  // namespace

Optional<size_t> shortest(const std::vector<double>& asked, double sr)
{
    Optional<size_t> most;
    for (double hz : asked) {
        if (isFollowed(hz)) {
            most = std::max(most.value, Shape(hz, sr).reach);
        }
    }
    return most;
}

// The normalised difference of x[0..width] and x[lag..lag + width].
static double difference(const double* x, size_t width, size_t lag)
{
    double n = double(width), sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
    for (size_t i = 0; i < width; i++) {
        double p = x[i], q = x[lag + i];
        sa += p;
        sb += q;
        saa += p * p;
        sbb += q * q;
        sab += p * q;
    }
    double spread = (saa - sa * sa / n) + (sbb - sb * sb / n);
    return spread > DBL_MIN ? 1.0 - 2.0 * (sab - sa * sb / n) / spread : 1.0;
}

static double variance(const double* x, size_t size)
{
    double n = double(size), sum = 0.0, square = 0.0;
    for (size_t i = 0; i < size; i++) {
        sum += x[i];
    }
    double mean = sum / n;
    for (size_t i = 0; i < size; i++) {
        square += (x[i] - mean) * (x[i] - mean);
    }
    return square / n;
}

// The window at the start of x; false when it is left out.
static bool window(const double* x, const double* asked, size_t size, double sr, Frame& frame)
{
    double first = asked[0];
    if (!isFollowed(first)) {
        return false;
    }
    Shape shape(first, sr);
    if (size < shape.reach) {
        return false;
    }
    double periods  = shape.periods;
    size_t width    = shape.width;
    size_t compared = width + static_cast<size_t>(periods * sr / first);
    if (!isSteady(asked, compared)) {
        return false;
    }
    if (variance(x, width) < kSilent) {
        return false;
    }
    double              want   = asked[compared / 2];
    double              around = periods * sr / want;
    double              span   = ratio(kSpan);
    size_t              low    = static_cast<size_t>(around / span);
    size_t              high   = std::min(static_cast<size_t>(around * span) + 2, size - width);
    std::vector<double> d;
    low = low > 2 ? low - 1 : 1;
    for (size_t lag = low; lag <= high; lag++) {
        d.push_back(difference(x, width, lag));
    }
    size_t best = 0;  // the first deepest dip; 0, which is never one, for none
    for (size_t i = 1; i + 1 < d.size(); i++) {
        double lag = double(low + i);
        if (lag >= around / span && lag <= around * span && d[i] <= d[i - 1] && d[i] <= d[i + 1] &&
            (best == 0 || d[i] < d[best])) {
            best = i;
        }
    }
    if (best == 0) {
        frame.cents   = kNaN;
        frame.clarity = 0.0;
        return true;
    }
    double a = d[best - 1], b = d[best], c = d[best + 1];
    double curve  = a - 2.0 * b + c;
    double offset = curve > 1e-15 ? 0.5 * (a - c) / curve : 0.0;
    double least  = std::max(b - 0.25 * (a - c) * offset, 0.0);
    double period = (double(low + best) + offset) / periods;
    double cents  = 1200.0 * log2(sr / period / want);
    for (int k : kHarmonics) {
        double lag  = (periods + 1.0 / double(k)) * period;
        size_t near = static_cast<size_t>(round(lag));
        if (near + 1 + width > size) {
            continue;
        }
        a            = difference(x, width, near - 1);
        b            = difference(x, width, near);
        c            = difference(x, width, near + 1);
        double t     = lag - double(near);
        double value = b + 0.5 * t * (c - a) + 0.5 * t * t * (a - 2.0 * b + c);
        if (value < least + 0.02) {
            cents += 1200.0 * log2(double(k));
            break;
        }
    }
    frame.cents   = cents;
    frame.clarity = std::min(std::max(1.0 - least, 0.0), 1.0);
    return true;
}

std::pair<double, double> spans(double asked, double sr)
{
    Shape shape(asked, sr);
    return std::make_pair(double(shape.width) / sr, shape.periods / asked);
}

double atTheMiddle(const double* signal, const double* asked, size_t size, double sr)
{
    size_t half = size / 2;
    Shape  shape(asked[half], sr);
    size_t start = size > shape.reach ? (size - shape.reach) / 2 : 0;
    // what window() counts its cents from
    size_t want = start + (shape.width + static_cast<size_t>(shape.periods * sr / asked[start])) / 2;
    Frame  frame;
    if (window(signal + start, asked + start, size - start, sr, frame) && frame.isNear()) {
        return asked[want] * ratio(frame.cents);
    }
    return asked[half];
}

std::vector<Frame> track(const double* signal, const double* asked, size_t size, double sr)
{
    size_t             hop = std::max<size_t>(static_cast<size_t>(round(kHopSeconds * sr)), 1);
    std::vector<Frame> frames;
    for (size_t start = 0; start < size; start += hop) {
        Frame frame;
        frame.start = start;
        if (window(signal + start, asked + start, size - start, sr, frame)) {
            frames.push_back(frame);
        }
    }
    return frames;
}

double cents(const std::vector<Frame>& frames)
{
    std::vector<double> values;
    for (const Frame& frame : frames) {
        if (frame.clarity >= kClear && std::isfinite(frame.cents)) {
            values.push_back(frame.cents);
        }
    }
    if (values.empty()) {
        return kNaN;
    }
    std::sort(values.begin(), values.end());
    size_t middle = values.size() / 2;
    if (values.size() % 2 == 0 && values[middle - 1] != values[middle]) {
        return 0.5 * (values[middle - 1] + values[middle]);
    }
    return values[middle];
}

double clarity(const std::vector<Frame>& frames)
{
    double sum = 0.0;
    for (const Frame& frame : frames) {
        sum += frame.clarity;
    }
    return sum / double(frames.size());
}

}  // namespace pitch
