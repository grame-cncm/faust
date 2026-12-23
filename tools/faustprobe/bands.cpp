/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "bands.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "analysis.h"

namespace bands {

static const double kTau = 6.283185307179586476925286766559;
// The place of 1 kHz in nominal().
static const double kReference = 17.0;
// The fewest bins in a band.
static const double kBins = 4.0;
// How far below the loudest frame the end of a decay must be, dB.
static const double kFall = 50.0;

const std::vector<double>& nominal()
{
    static const std::vector<double> frequencies = {
        20,   25,   31.5, 40,   50,   63,   80,   100,  125,  160,  200,   250,   315,   400,   500,  630,
        800,  1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000,  10000, 12500, 16000, 20000};
    return frequencies;
}

std::vector<double> usual()
{
    return std::vector<double>(nominal().begin() + 7, nominal().begin() + 28);
}

// The exact centre of a band.
static double centre(double hz)
{
    const std::vector<double>& all = nominal();
    double place = double(std::find(all.begin(), all.end(), hz) - all.begin());
    return 1000.0 * pow(10.0, (place - kReference) / 10.0);
}

std::pair<double, double> edges(double hz)
{
    double half = pow(10.0, 0.05);
    return std::make_pair(centre(hz) / half, centre(hz) * half);
}

static size_t nextPowerOfTwo(size_t n)
{
    size_t power = 1;
    while (power < n) {
        power *= 2;
    }
    return power;
}

size_t transform(double hz, double sr)
{
    std::pair<double, double> range = edges(hz);
    return nextPowerOfTwo(static_cast<size_t>(ceil(kBins * sr / (range.second - range.first))));
}

double within(const std::vector<double>& power, size_t n, double sr, const std::pair<double, double>& range)
{
    double low = range.first * double(n) / sr, high = range.second * double(n) / sr, sum = 0.0;
    for (size_t bin = 0; bin < power.size(); bin++) {
        double k     = double(bin);
        double share = std::min(k + 0.5, high) - std::max(k - 0.5, low);
        if (share > 0.0) {
            sum += share * power[bin];
        }
    }
    return sum;
}

double power(const double* signal, size_t size, double sr, double hz)
{
    size_t              n = transform(hz, sr);
    std::vector<double> hann(n), power(n / 2, 0.0), re(n), im(n);
    double              frames = 0.0;
    for (size_t i = 0; i < n; i++) {
        hann[i] = 0.5 - 0.5 * cos(kTau * double(i) / double(n));
    }
    for (size_t start = 0; start + n <= size; start += n / 2) {
        for (size_t i = 0; i < n; i++) {
            re[i] = hann[i] * signal[start + i];
            im[i] = 0.0;
        }
        fft(re, im);
        for (size_t k = 0; k < power.size(); k++) {
            power[k] += re[k] * re[k] + im[k] * im[k];
        }
        frames += 1.0;
    }
    // the square of the window sums to 3n/8
    double scale = 2.0 / (double(n) * double(n) * 0.375 * frames);
    return scale * within(power, n, sr, edges(hz));
}

std::vector<double> filter(const double* signal, size_t size, double sr, double hz)
{
    size_t              n = nextPowerOfTwo(2 * size);
    std::vector<double> re(signal, signal + size), im(n, 0.0);
    re.resize(n, 0.0);
    fft(re, im);
    double                    middle  = centre(hz);
    std::pair<double, double> range   = edges(hz);
    double                    quality = middle / (range.second - range.first);
    // a real and even gain: the inverse is a second forward transform, of the
    // conjugate; twice the positive frequencies stand for both
    for (size_t k = 0; k < n; k++) {
        double gain = 0.0;
        if (k > 0 && k < n / 2) {
            double f    = double(k) * sr / double(n);
            double x    = quality * (f / middle - middle / f);
            double cube = x * x * x;
            gain        = 2.0 / (double(n) * sqrt(1.0 + cube * cube));
        }
        re[k] *= gain;
        im[k] *= -gain;
    }
    fft(re, im);
    re.resize(size);
    return re;
}

static double energy(const double* x, size_t size)
{
    double sum = 0.0;
    for (size_t i = 0; i < size; i++) {
        sum += x[i] * x[i];
    }
    return sum;
}

double t60(const double* signal, size_t size, double sr, size_t hop)
{
    const double nan   = std::numeric_limits<double>::quiet_NaN();
    size_t       start = 0;
    double       peak  = 0.0;
    for (size_t frame = 0; frame + hop <= size; frame += hop) {
        double mean = energy(signal + frame, hop) / double(hop);
        if (mean > peak) {
            start = frame;
            peak  = mean;
        }
    }
    const double* sound  = signal + start;
    size_t        length = size - start;
    size_t        tail   = std::min(std::max<size_t>(length / 10, 1), length);
    double        left   = energy(sound + length - tail, tail) / double(tail);
    if (!(peak > 0.0 && left <= peak * pow(10.0, -kFall / 10.0))) {
        return nan;
    }
    // the energy from each sample to the end
    std::vector<double> after(length);
    double              sum = 0.0;
    for (size_t i = length; i-- > 0;) {
        sum += sound[i] * sound[i];
        after[i] = sum;
    }
    // the line through its level from -5 to -35 dB
    double n = 0.0, st = 0.0, sl = 0.0, stt = 0.0, stl = 0.0;
    size_t first = length;
    for (size_t i = 0; i < length; i++) {
        double level = 10.0 * log10(after[i] / sum);
        if (level > -5.0) {
            continue;
        }
        if (level < -35.0) {
            break;
        }
        first    = std::min(first, i);
        double t = double(i - first);
        n += 1.0;
        st += t;
        sl += level;
        stt += t * t;
        stl += t * level;
    }
    double slope = (n * stl - st * sl) / (n * stt - st * st);
    return n >= 2.0 && slope < 0.0 ? -60.0 / slope / sr : nan;
}

}  // namespace bands
