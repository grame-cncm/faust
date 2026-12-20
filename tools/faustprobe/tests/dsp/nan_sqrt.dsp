// Finite while g <= 0.5; above, out1 is the square root of a negative
// number: a NaN from the first frame, or from the frame of an --at write.
g = hslider("g", 0.5, 0, 2, 0.01);
h = hslider("h", 1, 0, 2, 0.1);
process = _ <: (_ * h), (sqrt(0.5 - g) + _);
