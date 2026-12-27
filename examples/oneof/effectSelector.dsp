declare name "effectSelector";
declare description "Five stereo effects, of which only the selected one is computed";
declare license "LGPL with exception";

// For instance: faust2jaqt effectSelector.dsp (or faust2jaqt -lang ocpp effectSelector.dsp, whose code is faster)

// oneof(P, Q, C): C is the parallel composition of n circuits of P inputs and Q outputs. The
// first input selects the circuit computed at each instant. select2 and ba.selectn choose
// between signals that are all computed; here the four other effects cost nothing, and their
// states wait.

import("stdfaust.lib");

choice = nentry("[0]effect[style:menu{'none':0;'reverberation':1;'phaser':2;'echo':3;'distortion':4}]", 1, 0, 4, 1);

reverb(l, r) = re.stereo_freeverb(0.9, 0.85, 0.4, 23, l, r) : *(0.1) + l, *(0.1) + r;
phaser = pf.phaser2_stereo(4, 1000, 400, 1.5, 6000, 0.4, 1, 0.3, 0);
echo = par(c, 2, +~(@(int(0.3 * ma.SR)) : *(0.5)));
distortion = par(c, 2, ef.cubicnl(0.6, 0));

process = choice, _, _ : oneof(2, 2, ((_, _), reverb, phaser, echo, distortion));
