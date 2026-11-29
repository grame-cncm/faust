// -lazyselect regression : ba.selectn over nested sums of the same terms, the
// TX81Z algorithm matrix. shareSums makes the sum of one branch a term of the
// sum of the next (o3 + o2 + o1 inside o4 + o3 + o2 + o1) ; the guards of the
// shared sub-sums must hold every branch that reads them, directly or through
// another sub-sum. Before the fix, branches 6 to 8 read sub-sums left stale
// by their guards (the output of branch 8 was o4 alone).

import("stdfaust.lib");

matrix(n, x1, x2, x3, x4) = ba.selectn(8, int(hslider("algorithm %n", n, 1, 8, 1)) - 1,
    x1, x1, x1, x1, x3 + x1, x3 + x2 + x1, x3 + x2 + x1, x4 + x3 + x2 + x1);

// four distinct signals per matrix, nothing shared between the two matrices
ramp(k) = k * 0.001 : (+ : ma.frac) ~ _;
osc(k) = sin(2 * ma.PI * ramp(k));

// branch 6 : a sub-sum read through another sub-sum ; branch 8 : the full sum
process = matrix(6, osc(1), osc(2), osc(3), osc(4)), matrix(8, osc(5), osc(6), osc(7), osc(8));
