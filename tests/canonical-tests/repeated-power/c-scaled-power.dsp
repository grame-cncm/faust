// 4 * (p - 0.5) ^ 2 : the same square, its number written out of the power
import("stdfaust.lib");
p = os.phasor(1, hslider("f", 440, 20, 2000, 1));
process = 4*(p - 0.5)^2, (4*(p - 0.5)^2)';
