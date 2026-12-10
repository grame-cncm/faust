// h/230 - 20/230 rewritten (h - 20)/230 by the program : the root decided on its numbers
import("stdfaust.lib");
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
h = hslider("h", 20, 20, 250, 1);
process = clip * sqrt(1/230*(h - 20));
