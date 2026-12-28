// the circuit of the bins runs at a demand that the compiler writes
process = spectral(64, 2, 32, par(k, 33, \(re, im).(re * k, im * k)));
