// evaluated at once, the calls being shared, and propagated for ever: 2^28 wires
f(0, x) = x;
f(n, x) = f(n - 1, x), f(n - 1, x + 1) :> _;
process = _ <: f(28, _);
