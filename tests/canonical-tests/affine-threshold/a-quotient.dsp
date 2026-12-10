// (h - 20) / 230 > 0 : false at h = 20, the default, true above
import("stdfaust.lib");
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
h = hslider("h", 20, 20, 250, 1);
process = clip * ((h - 20) / 230 > 0);
