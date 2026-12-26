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

# dsp_down_sampler and dsp_up_sampler on long blocks, also after the min and max macros of <windows.h>
.PHONY: check-sr-adapter-long-block
check-sr-adapter-long-block:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Sample-rate adapter long blocks (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" sr-adapter-long-block.cpp -o "$$tmp/test" -lpthread; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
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

# Also after the min and max macros of <windows.h> (windows-minmax.h): faustgen~ includes the
# Max SDK, and so <windows.h>, before poly-dsp.h and its dsp-combiner.h
.PHONY: check-combiner-long-block
check-combiner-long-block:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Combiner long blocks (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" combiner-long-block.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# The adapter chain of FaustHostAdapter, with the JUCE stand-in of juce-stub (in C++17, as JUCE),
# also after the min and max macros of <windows.h>
.PHONY: check-host-adapter-chain
check-host-adapter-chain:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Host adapter chain (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++17 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" -Ijuce-stub/JuceLibraryCode host-adapter-chain.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# Controls timestamped in frames under the timed_dsp of the JUCE architectures, in the blocks of
# FaustHostAdapter (with the JUCE stand-in of juce-stub, in C++17), also after the min and max
# macros of <windows.h>
.PHONY: check-host-frame-controls
check-host-frame-controls:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Controls in frames in the blocks of FaustHostAdapter (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++17 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" -Ijuce-stub/JuceLibraryCode host-frame-controls.cpp $(TIMED_LDLIBS) -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# createChannelAdapter (the channel adapter of the multichannel Max external), hosts of both
# sample types, also after the min and max macros of <windows.h>
.PHONY: check-channel-adapter-chain
check-channel-adapter-chain:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Channel adapter chain (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" channel-adapter-chain.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# The stacks the architectures build around the DSP (drivers, JUCE, Max, faustgen~), with
# the JUCE stand-in of juce-stub, in C++17, also after the min and max macros of <windows.h>
.PHONY: check-architecture-stacks
check-architecture-stacks:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Architecture stacks (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++17 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" -Ijuce-stub/JuceLibraryCode architecture-stacks.cpp $(TIMED_LDLIBS) -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# dsp_sample_adapter, dsp_adapter and mydsp_poly, also after the min and max macros of <windows.h>
.PHONY: check-adapter-long-block
check-adapter-long-block:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Adapter long blocks (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" adapter-long-block.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# mydsp_poly after an empty block, alone and followed by an effect, also after the min and max
# macros of <windows.h>
.PHONY: check-poly-empty-block
check-poly-empty-block:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Poly empty block (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" poly-empty-block.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# oscdsp works with float buffers. OSCIO.h comes from the OSC library sources
.PHONY: check-osc-dsp-receive
check-osc-dsp-receive:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for macros in none windows; do \
	  if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	  echo "OSC audio receive (min/max macros: $$macros)"; \
	  if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=float $$force \
	       -I"$(ARCH)" -I"$(ARCH)/osclib/faust/faust" osc-dsp-receive.cpp -o "$$tmp/test"; then \
	    "$$tmp/test" || status=1; \
	  else \
	    echo "FAIL does not compile"; status=1; \
	  fi; \
	done; exit $$status

# The contract of every object that computes in blocks (block-contract.cpp)
.PHONY: check-block-contract
check-block-contract:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "Block contract (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" block-contract.cpp $(TIMED_LDLIBS) -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
	done; exit $$status

# ofaudio-dsp.h with of-stub in place of openFrameworks, which computes in float
.PHONY: check-ofaudio
check-ofaudio:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for macros in none windows; do \
	  if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	  echo "openFrameworks audio (min/max macros: $$macros)"; \
	  if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=float $$force \
	       -I"$(ARCH)" -Iof-stub ofaudio-block.cpp -o "$$tmp/test"; then \
	    "$$tmp/test" || status=1; \
	  else \
	    echo "FAIL does not compile"; status=1; \
	  fi; \
	done; exit $$status

# vst.cpp with the instrument of vst-voices-dsp.h in place of the generated class, the test
# appended, and the VST SDK replaced by vst-stub/audioeffectx.h. VST 2 computes in float.
.PHONY: check-vst-voices
check-vst-voices:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	sed -e 's|<<includeIntrinsic>>||' -e 's|<<includeclass>>|#include "vst-voices-dsp.h"|' \
	  "$(ARCH)/vst.cpp" > "$$tmp/vst-voices-arch.cpp"; \
	echo '#include "vst-voices.cpp"' >> "$$tmp/vst-voices-arch.cpp"; \
	for macros in none windows; do \
	  if [ $$macros = windows ]; then force="-include $(CURDIR)/windows-minmax.h"; else force=""; fi; \
	  echo "VST voices (min/max macros: $$macros)"; \
	  if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -Wno-deprecated-declarations -DFAUSTFLOAT=float $$force \
	       -I"$(CURDIR)" -I"$(CURDIR)/vst-stub" -I"$(ARCH)" "$$tmp/vst-voices-arch.cpp" -o "$$tmp/test"; then \
	    "$$tmp/test" || status=1; \
	  else \
	    echo "FAIL does not compile"; status=1; \
	  fi; \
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

# The multi controls of mspUI given double and float samples, also after the min and max macros of <windows.h>
.PHONY: check-mspui-multi
check-mspui-multi:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  for macros in none windows; do \
	    if [ $$macros = windows ]; then force="-include windows-minmax.h"; else force=""; fi; \
	    echo "mspUI multi controls (FAUSTFLOAT $$precision, min/max macros: $$macros)"; \
	    if $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision $$force \
	         -I"$(ARCH)" mspui-multi.cpp -o "$$tmp/test"; then \
	      "$$tmp/test" || status=1; \
	    else \
	      echo "FAIL does not compile"; status=1; \
	    fi; \
	  done; \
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

# The min and max macros of <windows.h> rewrite std::min(a, b), std::max(a, b) and
# std::numeric_limits<T>::max() wherever <windows.h> came first without NOMINMAX: in the host, or
# in a Faust header that includes it (timed-dsp.h, JSONUIDecoder.h, RtMidi.h, miniaudio.h...).
# The architecture files write (std::min)(a, b) and (std::numeric_limits<T>::max)() instead.
# Third-party code kept as distributed is not checked.
MINMAX_PATTERN := std::(min|max)[[:space:]]*\(|numeric_limits[[:space:]]*<[^>]*>[[:space:]]*::[[:space:]]*(min|max)[[:space:]]*\(
MINMAX_THIRD_PARTY := svgplot/plot.h svgplot/heatmap.h

.PHONY: check-minmax-lint
check-minmax-lint:
	@set -u; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	cd "$(ARCH)" || exit 2; \
	git ls-files -z --cached --others --exclude-standard -- '*.h' '*.hh' '*.hpp' '*.c' '*.cpp' \
	  '*.m' '*.mm' > "$$tmp/files" || exit 2; \
	xargs -0 grep -n -I -E '$(MINMAX_PATTERN)' /dev/null < "$$tmp/files" > "$$tmp/all" 2> "$$tmp/err"; \
	if [ -s "$$tmp/err" ]; then echo "FAIL grep:"; cat "$$tmp/err"; exit 2; fi; \
	grep -v -F $(foreach f,$(MINMAX_THIRD_PARTY),-e "$(f):") "$$tmp/all" > "$$tmp/found"; \
	echo "min/max macros of <windows.h>: $$(tr -cd '\0' < "$$tmp/files" | wc -c | tr -d ' ') files checked," \
	  "$$(echo $(MINMAX_THIRD_PARTY) | wc -w | tr -d ' ') third-party files left as distributed"; \
	if [ -s "$$tmp/found" ]; then \
	  echo "FAIL $$(wc -l < "$$tmp/found" | tr -d ' ') calls the macros rewrite, write (std::min)(...):"; \
	  cat "$$tmp/found"; exit 1; \
	fi

# Each header of minmax-headers.txt compiled alone after the min and max macros of <windows.h>, in
# float and double. A header that does not compile alone without the macros on this machine (a
# missing library) is counted as skipped, with its first error.
.PHONY: check-headers-minmax
check-headers-minmax:
	@set -u; status=0; checked=0; skipped=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for h in $$(grep -v '^#' minmax-headers.txt); do \
	  printf '#include "%s"\n' "$$h" > "$$tmp/one.cpp"; \
	  for precision in float double; do \
	    flags="-std=c++11 -fsyntax-only -w -DFAUSTFLOAT=$$precision -I$(ARCH)"; \
	    if ! $(CXX) $$flags "$$tmp/one.cpp" 2> "$$tmp/err"; then \
	      echo "SKIP $$h ($$precision): $$(grep -m1 'error' "$$tmp/err")"; skipped=$$((skipped + 1)); \
	    elif $(CXX) $$flags -include "$(CURDIR)/windows-minmax.h" "$$tmp/one.cpp" 2> "$$tmp/err"; then \
	      checked=$$((checked + 1)); \
	    else \
	      echo "FAIL $$h ($$precision) does not compile after the macros:"; \
	      grep -m3 'error' "$$tmp/err"; status=1; \
	    fi; \
	  done; \
	done; \
	echo "Headers after the min/max macros of <windows.h>: $$checked compiled, $$skipped skipped"; \
	exit $$status

# Decimation phase belongs to the sample stream, not to a compute block.
.PHONY: check-downsampler-phase
check-downsampler-phase:
	@set -eu; status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	for precision in float double; do \
	  $(CXX) $(CXXFLAGS) -std=c++11 -ffp-contract=off -DFAUSTFLOAT=$$precision \
	    -I"$(ARCH)" downsampler-phase.cpp -o "$$tmp/test"; \
	  echo "Downsampler phase ($$precision), headers: $(ARCH)"; \
	  "$$tmp/test" || status=1; \
	done; exit $$status
