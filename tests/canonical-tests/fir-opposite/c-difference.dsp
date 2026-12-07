// z and 0 - z, z written as a sum of its taps
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
process = clip <: \(x).(0.2 * x'' + 0.3 * x - 0.7 * x') <: _, 0 - _;
