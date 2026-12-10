// 0.625 - h / 32 < 0 : a negative coefficient, the comparison mirrored
import("stdfaust.lib");
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
h = hslider("h", 20, 20, 250, 1);
process = clip * (0.625 - h / 32 < 0);
