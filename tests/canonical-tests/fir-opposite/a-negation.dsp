// z and -z, z = 0.3 x - 0.7 x' + 0.2 x'' : one FIR
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
process = clip <: \(x).(0.3 * x - 0.7 * x' + 0.2 * x'') <: _, *(-1);
