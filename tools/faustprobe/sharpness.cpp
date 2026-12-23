/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "sharpness.h"

#include <algorithm>
#include <cmath>
#include <limits>

using psychoacoustics::Spectrum;

static const double kPi       = 3.14159265358979323846264338327950288;
static const size_t kBands    = 28;  // the third-octave bands, 25 Hz to 12.5 kHz
static const size_t kLowBands = 11;  // the bands up to 250 Hz, which three critical bands gather
static const size_t kCriticalBands = 21;  // of the method, the last one empty
static const size_t kPattern = 240;  // samples of the specific loudness: every 0.1 Bark up to 24
// Brings the reference sound to 1 acum: DIN 45692 leaves it between 0.105 and 0.115.
static const double kScale = 0.11;
// The sample rate at which ISO 532-1 gives its filters.
static const double kFilterRate = 48000.0;

// Upper limits of the ranges of level of kLowCorrection, dB.
static const size_t kLowRangeCount             = 8;
static const double kLowRanges[kLowRangeCount] = {45.0, 55.0, 65.0, 71.0, 80.0, 90.0, 100.0, 120.0};

// Correction of the low bands after the equal-loudness contours, dB, by range of level.
static const double kLowCorrection[kLowRangeCount][kLowBands] = {
    {-32.0, -24.0, -16.0, -10.0, -5.0, 0.0, -7.0, -3.0, 0.0, -2.0, 0.0},
    {-29.0, -22.0, -15.0, -10.0, -4.0, 0.0, -7.0, -2.0, 0.0, -2.0, 0.0},
    {-27.0, -19.0, -14.0, -9.0, -4.0, 0.0, -6.0, -2.0, 0.0, -2.0, 0.0},
    {-25.0, -17.0, -12.0, -9.0, -3.0, 0.0, -5.0, -2.0, 0.0, -2.0, 0.0},
    {-23.0, -16.0, -11.0, -7.0, -3.0, 0.0, -4.0, -1.0, 0.0, -1.0, 0.0},
    {-20.0, -14.0, -10.0, -6.0, -3.0, 0.0, -4.0, -1.0, 0.0, -1.0, 0.0},
    {-18.0, -12.0, -9.0, -6.0, -2.0, 0.0, -3.0, -1.0, 0.0, -1.0, 0.0},
    {-15.0, -10.0, -8.0, -4.0, -2.0, 0.0, -3.0, -1.0, 0.0, -1.0, 0.0}};

// Per critical band, in dB: its level at the threshold in quiet, the transmission of the ear
// in a free field, and what brings the level of its third-octave band to the level of the
// critical band.
struct CriticalBand {
    double threshold;
    double ear;
    double width;
};
static const CriticalBand kCritical[kCriticalBands - 1] = {
    {30.0, 0.0, -0.25}, {18.0, 0.0, -0.6}, {12.0, 0.0, -0.8}, {8.0, 0.0, -0.8}, {7.0, 0.0, -0.5},
    {6.0, 0.0, 0.0},    {5.0, 0.0, 0.5},   {4.0, 0.0, 1.1},   {3.0, 0.0, 1.5},  {3.0, 0.0, 1.7},
    {3.0, -0.5, 1.8},   {3.0, -1.6, 1.8},  {3.0, -3.2, 1.7},  {3.0, -5.4, 1.6}, {3.0, -5.6, 1.4},
    {3.0, -4.0, 1.2},   {3.0, -1.5, 0.8},  {3.0, 2.0, 0.5},   {3.0, 5.0, 0.0},  {3.0, 12.0, -0.5}};

// Upper edges of the critical bands, Bark.
static const double kEdges[kCriticalBands] = {0.9,  1.8,  2.8,  3.5,  4.4,  5.4,  6.6,
                                              7.9,  9.2,  10.6, 12.3, 13.8, 15.2, 16.7,
                                              18.1, 19.3, 20.6, 21.8, 22.7, 23.6, 24.0};

