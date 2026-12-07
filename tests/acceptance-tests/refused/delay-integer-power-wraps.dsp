// a delay of 2^n samples, n up to 31 : 2^31 wraps to a negative integer
process = @(_, 2^int(nentry("n", 15, 5, 31, 1)));
