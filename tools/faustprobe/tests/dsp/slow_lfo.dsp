// A one-pole low-pass whose pole a 0.5 Hz LFO moves: not time-invariant. After
// 24000 frames of --settle at 48 kHz the LFO is at its crest, where a shift of
// 37 frames does not see it move; the long shifts of --freqresp do.
phase = (+(0.5 / 48000.0) : \(x).(x - floor(x))) ~ _;
p = 0.9 + 0.05 * sin(2.0 * 3.141592653589793 * phase);
process = *(1.0 - p) : + ~ *(p);
