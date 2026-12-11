// x ^ 2 : the same square, written as a power
import("stdfaust.lib");
p = os.phasor(1, hslider("f", 440, 20, 2000, 1));
x = 2*p - 1;
process = x^2, (x^2)';
