/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Roughness: the sensation of beats too fast to be followed, from about 20 to
// 250 Hz, in asper. What --describe roughness computes. Nothing here knows a
// DSP. Port of the probe::roughness module of faust-rs's faustprobe, which
// gives the same values.
//
// The definition is the published one of Daniel & Weber (1997), cited in full
// below. One asper is the roughness of a 1 kHz tone at 60 dB SPL, fully
// modulated in amplitude at 70 Hz.
//
// References:
// - P. Daniel, R. Weber, Psychoacoustical roughness: implementation of an
//   optimized model, Acustica united with Acta Acustica 83 (1997) 113-123: the
//   model below, after W. Aures (1985).
// - E. Terhardt, Calculating virtual pitch, Hearing Research 1 (1979): the
//   slopes of the excitation.
// - H. Fastl, E. Zwicker, Psychoacoustics: facts and models (2007), ch. 11: the
//   unit, the measured roughness tests/unit.cpp compares with, the transmission
//   of the outer and middle ear a0.
// - SQAT (MIT), Roughness_Daniel1997, and MoSQITo (Apache-2.0), roughness_dw:
//   where the model and the curves of the paper were read, as tables of numbers,
//   with SQAT's correction of September 2026 (g(z) weighs the roughness, not its
//   square root). No code is taken from either.
//
// Definition, on each frame of psychoacoustics.h (200 ms, every 100 ms):
//
// 1. Every component of the spectrum is weighted by a0; those under the
//    threshold in quiet are dropped.
// 2. 47 channels, one Bark wide, every half Bark. A channel receives the
//    components of its band as they are, and those outside it lowered by the
//    slopes of the excitation up to its nearest edge: 27 dB per Bark from
//    above, 24 + 230/f - 0.2 L dB per Bark from below.
// 3. The envelope of each channel, and its mean h0. Its movement from 15 Hz up
//    is weighted by H(fmod), a band-pass that depends on the channel: highest
//    near 30 Hz in the low channels, near 70 Hz above 1 kHz. The RMS of what is
//    left, over h0, is the modulation depth m, at most 1.
// 4. The correlation k of that movement with the one of the channels one Bark
//    below and above: a modulation counts when neighbours move together. That
//    is what tells it from noise, whose channels each have their own. A channel
//    that does not move correlates with none.
// 5. The roughness of a channel is g(z) (m k_below k_above)^2, and the roughness
//    of the frame the sum over the channels, scaled to the asper.
//
// Where it departs from Daniel & Weber (1997): the envelope is the magnitude of
// the analytic signal, not the rectified signal: |sin| moves at twice the
// frequency of the sine, which read as 0.08 asper in a steady 100 Hz tone. The
// two agree above 250 Hz. H is read in five tables, for the channels 1-4, 5-15,
// 16-20, 21-41 and 42-47, as in the two implementations cited.

#ifndef __faustprobe_roughness__
#define __faustprobe_roughness__

#include <cstddef>

// The roughness of the samples at sr, asper, by the published definition of
// Daniel & Weber (1997): the mean over the frames, an inaudible one counting 0;
// NaN when none is audible or there are fewer samples than a frame. A signal of
// RMS 1 is heard at spl dB SPL.
double roughness(const double* signal, size_t size, double sr, double spl);

#endif
