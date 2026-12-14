/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2025 GRAME, Centre National de Creation Musicale
    ---------------------------------------------------------------------
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU Lesser General Public License as published by
    the Free Software Foundation; either version 2.1 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#include <stdio.h>
#include <string.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <algorithm>

#ifdef _WIN32
#pragma warning(disable : 4251 4275 4800)
#endif

#include <math.h>

#include "compatibility.hh"
#include "libfaust.h"
#include "wasm_dsp_aux.hh"

#include "faust/gui/JSONUIDecoder.h"

#ifdef EMCC
#include <emscripten.h>
#include <emscripten/bind.h>
using namespace emscripten;
#endif

using namespace std;

dsp_factory_table<SDsp_factory> wasm_dsp_factory::gWasmFactoryTable;

#ifdef WASMTIME

using namespace std;
#define CTX(st) wasmtime_store_context(st)

// ---------------------------------------------------------------------
// Errors, traps and exports
// ---------------------------------------------------------------------

// The message of a wasmtime error, which is then deleted
static string takeMessage(wasmtime_error_t* error)
{
    wasm_byte_vec_t message;
    wasmtime_error_message(error, &message);
    string res(message.data, message.size);
    wasm_byte_vec_delete(&message);
    wasmtime_error_delete(error);
    return res.substr(0, res.find('\0'));
}

// The message of a trap, which is then deleted
static string takeMessage(wasm_trap_t* trap)
{
    wasm_message_t message;
    wasm_trap_message(trap, &message);
    string res(message.data, message.size);
    wasm_byte_vec_delete(&message);
    wasm_trap_delete(trap);
    return res.substr(0, res.find('\0'));
}

// Whether the module imports a memory, that is was compiled with an external memory
static bool importsMemory(const wasmtime_module_t* module)
{
    wasm_importtype_vec_t imports;
    wasmtime_module_imports(module, &imports);
    bool res = false;
    for (size_t i = 0; i < imports.size; i++) {
        res = res ||
              (wasm_externtype_kind(wasm_importtype_type(imports.data[i])) == WASM_EXTERN_MEMORY);
    }
    wasm_importtype_vec_delete(&imports);
    return res;
}

// The function 'name' exported by the instance: false if there is none
static bool exportedFunc(wasmtime_context_t* context, const wasmtime_instance_t* instance,
                         const char* name, wasmtime_func_t& func)
{
    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(context, instance, name, strlen(name), &item)) {
        return false;
    }
    bool res = (item.kind == WASMTIME_EXTERN_FUNC);
    if (res) {
        func = item.of.func;
    }
    wasmtime_extern_delete(&item);
    return res;
}

// ---------------------------------------------------------------------
// Functype helpers
// ---------------------------------------------------------------------

// helper – build 1-param/1-result functype (to be deleted by the caller)
static wasm_functype_t* fn_1_1(wasm_valkind_t p, wasm_valkind_t r)
{
    wasm_valtype_t* params[]  = {wasm_valtype_new(p)};
    wasm_valtype_t* results[] = {wasm_valtype_new(r)};

    // The vectors copy the arrays, and take ownership of the valtypes
    wasm_valtype_vec_t pvec;
    wasm_valtype_vec_t rvec;
    wasm_valtype_vec_new(&pvec, 1, params);
    wasm_valtype_vec_new(&rvec, 1, results);

    return wasm_functype_new(&pvec, &rvec);  // takes ownership of the vectors
}

// helper – 2-param/1-result
static wasm_functype_t* fn_2_1(wasm_valkind_t p0, wasm_valkind_t p1, wasm_valkind_t r0)
{
    wasm_valtype_t* params[]  = {wasm_valtype_new(p0), wasm_valtype_new(p1)};
    wasm_valtype_t* results[] = {wasm_valtype_new(r0)};

    wasm_valtype_vec_t pvec;
    wasm_valtype_vec_t rvec;
    wasm_valtype_vec_new(&pvec, 2, params);
    wasm_valtype_vec_new(&rvec, 1, results);

    return wasm_functype_new(&pvec, &rvec);
}

// ---------------------------------------------------------------------
// Host math callbacks
// ---------------------------------------------------------------------

// The math functions the WASM backend emits are host imports, so a DSP with
// transcendentals in its inner loop pays one wasm->host call per sample per
// call site. wasmtime's "unchecked" entry point uses the raw calling
// convention (wasmtime_val_raw_t, no per-call kind tagging or type check),
// which is materially cheaper than the checked one. Set
// FAUST_WASMTIME_RAW_MATH to 0 to fall back to the checked path.
//
// Measured on macOS arm64 (libfaust 2.85.5, wasmtime v47.0.2, 512-sample
// buffer): no change on DSP without transcendentals, 3-5x on DSP with them
// (a 5-shape antialiased clipper at 10 host calls/sample went 29 -> 142
// MBytes/sec). Output stays bit-identical to the interpreter backend.
//
// Note: wasmtime_val_raw_t fields are documented as little-endian, so the raw
// path needs a byte swap to be correct on a big-endian host. The checked
// fallback above is portable.
#ifndef FAUST_WASMTIME_RAW_MATH
#define FAUST_WASMTIME_RAW_MATH 1
#endif

