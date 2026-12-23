/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Clicks: --describe click and click-at. Nothing here knows a DSP. Port of the
// probe::clicks module of faust-rs's faustprobe, which gives the same values.
//
// A click is a jump of a sound or of its slope that nothing around it explains.
// The second difference |x[n+1] - 2 x[n] + x[n-1]| of an output is compared with
// the largest one from 2 to 50 ms before and after, or with 1e-5 (-100 dBFS) where
// the sound is quieter. A sound that repeats at 20 Hz or more, however sharp its
// edges, has the same jumps around and reads about 0 dB, a noise 1 to 4 dB; a
// cut, a step or a corner in a smooth sound reads tens of dB.
//
// Jumps that repeat within 50 ms hide one another. The onset of a struck sound is
// a corner, and reads as one: measure after it. What happens at the first and the
// last sample of the window is not seen.

#ifndef __faustprobe_clicks__
#define __faustprobe_clicks__

#include <cstddef>
#include <vector>

#include "audio.h"
#include "text.h"

namespace clicks {

// The fewest samples of a window whose clicks have surroundings.
size_t              shortest(double sr);
// At each sample, how many times its jump is the largest around it, the outputs'
// largest.
std::vector<double> track(const Channels& channels, double sr);
// The largest ratio of a stretch of track(), dB.
double              largest(const double* ratios, size_t size);
// Where its click is, in samples: the first of its largest ratios, but for the
// last digits. Absent under 6 dB, when there is none.
Optional<size_t>    place(const double* ratios, size_t size);

}  // namespace clicks

#endif
