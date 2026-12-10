// (h - 20) * (1/230) : the same sum, a product by the reciprocal
import("stdfaust.lib");
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
h = hslider("h", 20, 20, 250, 1);
process = clip * sqrt((h - 20) * (1.0/230));
