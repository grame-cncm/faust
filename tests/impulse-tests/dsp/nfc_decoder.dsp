declare name "nfc_decoder";
declare description "A decoder with near-field compensation : the sums of its filters are families in ocpp";

// A decoder of a degree-L scene for N loudspeakers. Each loudspeaker sums, over the degrees,
// the components weighted by its direction, each degree through a near-field compensation
// filter of the distance of the loudspeaker ; then a gain and a clip.
// A section of a filter is written with integrators of the past, y = x - c1.A - c2.B : the normal
// form writes it as one recursive group whose last definition reads the two others at the
// current sample. In ocpp, the sums over the degrees of the loudspeakers are families, whose
// loop writes these definitions in the order of their dependencies.
// The controls start at values that place the loudspeakers on an ellipse, with gains that are
// not zero : the impulse response reaches every filter.

L = 4;
N = 8;
c = 340;
PI = 3.141592653589793;
SR = min(192000.0, max(1.0, fconstant(int fSamplingFreq, <math.h>)));

px(j) = hslider("spk/%j/x", 2 * cos(2 * PI * j / N), -20, 20, 0.001);
py(j) = hslider("spk/%j/y", 3 * sin(2 * PI * j / N), -20, 20, 0.001);
gain(j) = hslider("spk/%j/gain", 0.5 + 0.0625 * j, 0, 4, 0.001);

r(j) = sqrt(px(j) * px(j) + py(j) * py(j)) : max(0.5);
az(j) = atan2(py(j), px(j));

// the weight of the component (l, m) for the loudspeaker j
w(l, m, j) = cos(m * az(j)) * (1 + l) / (1 + 2 * l);

// the sections of the filter of distance d : the coefficients of the factors of the reverse
// Bessel polynomials, scaled by c / (d . SR)
int1 = +~_;
sec2(a1, a2, d) = *(g) : (\(fb, x).(x - fb)) ~ (int1 <: (mem : int1 : *(k2)), *(k1) :> _)
with {
    k = c / (d * SR);
    g = 1 / (1 + a1 * k + a2 * k * k);
    k1 = (a1 * k + 2 * a2 * k * k) * g;
    k2 = 4 * a2 * k * k * g;
};
sec1(a1, d) = *(g) : (\(fb, x).(x - fb)) ~ (int1 : *(k1))
with {
    k = c / (d * SR);
    g = 1 / (1 + a1 * k);
    k1 = 2 * a1 * k * g;
};
nfc(0, d) = _;
nfc(1, d) = sec1(2, d);
nfc(2, d) = sec2(3, 3, d);
nfc(3, d) = sec1(2.3221853, d) : sec2(3.6778147, 6.4594326, d);
nfc(4, d) = sec2(4.2075787, 11.487801, d) : sec2(5.7924213, 9.140131, d);

out(j) = par(l, L + 1, par(m, 2 * l + 1, *(w(l, m - l, j))) :> nfc(l, r(j))) :> *(gain(j)) : max(-1) : min(1);

process = par(i, (L + 1) * (L + 1), _) <: par(j, N, out(j));
