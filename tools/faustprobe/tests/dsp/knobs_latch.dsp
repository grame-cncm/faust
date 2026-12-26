// knobs.dsp rewritten with two faults: the right output is 5 % low when the pan
// is hard right, and the gain is read at the first sample only, which no
// setting shows as long as it does not change.
first = 1 - 1';
held(x) = select2(first, _, x) ~ _;
gain = hslider("gain", 0.5, 0, 1, 0.1);
pan = hslider("pan", 0, -1, 1, 0.5);
mute = checkbox("mute");
process = *(held(gain)) : *(1 - mute) <: *(1 - pan), *(1 + min(pan, 0.9));
