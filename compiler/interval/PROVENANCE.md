# Provenance of this copy

`compiler/interval/` and `compiler/FaustAlgebra/` are byte-identical copies of the
directories `interval/` and `FaustAlgebra/` of the interval library :

| | |
| :--- | :--- |
| repository | https://github.com/grame-cncm/interval |
| branch | compound-nodes |
| commit | 63c694d0046d257a1594318104d110183fd2ff4d |

A change is made and tested there first, then copied here ; this file names the commit the
copy was taken from, and changes with every copy.

## Changes made in this branch

This prototype of the clock calculus changes the copy in place ; the changes are to be
brought back to the library when the calculus is settled.

- `FaustAlgebra/Clock.hh` is new : a clock, as an algebra receives it.
- `Mem`, `Delay`, `Prefix`, the kernels `Fir`, `Iir` and `Irm`, `Waveform` and `WRTbl`
  take the clock on which their instants are counted as their first operand (`FaustAlgebra.hh`,
  `FaustCoreAlgebra.hh`), and the interval algebras follow (`interval_algebra.hh`,
  `intervalValidity.cpp`, `intervalKernel.cpp`, `intervalCompound.cpp`, `affine_ops.hh`).
  They do not read it yet.
- `affint.hh` : `chordDrift` compares the bounds of a chord with those for all time in one
  precision. Made and tested in the library too (`witness_tests.cpp`), local commit bda0f3b.
