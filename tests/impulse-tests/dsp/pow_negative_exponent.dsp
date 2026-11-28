// Negative exponents must not be clamped to zero during interval analysis.
negative = int((waveform{0, 1} : !, _) > 0) - 2;
mixed = waveform{-2, -1, 0, 1, 2} : !, _;

process = pow(2.0, negative), pow(-2.0, negative),
          0.25 * pow(2.0, mixed), 0.25 * pow(-2.0, mixed);
