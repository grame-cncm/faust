// A 440 Hz sine whose phase step is a constant of init: 440 / the sample rate.
SR = min(192000.0, max(1.0, fconstant(int fSamplingFreq, <math.h>)));
frac(x) = x - floor(x);
phase = 440.0 / SR : (+ : frac) ~ _;
process = sin(2.0 * 3.141592653589793 * phase);
