// a delay of 2^n samples, n an integer from 5 to 16 : the power of integers keeps its exact
// interval [32, 65536] up to the check of the delays
process = @(_, 2^int(nentry("n", 15, 5, 16, 1)));
