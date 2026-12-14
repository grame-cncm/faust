LIB := $(shell faust --libdir)
LIB_OPT := /opt/local/lib
INC := $(shell faust --includedir)

DESTDIR ?=
PREFIX ?= /usr/local

LLVM := `llvm-config --link-static --ldflags --libs all --system-libs`

prefix := $(DESTDIR)$(PREFIX)

#all: wasm-test wasm-test-c wasm-machine-test
all: wasm-test

wasm-test: wasm-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 wasm-test.cpp -I $(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a $(LIB)/libwasmtime.a $(LLVM) -o wasm-test

# To test the wasm/MIR backend with static libfaust
wasm-test1: wasm-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 wasm-test.cpp -I $(INC) -L$(LIB_OPT) $(LIB)/libfaust.a $(LIB)/libmir.a -o wasm-test1

# To test the wasm/MIR backend with dynamic libfaust
wasm-test2: wasm-test.cpp
	$(CXX) -std=c++11 -O3 wasm-test.cpp -I $(INC) -L$(LIB) -lfaust -o wasm-test2

#wasm-test-c: wasm-test.c $(LIB)/libfaust.a
#	$(CXX) -O3 wasm-test.c -I $(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a $(LLVM) -o wasm-test-c

#wasm-machine-test: wasm-machine-test.cpp $(LIB)/libfaustmachine.a foo.wasm
#	$(CXX) -std=c++11 -O3 wasm-machine-test.cpp -I $(INC) -L$(LIB_OPT) $(LIB)/libfaustmachine.a -o wasm-machine-test

# The wasmtime runtime of a libfaust built with INCLUDE_WASMTIME, given explicitly:
#   make check-wasmtime-runtime LIBFAUST=<libfaust.a> WASMTIME_LIB=<libwasmtime.a>
# The headers come from this checkout (ARCH). Each case runs in its own process, so that an abort
# in one does not hide the others.
ARCH ?= ../../architecture
WASMTIME_CASES := long-block external-memory double not-wasm no-compute trap math-imports
ifeq ($(shell uname -s),Darwin)
WASMTIME_LDLIBS ?= -framework CoreFoundation -framework Security
else
WASMTIME_LDLIBS ?= -lpthread -ldl -lm
endif

.PHONY: check-wasmtime-runtime
check-wasmtime-runtime:
	@set -u; \
	if [ -z "$(LIBFAUST)" ] || [ -z "$(WASMTIME_LIB)" ]; then \
	  echo "usage: make check-wasmtime-runtime LIBFAUST=<libfaust.a with wasmtime> WASMTIME_LIB=<libwasmtime.a>"; \
	  exit 2; \
	fi; \
	status=0; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	$(CXX) $(CXXFLAGS) -std=c++11 -I"$(ARCH)" wasmtime-runtime.cpp "$(LIBFAUST)" "$(WASMTIME_LIB)" \
	  $(WASMTIME_LDLIBS) -o "$$tmp/test" || exit 1; \
	for c in $(WASMTIME_CASES); do \
	  "$$tmp/test" $$c; code=$$?; \
	  if [ $$code -ne 0 ]; then echo "$$c: FAIL (exit $$code)"; status=1; fi; \
	done; exit $$status

# The instances of a wasm factory, with a libfaust built with or without wasmtime:
#   make check-wasm-instances LIBFAUST=<libfaust.a> [WASMTIME_LIB=<libwasmtime.a>]
# A libfaust that needs other libraries (LLVM...) gets them through EXTRA_LDLIBS.
.PHONY: check-wasm-instances
check-wasm-instances:
	@set -u; \
	if [ -z "$(LIBFAUST)" ]; then \
	  echo "usage: make check-wasm-instances LIBFAUST=<libfaust.a> [WASMTIME_LIB=<libwasmtime.a>]"; \
	  exit 2; \
	fi; \
	tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	if [ -n "$(WASMTIME_LIB)" ]; then libs="$(WASMTIME_LIB) $(WASMTIME_LDLIBS)"; else libs=""; fi; \
	$(CXX) $(CXXFLAGS) -std=c++11 -I"$(ARCH)" wasm-instances.cpp "$(LIBFAUST)" $$libs \
	  $(EXTRA_LDLIBS) -o "$$tmp/test" || exit 1; \
	"$$tmp/test"; code=$$?; \
	if [ $$code -ne 0 ]; then echo "wasm-instances: FAIL (exit $$code)"; fi; exit $$code

foo.wasm:
	faust -lang wasm foo.dsp -o foo.wasm
	
install: 
	([ -e wasm-test ]) && cp wasm-test $(prefix)/bin
	([ -e wasm-machine-test ]) && cp wasm-machine-test $(prefix)/bin

test: wasm-test wasm-machine-test
	./wasm-test foo.dsp
	./wasm-machine-test foo.wasm

clean:
	rm -f wasm-test wasm-test-c wasm-machine-test foo.wasm
	
