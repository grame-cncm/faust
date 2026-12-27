declare name "spectralFreeze";
declare description "Holds a sound: its spectrum at the moment the box is checked, for as long as wanted";
declare license "LGPL with exception";

// For instance: faust2jaqt spectralFreeze.dsp (or faust2jaqt -lang ocpp spectralFreeze.dsp, whose code is faster)

// The magnitudes of the bins are held; their phases are drawn anew at each frame, so that
// nothing repeats: the sound becomes a still texture. Checked later, the box catches another.

import("stdfaust.lib");

N = 2048;
R = 4;

freeze = checkbox("[0]freeze");
gain   = hslider("[1]level of the texture[unit:dB]", 6, -40, 12, 0.1) : ba.db2linear;

BINS = N / 2 + 1;

bin(k, re, im) = select2(freeze, re, mag * cos(phase)), select2(freeze, im, mag * sin(phase))
with {
    now   = sqrt(re * re + im * im);
    held  = \(h).(select2(freeze, now, h)) ~ _;
    mag   = held * gain;
    // one random integer per frame, scattered over the bins by a multiplier that is not
    // proportional to k: phases proportional to k would be a delay, the frame would be a pulse
    phase  = ma.PI * (random * (1013 * k * k + 211 * k + 1)) / 2147483648.0;
    random = +(12345) ~ *(1103515245);
};

process = par(c, 2, spectral(N, R, N / R, par(k, BINS, bin(k))));
