# Makefile to exercise Faust compiler output across many backends.
# Default target builds C/C++, Cmajor, JSFX, Julia, etc. into a directory
# named after the Faust version (e.g., 2.82.5/...). Additional targets
# cover JSON generation/compare, platform-specific runs, and tracer demos.
system := $(shell uname -s)
system := $(shell echo $(system) | grep MINGW > /dev/null && echo MINGW || echo $(system))
ifeq ($(system), MINGW)
 FAUST ?= ../../build/bin/faust.exe
else
 FAUST ?= ../../build/bin/faust
endif
MAKE ?= make
FAUSTBENCH ?= faustbench -single
BENCH_OPTIONS ?=
BENCH_WARN_MIN ?= 5

# Source locations and includes shared across targets
SAMPLESROOT := ../..
REGRESSION := ..
FAUSTLIBS1 ?= ../../libraries
FAUSTLIBS2 ?= ../../libraries/old
FAUSTINC  ?= ../../architecture/faust

# Lists of DSPs used by the JSON targets (examples + codegen-tests, minus exclusions)
# but the examples that only ocpp compiles : the JSON targets use cpp
DSP_EXAMPLES := $(shell find $(SAMPLESROOT)/examples -name "*.dsp" | grep -v "TODO\|old\|faust-stk\|SAM" | xargs grep -L "Needs '-lang ocpp'")
DSP_REGRESSION := $(shell find $(REGRESSION)/codegen-tests -name "*.dsp" | grep -v BUG)

# Capture current Faust version to segregate outputs
version := $(shell $(FAUST) --version | grep Version | sed -e 's/^..*Version //')

cxxfiles  = $(shell find $(version) -name "*.cpp")
cfiles    = $(shell find $(version) -name "*.c")
cppobj := $(cxxfiles:%.cpp=%.o) 
cobj :=  $(cfiles:%.c=%.o)

CXX ?= g++
GCC ?= gcc

CPP_OPTIONS := -std=c++14 -Wno-unused-command-line-argument -I$(FAUSTINC)

C_OPTIONS := -Wno-unused-command-line-argument -I$(FAUSTINC)

BENCH_REF_VERSION ?= $(version)
BENCH_REF_DIR := $(BENCH_REF_VERSION)/bench-reference
BENCH_CSV ?=

