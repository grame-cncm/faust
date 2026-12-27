declare name "spectralDenoiser";
declare description "Learns the spectrum of a background noise, then removes it";
declare license "LGPL with exception";

// For instance: faust2jaqt spectralDenoiser.dsp (or faust2jaqt -lang ocpp spectralDenoiser.dsp, whose code is faster)

// Press 'learn' while the noise is alone. In P, time is counted in frames: the maximum below is
// a maximum over the frames, one for each bin.

import("stdfaust.lib");

N = 1024;
R = 4;

learn  = button("[0]learn");
amount = hslider("[1]amount", 1.5, 0, 4, 0.01);
least  = hslider("[2]least gain[unit:dB]", -30, -80, 0, 1) : ba.db2linear;

bin(re, im) = re * gain, im * gain
with {
    mag     = sqrt(re * re + im * im);
    start   = learn > learn';
    // the largest magnitude seen since the button was pressed, as long as it is
    profile = \(p).(select2(learn, p, max(mag, p * (1 - start)))) ~ _;
    // the magnitude of the noise is subtracted, and the gain is smoothed over the frames
    gain    = max(least, (mag - amount * profile) / max(mag, 1e-9)) : si.smooth(0.5);
};

process = par(c, 2, spectral(N, R, N / R, par(k, N / 2 + 1, bin)));
