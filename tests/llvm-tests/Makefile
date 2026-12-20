LIB := $(shell faust --libdir)
LIB_OPT := /opt/local/lib
INC := $(shell faust --includedir)
system := $(shell uname -s)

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

all: llvm-test llvm-algebra-test llvm-test-c faust-dynamic-engine-test

faust-dynamic-engine-test: faust-dynamic-engine-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 faust-dynamic-engine-test.cpp /usr/local/include/faust/dsp/faust-dynamic-engine.cpp -DLLVM_DSP -DJACK_DRIVER -DPORTAUDIO_DRIVER -DRTAUDIO_DRIVER -DSOUNDFILE -I$(INC) -I$(INC_OPT) -lsndfile -ljack -lportaudio -lrtaudio -L$(LIB) -L$(LIB_OPT) $(LIB_OPT1) $(LIB)/libfaust.a -lpthread $(LLVM) -o faust-dynamic-engine-test

llvm-test: llvm-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 llvm-test.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a -lpthread $(LLVM) $(LDFLAGS) -o llvm-test

llvm-test-poly: llvm-test-poly.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 llvm-test-poly.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a `pkg-config --cflags --libs jack gtk+-2.0` -lpthread $(LLVM) $(LDFLAGS) -o llvm-test-poly

llvm-apiui-test: llvm-apiui-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 llvm-apiui-test.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a -lpthread $(LLVM) $(LDFLAGS) -o llvm-apiui-test

# To test the LLVM backend with dynamic libfaust on Apple M1 and Rosetta
llvm-test-x86: llvm-test.cpp 
	$(CXX) -arch x86_64 -std=c++11 -O3 llvm-test.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) -lfaust -lpthread -DJIT_TARGET="\"x86_64-apple-darwin\"" -o llvm-test

# To test the LLVM backend with dynamic libfaust on Apple M1
llvm-test-arm: llvm-test.cpp 
	$(CXX) -std=c++11 -O3 llvm-test.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) -lfaust -lpthread  -o llvm-test

llvm-test-c: llvm-test.c $(LIB)/libfaust.a
	$(CXX) llvm-test.c -O3 -I $(INC) -L$(LIB_OPT) $(LIB)/libfaust.a -lpthread $(LLVM) -o llvm-test-c

llvm-algebra-test: llvm-algebra-test.cpp $(LIB)/libfaust.a
	$(CXX) -std=c++11 -O3 llvm-algebra-test.cpp -I$(INC) -L$(LIB) -L$(LIB_OPT) $(LIB)/libfaust.a -lpthread $(LLVM) `pkg-config --cflags --libs gtk+-2.0` -o llvm-algebra-test

install: 
	([ -e llvm-test ]) && cp llvm-test $(prefix)/bin

# Testing

test: llvm-test
	./llvm-test foo.dsp

test-c: llvm-test-c
	./llvm-test-c foo.dsp

test-algebra :llvm-algebra-test
	./llvm-algebra-test

test-poly: llvm-test-poly
	./llvm-test-poly organ.dsp
	./llvm-test-poly organ-effect.dsp

clean:
	rm -f llvm-test llvm-test-poly llvm-test-c llvm-algebra-test faust-dynamic-engine-test
	
help:
	@echo "Available targets:"
	@echo "  test-algebra - test the DSP algebra API"
	@echo "  test         - test the factory/instance API"
	@echo "  test-c       - test the factory/instance API in C"
	@echo "  test-poly    - test the polyphonic factory/instance API, then with a gloabl effect"
	@echo "  check-opt-cache - test JIT optimization levels and factory cache identity"
	@echo "  check-json-init - test the widget values of the JIT, its JSON and FAUST_LLVM_RELOAD"
	@echo "  check-parse-double - test the number parser of the JSON decoder"
	@echo "  check-foreign-math - test isnan, isinf and the Bessel functions in the JIT, and a foreign function it cannot link"
	@echo "  help         - Display this help message"

# Use the library and compiler from the same build explicitly in regression gates.
FAUST ?= ../../build/bin/faust
OPT_CACHE_LIB ?= ../../build/lib/libfaust.dylib
OPT_CACHE_INC ?= ../../architecture
LLVM_TEST_MAX_LEVEL ?= 3
OPT_CACHE_TEST ?= /tmp/faust-llvm-opt-cache-test

.PHONY: check-opt-cache
check-opt-cache:
	$(FAUST) --version
	$(CXX) --version
	$(CXX) -std=c++11 -O1 -ffp-contract=off -DLLVM_TEST_MAX_LEVEL=$(LLVM_TEST_MAX_LEVEL) -I$(OPT_CACHE_INC) llvm-opt-cache-test.cpp $(OPT_CACHE_LIB) -Wl,-rpath,$(abspath $(dir $(OPT_CACHE_LIB))) -o $(OPT_CACHE_TEST)
	$(OPT_CACHE_TEST)

# Linked statically: libfaust.dylib is not part of every build.
JSON_INIT_LIB ?= ../../build/lib/libfaust.a
JSON_INIT_INC ?= ../../architecture
JSON_INIT_TEST ?= /tmp/faust-llvm-json-init-test

.PHONY: check-json-init
check-json-init:
	$(FAUST) --version
	$(CXX) --version
	$(CXX) -std=c++11 -O1 -ffp-contract=off -I$(JSON_INIT_INC) llvm-json-init-test.cpp $(JSON_INIT_LIB) -L$(LIB_OPT) $(LIB_OPT1) -lpthread $(LLVM) $(LDFLAGS) -o $(JSON_INIT_TEST)
	$(JSON_INIT_TEST) $(JSON_INIT_TEST).o

PARSE_DOUBLE_TEST ?= /tmp/faust-parse-double-test

.PHONY: check-parse-double
check-parse-double:
	$(CXX) --version
	$(CXX) -std=c++11 -O1 -ffp-contract=off -I$(JSON_INIT_INC) parse-double-test.cpp -o $(PARSE_DOUBLE_TEST)
	$(PARSE_DOUBLE_TEST)

# Linked statically, as check-json-init
FOREIGN_MATH_LIB ?= ../../build/lib/libfaust.a
FOREIGN_MATH_INC ?= ../../architecture
FOREIGN_MATH_TEST ?= /tmp/faust-llvm-foreign-math-test

.PHONY: check-foreign-math
check-foreign-math:
	$(FAUST) --version
	$(CXX) --version
	$(CXX) -std=c++11 -O1 -ffp-contract=off -I$(FOREIGN_MATH_INC) llvm-foreign-math-test.cpp $(FOREIGN_MATH_LIB) -L$(LIB_OPT) $(LIB_OPT1) -lpthread $(LLVM) $(LDFLAGS) -o $(FOREIGN_MATH_TEST)
	$(FOREIGN_MATH_TEST)
