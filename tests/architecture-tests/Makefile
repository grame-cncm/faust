CXX ?= c++
ARCH ?= ../../architecture
CXXFLAGS ?= -O2

# On macOS, timed-dsp.h reads the clock with the CoreAudio host time functions.
ifeq ($(shell uname -s),Darwin)
TIMED_LDLIBS ?= -framework CoreAudio
endif

.PHONY: check-sequencer-timestamp
check-sequencer-timestamp:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" sequencer-timestamp.cpp -o "$$tmp/test"; \
	  echo "DSP sequencer timestamp ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-sr-adapter-reset
check-sr-adapter-reset:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" sr-adapter-reset.cpp -o "$$tmp/test"; \
	  echo "Sample-rate adapter reset ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-combiner-control
check-combiner-control:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" combiner-control.cpp -o "$$tmp/test"; \
	  echo "DSP combiner control ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-timed-controls
check-timed-controls:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" timed-controls.cpp $(TIMED_LDLIBS) -o "$$tmp/test"; \
	  echo "Timed controls ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-recursive-feedback-reset
check-recursive-feedback-reset:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" recursive-feedback-reset.cpp -o "$$tmp/test"; \
	  echo "Recursive combiner feedback reset ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-combiner-long-block
check-combiner-long-block:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" combiner-long-block.cpp -o "$$tmp/test"; \
	  echo "Combiner long blocks ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-smoothing-step
check-smoothing-step:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" smoothing-step.cpp -o "$$tmp/test"; \
	  echo "Smoothing step ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

.PHONY: check-mspui-shortnames
check-mspui-shortnames:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" mspui-shortnames.cpp -o "$$tmp/test"; \
	  echo "mspUI shortnames ($$precision)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status

# Also after the min and max macros of <windows.h> (windows-minmax.h), which broke JSONUI.h on Windows
.PHONY: check-jsonui-nonfinite
check-jsonui-nonfinite:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "JSONUI non-finite values (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" jsonui-nonfinite.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status
