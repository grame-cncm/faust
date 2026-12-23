/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "roughness.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "analysis.h"
#include "psychoacoustics.h"

using psychoacoustics::Spectrum;
using psychoacoustics::Table;

static const size_t kChannels = 47;
// Length of the transform that gives an envelope: at 5 Hz per bin, 40.96 kHz, the sample
// rate of Daniel & Weber (1997).
static const size_t kSynthesis = 8192;
// The modulation bins read, 15 to 645 Hz: under them, the 5 and 10 Hz of the window itself;
// above them H is 0.
static const size_t kModulationFirst = 3;
static const size_t kModulationEnd   = 130;
// Brings the reference tone to 1 asper. Daniel & Weber (1997) have 0.25.
static const double kScale = 0.2508;
// The depth of modulation (-120 dB) under which an envelope is still. A channel that holds a
// single component has none, but for what the rounding of the transforms leaves, near 1e-15:
// its correlation with a neighbour that does move is a number at random, which would reach
// the fourth decimal of the roughness and differ from a compiler to another.
static const double kStill = 1e-6;

// The transmission of the outer and middle ear, dB against Bark.
static const Table kA0 = {{0.0, 0.0},    {10.0, 0.0},   {12.0, 1.15},  {13.0, 2.31},  {14.0, 3.85},
                          {15.0, 5.62},  {16.0, 6.92},  {16.5, 7.38},  {17.0, 6.92},  {18.0, 4.23},
                          {18.5, 2.31},  {19.0, 0.0},   {20.0, -1.43}, {21.0, -2.59}, {21.5, -3.57},
                          {22.0, -5.19}, {22.5, -7.41}, {23.0, -11.3}, {23.5, -20.0}, {24.0, -40.0},
                          {25.0, -130.0}};

// The threshold in quiet, dB SPL against Bark.
static const Table kThreshold = {
    {0.0, 130.0}, {0.01, 70.0}, {0.17, 60.0}, {0.8, 30.0},  {1.0, 25.0},  {1.5, 20.0},  {2.0, 15.0},
    {3.3, 10.0},  {4.0, 8.1},   {5.0, 6.3},   {6.0, 5.0},   {8.0, 3.5},   {10.0, 2.5},  {12.0, 1.7},
    {13.3, 0.0},  {15.0, -2.5}, {16.0, -4.0}, {17.0, -3.7}, {18.0, -1.5}, {19.0, 1.4},  {20.0, 3.8},
    {21.0, 5.0},  {22.0, 7.5},  {23.0, 15.0}, {24.0, 48.0}, {24.5, 60.0}, {25.0, 130.0}};

// The weight g(z) of each critical band, at 0, 1, ... 24 Bark: Aures (1985), as Daniel &
// Weber (1997) use it.
static const double kG[25] = {0.15, 0.26, 0.38, 0.47, 0.54, 0.65, 0.76, 0.83, 0.9,
                              0.98, 0.98, 0.9,  0.8,  0.7,  0.62, 0.54, 0.49, 0.43,
                              0.39, 0.35, 0.3,  0.3,  0.3,  0.3,  0.3};

