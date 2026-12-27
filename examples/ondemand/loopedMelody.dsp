declare name "loopedMelody";
declare description "A melody that repeats its last notes, and draws a new one from time to time";
declare license "LGPL with exception";

// For instance: faust2jaqt loopedMelody.dsp (or faust2jaqt -lang ocpp loopedMelody.dsp, whose code is faster)

// The body of the ondemand is written as if time were counted in notes: a delay of 5 is a delay
// of 5 notes, whatever the tempo, and a counter counts the notes.

import("stdfaust.lib");

tempo = hslider("[0]tempo[unit:bpm]", 240, 40, 600, 1);
low   = hslider("[1]lowest note", 48, 36, 72, 1) : int;
range = hslider("[2]range[unit:semitones]", 24, 1, 36, 1) : int;
len   = hslider("[3]length of the loop[unit:notes]", 5, 2, 16, 1) : int;
renew = hslider("[4]notes between two draws", 7, 2, 64, 1) : int;

// One note at each demand: 'len' draws to begin with, then the note played 'len' notes before,
// or a new draw every 'renew' notes
note = (noise + 1) / 2 * range : int : scale : +(low) : loop : ba.midikey2hz
with {
    noise = no.noise;
    count = ba.time;  // the number of the note
    loop(new) = \(old).(select2((count < len) | (count % renew == 0), old, new)) ~ @(len - 1);
    // the nearest lower note of the minor pentatonic scale
    scale(k) = int(k / 12) * 12 + (waveform{0, 0, 0, 3, 3, 5, 5, 7, 7, 7, 10, 10}, int(k % 12) : rdtable);
};

beat = ba.pulse(int(60 * ma.SR / tempo)) > 0;

synth(freq, gate) = os.triangle(freq) + 0.3 * os.sawtooth(1.003 * freq)
                  : fi.lowpass(2, min(6 * freq, 10000)) : *(en.ar(0.002, 0.4, gate)) : *(0.3);

process = beat <: ondemand(note), _ : synth <: _, _;
