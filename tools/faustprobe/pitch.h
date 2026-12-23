/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/


// The pitch a render plays against the one it is asked: --describe pitch and
// clarity. Nothing here knows a DSP. Port of the probe::pitch module of
// faust-rs's faustprobe, which gives the same values.
//
// Every 5 ms from the start of a stretch, a window of max(18 ms, 2.2 periods)
// is compared with the sound k periods later, k periods lasting at least 2.5 ms
// (one below 400 Hz, five at most). The comparison is the normalised square
// difference of P. McLeod and G. Wyvill, A smarter way to find pitch,
// Proceedings of the ICMC (2005), the means removed:
//
//   d(lag) = 1 - 2 cov(x, x_lag) / (var(x) + var(x_lag))
//
// 0 when the sound repeats exactly, 1 when the two have nothing in common. A
// noise N dB under a periodic sound reads 1 / (1 + 10^(N/10)).
//
// - The pitch is the lag of the deepest dip of d within 120 cents of the period
//   asked, interpolated by a parabola, in cents from the pitch asked at the
//   middle of what is compared. A sound an octave above repeats at that period
//   too: when 1/2, 1/3 or 1/5 of the period does as well, within 0.02, the sound
//   plays that harmonic and its cents say so (+1200, ...).
// - Its clarity is 1 - d there, 0 when no dip is found: a noise, a silence
//   between two sounds, or a pitch more than 120 cents away.
//
// What cannot be compared is left out, and counts for nothing: a window below
// -120 dBFS, one asked no pitch from 20 Hz to 5 kHz, and one within which the
// pitch asked moves by more than 50 cents (two notes would be mixed).

#ifndef __faustprobe_pitch__
#define __faustprobe_pitch__

#include <cstddef>
#include <utility>
#include <vector>

#include "text.h"

namespace pitch {

// Seconds between two windows.
constexpr double kHopSeconds = 0.005;

// One window's pitch.
struct Frame {
    size_t start   = 0;    // its first sample
    double cents   = 0.0;  // from the pitch asked; NaN when no dip is found
    double clarity = 0.0;  // 1 for a periodic sound, 0 for one that does not repeat

    // Whether it has a clear pitch around the one asked, no harmonic of it.
    bool isNear() const;
};

// Cents as a ratio of frequencies.
double                    ratio(double cents);
// Whether a pitch asked is followed.
bool                      isFollowed(double hz);
// Whether the pitches asked stay within 50 cents of the first.
bool                      isSteady(const double* asked, size_t size);
// The seconds a window at the pitch asked lasts, and those between the two sounds it
// compares.
std::pair<double, double> spans(double asked, double sr);
// The pitch played in the middle of 'size' samples, Hz: that of the window there, or the
// one asked when it has no clear one around it.
double                    atTheMiddle(const double* signal, const double* asked, size_t size, double sr);

// The fewest samples a stretch needs for one window of every pitch asked, Hz;
// absent when none of them is followed.
Optional<size_t>   shortest(const std::vector<double>& asked, double sr);
// The pitch of 'size' samples, every 5 ms, against the pitch asked at each of
// them, Hz. The windows left out are not in the result.
std::vector<Frame> track(const double* signal, const double* asked, size_t size, double sr);
// The median of the cents of the windows of clarity 0.8 or more; NaN without one.
double             cents(const std::vector<Frame>& frames);
// The mean clarity; NaN when every window is left out.
double             clarity(const std::vector<Frame>& frames);

}  // namespace pitch

#endif
