// Controls of three kinds of range, on two outputs: what knobs_latch.dsp is
// compared with.
gain = hslider("gain", 0.5, 0, 1, 0.1);
pan = hslider("pan", 0, -1, 1, 0.5);
mute = checkbox("mute");
process = *(gain) : *(1 - mute) <: *(1 - pan), *(1 + pan);
