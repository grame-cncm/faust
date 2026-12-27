declare name "reversedGrains";
declare description "Each grain of the sound is played backwards";
declare license "LGPL with exception";

// For instance: faust2jaqt reversedGrains.dsp (or faust2jaqt -lang ocpp reversedGrains.dsp, whose code is faster)

// interleaved(1, 1, C) cuts the signal into frames of N samples, N being the number of inputs
// of C, and gives them together to C, once per frame. A circuit that crosses its N wires is a
// circuit that reverses time.

import("stdfaust.lib");

N = 2048;

wet = hslider("wet", 1, 0, 1, 0.01) : si.smoo;

// A frame reversed under a Hann window
grain = interleaved(1, 1, ro.cross(N) : par(i, N, *(window(i))))
with {
    window(i) = 0.5 - 0.5 * cos(2 * ma.PI * i / N);
};

// Two sequences of grains half a frame apart: the sum of their windows is 1
reversed = _ <: grain, (@(N / 2) : grain) :> _;

process = par(c, 2, _ <: *(1 - wet), (reversed : *(wet)) :> _);
