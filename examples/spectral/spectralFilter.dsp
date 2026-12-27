declare name "spectralFilter";
declare description "A band-pass filter with vertical slopes, drawn on the spectrum";
declare license "LGPL with exception";

// For instance: faust2jaqt spectralFilter.dsp (or faust2jaqt -lang ocpp spectralFilter.dsp, whose code is faster)

// spectral(N, R, d, P) cuts the signal into windowed frames of N samples, R of them covering
// each instant, and gives their spectrum to P, once per frame: N/2 + 1 bins, from 0 to half the
// sampling rate, each one being two wires, its real part and its imaginary part. The spectrum
// that comes out of P is turned back into sound, d samples after the end of the frame; the
// computation of a frame is spread over these d samples. The latency is N + d - 1 samples.

import("stdfaust.lib");

N = 2048;
R = 4;

low    = hslider("[0]low[unit:Hz][scale:log]", 300, 20, 20000, 1);
high   = hslider("[1]high[unit:Hz][scale:log]", 3000, 20, 20000, 1);
reject = checkbox("[2]reject the band");

P = par(k, N / 2 + 1, *(gain(k)), *(gain(k)))
with {
    freq(k) = k * ma.SR / N;
    gain(k) = ((freq(k) >= low) & (freq(k) <= high)) != reject;
};

process = par(c, 2, spectral(N, R, N / R, P));
