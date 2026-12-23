declare name "fir_iir";
declare description "FIRs longer than the IIR that reads them, and an IIR alone";

// An IIR that alone reads a FIR takes its taps into its own code when at most 7 of them are beyond
// the order of the IIR ; these taps are then a chain apart, so that y@1 does not go through them.
// With 8 taps or more beyond this order, the FIR is computed in partial sums. The outputs : 4 and 7
// taps beyond the order, a FIR with gaps, 8 and 40 taps beyond it, then an IIR that reads no FIR.
//
// The coefficients of the FIRs are odd integers over 256, all of different magnitudes : two taps
// of the same coefficient would share a product, and the FIR would not be read by the IIR alone.
// The source is an absolute value : the normal form would distribute the first tap over a sum, and
// take it out of the FIR.
// The coefficients of the IIRs are integers over 64, and the noise n takes exact values : all are
// exact in single precision.

c(i) = (2 * ((37 * i + 11) % 83) + 1) * (1 - 2 * (i % 3 == 0)) / 256.0;
fir(i, n) = _ <: sum(k, n, @(k) * c(i + k));
gaps(i, n) = _ <: sum(k, n, @(3 * k) * c(i + k));
pole(a) = + ~ *(a / 64.0);
iir(a1, a2) = + ~ (_ <: *(0 - a1 / 64.0), (_' : *(0 - a2 / 64.0)) :> _);

n = (+(12345) : *(1103515245) : &(65535)) ~ _ : -(32768) : /(65536.0);

process = abs(_ + n * 0.125) <: (fir(0, 6) : pole(32)), (fir(6, 10) : iir(-40, 24)), (gaps(16, 5) : iir(20, 12)),
                          (fir(21, 10) : pole(-32)), (fir(31, 43) : iir(-40, 24)), iir(-40, 24);
