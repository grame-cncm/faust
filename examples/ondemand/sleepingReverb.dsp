declare name "sleepingReverb";
declare description "A reverberation that is not computed when there is nothing to reverberate";
declare license "LGPL with exception";

// For instance: faust2jaqt sleepingReverb.dsp (or faust2jaqt -lang ocpp sleepingReverb.dsp, whose code is faster)

// While its clock is 0, the body of an ondemand costs nothing: its state is frozen and its
// outputs keep their last values. The clock of the reverberation is 1 as long as the input is
// loud enough, and for the duration of the tail after that. The processor load follows.

import("stdfaust.lib");

threshold = hslider("[0]threshold[unit:dB]", -70, -100, -20, 1) : ba.db2linear;
tail      = hslider("[1]tail[unit:s]", 4, 0.5, 10, 0.1) * ma.SR : int;
wet       = hslider("[2]wet", 0.3, 0, 1, 0.01) : si.smoo;

// The number of instants left before sleep, brought back to 'tail' by each loud instant
awake(l, r) = (max(abs(l), abs(r)) > threshold) : count : >(0) : display
with {
    count(loud) = \(n).(select2(loud, max(0, n - 1), tail)) ~ _;
    display = _ <: attach(_, vbargraph("[3]computed[style:led]", 0, 1));
};

reverb = re.zita_rev1_stereo(20, 200, 6000, 3, 2, 48000);

// A held output is a constant, not silence: it is multiplied by the clock
sleeping(l, r) = (awake(l, r) <: (_, l, r : ondemand(reverb)), si.bus(1)) : \(x, y, on).(x * on, y * on);

process(l, r) = sleeping(l, r) : *(wet) + l, *(wet) + r;
