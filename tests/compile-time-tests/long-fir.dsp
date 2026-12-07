// a FIR of 1500 taps : a sum of products that share no symbol, normalized at each of its
// partial sums ; the search for a common divisor must not compare every pair of its terms
process = _ <: sum(i, 1500, 0.5*sin(0.37*i + 0.1) * _@i);
