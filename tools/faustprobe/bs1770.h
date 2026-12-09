/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// ITU-R BS.1770 loudness and true peak, and the EBU R 128 measures built on
// them: what --describe lufs, lufs-momentary, lufs-short, lra, sample-peak,
// true-peak computes. Nothing here knows a DSP. Port of the probe::bs1770
// module of faust-rs's faustprobe, which gives the same values.
//
// References:
// - ITU-R BS.1770-5 (11/2023): K-weighting, the 400 ms gating blocks with 75 %
//   overlap, the absolute (-70 LUFS) and relative (-10 LU) gates, the channel
//   weights, true peak by oversampling (Annex 2).
// - EBU Tech 3341 (2023): momentary (0.4 s) and short-term (3 s) loudness,
//   ungated, and the test signals of its Table 1 (tests/unit.cpp).
// - EBU Tech 3342 (2023): loudness range, from 3 s short-term values sampled
//   every 100 ms, gates -70 LUFS and -20 LU, 10th to 95th percentile by nearest
//   rank (its MATLAB reference).
// - libebur128 (MIT): the analog constants of the K-weighting biquads, which
//   give the 48 kHz coefficients BS.1770 publishes and every other rate by the
//   bilinear transform; the 100 ms step round(sr / 10); the 49-tap
//   Hann-windowed sinc interpolator and its oversampling factors.
//
// Every loudness is -0.691 + 10 log10 of a weighted sum over the outputs of
// K-weighted mean squares. That sum is linear in the per-sample weighted power
// p(t) = sum_i G_i y_i(t)^2, so the outputs are collapsed into p once
// (weightedPower) and every measure reads p. The K-weighting starts from zero
// state on the first sample it is given: callers pass the measured window.

#ifndef __faustprobe_bs1770__
#define __faustprobe_bs1770__

#include <cstddef>
#include <vector>

#include "audio.h"

namespace bs1770 {

constexpr double kAbsoluteGate    = -70.0;  // LUFS, integrated loudness and LRA
constexpr double kRelativeGate    = -10.0;  // LU, integrated loudness
constexpr double kLraRelativeGate = -20.0;  // LU, loudness range
constexpr size_t kBlockSteps      = 4;      // a momentary block, in 100 ms steps
constexpr size_t kShortTermSteps  = 30;     // a short-term window, in 100 ms steps
// Centre frequency of the K-weighting shelf, Hz: a sample rate must exceed twice this.
constexpr double kShelfHz = 1681.974450955533;

// A second-order section, a[0] = 1.
struct Biquad {
    double b[3];
    double a[3];
    // Filters x in place from zero state (transposed direct form II).
    void run(std::vector<double>& x) const;
};

// The two K-weighting stages at one sample rate: the high shelf, then the RLB high-pass.
struct KWeighting {
    Biquad shelf;
    Biquad highpass;
    explicit KWeighting(double sr);
    std::vector<double> apply(const std::vector<double>& x) const;
};

// The 100 ms step at sr, whole samples.
size_t stepSamples(double sr);
// -0.691 + 10 log10(power), -inf for zero.
double lufsOf(double power);
// sum_i G_i y_i(t)^2, y_i being output i K-weighted at sr; an output of weight 0 is not filtered.
std::vector<double> weightedPower(const Channels& channels, double sr, const std::vector<double>& weights);
// Integrated loudness, LUFS: 400 ms blocks every 100 ms, gates -70 LUFS and -10 LU, both
// strict; -inf when no block passes the absolute gate.
double integrated(const std::vector<double>& power, double sr);
// The largest loudness of a window of len samples at every sample offset, ungated, LUFS;
// -inf for a silent window or one shorter than len.
double maxSliding(const std::vector<double>& power, size_t len);
// Loudness range of Tech 3342, LU; NaN when no value passes the gates.
double loudnessRange(const std::vector<double>& power, double sr);
// The largest sample magnitude over every output, dBFS.
double samplePeak(const Channels& channels);
// The oversampling factor of truePeak: 4 below 96 kHz, 2 below 192 kHz, 1 above.
size_t oversampling(double sr);
// True peak of Annex 2 over every output, dBTP. An interpolated point counts only where the
// filter's support lies wholly within the window: a window cut mid-signal would otherwise
// ring (Gibbs). Never below samplePeak.
double truePeak(const Channels& channels, double sr);

}  // namespace bs1770

#endif