# Common helpers for faustbench runs in this Makefile.
# Tools: faustbench, grep, sed, awk, mktemp.
define BENCH_SETUP
@set -e; \
bench_value() { \
  : Run faustbench and echo the parsed Mframes/sec value.; \
  file="$$1"; \
  tmp=$$(mktemp); \
  if $(FAUSTBENCH) $(BENCH_OPTIONS) -I $(FAUSTLIBS1) -I $(FAUSTLIBS2) "$$file" > "$$tmp" 2>&1; then \
    line="$$(grep -m1 'Mframes/sec' "$$tmp" || true)"; \
    if [ -n "$$line" ]; then \
      val="$$(printf '%s\n' "$$line" | sed -nE 's/.*: ([0-9.]+) Mframes\/sec.*/\1/p')"; \
      rm -f "$$tmp"; \
      if [ -n "$$val" ]; then \
        printf '%s' "$$val"; \
        return 0; \
      fi; \
    fi; \
  fi; \
  rm -f "$$tmp"; \
  return 1; \
}; \
rel_path() { \
  : Map an absolute example path to a samples-root-relative path.; \
  case "$$1" in \
    $(SAMPLESROOT)/*) printf '%s' "$${1#$(SAMPLESROOT)/}";; \
  esac; \
}; \
bench_ref_path() { \
  : Compute the reference file path for a given DSP file.; \
  rel=$$(rel_path "$$1"); \
  printf '%s/%s/%s.bench' "$(BENCH_REF_DIR)" "$$(dirname -- "$$rel")" "$$(basename "$$1")"; \
};
endef

# Default: run all backends plus native C/C++ compilation checks
all:
	$(MAKE) -f Make.lang outdir=cpp lang=cpp ext=cpp FAUSTOPTIONS=" -a ./min.cpp"
	$(MAKE) -f Make.lang outdir=ocpp lang=ocpp ext=cpp FAUSTOPTIONS=" -a ./min.cpp"
	$(MAKE) -f Make.lang outdir=c lang=c ext=c FAUSTOPTIONS=" -a ./min.c"
	$(MAKE) -f Make.lang outdir=cmajor lang=cmajor ext=cmajor FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=codebox lang=codebox ext=codebox FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=dlang lang=dlang ext=dlang FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=fir lang=fir ext=fir FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=julia lang=julia ext=julia FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=jsfx lang=jsfx ext=jsfx FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=interp lang=interp ext=fbc FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=linen lang=linen ext=linen FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=llvm lang=llvm ext=bc  FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=nnx lang=nnx ext=nnx FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=rust lang=rust ext=rs FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=wasm lang=wasm ext=wasm FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=wast lang=wast ext=wast FAUSTOPTIONS=""
	$(MAKE) gcc1
	$(MAKE) gcc2
	
json:  # Generate JSON descriptors only (-json/-O)
	$(call GENJSON,$(version)/json)
	
json-compare:
	@olddir=$(version)/json; newdir=$(version)/json-new; \
	if [ ! -d $$olddir ]; then \
		echo "Reference JSON directory '$$olddir' not found; run 'make json' first."; \
		exit 1; \
	fi; \
	rm -rf $$newdir; \
	$(call GENJSON,$$newdir); \
	diff -ru $$olddir $$newdir
	
# The regression scripts of the README : check-scripts runs those that need only faust and
# a C/C++ compiler ; check-scripts-all runs every one (they also need Java, Julia, Cargo,
# Node or the Xilinx ap_fixed.h header : SCRIPT_ARGS passes their paths). One verdict per
# script ; the target fails when one script fails.
SCRIPTS_CORE := backend-regions bargraph-groups block-partition circuit-selection clock-code clock-placement clock-propagation affine-root clock-regions column-fir dead-recursion-members defined-integer-operations directed-rounding display-contexts display-tail-sharing division-by-zero \
                dense-line-taps empty-letrec exe-path family-term-loop family-writable filter-gain float-limits gathered-sums late-taps llvm-foreign-functions \
                hoist-negation infinite-coefficients inline-math-pairs integer-pow mapp-remainders merge-sums multiplicative-algebra ocpp-examples ocpp-parallel-modes power-nature \
                minmax-ieee minmax-zeros phase-decisions primitive-labels random-regions real-power-ocpp region-diagrams scale-in-power scoped-options smoother-error-form spectral-diagrams step-regions svg-inner-process \
                soundfile-sample-range svg-root-name tables-read-by-generators \
                trig-special-angles
SCRIPTS_ALL  := $(SCRIPTS_CORE) fixed-point-tables integer-pow-backends java-math \
                julia-float-to-int math-domain nonfinite-constants signal-renderer-pow
SCRIPT_ARGS  ?=
SCRIPT_LIB   ?= $(abspath ../../libraries)
runscripts = test -f $(SCRIPT_LIB)/stdfaust.lib || { echo "NOT A VERDICT : $(SCRIPT_LIB) has no stdfaust.lib"; exit 2; }; \
	export FAUST_LIB_PATH=$(SCRIPT_LIB); log=$$(mktemp -d); bad=0; n=0; \
	$(abspath $(FAUST)) --version | grep "Source commit"; \
	echo "libraries : $(SCRIPT_LIB) $$(git -C $(SCRIPT_LIB) rev-parse --short HEAD 2>/dev/null)"; \
	for s in $(1); do \
	  n=$$((n+1)); \
	  if python3 $$s.py --faust $(abspath $(FAUST)) $(SCRIPT_ARGS) > $$log/$$s.txt 2>&1; then echo "ok    $$s"; \
	  else echo "FAIL  $$s"; tail -3 $$log/$$s.txt | sed 's/^/      /'; bad=$$((bad+1)); fi; \
	done; \
	rm -rf $$log; \
	echo "$$n scripts, $$bad failed"; \
	test $$n -gt 0 && test $$bad -eq 0

check-scripts:
	@$(call runscripts,$(SCRIPTS_CORE))

check-scripts-all:
	@$(call runscripts,$(SCRIPTS_ALL))

check: 
	export FAUST_DEBUG=FIR_VAR_CHECKER; \
	$(MAKE) -f Make.lang outdir=cpp lang=cpp ext=cpp FAUSTOPTIONS=" -a ./min.cpp"
	
release:
	$(MAKE) c
	$(MAKE) os
	$(MAKE) gcc1
	$(MAKE) gcc2
	$(MAKE) interp
	$(MAKE) trace
	
web:
	$(MAKE) -f Make.lang outdir=wasm lang=wasm ext=wasm FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=wast lang=wast ext=wast FAUSTOPTIONS=""
	
os:
	$(MAKE) -f Make.lang outdir=cppos0 lang=cpp ext=cpp FAUSTOPTIONS=" -os -a ./min.cpp"
	$(MAKE) -f Make.lang outdir=cos0 lang=c ext=c FAUSTOPTIONS="-lang c -os -a ./min.c"

c:  # Only C and C++ backends with minimal arch files
	$(MAKE) -f Make.lang outdir=cpp lang=cpp ext=cpp FAUSTOPTIONS=" -a ./min.cpp"
	$(MAKE) -f Make.lang outdir=ocpp lang=ocpp ext=o.cpp FAUSTOPTIONS=" -a ./min.cpp"
	$(MAKE) -f Make.lang outdir=c lang=c ext=c FAUSTOPTIONS=" -a ./min.c"

llvm:  # LLVM backend (scalar + vector)
	$(MAKE) -f Make.lang outdir=llvm lang=llvm ext=llvm FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=llvm/vec lang=llvm ext=llvm FAUSTOPTIONS=" -vec -lv 1"

julia:  # Julia backend
	$(MAKE) -f Make.lang outdir=julia lang=julia ext=julia FAUSTOPTIONS=""
	
rust:  # Rust backend
	$(MAKE) -f Make.lang outdir=rust lang=rust ext=rust FAUSTOPTIONS=""
	
trace:  # Interpreter tracer demo
	$(MAKE) -f Make.lang interp-tracer 
	
jtrace:  # Julia tracer demo
	$(MAKE) -f Make.lang julia-tracer 

cmajor: # faust2cmajor wrapper
	$(MAKE) -f Make.lang cmajor 

rnbo:  # faust2rnbo wrapper
	$(MAKE) -f Make.lang rnbo 
	
doc:  # Markdown/SVG documentation generation
	$(MAKE) -f Make.lang doc 

me:  # C++ backend with -me option
	$(MAKE) -f Make.lang outdir=cpp lang=cpp ext=cpp FAUSTOPTIONS=" -me -a ./min.cpp"

#########################################################################
# interp lang has a special status since the corresponding backend may not
# be available due to gcc specific extensions
interp:
	$(MAKE) -f Make.lang outdir=interp lang=interp ext=fbc FAUSTOPTIONS=""
	$(MAKE) -f Make.lang outdir=interp/vec lang=interp ext=fbc FAUSTOPTIONS=" -vec -lv 1"

bench-reference:  # Create benchmark reference for example DSPs using faustbench
	$(BENCH_SETUP) \
	for file in $(DSP_EXAMPLES); do \
		printf '[bench-reference] %s\n' "$$file"; \
		ref=$$(bench_ref_path "$$file"); \
		if [ -f "$$ref" ]; then \
			printf '[bench-reference] skip existing %s\n' "$$ref"; \
			continue; \
		fi; \
		mkdir -p "$$(dirname -- "$$ref")"; \
		if val="$$(bench_value "$$file")"; then \
			printf '%s\n' "$$val" > "$$ref"; \
		else \
			printf '[warn] could not parse bench output for %s\n' "$$file" >&2; \
		fi; \
	done

bench-check:  # Check current benchmarks against reference for example DSPs
	$(BENCH_SETUP) \
	refdir=$(BENCH_REF_DIR); \
	if [ ! -d "$$refdir" ]; then \
		echo "Reference benchmark directory '$$refdir' not found; run 'make bench-reference' first."; \
		exit 1; \
	fi; \
	if [ -n "$(BENCH_CSV)" ]; then \
		mkdir -p "$$(dirname -- "$(BENCH_CSV)")"; \
		printf 'file,ref,cur,diff_pct\n' > "$(BENCH_CSV)"; \
	fi; \
	total=0; better=0; worse=0; \
	for file in $(DSP_EXAMPLES); do \
		printf '[bench-check] %s\n' "$$file"; \
		ref=$$(bench_ref_path "$$file"); \
		if [ ! -f "$$ref" ]; then \
			printf '[skip] missing reference for %s\n' "$$file" >&2; \
			continue; \
		fi; \
		if cur="$$(bench_value "$$file")"; then \
			refval="$$(cat "$$ref")"; \
			if [ -n "$$cur" ] && [ -n "$$refval" ]; then \
				printf '[bench-check] ref %s cur %s for %s\n' "$$refval" "$$cur" "$$file"; \
				total=$$((total + 1)); \
				diff="$$(LC_ALL=C awk -v cur="$$cur" -v ref="$$refval" 'BEGIN { if (ref == 0) { print "inf"; } else { d=(cur-ref)/ref*100; if (d < 0) d=-d; printf "%.2f", d; } }')"; \
				delta="$$(LC_ALL=C awk -v cur="$$cur" -v ref="$$refval" 'BEGIN { if (ref == 0) { print "inf"; } else { d=(cur-ref)/ref*100; printf "%.2f", d; } }')"; \
				if [ -n "$(BENCH_CSV)" ]; then \
					printf '%s,%s,%s,%s\n' "$$(basename "$$file")" "$$refval" "$$cur" "$$delta" >> "$(BENCH_CSV)"; \
				fi; \
				if [ "$$diff" = "inf" ]; then \
					printf '[warn] zero reference for %s (ref %s)\n' "$$file" "$$refval" >&2; \
				else \
					is_warn=0; \
					if LC_ALL=C awk -v d="$$diff" -v min="$(BENCH_WARN_MIN)" 'BEGIN { exit !(d >= min) }'; then \
						is_warn=1; \
					fi; \
					if LC_ALL=C awk -v d="$$delta" 'BEGIN { exit !(d > 0) }'; then \
						better=$$((better + 1)); \
						printf '\033[32m[better]\033[0m %s +%s%% (ref %s, cur %s)\n' "$$file" "$$diff" "$$refval" "$$cur" >&2; \
					elif LC_ALL=C awk -v d="$$delta" 'BEGIN { exit !(d < 0) }'; then \
						worse=$$((worse + 1)); \
						printf '\033[31m[worse]\033[0m %s -%s%% (ref %s, cur %s)\n' "$$file" "$$diff" "$$refval" "$$cur" >&2; \
					else \
						printf '[same] %s 0.00%% (ref %s, cur %s)\n' "$$file" "$$refval" "$$cur" >&2; \
					fi; \
					if [ "$$is_warn" -eq 1 ]; then \
						printf '[warn] %s exceeds %s%% threshold\n' "$$file" "$(BENCH_WARN_MIN)" >&2; \
					fi; \
				fi; \
			else \
				printf '[warn] could not parse bench output for %s\n' "$$file" >&2; \
			fi; \
		else \
			printf '[warn] could not parse bench output for %s\n' "$$file" >&2; \
		fi; \
	done; \
	if [ "$$total" -gt 0 ]; then \
		better_pct="$$(LC_ALL=C awk -v b="$$better" -v t="$$total" 'BEGIN { printf "%.1f", (b / t) * 100 }')"; \
		worse_pct="$$(LC_ALL=C awk -v w="$$worse" -v t="$$total" 'BEGIN { printf "%.1f", (w / t) * 100 }')"; \
	else \
		better_pct="0.0"; \
		worse_pct="0.0"; \
	fi; \
	printf '[bench-check] total: %s, better: %s (%s%%), worse: %s (%s%%)\n' "$$total" "$$better" "$$better_pct" "$$worse" "$$worse_pct"

help:
	@echo "-------- FAUST compilation tests --------"
	@echo "Available targets are:"
	@echo " 'all' (default): compiles all the dsp found in the examples and regression"
	@echo "              folders using all backends (apart the interp backend)"
	@echo "              C and C++ output are also compile using $(GCC) and $(CXX)"
	@echo "              Output is located in a folder named using faust version ($(version))"
	@echo " 'release'  to test C++, C backend, 'os', 'interp' and 'trace' specific targets"
	@echo "Specific targets:"
	@echo " 'gcc1'       : compiles the C and C++ output of the 'cpp' and 'ocpp' backends"
	@echo " 'gcc2'       : compiles the C and C++ output of the 'c' backend"
	@echo " 'c'          : compiles using the 'cpp', 'ocpp' and 'c' backends"
	@echo " 'os'         : compiles using the 'cpp' and 'c' backends in -osX mode"
	@echo " 'llvm'       : compiles using the LLVM backend"
	@echo " 'interp'     : compiles using the interpreter backend"
	@echo " 'julia'      : compiles using the Julia backend"
	@echo " 'rust'       : compiles using the Rust backend"
	@echo " 'web'        : compiles using the wast/wasm backends"
	@echo " 'cmajor'     : compiles using faust2cmajor"
	@echo " 'rnbo'       : compiles using faust2rnbo"
	@echo " 'trace'      : compiles using the interp-tracer application"
	@echo " 'jtrace'     : compiles using Julia minimal-control architecture"
	@echo " 'json'       : generates JSON descriptions with '-json' and keeps them"
	@echo " 'json-compare': regenerates JSON (-json) and diffs against existing $(version)/json"
	@echo " 'me'         : compiles using the C++ backend with -me option"
	@echo " 'check'      : compiles using the C++ backend and FAUST_DEBUG=FIR_VAR_CHECKER"
	@echo " 'bench-reference' : creates faustbench references for example DSPs"
	@echo "                    Use FAUSTBENCH to setup the benchmark tool (default to 'faustbench -single')"
	@echo "                    Example: make bench-reference FAUSTBENCH=\"faustbench-llvm -scalar\""
	@echo "                    Use BENCH_OPTIONS to add additional compiler options"
	@echo "                    Example: make bench-reference BENCH_OPTIONS=\"-lang ocpp\""
	@echo " 'bench-check'     : compares current faustbench results to references"
	@echo "                    Use BENCH_OPTIONS to add additional compiler options"
	@echo "                    Example: make bench-check BENCH_OPTIONS=\"-lang ocpp\""
	@echo "                    Use BENCH_REF_VERSION to compare against another compiler's refs"
	@echo "                    Example: make bench-check BENCH_REF_VERSION=2.81.0"
	@echo "                    Use BENCH_WARN_MIN for percent warning threshold (default: 5)"
	@echo "                    Example: make bench-check BENCH_WARN_MIN=10"
	@echo "                    Use BENCH_CSV to write CSV output (file,ref,cur,diff_pct)"
	@echo "                    Example: make bench-check BENCH_CSV=bench-check.csv"
	@echo " 'doc'        : test the -mdoc, -svg options"

	@echo " 'clean'      : to remove the folder named using faust version"
	@echo "Using a specific version of Faust libraries:"
	@echo " 'make FAUSTLIBS=/path/to/libraries'"

gcc1: $(cppobj)

gcc2: $(cobj)

clean:
	rm -rf $(version)

# Generate JSON files only (no .o/.cpp) into a versioned directory using -json/-O.
#
# $(1): output root directory (e.g., $(version)/json or $(version)/json-new)
define GENJSON
@outdir=$(1); \
mkdir -p $$outdir; \
for file in $(DSP_EXAMPLES) $(DSP_REGRESSION); do \
	case $$file in \
	  $(SAMPLESROOT)/*) rel=$${file#$(SAMPLESROOT)/};; \
	  $(REGRESSION)/*) rel=$${file#$(REGRESSION)/};; \
	esac; \
	dest=$$outdir/$$(dirname -- "$$rel"); \
	mkdir -p "$$dest"; \
	$(FAUST) -lang cpp -I $(FAUSTLIBS1) -I $(FAUSTLIBS2) -json "$$file" -O "$$dest" > /dev/null; \
done
endef

#########################################################################
# rules for c/c++ compilation
%.o: %.cpp
	$(eval tmp1 := $(patsubst $(version)/cpp/%, $(SAMPLESROOT)/%, $(<D)))
	$(eval tmp := $(patsubst $(version)/ocpp/%, $(REGRESSION)/%, $(tmp1)))
	$(CXX) -c $(CPP_OPTIONS) -I$(tmp) $< -o $@ 

%.o: %.c
	$(eval tmp := $(patsubst $(version)/c/%, $(SAMPLESROOT)/%, $(<D)))
	$(GCC) -c $(C_OPTIONS) -I$(tmp) $< -o $@ 