#if FAUST_WASMTIME_RAW_MATH

#define UNARY_CB(NAME, FN, VKIND)                                                              \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, wasmtime_val_raw_t* vals, size_t) \
    {                                                                                          \
        if (VKIND == WASM_F32)                                                                 \
            vals[0].f32 = FN(vals[0].f32);                                                     \
        else                                                                                   \
            vals[0].f64 = FN(vals[0].f64);                                                     \
        return nullptr;                                                                        \
    }

#define BINARY_CB(NAME, FN, VKIND)                                                             \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, wasmtime_val_raw_t* vals, size_t) \
    {                                                                                          \
        if (VKIND == WASM_F32)                                                                 \
            vals[0].f32 = FN(vals[0].f32, vals[1].f32);                                        \
        else                                                                                   \
            vals[0].f64 = FN(vals[0].f64, vals[1].f64);                                        \
        return nullptr;                                                                        \
    }

#define PREDICATE_CB(NAME, FN, VKIND)                                                          \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, wasmtime_val_raw_t* vals, size_t) \
    {                                                                                          \
        int32_t res = (VKIND == WASM_F32) ? FN(vals[0].f32) : FN(vals[0].f64);                 \
        vals[0].i32 = res;                                                                     \
        return nullptr;                                                                        \
    }

#else

#define UNARY_CB(NAME, FN, VKIND)                                                                \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, const wasmtime_val_t* args, size_t, \
                                  wasmtime_val_t* res, size_t)                                   \
    {                                                                                            \
        res[0].kind = VKIND;                                                                     \
        if (VKIND == WASM_F32)                                                                   \
            res[0].of.f32 = FN(args[0].of.f32);                                                  \
        else                                                                                     \
            res[0].of.f64 = FN(args[0].of.f64);                                                  \
        return nullptr;                                                                          \
    }

#define BINARY_CB(NAME, FN, VKIND)                                                               \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, const wasmtime_val_t* args, size_t, \
                                  wasmtime_val_t* res, size_t)                                   \
    {                                                                                            \
        res[0].kind = VKIND;                                                                     \
        if (VKIND == WASM_F32)                                                                   \
            res[0].of.f32 = FN(args[0].of.f32, args[1].of.f32);                                  \
        else                                                                                     \
            res[0].of.f64 = FN(args[0].of.f64, args[1].of.f64);                                  \
        return nullptr;                                                                          \
    }

#define PREDICATE_CB(NAME, FN, VKIND)                                                            \
    static wasm_trap_t* NAME##_cb(void*, wasmtime_caller_t*, const wasmtime_val_t* args, size_t, \
                                  wasmtime_val_t* res, size_t)                                   \
    {                                                                                            \
        res[0].kind   = WASM_I32;                                                                \
        res[0].of.i32 = (VKIND == WASM_F32) ? FN(args[0].of.f32) : FN(args[0].of.f64);           \
        return nullptr;                                                                          \
    }

#endif

UNARY_CB(_sinf, ::sinf, WASM_F32)
UNARY_CB(_cosf, ::cosf, WASM_F32)
UNARY_CB(_tanf, ::tanf, WASM_F32)
UNARY_CB(_asinf, ::asinf, WASM_F32)
UNARY_CB(_acosf, ::acosf, WASM_F32)
UNARY_CB(_atanf, ::atanf, WASM_F32)
UNARY_CB(_expf, ::expf, WASM_F32)
UNARY_CB(_logf, ::logf, WASM_F32)
UNARY_CB(_log10f, ::log10f, WASM_F32)
UNARY_CB(_roundf, ::roundf, WASM_F32)
UNARY_CB(_sinhf, ::sinhf, WASM_F32)
UNARY_CB(_coshf, ::coshf, WASM_F32)
UNARY_CB(_tanhf, ::tanhf, WASM_F32)
UNARY_CB(_asinhf, ::asinhf, WASM_F32)
UNARY_CB(_acoshf, ::acoshf, WASM_F32)
UNARY_CB(_atanhf, ::atanhf, WASM_F32)

UNARY_CB(_sin, std::sin, WASM_F64)
UNARY_CB(_cos, std::cos, WASM_F64)
UNARY_CB(_tan, std::tan, WASM_F64)
UNARY_CB(_asin, std::asin, WASM_F64)
UNARY_CB(_acos, std::acos, WASM_F64)
UNARY_CB(_atan, std::atan, WASM_F64)
UNARY_CB(_exp, std::exp, WASM_F64)
UNARY_CB(_log, std::log, WASM_F64)
UNARY_CB(_log10, std::log10, WASM_F64)
UNARY_CB(_round, std::round, WASM_F64)
UNARY_CB(_sinh, std::sinh, WASM_F64)
UNARY_CB(_cosh, std::cosh, WASM_F64)
UNARY_CB(_tanh, std::tanh, WASM_F64)
UNARY_CB(_asinh, std::asinh, WASM_F64)
UNARY_CB(_acosh, std::acosh, WASM_F64)
UNARY_CB(_atanh, std::atanh, WASM_F64)

