/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "psychoacoustics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "analysis.h"

namespace psychoacoustics {

static const double kPi        = 3.14159265358979323846264338327950288;
static const double kLowestHz  = 20.0;
static const double kHighestHz = 20000.0;

size_t frameSamples(double sr)
{
    return std::max<size_t>(static_cast<size_t>(round(kFrameSeconds * sr)), 1);
}

double bark(double hz)
{
    double khz   = hz / 1000.0;
    double ratio = khz / 7.5;
    return 13.0 * atan(0.76 * khz) + 3.5 * atan(ratio * ratio);
}

double interpolate(const Table& table, double x)
{
    auto after = std::upper_bound(
        table.begin(), table.end(), x,
        [](double at, const std::pair<double, double>& point) { return at < point.first; });
    if (after == table.begin()) {
        return table.front().second;
    }
    const std::pair<double, double>& before = *(after - 1);
    if (after == table.end()) {
        return before.second;
    }
    return before.second +
           (after->second - before.second) * (x - before.first) / (after->first - before.first);
}

void inverseFft(std::vector<double>& re, std::vector<double>& im)
{
    fft(im, re);
}

Analysis::Analysis(double sr, double spl)
    : fLength(frameSamples(sr)), fBinHz(sr / double(fLength)), fWindow(fLength)
{
    size_t n    = fLength;
    fFirst      = static_cast<size_t>(ceil(kLowestHz / fBinHz));
    size_t last = std::min(static_cast<size_t>(floor(kHighestHz / fBinHz)), (n + 1) / 2 - 1);
    fEnd        = std::max(last + 1, fFirst);
    // a sinusoid of amplitude A on a bin gives A N 0.42 / 2; its RMS is A / sqrt(2)
    double scale = pow(10.0, spl / 20.0) * sqrt(2.0) / (double(n) * 0.42);
    for (size_t i = 0; i < n; i++) {
        double phase = 2.0 * kPi * double(i) / double(n);
        fWindow[i]   = scale * (0.42 - 0.5 * cos(phase) + 0.08 * cos(2.0 * phase));
    }
    for (size_t i = 0; i < std::max(n, fEnd); i++) {
        // n^2 reduced modulo 2N before it becomes an angle
        uint64_t square = (uint64_t(i) * uint64_t(i)) % (2 * uint64_t(n));
        double   angle  = -kPi * double(square) / double(n);
        fChirpRe.push_back(cos(angle));
        fChirpIm.push_back(sin(angle));
    }
    size_t size = 1;
    while (size < n + fEnd) {
        size *= 2;
    }
    fKernelRe.assign(size, 0.0);
    fKernelIm.assign(size, 0.0);
    for (size_t i = 0; i < fChirpRe.size(); i++) {
        if (i < fEnd) {
            fKernelRe[i] = fChirpRe[i];
            fKernelIm[i] = -fChirpIm[i];
        }
        if (i >= 1 && i < n) {
            fKernelRe[size - i] = fChirpRe[i];
            fKernelIm[size - i] = -fChirpIm[i];
        }
    }
    fft(fKernelRe, fKernelIm);
}

size_t Analysis::frames(size_t size) const
{
    return size < fLength ? 0 : (size - fLength) / std::max<size_t>(fLength / 2, 1) + 1;
}

Spectrum Analysis::frame(const double* signal, size_t k) const
{
    const double*       samples = signal + k * std::max<size_t>(fLength / 2, 1);
    size_t              size    = fKernelRe.size();
    std::vector<double> re(size, 0.0), im(size, 0.0);
    for (size_t i = 0; i < fLength; i++) {
        double x = samples[i] * fWindow[i];
        re[i]    = x * fChirpRe[i];
        im[i]    = x * fChirpIm[i];
    }
    fft(re, im);
    for (size_t i = 0; i < size; i++) {
        double a = re[i], b = im[i];
        re[i] = a * fKernelRe[i] - b * fKernelIm[i];
        im[i] = a * fKernelIm[i] + b * fKernelRe[i];
    }
    inverseFft(re, im);
    Spectrum spectrum;
    spectrum.binHz = fBinHz;
    spectrum.first = fFirst;
    for (size_t bin = fFirst; bin < fEnd; bin++) {
        spectrum.re.push_back((re[bin] * fChirpRe[bin] - im[bin] * fChirpIm[bin]) / double(size));
        spectrum.im.push_back((re[bin] * fChirpIm[bin] + im[bin] * fChirpRe[bin]) / double(size));
    }
    return spectrum;
}

}  // namespace psychoacoustics
