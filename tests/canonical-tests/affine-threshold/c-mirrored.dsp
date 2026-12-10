// 0 < (2h - 40) / 460 : the number on the left, the same comparison
import("stdfaust.lib");
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
h = hslider("h", 20, 20, 250, 1);
process = clip * (0 < (2*h - 40) / 460);
