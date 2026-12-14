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

// The wasmtime runtime of a libfaust built with INCLUDE_WASMTIME. A module that cannot run gives
// no factory and a message, instead of a wasmtime abort; a trap in compute gives silence, reported
// once, instead of garbage; blocks longer than the 4096-frame wasm buffers are computed whole.
// The case to run is the first argument: each runs in its own process (see the Makefile), so that
// an abort in one does not hide the others.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <unistd.h>

#include "faust/dsp/wasm-dsp.h"

// 2 inputs: an integrator and a delay of 7 frames
static const char* kCode = "process = +~_, @(7);";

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

static bool contains(const std::string& text, const char* part)
{
    return text.find(part) != std::string::npos;
}

// What 'action' writes to the error channel
template <typename ACTION>
static std::string captureStderr(ACTION action)
{
    std::fflush(stderr);
    FILE* file  = std::tmpfile();
    int   saved = dup(2);
    dup2(fileno(file), 2);
    action();
    std::fflush(stderr);
    dup2(saved, 2);
    close(saved);
    std::string text;
    std::rewind(file);
    for (int c; (c = std::fgetc(file)) != EOF;) {
        text += char(c);
    }
    std::fclose(file);
    return text;
}

static int count(const std::string& text, const char* part)
{
    int n = 0;
    for (size_t pos = text.find(part); pos != std::string::npos; pos = text.find(part, pos + 1)) {
        ++n;
    }
    return n;
}

// ---------------------------------------------------------------------
// Reading and patching a wasm module
// ---------------------------------------------------------------------

static unsigned readU32(const std::string& bytes, size_t& pos)
{
    unsigned      res   = 0;
    int           shift = 0;
    unsigned char byte;
    do {
        byte = (unsigned char)bytes.at(pos++);
        res |= unsigned(byte & 0x7f) << shift;
        shift += 7;
    } while (byte & 0x80);
    return res;
}

// The content of section 'id': false if the module has none
static bool findSection(const std::string& bytes, int id, size_t& begin, size_t& end)
{
    size_t pos = 8;  // Magic number and version
    while (pos < bytes.size()) {
        int    section = (unsigned char)bytes[pos++];
        size_t size    = readU32(bytes, pos);
        if (section == id) {
            begin = pos;
            end   = pos + size;
            return true;
        }
        pos += size;
    }
    return false;
}

// The position of the name "compute" in the export section, and the function it exports
static bool findCompute(const std::string& bytes, size_t& name_pos, unsigned& index)
{
    size_t pos, end;
    if (!findSection(bytes, 7, pos, end)) {
        return false;
    }
    for (unsigned n = readU32(bytes, pos); n > 0; n--) {
        unsigned    length = readU32(bytes, pos);
        std::string name   = bytes.substr(pos, length);
        size_t      at     = pos;
        pos += length;
        int kind = (unsigned char)bytes[pos++];
        index    = readU32(bytes, pos);
        if (kind == 0 && name == "compute") {
            name_pos = at;
            return true;
        }
    }
    return false;
}

// The number of imported functions, which come first in the function index space
static unsigned importedFunctions(const std::string& bytes)
{
    size_t pos, end;
    if (!findSection(bytes, 2, pos, end)) {
        return 0;
    }
    unsigned functions = 0;
    for (unsigned n = readU32(bytes, pos); n > 0; n--) {
        for (int name = 0; name < 2; name++) {  // Module and field names
            pos += readU32(bytes, pos);
        }
        int kind = (unsigned char)bytes[pos++];
        if (kind == 0) {  // Function: its type
            readU32(bytes, pos);
            functions++;
        } else if (kind == 1 || kind == 2) {  // Table (reference type, limits) or memory (limits)
            pos += (kind == 1);
            int flags = (unsigned char)bytes[pos++];
            readU32(bytes, pos);
            if (flags & 1) {
                readU32(bytes, pos);
            }
        } else {  // Global: value type and mutability
            pos += 2;
        }
    }
    return functions;
}

// Replaces the body of function 'index' with 'unreachable', followed by 'nop' up to its own size,
// so that no size in the module changes
static bool makeTrap(std::string& bytes, unsigned index)
{
    size_t pos, end;
    if (!findSection(bytes, 10, pos, end)) {
        return false;
    }
    unsigned body = index - importedFunctions(bytes);
    unsigned n    = readU32(bytes, pos);
    for (unsigned k = 0; k < n; k++) {
        size_t size     = readU32(bytes, pos);
        size_t body_end = pos + size;
        if (k == body) {
            for (unsigned locals = readU32(bytes, pos); locals > 0; locals--) {
                readU32(bytes, pos);  // Count
                pos++;                // Value type
            }
            if (body_end - pos < 2) {
                return false;
            }
            bytes[pos] = char(0x00);  // unreachable
            for (size_t i = pos + 1; i < body_end - 1; i++) {
                bytes[i] = char(0x01);  // nop
            }
            bytes[body_end - 1] = char(0x0b);  // end
            return true;
        }
        pos = body_end;
    }
    return false;
}

