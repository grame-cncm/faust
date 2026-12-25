# Spectral processing in interleaved(1, 1, C) : see README.md.
#
#   make check              the programs against numpy, double, scalar, -vec and -cut
#   make check-single       the same in float
#   make check-plant        every planted fault must be seen (double and float)
#   make bench              the costs, against a C++ FFT and vDSP (macOS)
#   make check-construct    spectral(N, R, d, P) against numpy, double and float
#   make check-construct-plant  every planted fault of the construction must be seen
#   make check-schedule     the spread transforms against the transforms in one piece, bit for bit
#   make check-loop         the loop over the bins of P against each bin written apart, and against
#                           the whole loop at the instant of P, bit for bit
#   make check-nesting      spectral in the other clock regions and the regions in P, against a model of
#                           each nesting, under several partitions in blocks ; and a planted fault ;
#                           spectral and oneof against the definition of oneof
#
# FAUST names the compiler under test ; CXX the C++ compiler of the programs.

# a verdict piped to tail keeps its status
SHELL       := /bin/bash
.SHELLFLAGS := -o pipefail -c

FAUST    ?= ../../build/bin/faust
CXX      ?= c++
SIZES    ?= 8,32,128
PYTHON   ?= python3

.PHONY: check check-single check-plant bench check-construct check-construct-plant check-schedule check-loop check-nesting

check:
	$(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes $(SIZES)
	$(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes $(SIZES) --options=-vec
	$(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes $(SIZES) --options=-cut

check-single:
	$(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes $(SIZES) --options=-single
	$(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes $(SIZES) --options="-single -vec"

check-plant:
	for p in sample shift twiddle; do \
	  $(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes 8,32 --plant $$p || exit 1; \
	  $(PYTHON) spectral-check.py --faust $(FAUST) --cxx $(CXX) --sizes 8,32 --options=-single --plant $$p || exit 1; \
	done

bench:
	$(PYTHON) spectral-bench.py --faust $(FAUST) --cxx $(CXX)

check-construct:
	$(PYTHON) spectral-construct-check.py --faust $(FAUST) --cxx $(CXX) --options=-double
	$(PYTHON) spectral-construct-check.py --faust $(FAUST) --cxx $(CXX) --options=

check-construct-plant:
	for p in sample shift late; do \
	  $(PYTHON) spectral-construct-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --sizes 16,64 --plant $$p | tail -2 || exit 1; \
	done

check-schedule:
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=-double
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --sizes 256 --plant

check-loop:
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --reference FAUST_SPECTRAL_NO_LOOP
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options= --reference FAUST_SPECTRAL_NO_LOOP
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --sizes 256 --reference FAUST_SPECTRAL_NO_LOOP --plant
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --reference FAUST_SPECTRAL_LOOP_AT_P
	$(PYTHON) spectral-schedule-check.py --faust $(FAUST) --cxx $(CXX) --options= --reference FAUST_SPECTRAL_LOOP_AT_P

check-nesting:
	$(PYTHON) spectral-nesting-check.py --faust $(FAUST) --cxx $(CXX) --options=-double
	$(PYTHON) spectral-nesting-check.py --faust $(FAUST) --cxx $(CXX) --options=
	$(PYTHON) spectral-nesting-check.py --faust $(FAUST) --cxx $(CXX) --options="-double -cut"
	$(PYTHON) spectral-nesting-check.py --faust $(FAUST) --cxx $(CXX) --options=-double --shapes 32/2/0 --plant sample | tail -2
	$(PYTHON) spectral-selection-check.py --faust $(FAUST) --cxx $(CXX)