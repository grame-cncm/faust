/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Third-octave bands: the level in one (--describe band:HZ) and how long it
// rings (--describe t60:HZ). Nothing here knows a DSP. Port of the probe::bands
// module of faust-rs's faustprobe, which gives the same values.
//
// The bands are those of IEC 61260-1:2014, named by their nominal frequency:
// 1250 is centred on 1000 * 10^(1/10) = 1258.9 Hz. A band goes from its centre
// over 10^(1/20) to its centre times it: the bands touch, and the powers of all
// of them add up to that of the sound.
//
// - The level is the mean square of the sound in the band. It is read on power
//   spectra of a periodic Hann window, hop half of it, the transform being the
//   shortest power of two that puts 4 bins in the band. A bin that crosses an
//   edge counts for its share on each side.
// - The decay is the reverberation time of ISO 3382, T30: the energy left after
//   each instant (M. R. Schroeder, New method of measuring reverberation time,
//   JASA 37, 1965), from the loudest frame on; a line is fitted to its level
//   between -5 and -35 dB, and the time is what that line takes to fall by 60 dB.
//   NaN when the last tenth of the sound is not 50 dB below its loudest frame.
//   The band is taken by the magnitude of the third-order Butterworth band-pass
//   of the standard, without its phase. The filter rings too: a time shorter
//   than about 16 / (0.23 HZ) s is the filter's as much as the sound's.

#ifndef __faustprobe_bands__
#define __faustprobe_bands__

#include <cstddef>
#include <utility>
#include <vector>

namespace bands {

// The nominal frequencies, Hz, from 20 to 20000; those from 100 to 10000.
const std::vector<double>& nominal();
std::vector<double>        usual();
// The edges of the band of nominal frequency hz, Hz.
std::pair<double, double>  edges(double hz);
// The transform that reads the band, and so the fewest samples it needs.
size_t                     transform(double hz, double sr);
// The part of 'power', one value per bin of a transform of n samples, that lies
// between two frequencies.
double                     within(const std::vector<double>& power, size_t n, double sr,
                                  const std::pair<double, double>& range);
// The mean square of 'size' samples in the band.
double                     power(const double* signal, size_t size, double sr, double hz);
// The samples through the band.
std::vector<double>        filter(const double* signal, size_t size, double sr, double hz);
// How long they take to fall by 60 dB from their loudest frame of 'hop' samples,
// seconds; NaN when they do not fall enough.
double                     t60(const double* signal, size_t size, double sr, size_t hop);

}  // namespace bands

#endif
