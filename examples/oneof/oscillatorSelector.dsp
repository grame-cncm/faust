declare name "oscillatorSelector";
declare description "Sixteen voices choosing between four waveforms: each voice computes one of them";
declare license "LGPL with exception";

// For instance: faust2jaqt oscillatorSelector.dsp (or faust2jaqt -lang ocpp oscillatorSelector.dsp, whose code is faster)

// The circuits of a oneof can be generators: here P is 1, the frequency, and Q is 1. The
// selector of each voice is a signal: it changes with time.

import("stdfaust.lib");

VOICES = 16;

base  = hslider("[0]base[unit:Hz][scale:log]", 55, 20, 220, 0.1);
speed = hslider("[1]changes per second", 2, 0.1, 20, 0.1);
gain  = hslider("[2]gain", 0.3, 0, 1, 0.01) : si.smoo;

wave = oneof(1, 1, (os.osc, os.triangle, os.sawtooth, os.square));

voice(i) = select, freq : wave : fi.dcblocker : *(1 / (i + 1))
with {
    freq   = base * (i + 1) * (1 + 0.002 * sin(i));
    // a number from 0 to 3, drawn at each period of a clock of the voice
    select = ba.pulse(int(ma.SR / speed * (1 + i / 7))) > 0 : ondemand((no.noises(VOICES, i) + 1) * 2 : int);
};

process = par(i, VOICES, voice(i) : *(gain) : sp.panner(i / (VOICES - 1))) :> _, _;
