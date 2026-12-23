declare name "long_fir";
declare description "A FIR of 128 coefficients between two recursions : ocpp computes it by columns";

// A FIR long enough (80 coefficients or more) for ocpp to compute it several outputs at once : the
// sample loop is cut in two, the first loop computes the input of the filter, the last one what
// follows it. The program has a recursion on each side, and the noise n, read on both sides, goes
// from the first loop to the last through a buffer. The harness calls compute with blocks of 64
// samples, then with blocks of random lengths : every rest after the blocks of 16 outputs is met.
//
// The coefficients are odd integers over 2048, all different and none zero : they are exact in
// single precision. The noise is made of integers and its values are exact as well.

N = 128;
c(k) = (2 * ((37 * k + 11) % 131) - 131) / 2048.0;
fir(x) = sum(k, N, c(k) * (x @ k));
pole(a) = + ~ *(a);

n = (+(12345) : *(1103515245) : &(65535)) ~ _ : -(32768) : /(65536.0);

process = +(n * 0.125) : pole(0.5) : fir : *(1 + n) : pole(0.25);
