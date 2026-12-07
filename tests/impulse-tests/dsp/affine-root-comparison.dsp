// a number times a sum (h - 20) / 230 is distributed : at the root h = 20 (the default) the sum
// must still be 0, so that its comparison with 0 is false, as in the written expression
h = hslider("h", 20, 0, 250, 1);
process = _ <: select2(((h - 20) / 230) < 0, _, 0.5 * _);
