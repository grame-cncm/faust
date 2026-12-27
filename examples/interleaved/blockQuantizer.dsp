declare name "blockQuantizer";
declare description "Few bits per sample, and a scale factor per frame, as in the early digital broadcasting";
declare license "LGPL with exception";

// For instance: faust2jaqt blockQuantizer.dsp (or faust2jaqt -lang ocpp blockQuantizer.dsp, whose code is faster)

// The samples of a frame share a scale factor, their largest magnitude, and each one is rounded
// to a few bits relative to it: the principle of NICAM. The noise follows the level of the
// sound, frame by frame. Compare with the same number of bits without a scale factor.

import("stdfaust.lib");

N = 32;

bits   = hslider("[1]bits", 4, 2, 12, 1);
scaled = checkbox("[0]scale factors");

levels = 2 ^ (bits - 1);
quantize(scale, x) = rint(x / scale * levels) / levels * scale;

frame = si.bus(N) <: (par(i, N, abs) : ba.parallelMax(N) : max(1e-6) <: si.bus(N)), si.bus(N)
      : ro.interleave(N, 2) : par(i, N, quantize);

quantizer = _ <: select2(scaled, quantize(1), interleaved(1, 1, frame));

process = quantizer, quantizer;
