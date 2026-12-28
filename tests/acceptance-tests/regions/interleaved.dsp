// the circuit of the frames runs at a demand that the compiler writes
process = interleaved(1, 1, par(i, 8, *(0.5)));
