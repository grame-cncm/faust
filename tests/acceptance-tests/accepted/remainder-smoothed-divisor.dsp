// a metronome of smoothed tempo : the smoother stays above its first value, under -ftz 1 in
// single precision too, so that the period is never 0 and the counter stays below it
speed = hslider("speed", 240, 120, 480, 0.1) : *(0.001) : + ~ *(0.999);
sr = min(192000.0, max(50.0, fconstant(int fSamplingFreq, <math.h>)));
process = (+(1) : %(int(60 * sr / speed))) ~ _;
