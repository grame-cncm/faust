declare name "spectralVocoder";
declare description "A voice, at the input, opens the spectrum of a chord";
declare license "LGPL with exception";

// For instance: faust2jaqt spectralVocoder.dsp (or faust2jaqt -lang ocpp spectralVocoder.dsp, whose code is faster)

// spectral accepts several inputs: P receives the bins of each one, one spectrum after the
// other. Here the magnitudes of the first, the voice, multiply the bins of the second, a chord.

import("stdfaust.lib");

N = 1024;
R = 4;
M = N / 2;

note  = hslider("[0]note", 45, 30, 70, 1);
gain  = hslider("[1]gain[unit:dB]", -20, -60, 20, 0.1) : ba.db2linear;

chord = par(i, 4, os.sawtooth(ba.midikey2hz(note + ba.take(i + 1, (0, 7, 12, 16))))) :> /(4);

// The magnitudes of the voice are averaged over 2 W + 1 bins: what remains is the envelope of its
// spectrum, the vowels, and not its pitch
W = 4;

P = par(k, M + 1, magnitude), si.bus(N + 2) : average, si.bus(N + 2) : triplets : par(k, M + 1, apply)
with {
    magnitude(re, im) = sqrt(re * re + im * im);
    // several wires arriving at the same output of a route are added
    average = route(M + 1, M + 1, par(k, M + 1, par(j, 2 * W + 1, (near(k + j - W) + 1, k + 1)))) : par(k, M + 1, /(2 * W + 1));
    near(k) = max(0, min(M, k));
    // the envelope and the two parts of each bin of the chord, side by side
    triplets = route(3 * (M + 1), 3 * (M + 1),
                     par(k, M + 1, (k + 1, 3 * k + 1), (M + 2 + 2 * k, 3 * k + 2), (M + 3 + 2 * k, 3 * k + 3)));
    apply(e, re, im) = e * re, e * im;
};

process = _, chord : spectral(N, R, N / R, P) : *(gain) <: _, _;
