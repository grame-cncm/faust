declare name "guitarCabinet";
declare description "A guitar amplifier: a distortion computed at four times the sampling rate, then the response of a loudspeaker cabinet";
declare license "LGPL with exception";

// Needs '-lang ocpp', and files at run time, for instance:
//     faust2jaqt -convolve -lang ocpp guitarCabinet.dsp

// A cabinet is a short response: 2048 samples are enough. The two of the menu are computed by
// make-responses.py; the measured ones that guitarists exchange can take their place.

import("stdfaust.lib");

drive  = hslider("[0]drive[unit:dB]", 25, 0, 60, 0.1) : ba.db2linear : si.smoo;
bass   = hslider("[1]bass[unit:dB]", 0, -15, 15, 0.1);
treble = hslider("[2]treble[unit:dB]", 0, -15, 15, 0.1);
level  = hslider("[3]level[unit:dB]", -18, -60, 6, 0.1) : ba.db2linear : si.smoo;

// The bias makes the distortion asymmetric, hence the even harmonics
stage = 4, _ : upsampling(antialias : +(0.2) : ma.tanh : antialias)
with {
    antialias = fi.lowpass(6, 16000);
};

amplifier = fi.highpass(1, 120) : *(drive) : stage : fi.dcblocker : fi.low_shelf(bass, 250) : fi.high_shelf(treble, 2500);

process = amplifier : convolve("cabinet[url:{'combo.wav';'stack.wav'}]", 1, 2048) : *(level) <: _, _;