// Lower limits of the ranges of specific loudness of kFalls, sone/Bark.
static const size_t kFallRangeCount              = 18;
static const double kFallRanges[kFallRangeCount] = {21.5, 18.0, 15.1, 11.5, 9.0,   6.1,
                                                    4.4,  3.1,  2.13, 1.36, 0.82,  0.42,
                                                    0.3,  0.22, 0.15, 0.1,  0.035, 0.0};

// How fast the specific loudness falls above a critical band, sone/Bark per Bark, by range of
// specific loudness and by band from the second to the ninth, which stands for those above it.
static const double kFalls[kFallRangeCount][8] = {{13.0, 8.2, 6.3, 5.5, 5.5, 5.5, 5.5, 5.5},
                                                  {9.0, 7.5, 6.0, 5.1, 4.5, 4.5, 4.5, 4.5},
                                                  {7.8, 6.7, 5.6, 4.9, 4.4, 3.9, 3.9, 3.9},
                                                  {6.2, 5.4, 4.6, 4.0, 3.5, 3.2, 3.2, 3.2},
                                                  {4.5, 3.8, 3.6, 3.2, 2.9, 2.7, 2.7, 2.7},
                                                  {3.7, 3.0, 2.8, 2.35, 2.2, 2.2, 2.2, 2.2},
                                                  {2.9, 2.3, 2.1, 1.9, 1.8, 1.7, 1.7, 1.7},
                                                  {2.4, 1.7, 1.5, 1.35, 1.3, 1.3, 1.3, 1.3},
                                                  {1.95, 1.45, 1.3, 1.15, 1.1, 1.1, 1.1, 1.1},
                                                  {1.5, 1.2, 0.94, 0.86, 0.82, 0.82, 0.82, 0.82},
                                                  {0.72, 0.67, 0.64, 0.63, 0.62, 0.62, 0.62, 0.62},
                                                  {0.59, 0.53, 0.51, 0.5, 0.42, 0.42, 0.42, 0.42},
                                                  {0.4, 0.33, 0.26, 0.24, 0.24, 0.22, 0.22, 0.22},
                                                  {0.27, 0.21, 0.2, 0.18, 0.17, 0.17, 0.17, 0.17},
                                                  {0.16, 0.15, 0.14, 0.12, 0.11, 0.11, 0.11, 0.11},
                                                  {0.12, 0.11, 0.1, 0.08, 0.08, 0.08, 0.08, 0.08},
                                                  {0.09, 0.08, 0.07, 0.06, 0.06, 0.06, 0.06, 0.05},
                                                  {0.06, 0.05, 0.03, 0.02, 0.02, 0.02, 0.02, 0.02}};

ThirdOctaves::ThirdOctaves(const Spectrum& spectrum)
{
    // the bilinear transform's frequency axis
    auto warp = [](double hz) { return tan(kPi * hz / kFilterRate); };
    for (size_t band = 0; band < kBands; band++) {
        double              center  = pow(10.0, double(band + 14) / 10.0);
        double              low     = warp(center * pow(10.0, -0.05));
        double              high    = warp(center * pow(10.0, 0.05));
        double              product = low * high, width = high - low;
        std::vector<double> response;
        for (size_t i = 0; i < spectrum.re.size(); i++) {
            double w     = warp(spectrum.hz(i));
            double ratio = (w * w - product) / (width * w);
            double cube  = ratio * ratio * ratio;
            response.push_back(1.0 / (1.0 + cube * cube));
        }
        fResponses.push_back(response);
    }
}

std::vector<double> ThirdOctaves::levels(const Spectrum& spectrum) const
{
    std::vector<double> levels;
    for (const std::vector<double>& response : fResponses) {
        double power = 0.0;
        for (size_t i = 0; i < response.size(); i++) {
            power +=
                response[i] * (spectrum.re[i] * spectrum.re[i] + spectrum.im[i] * spectrum.im[i]);
        }
        levels.push_back(10.0 * log10(power / psychoacoustics::kNoiseBandwidth));
    }
    return levels;
}