// The weight of a modulation frequency (Hz) in the channels up to 'last', counted from 1
// (Daniel & Weber 1997, figure 2).
struct ModulationWeight {
    size_t last;
    Table  curve;
};
static const std::vector<ModulationWeight> kH = {
    {4,
     {{0.0, 0.0},
      {17.0, 0.8},
      {23.0, 0.95},
      {25.0, 0.975},
      {32.0, 1.0},
      {37.0, 0.975},
      {48.0, 0.9},
      {67.0, 0.8},
      {90.0, 0.7},
      {114.0, 0.6},
      {171.0, 0.4},
      {206.0, 0.3},
      {247.0, 0.2},
      {294.0, 0.1},
      {358.0, 0.0}}},
    {15,
     {{0.0, 0.0},
      {32.0, 0.8},
      {43.0, 0.95},
      {56.0, 1.0},
      {69.0, 0.975},
      {92.0, 0.9},
      {120.0, 0.8},
      {142.0, 0.7},
      {165.0, 0.6},
      {231.0, 0.4},
      {277.0, 0.3},
      {331.0, 0.2},
      {397.0, 0.1},
      {502.0, 0.0}}},
    {20, {{0.0, 0.0},    {23.5, 0.4},  {34.0, 0.6},    {47.0, 0.8},   {56.0, 0.9},
          {63.0, 0.95},  {79.0, 1.0},  {100.0, 0.975}, {115.0, 0.95}, {135.0, 0.9},
          {159.0, 0.85}, {172.0, 0.8}, {194.0, 0.7},   {215.0, 0.6},  {244.0, 0.5},
          {290.0, 0.4},  {348.0, 0.3}, {415.0, 0.2},   {500.0, 0.1},  {645.0, 0.0}}},
    {41,
     {{0.0, 0.0},
      {19.0, 0.4},
      {44.0, 0.8},
      {52.5, 0.9},
      {58.0, 0.95},
      {75.0, 1.0},
      {101.5, 0.95},
      {114.5, 0.9},
      {132.5, 0.85},
      {143.5, 0.8},
      {165.5, 0.7},
      {197.5, 0.6},
      {241.0, 0.5},
      {290.0, 0.4},
      {348.0, 0.3},
      {415.0, 0.2},
      {500.0, 0.1},
      {645.0, 0.0}}},
    {47,
     {{0.0, 0.0},
      {15.0, 0.4},
      {41.0, 0.8},
      {49.0, 0.9},
      {53.0, 0.965},
      {64.0, 0.99},
      {71.0, 1.0},
      {88.0, 0.95},
      {94.0, 0.9},
      {106.0, 0.85},
      {115.0, 0.8},
      {137.0, 0.7},
      {180.0, 0.6},
      {238.0, 0.5},
      {290.0, 0.4},
      {348.0, 0.3},
      {415.0, 0.2},
      {500.0, 0.1},
      {645.0, 0.0}}},
};

// A component of the spectrum above the threshold.
struct Component {
    size_t bin;
    double re, im;
    double z;           // critical-band rate, Bark
    double level;       // dB SPL
    double upperSlope;  // fall of its excitation above it, dB per Bark
};

static std::vector<Component> audibleComponents(const Spectrum& spectrum)
{
    std::vector<Component> components;
    for (size_t i = 0; i < spectrum.re.size(); i++) {
        double hz    = spectrum.hz(i);
        double z     = psychoacoustics::bark(hz);
        double a0    = pow(10.0, psychoacoustics::interpolate(kA0, z) / 20.0);
        double re    = a0 * spectrum.re[i];
        double im    = a0 * spectrum.im[i];
        double level = 10.0 * log10(re * re + im * im);
        if (level > psychoacoustics::interpolate(kThreshold, z)) {
            double slope = std::max(24.0 + 230.0 / hz - 0.2 * level, 0.0);
            components.push_back({spectrum.first + i, re, im, z, level, slope});
        }
    }
    return components;
}

// The movement of one channel's envelope, weighted by H.
struct Movement {
    double              mean  = 0.0;  // of the envelope
    double              power = 0.0;  // mean square of the movement
    std::vector<double> re, im;       // its transform on the modulation bins

    double depth() const { return mean > 0.0 ? std::min(sqrt(power) / mean, 1.0) : 0.0; }
};

// The correlation coefficient of two movements, 0 when one is still.
static double correlation(const Movement& a, const Movement& b)
{
    double norm = sqrt(a.power * b.power);
    if (norm <= 0.0) {
        return 0.0;
    }
    double re = 0.0, im = 0.0;
    for (size_t k = 0; k < a.re.size(); k++) {
        re += a.re[k] * b.re[k];
        im += a.im[k] * b.im[k];
    }
    return 2.0 * (re + im) / norm;
}