// The binary of the module of kCode
static std::string goodModule()
{
    std::string       error;
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("good", kCode, 0, nullptr, error, true);
    if (!factory) {
        return "";
    }
    std::string bytes = writeWasmDSPFactoryToBitcode(factory);
    deleteWasmDSPFactory(factory);
    return bytes;
}

// ---------------------------------------------------------------------
// The cases
// ---------------------------------------------------------------------

// Blocks of every length, among them one longer than the wasm buffers, against the exact result
static void longBlock()
{
    std::string       error;
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("long", kCode, 0, nullptr, error, true);
    check(factory != nullptr, "factory: " + error);
    if (!factory) {
        return;
    }
    dsp* instance = factory->createDSPInstance();
    check(instance && instance->getNumInputs() == 2 && instance->getNumOutputs() == 2,
          "instance with 2 inputs and 2 outputs");
    if (!instance) {
        deleteWasmDSPFactory(factory);
        return;
    }

    // Small integers: the sums are exact in float
    const int          frames = 10000;
    std::vector<float> in0(frames), in1(frames), expected0(frames), expected1(frames);
    float              sum = 0;
    for (int i = 0; i < frames; i++) {
        in0[i] = float(i % 3);
        in1[i] = float(i % 5 + 1);
        sum += in0[i];
        expected0[i] = sum;
        expected1[i] = (i >= 7) ? in1[i - 7] : 0.f;
    }

    for (int block : {frames, 4096, 4097, 1000, 1}) {
        std::vector<float> out0(frames, -1.f), out1(frames, -1.f);
        instance->init(48000);
        float* none[] = {nullptr, nullptr};
        instance->compute(0, none, none);  // An empty block changes nothing
        for (int offset = 0; offset < frames; offset += block) {
            int    length    = std::min(block, frames - offset);
            float* inputs[]  = {in0.data() + offset, in1.data() + offset};
            float* outputs[] = {out0.data() + offset, out1.data() + offset};
            instance->compute(length, inputs, outputs);
        }
        int first = -1;
        for (int i = 0; i < frames && first < 0; i++) {
            if (out0[i] != expected0[i] || out1[i] != expected1[i]) {
                first = i;
            }
        }
        check(first < 0, "blocks of " + std::to_string(block) + " frames: first wrong frame " +
                             std::to_string(first) +
                             ((first < 0) ? std::string()
                                          : ", " + std::to_string(out0[first]) + " " +
                                                std::to_string(out1[first]) + " instead of " +
                                                std::to_string(expected0[first]) + " " +
                                                std::to_string(expected1[first])));
    }
    delete instance;
    deleteWasmDSPFactory(factory);
    std::printf("long-block: 5 block lengths, 2 x %d samples each\n", frames);
}

// No factory, and a message: the module would import its memory
static void externalMemory()
{
    std::string       error;
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("external", kCode, 0, nullptr, error, false);
    check(factory == nullptr, "no factory");
    check(contains(error, "imports its memory"), "message: " + error);
}

// No factory, and a message: the samples of a -double module are not FAUSTFLOAT
static void doublePrecision()
{
    std::string       error;
    const char*       argv[] = {"-double"};
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("double", kCode, 1, argv, error, true);
    check(factory == nullptr, "no factory");
    check(contains(error, "double precision"), "message: " + error);
}

// copysign, isnan and isinf, as maths.lib declares them: the module imports them from the host
static const char* kMathCode =
    "copysign = ffunction(float copysignf|copysign|copysignl (float, float), <math.h>, \"\");\n"
    "isnan = ffunction(int isnanf|isnan|isnanl (float), <math.h>, \"\");\n"
    "isinf = ffunction(int isinff|isinf|isinfl (float), <math.h>, \"\");\n"
    "process = _ <: copysign(_, -1.0), isnan, isinf;";