BINARY_CB(_atan2f, ::atan2f, WASM_F32)
BINARY_CB(_fmodf, ::fmodf, WASM_F32)
BINARY_CB(_powf, ::powf, WASM_F32)
BINARY_CB(_remainderf, ::remainderf, WASM_F32)

BINARY_CB(_atan2, std::atan2, WASM_F64)
BINARY_CB(_fmod, std::fmod, WASM_F64)
BINARY_CB(_pow, std::pow, WASM_F64)
BINARY_CB(_remainder, std::remainder, WASM_F64)

// copysign, isnan and isinf, as imported by the modules of the maths.lib functions
BINARY_CB(_copysignf, ::copysignf, WASM_F32)
BINARY_CB(_copysign, std::copysign, WASM_F64)

static int32_t isNaN(double x)
{
    return std::isnan(x) ? 1 : 0;
}

static int32_t isInf(double x)
{
    return std::isinf(x) ? 1 : 0;
}

PREDICATE_CB(_isnanf, isNaN, WASM_F32)
PREDICATE_CB(_isinff, isInf, WASM_F32)
PREDICATE_CB(_isnan, isNaN, WASM_F64)
PREDICATE_CB(_isinf, isInf, WASM_F64)

// abs(int)
#if FAUST_WASMTIME_RAW_MATH
static wasm_trap_t* _abs_cb(void*, wasmtime_caller_t*, wasmtime_val_raw_t* vals, size_t)
{
    vals[0].i32 = std::abs(vals[0].i32);
    return nullptr;
}
#else
static wasm_trap_t* _abs_cb(void*, wasmtime_caller_t*, const wasmtime_val_t* args, size_t,
                            wasmtime_val_t* res, size_t)
{
    res[0].kind   = WASM_I32;
    res[0].of.i32 = std::abs(args[0].of.i32);
    return nullptr;
}
#endif

// ---------------------------------------------------------------------
// Factory
// ---------------------------------------------------------------------

// A module that cannot run leaves the reason in fError (see checkFactory)
wasm_dsp_factory::wasm_dsp_factory(const string& binary_code) : wasm_dsp_factory_imp()
{
    fEngine = wasm_engine_new();
    fLinker = (fEngine) ? wasmtime_linker_new(fEngine) : nullptr;
    if (!fLinker) {
        fError = "cannot create the wasmtime engine";
        return;
    }

    // Register math funcs
    fError = registerMathFuns(fLinker);
    if (!fError.empty()) {
        return;
    }

    // Compile module
    wasm_byte_vec_new_uninitialized(&fWasmBytes, binary_code.size());
    memcpy(fWasmBytes.data, binary_code.data(), binary_code.size());

    if (wasmtime_error_t* error =
            wasmtime_module_new(fEngine, reinterpret_cast<const uint8_t*>(fWasmBytes.data),
                                fWasmBytes.size, &fModule)) {
        fModule = nullptr;
        fError  = "cannot compile the wasm module : " + takeMessage(error);
        return;
    }

    // Nothing provides an imported memory: a module compiled with internal_memory = false, or
    // a DSP with soundfiles (always compiled with an external memory)
    if (importsMemory(fModule)) {
        fError =
            "the wasm module imports its memory : the wasmtime runtime needs a module compiled "
            "with an internal memory (internal_memory = true, and no soundfile)";
        return;
    }

    // A first instance, to check the module and read the JSON at the start of its memory
    wasmtime_store_t*   store = wasmtime_store_new(fEngine, nullptr, nullptr);
    wasmtime_instance_t instance;
    char*               memory      = nullptr;
    size_t              memory_size = 0;
    wasm_dsp_exports    exports;
    if (instantiate(store, instance, memory, memory_size, exports, fError)) {
        const char* end = static_cast<const char*>(memchr(memory, 0, memory_size));
        if (!end || end == memory) {
            fError = "the wasm module has no JSON at the start of its memory";
        } else {
            fDecoder = createJSONUIDecoder(string(memory, size_t(end - memory)));
            // The audio buffers in wasm memory have the precision of the module, the caller's
            // ones are in FAUSTFLOAT: both must agree
            bool module_double = fDecoder->hasCompileOption("-double");
            bool host_double   = (sizeof(FAUSTFLOAT) == sizeof(double));
            if (module_double != host_double) {
                fError = string("the wasm module computes in ") +
                         (module_double ? "double" : "single") +
                         " precision, and this libfaust exchanges samples in " +
                         (host_double ? "double" : "single") + " precision (FAUSTFLOAT)";
            } else if (memory_size < wasm_dsp::requiredMemory(fDecoder)) {
                fError = "the memory of the wasm module cannot hold its DSP and its audio buffers";
            }
        }
    }
    if (store) {
        wasmtime_store_delete(store);
    }
}