// The envelope of a channel (counted from 1) over one frame.
static std::vector<double> envelope(const std::vector<Component>& components, size_t channel)
{
    double              lower          = double(channel) / 2.0 - 0.5;
    double              upper          = double(channel) / 2.0 + 0.5;
    double              lowerThreshold = psychoacoustics::interpolate(kThreshold, lower);
    double              upperThreshold = psychoacoustics::interpolate(kThreshold, upper);
    std::vector<double> re(kSynthesis, 0.0), im(kSynthesis, 0.0);
    for (const Component& c : components) {
        double fall = 0.0, threshold = -std::numeric_limits<double>::infinity();
        if (c.z > upper) {
            fall      = 27.0 * (c.z - upper);
            threshold = upperThreshold;
        } else if (c.z < lower) {
            fall      = c.upperSlope * (lower - c.z);
            threshold = lowerThreshold;
        }
        if (c.level - fall > threshold) {
            double gain = pow(10.0, -fall / 20.0);
            re[c.bin]   = gain * c.re;
            im[c.bin]   = gain * c.im;
        }
    }
    // only positive frequencies: the inverse transform is the analytic signal
    psychoacoustics::inverseFft(re, im);
    for (size_t i = 0; i < kSynthesis; i++) {
        re[i] = hypot(re[i], im[i]);
    }
    return re;
}

// The movement of a channel, from the transform of an envelope at the modulation bins k:
// x and y give twice its real and imaginary parts there.
template <class X, class Y>
static Movement movementOf(size_t channel, double sum, double binHz, X x, Y y)
{
    const Table* curve = &kH.back().curve;
    for (const ModulationWeight& weight : kH) {
        if (channel <= weight.last) {
            curve = &weight.curve;
            break;
        }
    }
    Movement movement;
    movement.mean = sum / double(kSynthesis);
    for (size_t k = kModulationFirst; k < kModulationEnd; k++) {
        double weight =
            psychoacoustics::interpolate(*curve, double(k) * binHz) / (2.0 * double(kSynthesis));
        double re = weight * x(k);
        double im = weight * y(k);
        movement.re.push_back(re);
        movement.im.push_back(im);
        movement.power += 2.0 * (re * re + im * im);
    }
    if (movement.depth() < kStill) {
        movement.power = 0.0;
    }
    return movement;
}

// The roughness of one frame (Daniel & Weber 1997) into 'value', false when nothing in it is
// audible.
static bool frameRoughness(const Spectrum& spectrum, double& value)
{
    std::vector<Component> components = audibleComponents(spectrum);
    if (components.empty()) {
        return false;
    }
    // two channels per transform: a real envelope in each part
    std::vector<Movement> movements;
    for (size_t channel = 1; channel <= kChannels; channel += 2) {
        std::vector<double> re = envelope(components, channel);
        std::vector<double> im = channel < kChannels ? envelope(components, channel + 1)
                                                     : std::vector<double>(kSynthesis, 0.0);
        fft(re, im);
        const size_t n = kSynthesis;
        movements.push_back(movementOf(
            channel, re[0], spectrum.binHz, [&](size_t k) { return re[k] + re[n - k]; },
            [&](size_t k) { return im[k] - im[n - k]; }));
        if (channel < kChannels) {
            movements.push_back(movementOf(
                channel + 1, im[0], spectrum.binHz, [&](size_t k) { return im[k] + im[n - k]; },
                [&](size_t k) { return re[n - k] - re[k]; }));
        }
    }
    // together[i]: the channels i and i + 2, one Bark apart
    std::vector<double> together;
    for (size_t i = 0; i + 2 < kChannels; i++) {
        together.push_back(correlation(movements[i], movements[i + 2]));
    }
    double sum = 0.0;
    for (size_t i = 0; i < kChannels; i++) {
        double below  = i >= 2 ? together[i - 2] : 1.0;
        double above  = i < together.size() ? together[i] : 1.0;
        double z      = double(i + 1) / 2.0;
        size_t low    = static_cast<size_t>(z);
        double weight = kG[low] + (kG[low + 1] - kG[low]) * (z - double(low));
        double moved  = movements[i].depth() * below * above;
        sum += weight * (moved * moved);
    }
    value = kScale * sum;
    return true;
}

double roughness(const double* signal, size_t size, double sr, double spl)
{
    psychoacoustics::Analysis analysis(sr, spl);
    size_t                    frames  = analysis.frames(size);
    double                    total   = 0.0;
    bool                      audible = false;
    for (size_t k = 0; k < frames; k++) {
        double value;
        if (frameRoughness(analysis.frame(signal, k), value)) {
            audible = true;
            total += value;
        }
    }
    return audible ? total / double(frames) : std::numeric_limits<double>::quiet_NaN();
}
