// y = -x, then 0.5 (y + y')
clip = max(-1.0) : min(1.0); // a bounded input : the intervals then say something
process = clip <: \(x).(x * -1.0) <: \(y).(0.5 * y + 0.5 * y');
