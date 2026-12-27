declare name "euclideanRhythms";
declare description "Three percussions playing Euclidean rhythms: B onsets spread as evenly as possible over S steps";
declare license "LGPL with exception";

// For instance: faust2jaqt euclideanRhythms.dsp (or faust2jaqt -lang ocpp euclideanRhythms.dsp, whose code is faster)

// Godfried Toussaint, "The Euclidean Algorithm Generates Traditional Musical Rhythms", 2005:
// spreading B onsets as evenly as possible over S steps gives many rhythms of traditional
// musics. E(3,8) is the Cuban tresillo, E(5,8) the cinquillo.
//
// ondemand(C) has one more input than C, its clock: C computes one sample each time the clock
// is 1, and its outputs keep their values the rest of the time. Here C is a counter of steps:
// it advances at each pulse of the tempo, not at each sample.

import("stdfaust.lib");

upfront(x) = x > x';
decr(x) = x < x';

// The onsets of E(b,s) among the pulses c: the ramp b*step modulo s falls b times in s steps
euclid(b, s, c) = c * ondemand((+(1) : %(s)) ~ _ : *(b) : %(s) : decr)(upfront(c));

tempo = hslider("[0]tempo[unit:bpm]", 110, 40, 240, 1);
clock = ba.pulse(int(60 * ma.SR / (4 * tempo))) > 0;  // the sixteenth notes

voice(b0, s0, sound) = euclid(b, s) : upfront : sound : *(level)
with {
    b = nentry("[0]onsets", b0, 1, 16, 1) : int : min(s);
    s = nentry("[1]steps", s0, 2, 16, 1) : int;
    level = vslider("[2]level", 0.7, 0, 1, 0.01) : si.smoo;
};

kick(t) = os.osc(50 * (1 + 3 * en.ar(0.001, 0.05, t))) * en.ar(0.001, 0.3, t);
drum    = pm.djembe(180, 0.4, 0.5, 1);
hat(t)  = no.noise * en.ar(0.001, 0.06, t) : fi.highpass(2, 7000) : *(0.4);

process = clock <: hgroup("[1]voices", vgroup("[0]kick", voice(3, 8, kick)),
                                       vgroup("[1]djembe", voice(5, 8, drum)),
                                       vgroup("[2]hat", voice(7, 16, hat))) :> *(0.6) <: _, _;
