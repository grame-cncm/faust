// a comparison is 0 or 1 even when an operand may be NaN (the square root of a negative
// value) : a NaN makes it false, and the delay, 3 or 5, lies within [3, 5]
v = sqrt(hslider("v", 0.5, -2, 2, 0.001));
process = _ @ select2(v >= 0, 3, 5);