bool wasm_dsp_factory::instantiate(wasmtime_store_t* store, wasmtime_instance_t& instance,
                                   char*& memory, size_t& memory_size, wasm_dsp_exports& exports,
                                   string& error)
{
    if (!store) {
        error = "cannot create a wasmtime store";
        return false;
    }
    wasm_trap_t* trap = nullptr;
    if (wasmtime_error_t* err =
            wasmtime_linker_instantiate(fLinker, CTX(store), fModule, &instance, &trap)) {
        error = "cannot instantiate the wasm module : " + takeMessage(err);
        return false;
    }
    if (trap) {
        error = "the start of the wasm module traps : " + takeMessage(trap);
        return false;
    }

    wasmtime_extern_t item;
    if (!wasmtime_instance_export_get(CTX(store), &instance, "memory", strlen("memory"), &item)) {
        error = "the wasm module exports no memory";
        return false;
    }
    bool is_memory = (item.kind == WASMTIME_EXTERN_MEMORY);
    if (is_memory) {
        memory      = reinterpret_cast<char*>(wasmtime_memory_data(CTX(store), &item.of.memory));
        memory_size = wasmtime_memory_data_size(CTX(store), &item.of.memory);
    }
    wasmtime_extern_delete(&item);
    if (!is_memory) {
        error = "the 'memory' export of the wasm module is not a memory";
        return false;
    }

    const struct {
        const char*      name;
        wasmtime_func_t* func;
    } funcs[] = {{"compute", &exports.compute},
                 {"getNumInputs", &exports.getNumInputs},
                 {"getNumOutputs", &exports.getNumOutputs},
                 {"getSampleRate", &exports.getSampleRate},
                 {"init", &exports.init},
                 {"instanceInit", &exports.instanceInit},
                 {"instanceConstants", &exports.instanceConstants},
                 {"instanceResetUserInterface", &exports.instanceResetUserInterface},
                 {"instanceClear", &exports.instanceClear}};
    for (const auto& f : funcs) {
        if (!exportedFunc(CTX(store), &instance, f.name, *f.func)) {
            error = string("the wasm module exports no function '") + f.name + "'";
            return false;
        }
    }
    return true;
}

wasm_dsp_factory* wasm_dsp_factory::checkFactory(wasm_dsp_factory* factory, string& error_msg)
{
    if (factory->fError.empty()) {
        return factory;
    }
    error_msg = "ERROR : " + factory->fError + "\n";
    delete factory;
    return nullptr;
}

//--------------------------------------------------------------------
// Helper: register one host callback
//--------------------------------------------------------------------
// The linker does not keep the type 'ft', which is deleted: the error message, or ""
#if FAUST_WASMTIME_RAW_MATH
static string define_func(wasmtime_linker_t* linker, const char* name, wasm_functype_t* ft,
                          wasmtime_func_unchecked_callback_t cb)
{
    wasmtime_error_t* error =
        wasmtime_linker_define_func_unchecked(linker, "env", 3,    // module name
                                              name, strlen(name),  // export name
                                              ft,                  // type
                                              cb,                  // callback
                                              nullptr,             // env  (not needed)
                                              nullptr              // finalizer (not needed)
        );
    wasm_functype_delete(ft);
    return (error) ? string("cannot define '") + name + "' : " + takeMessage(error) : "";
}
#else
static string define_func(wasmtime_linker_t* linker, const char* name, wasm_functype_t* ft,
                          wasmtime_func_callback_t cb)
{
    wasmtime_error_t* error = wasmtime_linker_define_func(linker, "env", 3,    // module name
                                                          name, strlen(name),  // export name
                                                          ft,                  // type
                                                          cb,                  // callback
                                                          nullptr,             // env  (not needed)
                                                          nullptr  // finalizer (not needed)
    );
    wasm_functype_delete(ft);
    return (error) ? string("cannot define '") + name + "' : " + takeMessage(error) : "";
}
#endif

