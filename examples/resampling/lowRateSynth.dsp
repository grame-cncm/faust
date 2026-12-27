declare name "lowRateSynth";
declare description "A synthesizer computed at a sixth of the sampling rate";
declare license "LGPL with exception";

// For instance: faust2jaqt lowRateSynth.dsp (or faust2jaqt -lang ocpp lowRateSynth.dsp, whose code is faster)

// downsampling(C) computes one sample of C out of N, and its outputs keep their values in
// between: six times less work. ma.SR is N times lower inside: the oscillators are in tune.
// The staircase has the brilliant images of the first samplers; the last filter removes them.

import("stdfaust.lib");

N = 6;

freq   = hslider("[0]freq[unit:Hz][scale:log]", 110, 40, 1000, 0.1);
gain   = hslider("[1]gain", 0.3, 0, 1, 0.01);
gate   = button("[2]gate");
detune = hslider("[3]detune", 0.004, 0, 0.02, 0.0001);
smooth = checkbox("[4]remove the images");

VOICES = 12;

synth = par(i, VOICES, os.sawtooth(freq * (1 + detune * (i - (VOICES - 1) / 2)))) :> /(VOICES)
      : fi.resonlp(300 + 2500 * env, 2, 1) : *(env * gain)
with {
    env = en.adsr(0.01, 0.4, 0.6, 0.6, gate);
};

process = N : downsampling(synth) <: select2(smooth, _, fi.lowpass(6, 0.4 * ma.SR / N)) <: _, _;
