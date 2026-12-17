# Spectral processing in interleaved(1, 1, C) : see README.md.
#
#   make check              the programs against numpy, double, scalar, -vec and -cut
#   make check-single       the same in float
#   make check-plant        every planted fault must be seen (double and float)
#   make bench              the costs, against a C++ FFT and vDSP (macOS)
#
# FAUST names the compiler under test ; CXX the C++ compiler of the programs.

FAUST    ?= ../../build/bin/faust
CXX      ?= c++
SIZES    ?= 8,32,128
PYTHON   ?= python3

.PHONY: check check-single check-plant bench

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
