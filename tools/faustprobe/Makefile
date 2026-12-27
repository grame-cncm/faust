# faustprobe needs libfaust with the LLVM backend, as a static library that
# already holds LLVM: libfaustwithllvm.a,
# installed by 'make install' of a build with the LLVM backend (see build/README.md).

DESTDIR   ?=
PREFIX    ?= /usr/local
prefix    := $(DESTDIR)$(PREFIX)

FAUST     ?= faust
INCDIR    ?= $(shell $(FAUST) -includedir)
LIBDIR    ?= $(shell $(FAUST) -libdir)
LIBFAUST  ?= $(LIBDIR)/libfaustwithllvm.a
CXX       ?= c++
CXXFLAGS  ?= -O2
LLVMCONFIG ?= llvm-config
SYSTEMLIBS ?= $(shell $(LLVMCONFIG) --link-static --system-libs 2>/dev/null)
LIBPATHS  ?= $(shell $(LLVMCONFIG) --ldflags 2>/dev/null) -L/opt/local/lib -L/opt/homebrew/lib

system := $(shell uname -s)
ifeq ($(system), Darwin)
DEADSTRIP := -Wl,-dead_strip
else
DEADSTRIP := -Wl,--gc-sections
endif

SOURCES := faustprobe.cpp analysis.cpp audio.cpp bands.cpp bs1770.cpp cache.cpp cli.cpp clicks.cpp engine.cpp eval.cpp json.cpp limit.cpp mode_freqresp.cpp \
           mode_poly.cpp mode_render.cpp mode_svg.cpp mode_train.cpp modulation.cpp noise.cpp pitch.cpp poly.cpp provenance.cpp \
           psychoacoustics.cpp report.cpp roughness.cpp sharpness.cpp text.cpp train.cpp
OBJECTS := $(SOURCES:%.cpp=build/%.o)

all: faustprobe

faustprobe: $(OBJECTS) $(LIBFAUST)
	$(CXX) $(OBJECTS) $(LIBFAUST) $(LDFLAGS) $(LIBPATHS) $(SYSTEMLIBS) -lz -lncurses -lpthread $(DEADSTRIP) -o $@

build/%.o: %.cpp $(wildcard *.h)
	@mkdir -p build
	$(CXX) -std=c++17 $(CXXFLAGS) -Wall -I$(INCDIR) -c $< -o $@

# The provenance of the JSON documents: the version of the checkout, its commit,
# and whether git lists a change of the tool's own sources. Rewritten only when
# it changes, so that provenance.o alone is rebuilt.
GIT      ?= git
VERSION  := $(shell sed -n 's/^version := //p' ../../Makefile 2>/dev/null)
COMMIT   := $(shell $(GIT) rev-parse HEAD 2>/dev/null)
MODIFIED := $(if $(shell $(GIT) status --porcelain --untracked-files=no -- . 2>/dev/null),true,false)

build/provenance.h: FORCE
	@mkdir -p build
	@printf '#define FAUSTPROBE_VERSION "%s"\n#define FAUSTPROBE_COMMIT "%s"\n#define FAUSTPROBE_MODIFIED %s\n' \
		"$(VERSION)" "$(COMMIT)" "$(MODIFIED)" > $@.new
	@cmp -s $@.new $@ && rm $@.new || mv $@.new $@

build/provenance.o: build/provenance.h

FORCE:

UNITSOURCES := tests/unit.cpp analysis.cpp audio.cpp bands.cpp bs1770.cpp clicks.cpp json.cpp limit.cpp modulation.cpp \
               noise.cpp pitch.cpp psychoacoustics.cpp roughness.cpp sharpness.cpp text.cpp

tests/unit: $(UNITSOURCES) $(wildcard *.h)
	$(CXX) -std=c++17 $(CXXFLAGS) -Wall $(UNITSOURCES) -o $@

test: faustprobe tests/unit
	@mkdir -p tests/out
	cd tests && ./unit
	./tests/run.sh

# 'make benchmark' at the root links faustprobe with the library of the build
# tree: rebuilding it here would link it with the installed one.
install:
	@test -x faustprobe || (echo "faustprobe is not built: run 'make benchmark' at the root, or 'make' here"; false)
	install -d $(prefix)/bin
	install -m 755 faustprobe $(prefix)/bin

uninstall:
	rm -f $(prefix)/bin/faustprobe

clean:
	rm -rf build faustprobe tests/unit tests/out

.PHONY: all test install uninstall clean FORCE
