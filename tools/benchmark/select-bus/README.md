# Two-bus C++ benchmark

Compare a stock Faust compiler and a build with the wide two-bus optimization.
Both compile the same DSP against the same libraries. The benchmark extracts the
stateless C++ compute methods, renames them and calls them through the same
function pointer interface. It times selection between already computed planar
float buffers. It excludes input generation, UI code and the rest of a DSP graph.

From the repository root, use Python 3.9+ and a C++20 compiler. Choose a new
output directory for each run.

~~~sh
CXX=clang++ python3 tools/benchmark/select-bus/run.py \
    /path/to/stock/faust build/bin/faust --out /tmp/select-clang

CXX=g++ python3 tools/benchmark/select-bus/run.py \
    /path/to/stock/faust build/bin/faust --out /tmp/select-gcc
~~~

The default library path is the repository's libraries submodule. Override it
with `--lib PATH`. Use `--rounds 1` for a smoke test. For comparisons, use the
default two runs of 11 and 9 rounds and report the processor, compiler versions,
Faust source commits and library revision. Check that the named compilers are
distinct. On macOS, `g++` may invoke Apple Clang.

Each run checks output bits at 12 block sizes including tails, warms up once
per scenario and shuffles the kernels in every round. Raw CSV values are
nanoseconds per block. Each observation averages repeated calls on one block
or one pass through approximately 64 MiB of blocks. The 64-sample switch
changes partway through the first block. The constant selector still comes
from an audio buffer.

The summary compares candidate default with stock default and the fastest
stock mode in each scenario. It pools both runs, takes the median time per
kernel and then the median of the 42 per-scenario speed ratios. These cover
32, 64 and 128 channels per bus. The eight-channel fallback control stays in
the CSV. The hand-written kernels include frame and channel loops, a search
for constant runs followed by copies, and optional ARM NEON comparisons
sharing a mask across one, two or four channels.
