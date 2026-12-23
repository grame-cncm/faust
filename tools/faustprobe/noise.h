/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// What a pitched sound holds beside its partials: --describe noise and
// noise-band:HZ. Nothing here knows a DSP. Port of the probe::noise module of
// faust-rs's faustprobe, which gives the same values.
//
// Power spectra of n samples, a power of two that holds 16 periods of the pitch
// asked, hop n/2, under the four-term Blackman-Harris window (F. J. Harris, On the
// use of windows for harmonic analysis with the discrete Fourier transform, Proc.
// IEEE 66, 1978: sidelobes under -92 dB). The pitch played at the middle of each is
// that of pitch.h, or the one asked where none is clear within 120 cents.
//
// The spectrum is cut into one stretch per harmonic of that pitch, half the pitch
// on each side. The strongest bin within an eighth of the pitch of the harmonic's
// place is a partial when it is more than 5 times (7 dB) the mean of the bins
// farther than 5 from it. The partial is then that bin and 5 on each side, under
// which the noise is that mean; all the rest is noise. What lies under half the
// pitch is noise too, but for the constant.
//
// What is not at a harmonic is noise: breath, bow and hiss, but also aliasing, the
// partials of a bell, a second note, and what a fast vibrato or a decay spreads
// beyond 5 bins. A pure tone reads under -75 dB, and white noise alone 0 dB within
// 0.5. A lone tone between two partials reads up to 5 dB high.

#ifndef __faustprobe_noise__
#define __faustprobe_noise__

#include <cstddef>
#include <vector>

#include "text.h"

namespace noise {

// The mean square under which a sound is silent (-120 dBFS).
constexpr double kSilent = 1e-12;

// The noise of a stretch.
struct Noise {
    double noise = 0.0;  // its mean square, in the band asked when one is
    double whole = 0.0;  // that of the sound, but for the constant
};

// The fewest samples a stretch needs for one spectrum at every pitch asked, Hz;
// absent when none of them is followed.
Optional<size_t> shortest(const std::vector<double>& asked, const Optional<double>& band, double sr);
// The noise of 'size' samples against the pitch asked at each of them, over it or
// in a third-octave band; absent when nothing could be read.
Optional<Noise>  split(const double* signal, const double* asked, size_t size, double sr,
                       const Optional<double>& band);

}  // namespace noise

#endif
