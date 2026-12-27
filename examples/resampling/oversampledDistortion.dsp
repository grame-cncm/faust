declare name "oversampledDistortion";
declare description "A distortion computed at four times the sampling rate, against the same one at the sampling rate";
declare license "LGPL with exception";

// For instance: faust2jaqt oversampledDistortion.dsp (or faust2jaqt -lang ocpp oversampledDistortion.dsp, whose code is faster)

// A distortion creates harmonics; those above half the sampling rate fold back into the audible
// range, out of tune. upsampling(C) computes N samples of C for each sample outside: the first
// input is N, a constant, and ma.SR is N times higher inside, so that the filters are right.
//
// Play the sine at a high pitch, and compare the two sounds.

import("stdfaust.lib");

N = 4;

drive = hslider("[1]drive[unit:dB]", 30, 0, 60, 0.1) : ba.db2linear : si.smoo;
test  = checkbox("[2]test tone");
freq  = hslider("[3]frequency of the tone[unit:Hz][scale:log]", 2500, 100, 10000, 1) : si.smoo;
over  = checkbox("[0]oversampled");

distortion = *(drive) : ma.tanh;

// Inside, an input keeps its value for N samples: the first filter removes the images of its
// spectrum. The second one removes what would fold back when one sample out of N is kept.
oversampled = N, _ : upsampling(antialias : distortion : antialias)
with {
    antialias = fi.lowpass(8, 18000);
};

process = select2(test, _, os.osc(freq)) <: select2(over, distortion, oversampled) : *(0.3) <: _, _;