static void mathImports()
{
    std::string       error;
    wasm_dsp_factory* factory =
        createWasmDSPFactoryFromString("math", kMathCode, 0, nullptr, error, true);
    check(factory != nullptr, "a factory: " + error);
    if (factory) {
        dsp* instance = factory->createDSPInstance();
        instance->init(48000);
        const float inf     = std::numeric_limits<float>::infinity();
        const float nan     = std::numeric_limits<float>::quiet_NaN();
        float       in[6]   = {1.5f, -2.f, 0.f, nan, inf, -inf};
        float       out[3][6];
        float*      inputs[]  = {in};
        float*      outputs[] = {out[0], out[1], out[2]};
        instance->compute(6, inputs, outputs);
        for (int i = 0; i < 6; i++) {
            bool sign  = std::signbit(out[0][i]) && (std::isnan(in[i]) ? std::isnan(out[0][i])
                                                                       : out[0][i] == -std::fabs(in[i]));
            bool isnan = out[1][i] == (std::isnan(in[i]) ? 1.f : 0.f);
            bool isinf = out[2][i] == (std::isinf(in[i]) ? 1.f : 0.f);
            check(sign && isnan && isinf, "frame " + std::to_string(i) + ": copysign " +
                                              std::to_string(out[0][i]) + ", isnan " +
                                              std::to_string(out[1][i]) + ", isinf " +
                                              std::to_string(out[2][i]));
        }
        delete instance;
        deleteWasmDSPFactory(factory);
    }

    // The double versions are linked too: the module is then refused only for its precision
    const char* argv[] = {"-double"};
    factory = createWasmDSPFactoryFromString("math-double", kMathCode, 1, argv, error, true);
    check(factory == nullptr && contains(error, "double precision"),
          "-double refused for its precision only: " + error);
}

// No factory, and a message: the bytes are not a wasm module
static void notWasm()
{
    std::string       error;
    wasm_dsp_factory* factory = readWasmDSPFactoryFromBitcode("not a wasm module", error);
    check(factory == nullptr, "no factory");
    check(contains(error, "cannot compile the wasm module"), "message: " + error);
}

// No factory, and a message: the module exports no 'compute'
static void noCompute()
{
    std::string bytes = goodModule();
    size_t      name_pos;
    unsigned    index;
    check(findCompute(bytes, name_pos, index), "the module exports 'compute'");
    bytes[name_pos + 6] = 'X';  // "computX"
    std::string       error;
    wasm_dsp_factory* factory = readWasmDSPFactoryFromBitcode(bytes, error);
    check(factory == nullptr, "no factory");
    check(contains(error, "no function 'compute'"), "message: " + error);
}

// A compute that traps: silence instead of garbage, reported once until the next init
static void trap()
{
    std::string bytes = goodModule();
    size_t      name_pos;
    unsigned    index;
    check(findCompute(bytes, name_pos, index) && makeTrap(bytes, index),
          "compute replaced by a trap");
    std::string       error;
    wasm_dsp_factory* factory = readWasmDSPFactoryFromBitcode(bytes, error);
    check(factory != nullptr, "factory: " + error);
    if (!factory) {
        return;
    }
    dsp* instance = factory->createDSPInstance();
    check(instance != nullptr, "instance");
    if (!instance) {
        deleteWasmDSPFactory(factory);
        return;
    }

    std::vector<float> in(100, 1.f), out0(100, -1.f), out1(100, -1.f);
    float*             inputs[]  = {in.data(), in.data()};
    float*             outputs[] = {out0.data(), out1.data()};
    bool               silent    = true;
    std::string        messages  = captureStderr([&] {
        instance->init(48000);
        for (int i = 0; i < 3; i++) {
            std::fill(out0.begin(), out0.end(), -1.f);
            std::fill(out1.begin(), out1.end(), -1.f);
            instance->compute(100, inputs, outputs);
            for (int f = 0; f < 100; f++) {
                silent = silent && out0[f] == 0.f && out1[f] == 0.f;
            }
        }
        instance->init(48000);  // Reported again after init
        instance->compute(100, inputs, outputs);
    });
    check(silent, "the outputs are silent");
    check(count(messages, "ERROR : wasm_dsp::compute") == 2,
          "2 messages, one per init: " + messages);
    check(instance->getNumInputs() == 2 && instance->getSampleRate() == 48000,
          "the other functions still work");
    delete instance;
    deleteWasmDSPFactory(factory);
}

int main(int argc, const char* argv[])
{
    // A case that hangs fails, instead of blocking the target
    alarm(120);

    const struct {
        const char* name;
        void (*run)();
    } cases[]        = {{"long-block", longBlock},   {"external-memory", externalMemory},
                        {"double", doublePrecision}, {"not-wasm", notWasm},
                        {"no-compute", noCompute},   {"trap", trap},
                        {"math-imports", mathImports}};
    std::string name = (argc > 1) ? argv[1] : "";
    for (const auto& c : cases) {
        if (name == c.name) {
            c.run();
            std::printf("%s: %d checks, %d failures\n", c.name, gChecks, gFailures);
            return gFailures ? 1 : 0;
        }
    }
    std::printf("usage: %s <case>, a case among:", argv[0]);
    for (const auto& c : cases) {
        std::printf(" %s", c.name);
    }
    std::printf("\n");
    return 2;
}