string wasm_dsp_factory::registerMathFuns(wasmtime_linker_t* linker)
{
    string error = define_func(linker, "_abs", fn_1_1(WASM_I32, WASM_I32), _abs_cb);

// After an error, the other functions are not defined
#define REG_UN(name, kind) \
    error = (error.empty()) ? define_func(linker, #name, fn_1_1(kind, kind), name##_cb) : error
#define REG_BIN(name, kind) \
    error =                 \
        (error.empty()) ? define_func(linker, #name, fn_2_1(kind, kind, kind), name##_cb) : error
#define REG_PRED(name, kind) \
    error = (error.empty()) ? define_func(linker, #name, fn_1_1(kind, WASM_I32), name##_cb) : error

    // Float
    REG_UN(_sinf, WASM_F32);
    REG_UN(_cosf, WASM_F32);
    REG_UN(_tanf, WASM_F32);
    REG_UN(_asinf, WASM_F32);
    REG_UN(_acosf, WASM_F32);
    REG_UN(_atanf, WASM_F32);
    REG_UN(_expf, WASM_F32);
    REG_UN(_logf, WASM_F32);
    REG_UN(_log10f, WASM_F32);
    REG_UN(_roundf, WASM_F32);
    REG_UN(_sinhf, WASM_F32);
    REG_UN(_coshf, WASM_F32);
    REG_UN(_tanhf, WASM_F32);
    REG_UN(_asinhf, WASM_F32);
    REG_UN(_acoshf, WASM_F32);
    REG_UN(_atanhf, WASM_F32);

    REG_BIN(_atan2f, WASM_F32);
    REG_BIN(_fmodf, WASM_F32);
    REG_BIN(_powf, WASM_F32);
    REG_BIN(_remainderf, WASM_F32);
    REG_BIN(_copysignf, WASM_F32);

    REG_PRED(_isnanf, WASM_F32);
    REG_PRED(_isinff, WASM_F32);

    // Double
    REG_UN(_sin, WASM_F64);
    REG_UN(_cos, WASM_F64);
    REG_UN(_tan, WASM_F64);
    REG_UN(_asin, WASM_F64);
    REG_UN(_acos, WASM_F64);
    REG_UN(_atan, WASM_F64);
    REG_UN(_exp, WASM_F64);
    REG_UN(_log, WASM_F64);
    REG_UN(_log10, WASM_F64);
    REG_UN(_round, WASM_F64);
    REG_UN(_sinh, WASM_F64);
    REG_UN(_cosh, WASM_F64);
    REG_UN(_tanh, WASM_F64);
    REG_UN(_asinh, WASM_F64);
    REG_UN(_acosh, WASM_F64);
    REG_UN(_atanh, WASM_F64);

    REG_BIN(_atan2, WASM_F64);
    REG_BIN(_fmod, WASM_F64);
    REG_BIN(_pow, WASM_F64);
    REG_BIN(_remainder, WASM_F64);
    REG_BIN(_copysign, WASM_F64);

    REG_PRED(_isnan, WASM_F64);
    REG_PRED(_isinf, WASM_F64);

#undef REG_UN
#undef REG_BIN
#undef REG_PRED

    return error;
}

wasm_dsp_factory::wasm_dsp_factory(dsp_factory_base* factory)
    : wasm_dsp_factory(factory->getBinaryCode())
{
    fFactory = factory;
}

wasm_dsp_factory::~wasm_dsp_factory()
{
    delete fFactory;
    if (fModule) {
        wasmtime_module_delete(fModule);
    }
    if (fLinker) {
        wasmtime_linker_delete(fLinker);
    }
    if (fEngine) {
        wasm_engine_delete(fEngine);
    }
    wasm_byte_vec_delete(&fWasmBytes);
}

LIBFAUST_API string wasm_dsp_factory::getSHAKey()
{
    return fFactory->getSHAKey();
}
LIBFAUST_API void wasm_dsp_factory::setSHAKey(const string& sha_key)
{
    fFactory->setSHAKey(sha_key);
}

LIBFAUST_API string wasm_dsp_factory::getDSPCode()
{
    return fFactory->getDSPCode();
}
LIBFAUST_API void wasm_dsp_factory::setDSPCode(const string& code)
{
    fFactory->setDSPCode(code);
}

LIBFAUST_API string wasm_dsp_factory::getCompileOptions()
{
    return fDecoder->getCompileOptions();
}

LIBFAUST_API vector<string> wasm_dsp_factory::getLibraryList()
{
    return fDecoder->getLibraryList();
}

LIBFAUST_API vector<string> wasm_dsp_factory::getIncludePathnames()
{
    return fDecoder->getIncludePathnames();
}

LIBFAUST_API string wasm_dsp_factory::getJSON()
{
    if (!fDecoder) {
        return "";
    }
    if (auto* decoder = dynamic_cast<JSONUIDecoderReal<float>*>(fDecoder)) {
        return decoder->fJSON;
    }
    if (auto* decoder = dynamic_cast<JSONUIDecoderReal<double>*>(fDecoder)) {
        return decoder->fJSON;
    }
    return "";
}

wasm_dsp* wasm_dsp_factory::createDSPInstance()
{
    // A factory whose module cannot run, when not removed by checkFactory
    if (!fError.empty()) {
        cerr << "ERROR : wasm_dsp_factory::createDSPInstance : " << fError << endl;
        return nullptr;
    }
    wasmtime_store_t*   store = wasmtime_store_new(fEngine, nullptr, nullptr);
    wasmtime_instance_t instance;
    char*               memory      = nullptr;
    size_t              memory_size = 0;
    wasm_dsp_exports    exports;
    string              error;
    if (!instantiate(store, instance, memory, memory_size, exports, error)) {
        cerr << "ERROR : wasm_dsp_factory::createDSPInstance : " << error << endl;
        if (store) {
            wasmtime_store_delete(store);
        }
        return nullptr;
    }
    // Registered so that deleting the factory deletes its remaining instances first, as with
    // the interpreter and LLVM: an instance uses the engine and the module of its factory
    wasm_dsp* dsp = new wasm_dsp(this, store, memory, exports);
    gWasmFactoryTable.addDSP(this, dsp);
    return dsp;
}

// ---------------------------------------------------------------------
// DSP instance
// ---------------------------------------------------------------------

wasm_dsp::wasm_dsp(wasm_dsp_factory* factory, wasmtime_store_t* store, char* memory,
                   const wasm_dsp_exports& exports)
    : wasm_dsp_imp(factory, memory), fStore(store), fExports(exports)
{
    initDecoder();
}

wasm_dsp::~wasm_dsp()
{
    // Only wasm_dsp_factory::createDSPInstance creates a wasm_dsp
    wasm_dsp_factory::gWasmFactoryTable.removeDSP(static_cast<wasm_dsp_factory*>(fFactory), this);
    wasmtime_store_delete(fStore);
}

size_t wasm_dsp::requiredMemory(JSONUIDecoderBase* decoder)
{
    // As laid out by initDecoder: the DSP, then the pointers to the audio buffers, then the buffers
    size_t channels = size_t(decoder->getNumInputs() + decoder->getNumOutputs());
    return size_t(decoder->getDSPSize()) +
           channels * (sizeof(FAUSTFLOAT*) + size_t(kBufferSize) * sizeof(FAUSTFLOAT));
}

bool wasm_dsp::call(const wasmtime_func_t& func, const char* name, const wasmtime_val_t* args,
                    size_t nargs, wasmtime_val_t* results, size_t nresults)
{
    wasm_trap_t*      trap = nullptr;
    wasmtime_error_t* error =
        wasmtime_func_call(CTX(fStore), &func, args, nargs, results, nresults, &trap);
    if (!error && !trap) {
        return true;
    }
    // A failed call: the message is reported once, until the DSP is initialized again
    string message = (error) ? takeMessage(error) : "";
    if (trap) {
        message += (message.empty() ? "" : " ; ") + takeMessage(trap);
    }
    if (!fFailed) {
        cerr << "ERROR : wasm_dsp::" << name << " : " << message << endl;
    }
    fFailed = true;
    return false;
}

int wasm_dsp::callInt(const wasmtime_func_t& func, const char* name, int fallback)
{
    wasmtime_val_t arg;
    arg.kind   = WASM_I32;
    arg.of.i32 = 0;
    wasmtime_val_t res;
    return (call(func, name, &arg, 1, &res, 1) && res.kind == WASM_I32) ? res.of.i32 : fallback;
}

void wasm_dsp::callWithInt(const wasmtime_func_t& func, const char* name, int value)
{
    wasmtime_val_t args[2];
    args[0].kind   = WASM_I32;
    args[0].of.i32 = 0;
    args[1].kind   = WASM_I32;
    args[1].of.i32 = value;
    call(func, name, args, 2, nullptr, 0);
}

int wasm_dsp::getNumInputs()
{
    return callInt(fExports.getNumInputs, "getNumInputs", fFactory->fDecoder->getNumInputs());
}
int wasm_dsp::getNumOutputs()
{
    return callInt(fExports.getNumOutputs, "getNumOutputs", fFactory->fDecoder->getNumOutputs());
}
int wasm_dsp::getSampleRate()
{
    return callInt(fExports.getSampleRate, "getSampleRate", -1);
}

void wasm_dsp::instanceResetUserInterface()
{
    wasmtime_val_t arg;
    arg.kind   = WASM_I32;
    arg.of.i32 = 0;
    call(fExports.instanceResetUserInterface, "instanceResetUserInterface", &arg, 1, nullptr, 0);
}

void wasm_dsp::instanceClear()
{
    fFailed = false;
    wasmtime_val_t arg;
    arg.kind   = WASM_I32;
    arg.of.i32 = 0;
    call(fExports.instanceClear, "instanceClear", &arg, 1, nullptr, 0);
}

void wasm_dsp::init(int sr)
{
    fFailed = false;
    callWithInt(fExports.init, "init", sr);
}
void wasm_dsp::instanceInit(int sr)
{
    fFailed = false;
    callWithInt(fExports.instanceInit, "instanceInit", sr);
}
void wasm_dsp::instanceConstants(int sr)
{
    callWithInt(fExports.instanceConstants, "instanceConstants", sr);
}

wasm_dsp* wasm_dsp::clone()
{
    return reinterpret_cast<wasm_dsp*>(fFactory->createDSPInstance());
}

void wasm_dsp::compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
{
    // The audio buffers in the wasm memory hold kBufferSize frames: a longer block is
    // computed in slices of at most kBufferSize frames, a shorter one in a single call.
    // An empty block does not call the module, so that compute(0) changes nothing even with a
    // module whose loops test their end after their body.
    int offset = 0;
    while (!fFailed && offset < count) {
        int slice = std::min<int>(kBufferSize, count - offset);

        for (int c = 0; c < fFactory->fDecoder->getNumInputs(); ++c) {
            memcpy(fInputs[c], inputs[c] + offset, sizeof(FAUSTFLOAT) * slice);
        }

        wasmtime_val_t a[4];
        a[0].kind   = WASM_I32;
        a[0].of.i32 = 0;
        a[1].kind   = WASM_I32;
        a[1].of.i32 = slice;
        a[2].kind   = WASM_I32;
        a[2].of.i32 = fWasmInputs;
        a[3].kind   = WASM_I32;
        a[3].of.i32 = fWasmOutputs;
        if (!call(fExports.compute, "compute", a, 4, nullptr, 0)) {
            break;
        }

        for (int c = 0; c < fFactory->fDecoder->getNumOutputs(); ++c) {
            memcpy(outputs[c] + offset, fOutputs[c], sizeof(FAUSTFLOAT) * slice);
        }

        offset += slice;
    }

    // After a failed call, the frames not computed are silent
    if (offset < count) {
        for (int c = 0; c < fFactory->fDecoder->getNumOutputs(); ++c) {
            memset(outputs[c] + offset, 0, sizeof(FAUSTFLOAT) * (count - offset));
        }
    }
}

#else

// The JSON a Faust wasm module carries: the string at offset 0 of its first data segment
// (see WASMCodeContainer::produceClass), read from the module's sections, without a wasm
// engine to instantiate it. Empty if the module has none.
static unsigned long long readLEB128(const string& bytes, size_t& pos, bool& ok)
{
    unsigned long long result = 0;
    int                shift  = 0;
    while (pos < bytes.size() && shift < 64) {
        unsigned char byte = (unsigned char)bytes[pos++];
        result |= (unsigned long long)(byte & 0x7f) << shift;
        if (!(byte & 0x80)) {
            return result;
        }
        shift += 7;
    }
    ok = false;
    return 0;
}

static string wasmModuleJSON(const string& bytes)
{
    // Magic number "\0asm" and version
    if (bytes.size() < 8 || bytes.compare(0, 4, string("\0asm", 4)) != 0) {
        return "";
    }
    size_t pos = 8;
    bool   ok  = true;
    while (ok && pos < bytes.size()) {
        unsigned char id   = (unsigned char)bytes[pos++];
        size_t        size = (size_t)readLEB128(bytes, pos, ok);
        if (!ok || size > bytes.size() - pos) {
            return "";
        }
        size_t end = pos + size;
        if (id == 11) {
            // Data section: its first segment, active in memory 0 at 'i32.const 0'
            readLEB128(bytes, pos, ok);  // segment count
            unsigned long long flags = readLEB128(bytes, pos, ok);
            if (!ok || flags != 0 || pos >= end || (unsigned char)bytes[pos++] != 0x41) {
                return "";
            }
            unsigned long long offset = readLEB128(bytes, pos, ok);
            if (!ok || offset != 0 || pos >= end || (unsigned char)bytes[pos++] != 0x0b) {
                return "";
            }
            size_t length = (size_t)readLEB128(bytes, pos, ok);
            if (!ok || length > end - pos) {
                return "";
            }
            string data = bytes.substr(pos, length);
            // The JSON, without the padding that may follow it
            size_t zero = data.find('\0');
            return (zero == string::npos) ? data : data.substr(0, zero);
        }
        pos = end;
    }
    return "";
}

// Without wasmtime the module cannot be instantiated: its JSON is read in its data segment,
// so that getJSON, getCompileOptions... work as with wasmtime
LIBFAUST_API wasm_dsp_factory::wasm_dsp_factory(dsp_factory_base* factory)
{
    fFactory = factory;
    fJSON    = wasmModuleJSON(factory->getBinaryCode());
    fDecoder = fJSON.empty() ? nullptr : createJSONUIDecoder(fJSON);
}

LIBFAUST_API string wasm_dsp_factory::getName()
{
    // As with wasmtime: from the module's JSON (the base factory does not keep the name)
    return fDecoder ? fDecoder->getName() : fFactory->getName();
}

LIBFAUST_API string wasm_dsp_factory::getSHAKey()
{
    return fFactory->getSHAKey();
}
LIBFAUST_API void wasm_dsp_factory::setSHAKey(const string& sha_key)
{
    fFactory->setSHAKey(sha_key);
}

LIBFAUST_API string wasm_dsp_factory::getDSPCode()
{
    return fFactory->getDSPCode();
}
LIBFAUST_API void wasm_dsp_factory::setDSPCode(const string& code)
{
    fFactory->setDSPCode(code);
}

LIBFAUST_API string wasm_dsp_factory::getCompileOptions()
{
    return fDecoder->getCompileOptions();
}

LIBFAUST_API vector<string> wasm_dsp_factory::getLibraryList()
{
    return fDecoder->getLibraryList();
}

LIBFAUST_API vector<string> wasm_dsp_factory::getIncludePathnames()
{
    return fDecoder->getIncludePathnames();
}

LIBFAUST_API string wasm_dsp_factory::getJSON()
{
    return fJSON;
}

LIBFAUST_API vector<string> wasm_dsp_factory::getWarningMessages()
{
    return gWarningMessages;
}

LIBFAUST_API void wasm_dsp_factory::setMemoryManager(dsp_memory_manager* manager)
{
}

LIBFAUST_API dsp_memory_manager* wasm_dsp_factory::getMemoryManager()
{
    return nullptr;
}

LIBFAUST_API void wasm_dsp_factory::write(ostream* out, bool binary, bool small)
{
    fFactory->write(out, binary, small);
}

LIBFAUST_API void wasm_dsp_factory::writeHelper(ostream* out, bool binary, bool small)
{
    fFactory->writeHelper(out, binary, small);
}

LIBFAUST_API string wasm_dsp_factory::getBinaryCode()
{
    return fFactory->getBinaryCode();
}

LIBFAUST_API wasm_dsp* wasm_dsp_factory::createDSPInstance()
{
    wasm_dsp* dsp = new wasm_dsp(this);
    wasm_dsp_factory::gWasmFactoryTable.addDSP(this, dsp);
    return dsp;
}

LIBFAUST_API void wasm_dsp_factory::deleteDSPInstance(wasm_dsp* dsp)
{
    delete dsp;
}

// An instance deleted before its factory leaves the factory's list: deleting the factory
// would otherwise delete it a second time
wasm_dsp::~wasm_dsp()
{
    if (fFactory) {
        wasm_dsp_factory::gWasmFactoryTable.removeDSP(fFactory, this);
    }
}

#endif

// Bitcode: the module's binary code, with or without wasmtime

LIBFAUST_API wasm_dsp_factory* readWasmDSPFactoryFromBitcode(const string& bit_code,
                                                             string&       error_msg)
{
    wasm_dsp_factory* factory =
        new wasm_dsp_factory(new text_dsp_factory_aux("BitcodeDSP", "", "", bit_code, ""));
#ifdef WASMTIME
    if (!(factory = wasm_dsp_factory::checkFactory(factory, error_msg))) {
        return nullptr;
    }
#endif
    wasm_dsp_factory::gWasmFactoryTable.setFactory(factory);
    return factory;
}

LIBFAUST_API string writeWasmDSPFactoryToBitcode(wasm_dsp_factory* factory)
{
    return factory->getBinaryCode();
}

LIBFAUST_API wasm_dsp_factory* readWasmDSPFactoryFromBitcodeFile(const string& bit_code_path,
                                                                 string&       error_msg)
{
    ifstream infile;
    infile.open(bit_code_path, ifstream::in | ifstream::binary);

    if (infile.is_open()) {
        // get length of file:
        infile.seekg(0, infile.end);
        int length = infile.tellg();
        infile.seekg(0, infile.beg);

        // read code
        char* bit_code = new char[length];
        infile.read(bit_code, length);

        // create factory
        wasm_dsp_factory* factory = readWasmDSPFactoryFromBitcode(
            string(bit_code, length), error_msg);  // Keep the binary string

        infile.close();
        delete[] bit_code;

        return factory;
    } else {
        error_msg = "ERROR : cannot open '" + bit_code_path + "' file\n";
        return nullptr;
    }
}

LIBFAUST_API bool writeWasmDSPFactoryToBitcodeFile(wasm_dsp_factory* factory,
                                                   const string&     bit_code_path)
{
    ofstream outfile;
    outfile.open(bit_code_path, ofstream::out | ofstream::binary);
    if (outfile.is_open()) {
        outfile << factory->getBinaryCode();
        ;
        outfile.close();
        return true;
    } else {
        cerr << "writeWasmDSPFactoryToBitcodeFile : cannot open '" << bit_code_path << "' file\n";
        return false;
    }
}

// Static constructor

string wasm_dsp_factory::gErrorMessage = "";

// C++ API

LIBFAUST_API bool deleteWasmDSPFactory(wasm_dsp_factory* factory)
{
    return (factory) ? wasm_dsp_factory::gWasmFactoryTable.deleteDSPFactory(factory) : false;
}

LIBFAUST_API void deleteAllWasmDSPFactories()
{
    wasm_dsp_factory::gWasmFactoryTable.deleteAllDSPFactories();
}
