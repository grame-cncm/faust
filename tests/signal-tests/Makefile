FAUST ?= faust
PYTHON ?= python3
LIB ?= $(shell $(FAUST) --libdir)
LIB_OPT := /opt/local/lib
INC ?= $(shell $(FAUST) --includedir)
system := $(shell uname -s)

ifeq ($(system), Darwin)
SHARED_LIBFAUST ?= $(LIB)/libfaust.dylib
else
SHARED_LIBFAUST ?= $(LIB)/libfaust.so
endif

.PHONY: all clean clean-api help api-info check-shared-api check-signal-api check-box-api check-signal-c-api check-box-c-api check-api-sequence check-signal-c-attach
.SECONDARY: signal-api-references.inc box-api-references.inc signal-c-api-references.inc box-c-api-references.inc

DESTDIR ?=
PREFIX ?= /usr/local
LIB_OPT1 ?=

ifeq ($(system), Darwin)
LIB_OPT1=-framework CoreFoundation
INC_OPT=/opt/local/include
else ifeq ($(system), Linux)
LDFLAGS=-Wl,--export-dynamic
endif

MACOSLIBS := -framework CoreAudio -framework AudioUnit -framework CoreServices -framework CoreMIDI -framework CoreFoundation

LLVM := `llvm-config --link-static --ldflags --libs all --system-libs`

prefix := $(DESTDIR)$(PREFIX)

all: signal-test

signal-test: signal-test.cpp $(LIB)/libfaust.a
	c++ -O3 -std=c++11 signal-test.cpp $(LIB)/libfaust.a $(LLVM) -L$(LIB_OPT) `pkg-config --cflags --libs gtk+-2.0` `pkg-config --cflags` $(MACOSLIBS) -o signal-test

# Link directly to the shared library so a static archive cannot hide missing exports.
signal-api-test box-api-test signal-c-api-test box-c-api-test: %-api-test: %-api-test.cpp %-api-references.inc $(SHARED_LIBFAUST) Makefile | api-info
	$(CXX) $(CXXFLAGS) -std=c++11 -I"$(INC)" $< "$(SHARED_LIBFAUST)" -Wl,-rpath,"$(abspath $(LIB))" $(LDFLAGS) -o $@

api-sequence-test: api-sequence-test.cpp $(SHARED_LIBFAUST) Makefile | api-info
	$(CXX) $(CXXFLAGS) -std=c++11 -I"$(INC)" $< "$(SHARED_LIBFAUST)" -Wl,-rpath,"$(abspath $(LIB))" $(LDFLAGS) -o $@

signal-c-attach-test: signal-c-attach-test.c $(SHARED_LIBFAUST) Makefile | api-info
	$(CC) $(CFLAGS) -std=c11 -I"$(INC)" $< "$(SHARED_LIBFAUST)" -Wl,-rpath,"$(abspath $(LIB))" $(LDFLAGS) -o $@

%-api-references.inc: $(INC)/faust/dsp/libfaust-%.h generate-api-references.py
	$(PYTHON) generate-api-references.py $< $@

api-info:
	$(FAUST) --version
	$(CXX) --version
	uname -sm
	@echo "Shared library under test: $(SHARED_LIBFAUST)"
	@echo "Public headers under test: $(INC)"
	@echo "Dates of the compiler and of the library (they must come from the same build):"
	@ls -lL "$(FAUST)" "$(SHARED_LIBFAUST)" | awk '{print "    " $$6, $$7, $$8, $$9}'

check-signal-api: signal-api-test
	./signal-api-test

check-box-api: box-api-test
	./box-api-test

check-signal-c-api: signal-c-api-test
	./signal-c-api-test

check-box-c-api: box-c-api-test
	./box-c-api-test

check-signal-c-attach: signal-c-attach-test
	./signal-c-attach-test

check-shared-api: check-signal-api check-box-api check-signal-c-api check-box-c-api check-signal-c-attach

# Successive compilations in one context against each compilation in a fresh process : the
# same refusals and the same generated code.
check-api-sequence: api-sequence-test
	@out=$$(mktemp -d); n=$$(./api-sequence-test count); \
	./api-sequence-test seq > $$out/seq.txt; \
	for i in $$(seq 1 $$n); do ./api-sequence-test one $$i >> $$out/fresh.txt; done; \
	if cmp -s $$out/seq.txt $$out/fresh.txt; then echo "$$n steps : one context gives what fresh processes give"; rm -r $$out; \
	else echo "$$n steps : one context DIFFERS from fresh processes"; diff $$out/seq.txt $$out/fresh.txt | head -40; rm -r $$out; exit 1; fi

install: 
	([ -e signal-test ]) && cp signal-test $(prefix)/bin

clean-api:
	rm -f signal-api-test box-api-test signal-c-api-test box-c-api-test api-sequence-test signal-c-attach-test signal-api-references.inc box-api-references.inc signal-c-api-references.inc box-c-api-references.inc

clean: clean-api
	rm -f signal-test
	
help:
	@echo "Available targets:"
	@echo "  signal-test - test the Signal interpreter"
	@echo "  check-shared-api - check public Signal and Box APIs against shared libfaust"
	@echo "  check-signal-api / check-box-api - check one public API"
	@echo "  check-api-sequence - successive compilations in one context against fresh processes"
	@echo "  check-signal-c-attach - check C Signal API attach operands against shared libfaust"
	@echo "  clean-api - remove API test executables and generated references"
	@echo "  help         - Display this help message"
