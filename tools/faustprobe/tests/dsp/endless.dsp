// 2^60 calls, each with an argument of its own: it is never evaluated, and
// takes little memory at it
f(0, x) = 0;
f(n, x) = max(f(n - 1, 2 * x), f(n - 1, 2 * x + 1));
process = _ * f(60, 1);
