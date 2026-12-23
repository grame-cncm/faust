// eight harmonics at a MIDI key, detuned by a number of cents
SR = fconstant(int fSamplingFreq, <math.h>);
key = hslider("key", 69, 0, 127, 0.01);
cents = hslider("cents", 0, -200, 1200, 1);
f = 440 * pow(2, (key - 69) / 12 + cents / 1200);
phase = (+(f / SR) : fr) ~ _ with { fr(x) = x - floor(x); };
process = par(i, 8, sin(6.283185307179586 * (i + 1) * phase) / (i + 1)) :> *(0.2);
