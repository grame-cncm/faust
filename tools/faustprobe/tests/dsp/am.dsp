// The tone that defines the asper: 1 kHz at 60 dB SPL (-34 dBFS), fully modulated in
// amplitude at 70 Hz.
SR = fconstant(int fSamplingFreq, <math.h>);
n = (+(1) ~ _) - 1;
wave(f) = sin(6.283185307179586 * f * n / SR);
fm = hslider("fm", 70, 0, 1000, 1);
fc = hslider("fc", 1000, 20, 20000, 1);
depth = hslider("depth", 1, 0, 1, 0.01);
level = hslider("level", -34, -120, 20, 0.1);
gain = pow(10, level / 20) / sqrt(0.5 * (1 + depth * depth / 2));
process = gain * wave(fc) * (1 + depth * wave(fm));
