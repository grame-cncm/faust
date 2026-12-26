// A delay line in an rwtable that starts at 0.25: what a render writes there
// must not be read by the next one.
delay = hslider("delay", 100, 1, 255, 1) : int;
count = +(1) ~ _;
process = rwtable(256, 0.25, count & 255, _, (count - delay) & 255);
