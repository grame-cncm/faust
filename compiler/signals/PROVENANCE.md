# Provenance of this copy

`compiler/signals/` is a byte-identical copy of the directory `signals/` of the signals
library, except `simplify.hh`, which the compiler takes from `compiler/normalize/` :

| | |
| :--- | :--- |
| repository | https://github.com/orlarey/signals |
| branch | faust-intervals-nodes |
| commit | 24809e1d28272680cb30e5dfb25f4520ee348ffc |

A change is made and tested there first, then copied here ; this file names the commit the
copy was taken from, and changes with every copy.

## Changes made in this branch

This prototype of the clock calculus changes the copy in place ; the changes are to be
brought back to the library when the calculus is settled.

- `sigclock.hh` and `sigclock.cpp` are new : the clocks as trees, with their own signature. A
  derived clock carries its occurrence, the place it is the clock of ; `Clock<T>`
  (`FaustAlgebra/Clock.hh`) carries the occurrences beside the cadences, uninterpreted.
- `sigclockrules.hh` and `sigclockrules.cpp` are new : the clock rules, that verify the
  clocks of a list of signals (`checkClockRules`).
- `Up`, the exit of a clock region, and `Braid` and `Unbraid`, the exit and the entry of a
  interleaved circuit, are new operations : opcodes, symbols, constructors, dispatch, tree and
  transformation algebras, sub-signals, printing.
- `OneOf`, an output of a selection of circuits, carries its selector and the clock of each
  circuit : opcode, symbol, constructor, dispatch, tree and transformation algebras, sub-signals,
  clock rule, printing.
- `Mem`, `Delay`, `Prefix`, the kernels `Fir`, `Iir` and `Irm` (with its computation
  form), `Waveform` and the table that is written, `WRTbl`, carry their clock as their
  first branch (a read-only table has none) : the constructors (`signals.hh`,
  `computeSignals.hh`), the patterns (`sigpattern.hh`), the dispatch (`signalAlgebra.hh`),
  the tree and transformation algebras, the attribute algebras and the horizon algebra
  follow. The helpers of `sigFIR.cpp` and `sigIIR.cpp`, that nothing calls, write
  `clkPending()`.
