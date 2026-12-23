/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Slow modulations: --describe vibrato, vibrato-rate, tremolo and tremolo-rate.
// Nothing here knows a DSP. Port of the probe::modulation module of faust-rs's
// faustprobe, which gives the same values.
//
// What moves is read every 5 ms: for the vibrato, the pitch played, in cents from
// the pitch asked (the windows of pitch.h that have a clear one within 120
// cents); for the tremolo, the level in dB, the mean square under a Hann window of
// 20 ms, no lower than 60 dB under the loudest.
//
// The straight line that fits it best is removed (a glide, a decay), then the
// sinusoid is found that explains the most of it, under a Hann window over the
// stretch, from 0.5 to 20 Hz, with at least two cycles in the stretch and at most
// three quarters of one in a window (14 Hz for a note of 41 Hz). The depth is
// its amplitude, half of what it moves from end to end, corrected for what the
// windows smooth; the rate its frequency, Hz. A gain 1 + m sin has a level that
// moves by 17.37 (1 - sqrt(1 - m^2)) / m dB: 0.87 dB for m = 0.1.

#ifndef __faustprobe_modulation__
#define __faustprobe_modulation__

#include <cstddef>
#include <vector>

#include "text.h"

namespace modulation {

// A sinusoid.
struct Modulation {
    double depth;  // NaN when fewer than half of the windows can be read, or nothing moves
    double rate;   // NaN also when the depth is under 1 cent or 0.1 dB
};

// The fewest samples of a stretch for a tremolo, and for a vibrato around the
// pitches asked, Hz: absent when none of them is followed.
size_t           shortest(double sr);
Optional<size_t> shortestVibrato(const std::vector<double>& asked, double sr);
// Around the pitch asked at each sample, cents.
Modulation       vibrato(const double* signal, const double* asked, size_t size, double sr);
// Of the level, dB.
Modulation       tremolo(const double* signal, size_t size, double sr);

}  // namespace modulation

#endif
