/************************************************************************
    FAUST Architecture File
    Copyright (C) 2026 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This Architecture section is free software; you can redistribute it
    and/or modify it under the terms of the GNU Lesser General Public License
    as published by the Free Software Foundation; either version 2.1 of
    the License, or (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this program; If not, see <http://www.gnu.org/licenses/>.
 ************************************************************************/

// The instances of a wasm factory, in a libfaust built with or without wasmtime. As with the
// interpreter and LLVM, deleting the factory deletes the instances still alive, and an instance
// deleted before its factory is not deleted again.
//
// The global operator delete is replaced to count the deletions of the two instances. Their memory
// is never freed, so that a second deletion is counted instead of corrupting the heap.

#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

#include "faust/dsp/wasm-dsp.h"

static void* gWatched[2]   = {nullptr, nullptr};
static int   gDeletions[2] = {0, 0};

static bool watched(void* ptr)
{
    for (int i = 0; i < 2; i++) {
        if (ptr && ptr == gWatched[i]) {
            ++gDeletions[i];
            return true;
        }
    }
    return false;
}

void* operator new(std::size_t size)
{
    if (void* ptr = std::malloc(size ? size : 1)) {
        return ptr;
    }
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept
{
    if (!watched(ptr)) {
        std::free(ptr);
    }
}

void operator delete(void* ptr, std::size_t) noexcept
{
    operator delete(ptr);
}

static int gChecks   = 0;
static int gFailures = 0;

static void check(bool ok, const std::string& what)
{
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("  FAIL %s\n", what.c_str());
    }
}

int main()
{
    std::string       error;
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("instances", "process = +~_;", 0, nullptr, error, true);
    check(factory != nullptr, "a factory: " + error);
    if (!factory) {
        std::printf("wasm-instances: %d checks, %d failures\n", gChecks, gFailures);
        return 1;
    }

    dsp* first  = factory->createDSPInstance();
    dsp* second = factory->createDSPInstance();
    check(first && second, "two instances");
    gWatched[0] = first;
    gWatched[1] = second;

    // The first one by its owner, the second one left to the factory
    delete first;
    bool deleted = deleteWasmDSPFactory(factory);

    check(deleted, "the factory is deleted");
    check(gDeletions[0] == 1, "the instance deleted before its factory is deleted once, not " +
                                  std::to_string(gDeletions[0]) + " times");
    check(gDeletions[1] == 1, "the factory deletes the instance still alive: deleted " +
                                  std::to_string(gDeletions[1]) + " times");

    std::printf("wasm-instances: %d checks, %d failures\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