// The loudness of each critical band without what its neighbours spread over it, sone/Bark.
static std::vector<double> coreLoudness(const std::vector<double>& levels)
{
    // the bands up to 250 Hz, corrected, then gathered into three critical bands
    double gathered[3] = {0.0, 0.0, 0.0};
    for (size_t band = 0; band < kLowBands; band++) {
        double correction = 0.0;
        for (size_t range = 0; range < kLowRangeCount; range++) {
            if (levels[band] <= kLowRanges[range] - kLowCorrection[range][band]) {
                correction = kLowCorrection[range][band];
                break;
            }
        }
        gathered[band < 6 ? 0 : band < 9 ? 1 : 2] += pow(10.0, (levels[band] + correction) / 10.0);
    }
    std::vector<double> core(kCriticalBands, 0.0);
    for (size_t band = 0; band < kCriticalBands - 1; band++) {
        const CriticalBand& critical = kCritical[band];
        double level = band < 3 ? 10.0 * log10(gathered[band]) : levels[kLowBands + band - 3];
        level -= critical.ear;
        if (level > critical.threshold) {
            double over  = pow(10.0, (level - critical.width - critical.threshold) / 10.0);
            double value = 0.0635 * pow(10.0, 0.025 * critical.threshold) *
                           (pow(0.75 + 0.25 * over, 0.25) - 1.0);
            core[band] = std::max(value, 0.0);
        }
    }
    // the threshold falls steeply within the lowest band
    core[0] *= std::min(0.4 + 0.32 * pow(core[0], 0.2), 1.0);
    return core;
}

// Spreads each core loudness above its band: N' rises at once to a louder band, and falls to
// a softer one by the slopes of kFalls.
SpecificLoudness::SpecificLoudness(const std::vector<double>& levels)
{
    std::vector<double> core  = coreLoudness(levels);
    double              value = 0.0, z = 0.0;
    for (size_t band = 0; band < kCriticalBands; band++) {
        double edge = kEdges[band];
        while (z < edge) {
            double fall = 0.0, floorLevel = core[band];
            if (value <= core[band]) {
                value = core[band];
            } else {
                // the first range whose lower limit is under the value
                size_t range = 0;
                while (range < kFallRangeCount - 1 && kFallRanges[range] >= value) {
                    range++;
                }
                fall       = kFalls[range][std::min<size_t>(band > 0 ? band - 1 : 0, 7)];
                floorLevel = std::max(kFallRanges[range], core[band]);
            }
            // to the edge of the band, or to where the value reaches the floor of its range; a
            // flat stretch goes to the edge
            double next = edge, end = value - fall * (edge - z);
            if (fall > 0.0 && z + (value - floorLevel) / fall < edge) {
                next = z + (value - floorLevel) / fall;
                end  = floorLevel;
            }
            while (pattern.size() < kPattern) {
                double at = double(pattern.size() + 1) * 0.1;
                if (at > next + 1e-9) {
                    break;
                }
                pattern.push_back(value - fall * (at - z));
            }
            total += (value + end) / 2.0 * (next - z);
            value = end;
            z     = next;
        }
    }
}

double SpecificLoudness::weightedMoment() const
{
    double sum = 0.0;
    for (size_t i = 0; i < pattern.size(); i++) {
        double z = double(i + 1) * 0.1;
        double g = z > 15.8 ? 0.15 * exp(0.42 * (z - 15.8)) + 0.85 : 1.0;
        sum += pattern[i] * g * z * 0.1;
    }
    return sum;
}

double SpecificLoudness::acum(double moment, double loudness)
{
    return loudness > 0.0 ? kScale * moment / loudness : std::numeric_limits<double>::quiet_NaN();
}

double sharpness(const double* signal, size_t size, double sr, double spl)
{
    psychoacoustics::Analysis analysis(sr, spl);
    size_t                    frames = analysis.frames(size);
    if (frames == 0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    ThirdOctaves filters(analysis.frame(signal, 0));
    double       loudness = 0.0, moment = 0.0;
    for (size_t k = 0; k < frames; k++) {
        SpecificLoudness specific(filters.levels(analysis.frame(signal, k)));
        loudness += specific.total;
        moment += specific.weightedMoment();
    }
    return SpecificLoudness::acum(moment, loudness);
}
