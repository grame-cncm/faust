declare name "convolutionReverb";
declare description "The reverberation of a place, given by its response to an impulse";
declare license "LGPL with exception";

// Needs '-lang ocpp', and files at run time, for instance:
//     faust2jaqt -convolve -lang ocpp convolutionReverb.dsp

// convolve("label[url:{'a.wav';'b.wav'}]", N, M) convolves N channels by responses of M samples at
// most, read from the files of the label. The architecture reads them, brings them to the
// sampling rate, and presents a menu to choose one while the sound plays. There is no latency:
// the first samples of the response are computed at each sample, the others by blocks.
//
// The three responses are computed by make-responses.py; put yours in their place.

import("stdfaust.lib");

LENGTH = 96000;  // 2 seconds at 48000 Hz: a longer response is cut, a shorter one completed by zeros

wet   = hslider("[0]wet", 0.3, 0, 1, 0.01) : si.smoo;
delay = hslider("[1]predelay[unit:ms]", 0, 0, 200, 1) * ma.SR / 1000 : int;

reverb = par(c, 2, de.delay(65536, delay))
       : convolve("place[url:{'hall.wav';'plate.wav';'room.wav'}]", 2, LENGTH);

process(l, r) = reverb(l, r) : *(wet) + l * (1 - wet), *(wet) + r * (1 - wet);
