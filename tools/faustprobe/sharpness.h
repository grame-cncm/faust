/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Sharpness: how much of a sound's loudness lies high, in acum. What --describe
// sharpness computes. Nothing here knows a DSP. Port of the probe::sharpness
// module of faust-rs's faustprobe, which gives the same values.
//
// One acum is the sharpness of a band of noise one critical band wide around
// 1 kHz, at 60 dB SPL.
//
// References:
// - DIN 45692:2009, Measurement technique for the simulation of the auditory
//   sensation of sharpness: the weighting below, and the 41 test sounds of its
//   tables A.2 and A.3, which tests/unit.cpp synthesizes.
// - ISO 532-1:2017, Methods for calculating loudness - Part 1: Zwicker method,
//   stationary sounds in a free field: the specific loudness, and its tables,
//   after the program of E. Zwicker, H. Fastl, U. Widmann, K. Kurakata,
//   S. Kuwano, S. Namba, Program for calculating loudness according to DIN
//   45631, J. Acoust. Soc. Japan (E) 12 (1991).
// - MoSQITo (Apache-2.0), loudness_zwst, and SQAT, Sharpness_DIN45692: where the
//   tables of the two standards were read, as numbers. No code is taken from
//   either.
//
// Definition, on each frame of psychoacoustics.h (200 ms, every 100 ms):
//
// 1. The levels of the 28 third-octave bands from 25 Hz to 12.5 kHz, from the
//    power of the bins through the response of the filters of ISO 532-1
//    (third-order Butterworth band-passes designed at 48 kHz).
// 2. The specific loudness N'(z), sone per Bark every 0.1 Bark up to 24, and its
//    integral, the loudness N: ISO 532-1.
// 3. S = 0.11 integral(N'(z) g(z) z dz) / N, with g(z) = 1 up to 15.8 Bark
//    (3.1 kHz) and 0.15 exp(0.42 (z - 15.8)) + 0.85 above: DIN 45692.
//
// The two integrals are summed over the frames before the division, so that a
// frame counts by its loudness and the silence after a note not at all.
//
// The standard measures stationary sounds; here each frame is taken for one. It
// allows 5 % on its test sounds: this is within 4 % on all of them.

#ifndef __faustprobe_sharpness__
#define __faustprobe_sharpness__

#include <cstddef>
#include <vector>

#include "psychoacoustics.h"

// The sharpness of the samples at sr, acum; NaN when they have no loudness or are fewer than
// a frame. A signal of RMS 1 is heard at spl dB SPL.
double sharpness(const double* signal, size_t size, double sr, double spl);

// The third-octave filters of ISO 532-1, as power responses on the bins of a spectrum.
class ThirdOctaves {
   private:
    std::vector<std::vector<double>> fResponses;

   public:
    explicit ThirdOctaves(const psychoacoustics::Spectrum& spectrum);
    // The levels of the bands, dB SPL.
    std::vector<double> levels(const psychoacoustics::Spectrum& spectrum) const;
};

// The specific loudness of ISO 532-1, from the levels of the third-octave bands.
struct SpecificLoudness {
    double              total = 0.0;  // its integral, the loudness, sone
    std::vector<double> pattern;      // its values at 0.1, 0.2, ... 24 Bark, sone/Bark

    explicit SpecificLoudness(const std::vector<double>& levels);
    // The integral of N'(z) g(z) z of DIN 45692.
    double weightedMoment() const;
    // The sharpness, acum: the moment over the loudness, scaled.
    static double acum(double moment, double loudness);
};

#endif
