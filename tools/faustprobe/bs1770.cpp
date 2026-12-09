/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "bs1770.h"

#include <algorithm>
#include <cmath>
#include <limits>

// No fused multiply-add: clang contracts a * b + c by default, which changes the last
// digits of the K-weighting and of every loudness against faust-rs's faustprobe (Rust never
// contracts). The values then agree to the bit on the same samples.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

namespace bs1770 {

static const double kPi = 3.14159265358979323846264338327950288;

void Biquad::run(std::vector<double>& x) const
{
    double s1 = 0.0, s2 = 0.0;
    for (double& v : x) {
        double input  = v;
        double output = b[0] * input + s1;
        s1            = b[1] * input - a[1] * output + s2;
        s2            = b[2] * input - a[2] * output;
        v             = output;
    }
}

// From libebur128's analog constants by the bilinear transform with pre-warping: at
// 48 kHz, the coefficient table of BS.1770 to the last digit it prints.
KWeighting::KWeighting(double sr)
{
    double g = 3.999843853973347, q = 0.7071752369554196;
    double k  = tan(kPi * kShelfHz / sr);
    double vh = pow(10.0, g / 20.0);
    double vb = pow(vh, 0.4996667741545416);
    double a0 = 1.0 + k / q + k * k;
    shelf     = {{(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0},
                 {1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0}};
    double f0 = 38.13547087602444;
    q         = 0.5003270373238773;
    k         = tan(kPi * f0 / sr);
    a0        = 1.0 + k / q + k * k;
    highpass  = {{1.0, -2.0, 1.0}, {1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0}};
}

std::vector<double> KWeighting::apply(const std::vector<double>& x) const
{
    std::vector<double> y = x;
    shelf.run(y);
    highpass.run(y);
    return y;
}

// libebur128's (sr + 5) / 10.
size_t stepSamples(double sr)
{
    return static_cast<size_t>(std::max(round(sr / 10.0), 1.0));
}

double lufsOf(double power)
{
    return -0.691 + 10.0 * log10(power);
}

std::vector<double> weightedPower(const Channels& channels, double sr, const std::vector<double>& weights)
{
    size_t              length = channels.empty() ? 0 : channels[0].size();
    KWeighting          k(sr);
    std::vector<double> power(length, 0.0);
    for (size_t ch = 0; ch < channels.size() && ch < weights.size(); ch++) {
        double g = weights[ch];
        if (g == 0.0) {
            continue;
        }
        std::vector<double> y = k.apply(channels[ch]);
        for (size_t i = 0; i < length; i++) {
            power[i] += g * y[i] * y[i];
        }
    }
    return power;
}

// The mean of power over windows of 'steps' steps of 'step' samples, one window starting
// at every step and wholly inside power. Summed by steps, so each sample is added once.
static std::vector<double> steppedMeans(const std::vector<double>& power, size_t step, size_t steps)
{
    std::vector<double> sums;
    for (size_t start = 0; start + step <= power.size(); start += step) {
        double sum = 0.0;
        for (size_t i = start; i < start + step; i++) {
            sum += power[i];
        }
        sums.push_back(sum);
    }
    std::vector<double> means;
    double              length = double(step * steps);
    for (size_t first = 0; first + steps <= sums.size(); first++) {
        double sum = 0.0;
        for (size_t i = first; i < first + steps; i++) {
            sum += sums[i];
        }
        means.push_back(sum / length);
    }
    return means;
}

static double mean(const std::vector<double>& values)
{
    double sum = 0.0;
    for (double value : values) {
        sum += value;
    }
    return sum / double(values.size());
}

double integrated(const std::vector<double>& power, double sr)
{
    std::vector<double> absolute;
    for (double z : steppedMeans(power, stepSamples(sr), kBlockSteps)) {
        if (lufsOf(z) > kAbsoluteGate) {
            absolute.push_back(z);
        }
    }
    if (absolute.empty()) {
        return -std::numeric_limits<double>::infinity();
    }
    double              relative = lufsOf(mean(absolute)) + kRelativeGate;
    // the relative gate is above the absolute one: only it needs testing
    std::vector<double> gated;
    for (double z : absolute) {
        if (lufsOf(z) > relative) {
            gated.push_back(z);
        }
    }
    return lufsOf(mean(gated));
}

// A running sum, re-summed exactly at every multiple of len so that rounding drift
// cannot accumulate past one window.
double maxSliding(const std::vector<double>& power, size_t len)
{
    if (len == 0 || power.size() < len) {
        return -std::numeric_limits<double>::infinity();
    }
    double best = 0.0, sum = 0.0;
    for (size_t start = 0; start + len <= power.size(); start++) {
        if (start % len == 0) {
            sum = 0.0;
            for (size_t i = start; i < start + len; i++) {
                sum += power[i];
            }
        } else {
            sum += power[start + len - 1] - power[start - 1];
        }
        best = std::max(best, sum);
    }
    return lufsOf(best / double(len));
}

// Percentiles by nearest rank, round((m - 1) p / 100) 0-based, halves away from zero.
double loudnessRange(const std::vector<double>& power, double sr)
{
    std::vector<double> levels;
    for (double z : steppedMeans(power, stepSamples(sr), kShortTermSteps)) {
        double level = lufsOf(z);
        if (level >= kAbsoluteGate) {
            levels.push_back(level);
        }
    }
    if (levels.empty()) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    double meanPower = 0.0;
    for (double level : levels) {
        meanPower += pow(10.0, level / 10.0);
    }
    meanPower /= double(levels.size());
    double              relative = 10.0 * log10(meanPower) + kLraRelativeGate;
    std::vector<double> gated;
    for (double level : levels) {
        if (level >= relative) {
            gated.push_back(level);
        }
    }
    std::sort(gated.begin(), gated.end());
    auto rank = [&gated](size_t percent) { return ((gated.size() - 1) * percent + 50) / 100; };
    return gated[rank(95)] - gated[rank(10)];
}

double samplePeak(const Channels& channels)
{
    double peak = 0.0;
    for (const std::vector<double>& channel : channels) {
        for (double v : channel) {
            peak = std::max(peak, fabs(v));
        }
    }
    return 20.0 * log10(peak);
}

size_t oversampling(double sr)
{
    return sr < 96000.0 ? 4 : (sr < 192000.0 ? 2 : 1);
}

// Odd: the centre tap is 1 and the other taps of its phase 0, so the input samples come
// out unchanged.
static const size_t kInterpolatorTaps = 49;

// h[k] = sinc((k - 24) / f) (0.5 - 0.5 cos(2 pi k / 48)).
static std::vector<double> interpolator(size_t f)
{
    double              centre = double(kInterpolatorTaps / 2);
    std::vector<double> h(kInterpolatorTaps);
    for (size_t i = 0; i < kInterpolatorTaps; i++) {
        double k      = double(i);
        double t      = kPi * (k - centre) / double(f);
        double sinc   = t == 0.0 ? 1.0 : sin(t) / t;
        double window = 0.5 - 0.5 * cos(2.0 * kPi * k / double(kInterpolatorTaps - 1));
        h[i]          = sinc * window;
    }
    return h;
}

double truePeak(const Channels& channels, double sr)
{
    size_t f = oversampling(sr);
    if (f == 1) {
        return samplePeak(channels);
    }
    std::vector<double> h    = interpolator(f);
    double              peak = 0.0;
    for (const std::vector<double>& x : channels) {
        if (x.empty()) {
            continue;
        }
        size_t last = x.size() - 1;
        // the zero-stuffed input u[m] = x[m / f] (m % f == 0), convolved with h:
        // y[q] = sum_k h[k] u[q - k], for every q whose support u[q - 48 .. q] lies
        // within u[0 .. last f]
        for (size_t q = kInterpolatorTaps - 1; q <= last * f; q++) {
            double acc = 0.0;
            for (size_t k = q % f; k < kInterpolatorTaps; k += f) {
                acc += h[k] * x[(q - k) / f];
            }
            peak = std::max(peak, fabs(acc));
        }
    }
    return 20.0 * log10(std::max(peak, pow(10.0, samplePeak(channels) / 20.0)));
}

}  // namespace bs1770
