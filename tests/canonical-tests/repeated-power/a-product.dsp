// x * x : the square of an affine sum around its root, written as a product
import("stdfaust.lib");
p = os.phasor(1, hslider("f", 440, 20, 2000, 1));
x = 2*p - 1;
process = x*x, (x*x)';
