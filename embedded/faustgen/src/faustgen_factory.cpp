/************************************************************************
 FAUST Architecture File
 Copyright (C) 2012-2024 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This Architecture section is free software; you can redistribute it
 and/or modify it under the terms of the GNU Lesser General Public License
 as published by the Free Software Foundation; either version 2.1 of
 the License, or (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 GNU Lesser General Public License for more details.
 
 You should have received a copy of the GNU Lesser General Public License
 along with this program; If not, see <http://www.gnu.org/licenses/>.
 
 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************
 ************************************************************************/

#ifdef WIN32
#pragma warning (disable: 4244 4800 4267)
#define _CRT_SECURE_NO_WARNINGS
#else
#include <Carbon/Carbon.h>
#endif

#include "faustgen_factory.h"
#include "faustgen_cache.h"
#include "faustgen~.h"

#include <cctype>
#include <faust/dsp/libfaust.h>
#include <faust/dsp/poly-dsp.h>
#include <faust/dsp/wasm-dsp.h>

using namespace std;

const char* TEXT_APPL_LIST[] = {"Visual\\ Studio\\ Code", "Atom", "Smultron", "TextWrangler", "TextExit", "" };

// Globals
int faustgen_factory::gFaustCounter = 0;

//===================
// Faust DSP Factory
//===================

struct MyMeta : public Meta, public map<string, string>
{
    void declare(const char* key, const char* value)
    {
        (*this)[key] = value;
    }
    const string get(const char* key, const char* def)
    {
        return (this->find(key) != this->end()) ? (*this)[key] : def;
    }
};

struct FaustPluginMeta : public Meta
{
    FaustPluginMeta(::dsp* dsp)
    {
        dsp->metadata(this);
    }
    void declare(const char* key, const char* value)
    {
        if ((strcmp("name", key) == 0) || (strcmp("author", key) == 0)) {
            post("%s : %s", key, value);
        }
    }
};

#ifdef __APPLE__

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>

#if TARGET_CPU_ARM64
// Content of commonsyms.c, adding this code solves missing symbols issue.
t_common_symbols_table *_common_symbols = NULL;

void common_symbols_init(void)
{
    _common_symbols = common_symbols_gettable();
}
#endif

static string getTarget()
{
    int tmp;
    return (sizeof(&tmp) == 8) ? "" : "i386-apple-darwin10.6.0";
}

// Returns the serial number as a CFString.
// It is the caller's responsibility to release the returned CFString when done with it.

#if (MAC_OS_X_VERSION_MAX_ALLOWED < 120000) // Before macOS 12 Monterey
    #define kIOMainPortDefault kIOMasterPortDefault
#endif

static string getSerialNumber()
{
    io_service_t platformExpert = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOPlatformExpertDevice"));
    
    if (platformExpert) {
        CFTypeRef serialNumberAsCFString =
        IORegistryEntryCreateCFProperty(platformExpert,
                                        CFSTR(kIOPlatformSerialNumberKey),
                                        kCFAllocatorDefault, 0);
        if (serialNumberAsCFString) {
            char serial_name[256];
            CFStringGetCString((CFStringRef)serialNumberAsCFString, serial_name, 256, kCFStringEncodingMacRoman);
            string res = string(serial_name) + string(getCodeSize());
            CFRelease(serialNumberAsCFString);
            IOObjectRelease(platformExpert);
            return res;
        }
        IOObjectRelease(platformExpert);
    }
    return "";
}

#else

static string getTarget() { return ""; }

static int getComputerName(char* computer_name, DWORD* computer_name_lg)
{
    HKEY hKey;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                     "SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ComputerName",
                     0, KEY_QUERY_VALUE, &hKey ) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueEx(hKey, "ComputerName", NULL, NULL,
                        (LPBYTE) computer_name,
                        (LPDWORD) computer_name_lg) != ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return FALSE;
    }
    RegCloseKey(hKey);
    return TRUE;
}

static string getSerialNumber()
{
    char serial_name[256] = "Default Windows name";
    DWORD name_lg = 256;
    if (getComputerName(serial_name, &name_lg) == TRUE) {
        return string(serial_name) + string(getCodeSize());
    } else {
        return "Windows";
    }
}

#endif

static string getFolderFromFilename(const string& full_path)
{
    size_t first = full_path.find_first_of(SEPARATOR);
    size_t last = full_path.find_last_of(SEPARATOR);
    return (first != string::npos && last != string::npos) ? full_path.substr(first, last - first) : "";
}

static string getFolderFromPath(const string& full_path)
{
    size_t first = full_path.find_first_of(SEPARATOR);
    return (first != string::npos) ? full_path.substr(first, full_path.size() - first) : "";
}

static bool isSafePathSegment(const std::string& value)
{
    // Allow common filesystem characters while rejecting anything that could be
    // interpreted by the shell even when wrapped in double quotes.
    static const std::string forbidden = "\"`$|&;<>%\n\r";
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7F) return false;   // reject control chars
        if (forbidden.find(static_cast<char>(c)) != string::npos) return false;
    }
    return true;
}

// Build a factory and preload defaults/resource paths for a given DSP name
faustgen_factory::faustgen_factory(const string& name)
{
    m_siginlets = 0;
    m_sigoutlets = 0;
    
    fDefaultPath = path_getdefault();
    fName = name;
    fDSPfactory = nullptr;
    fBitCodeSize = 0;
    fBitCode = nullptr;
    fSourceCodeSize = 0;
    fSourceCode = sysmem_newhandleclear(1); // keep a valid empty handle
    gFaustCounter++;
    fFaustNumber = gFaustCounter;
    fOptLevel = LLVM_OPTIMIZATION;
    fSoundUI = nullptr;
    fSampleFormat = kNone;
    fSVGReady = false;
    
#ifdef __APPLE__
    // OSX only : access to the fautgen~ bundle
    CFBundleRef faustgen_bundle = CFBundleGetBundleWithIdentifier(CFSTR("com.grame.faustgen-"));  // - character added since SDK 7.3.3
    CFURLRef faustgen_ref = CFBundleCopyBundleURL(faustgen_bundle);
    UInt8 bundle_path[512];
    Boolean res = CFURLGetFileSystemRepresentation(faustgen_ref, true, bundle_path, 512);
    assert(res);
    
    // Built the complete resource path
    fResourcePath = string((const char*)bundle_path) + string(FAUST_LIBRARY_PATH);
    fLibraryPath.insert(fResourcePath);
    
    // Draw path in temporary folder
    fDrawPath = string(FAUST_DRAW_PATH);
#endif
    
#ifdef WIN32
    HMODULE handle = LoadLibrary("faustgen~.mxe64");
    if (handle) {
        // Get faustgen~.mxe64 path
        char name[512];
        GetModuleFileName(handle, name, 512);
        string str_name = string(name);
        str_name = str_name.substr(0, str_name.find_last_of("\\"));
        // Built the complete resource path
        fResourcePath = string(str_name) + string(FAUST_LIBRARY_PATH);
        fLibraryPath.insert(fResourcePath);
        // Draw path in temporary folder
        TCHAR lpTempPathBuffer[MAX_PATH];
        // Gets the temp path env string (no guarantee it's a valid path).
        DWORD dwRetVal = GetTempPath(MAX_PATH, lpTempPathBuffer);
        if (dwRetVal > MAX_PATH || (dwRetVal == 0)) {
            post("GetTempPath failed...");
            // Try our value instead...
            fDrawPath = string(str_name) + string(FAUST_DRAW_PATH);
        } else {
            fDrawPath = string(lpTempPathBuffer);
        }
        FreeLibrary(handle);
    } else {
        post("Error : cannot locate faustgen~.mxe64...");
        fDrawPath = "";
    }
#endif
}

// Tear down the factory, cached code, and generated resources
faustgen_factory::~faustgen_factory()
{
    free_dsp_factory();
    free_sourcecode();
    free_bitcode();
    
    remove_svg();
 
    delete fSoundUI;
    fSoundUI = nullptr;
}

// Free the stored Faust source code buffer
void faustgen_factory::free_sourcecode()
{
    if (fSourceCode) {
        sysmem_freehandle(fSourceCode);
    }
    fSourceCodeSize = 0;
    fSourceCode = nullptr;
}

// Free the stored bitcode buffer
void faustgen_factory::free_bitcode()
{
    if (fBitCode) {
        sysmem_freehandle(fBitCode);
    }
    fBitCodeSize = 0;
    fBitCode = nullptr;
}

// Free all DSP instances and delete the current DSP factory
void faustgen_factory::free_dsp_factory()
{
    // No object may compute while the factory goes: all their audio mutexes, then the UI one,
    // in the order of every other user (an object's audio, then the UI)
    for (const auto& it : fInstances) {
        it->lock_audio();
    }
    lock_ui();
    {
        // Free all instances
        for (const auto& it : fInstances) {
            it->free_dsp();
        }
    #ifdef INTERP_BACKEND
        deleteInterpreterDSPFactory(static_cast<interpreter_dsp_factory*>(fDSPfactory));
    #else
        deleteDSPFactory(static_cast<llvm_dsp_factory*>(fDSPfactory));
    #endif
        fDSPfactory = nullptr;
    }
    // The diagram drawn for this DSP, if any, is drawn again when asked
    fSVGReady = false;
    unlock_ui();
    for (const auto& it : fInstances) {
        it->unlock_audio();
    }
}

// Recreate an LLVM/Interp factory from cached bitcode
dsp_factory* faustgen_factory::create_factory_from_bitcode()
{
    // Alternate model using machine code
    string error_msg;
#ifdef INTERP_BACKEND
    dsp_factory* factory = readInterpreterDSPFactoryFromBitcode(*fBitCode, error_msg);
#else
    dsp_factory* factory = readDSPFactoryFromMachine(*fBitCode, getTarget(), error_msg);
#endif
    if (factory) {
        // Reset fSoundUI with the new factory getIncludePathnames
        delete fSoundUI;
        fSoundUI = new SoundUI(factory->getIncludePathnames(), -1, nullptr, true);
        /*
         vector<string> sound_directories = factory->getIncludePathnames();
         for (int i = 0; i < sound_directories.size(); i++) {
            post("sound_directories %d %s", i, sound_directories[i].c_str());
         }
        */
    } else {
        post("%s", error_msg.c_str());
    }
    return factory;
}

// Compile stored source code and rebuild the factory with current options
dsp_factory* faustgen_factory::create_factory_from_sourcecode()
{
    char name_app[64];
    snprintf(name_app, 64, "faustgen-%d", fFaustNumber);
    
    default_compile_options();
    print_compile_options();
    
    // Prepare compile options
    string error_msg;
    const char* argv[64];
    
    assert(fCompileOptions.size() < 64);
    int i = 0;
    for (const auto& it : fCompileOptions) {
        argv[i++] = (char*)it.c_str();
    }
    argv[fCompileOptions.size()] = nullptr;  // NULL terminated argv
  
#ifdef INTERP_BACKEND
    dsp_factory* factory = createInterpreterDSPFactoryFromString(name_app, *fSourceCode, fCompileOptions.size(), argv, error_msg);
#else
    dsp_factory* factory = createDSPFactoryFromString(name_app, *fSourceCode, fCompileOptions.size(), argv, getTarget(), error_msg, fOptLevel);
#endif

    if (factory) {
        // Reset fSoundUI with the new factory getIncludePathnames
        delete fSoundUI;
        fSoundUI = new SoundUI(factory->getIncludePathnames(), -1, nullptr, true);
        /*
        std::vector<std::string> sound_directories = factory->getIncludePathnames();
        for (int i = 0; i < sound_directories.size(); i++) {
            post("sound_directories %d %s", i, sound_directories[i].c_str());
        }
        */
        return factory;
    } else {
        // Hilight the error in the patch window
        if (fInstances.begin() != fInstances.end()) {
            (*fInstances.begin())->hilight_error(error_msg);
        }
        post("Invalid Faust code or compile options : %s", error_msg.c_str());
        return 0;
    }
}

// Write 'content' to 'path' through a temporary file renamed over it: a phone loading the
// file while it is written gets the old one or the new one, never half of one.
// On Windows, rename fails when the destination exists, as it does from the second DSP on:
// MoveFileEx replaces it (as faustgen_cache::write does).
static bool write_file_atomically(const std::string& path, const std::string& content)
{
    std::string temporary = path + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), content.size());
        if (!out) return false;
    }
#ifdef WIN32
    bool renamed = MoveFileExA(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    bool renamed = std::rename(temporary.c_str(), path.c_str()) == 0;
#endif
    if (!renamed) {
        std::remove(temporary.c_str());
        return false;
    }
    return true;
}

// Compile the source to wasm for the phones and write it in 'folder'
bool faustgen_factory::write_wasm(const std::string& folder, bool poly, std::string& error)
{
    if (!fSourceCode || fSourceCodeSize == 0) {
        error = "no source code";
        return false;
    }
    // The name of the LLVM compilation (create_factory_from_sourcecode), so that both
    // compilations give the controls the same paths
    char name_app[64];
    snprintf(name_app, 64, "faustgen-%d", fFaustNumber);
    
    // The library paths and the 'compileoptions' options, as for LLVM, but those only LLVM
    // reads; and the flush to zero faustwasm compiles with
    std::vector<std::string> options;
    for (const auto& path : fLibraryPath) {
        options.push_back("-I");
        options.push_back(path);
    }
    for (size_t i = 0; i < fOptions.size(); i++) {
        if (fOptions[i] == "-opt") {
            i++;
            continue;
        }
        options.push_back(fOptions[i]);
    }
    options.push_back("-ftz");
    options.push_back("2");
    std::vector<const char*> argv;
    for (const auto& option : options) argv.push_back(option.c_str());
    argv.push_back(nullptr);
    
    // Internal memory for a mono DSP, external memory for the voices of a polyphonic one
    wasm_dsp_factory* factory = createWasmDSPFactoryFromString(name_app, *fSourceCode, int(options.size()),
                                                               argv.data(), error, !poly);
    if (!factory) {
        if (error.empty()) error = "wasm compilation failed";
        return false;
    }
    std::string module = writeWasmDSPFactoryToBitcode(factory);
    std::string json = factory->getJSON();
    deleteWasmDSPFactory(factory);
    if (module.empty() || json.empty()) {
        // A libfaust older than the one where this API works without wasmtime
        error = "no wasm module or JSON from libfaust";
        return false;
    }
    // The module first: a phone told of the new JSON finds the module that goes with it
    if (!write_file_atomically(folder + "/dsp-module.wasm", module)
        || !write_file_atomically(folder + "/dsp-meta.json", json)) {
        error = "cannot write in " + folder;
        return false;
    }
    return true;
}

// Instantiate a DSP with optional polyphony and sample-format adaptation
::dsp* faustgen_factory::create_dsp_instance(int nvoices)
{
    // No code could be compiled (create_dsp_aux): a silent DSP keeping the current inputs and outputs
    if (!fDSPfactory) {
        fLastVoices = 0;
        return new silent_dsp(m_siginlets, m_sigoutlets);
    }
    
    ::dsp* dsp = fDSPfactory->createDSPInstance();
    
    // Check 'nvoices' metadata
    if (nvoices == 0) {
        MyMeta meta;
        dsp->metadata(&meta);
        std::string numVoices = meta.get("nvoices", "0");
        nvoices = atoi(numVoices.c_str());
        if (nvoices < 0) nvoices = 0;
    }
    
    // Add the sample size if needed
    if (fSampleFormat == kFloat) {
        dsp = new dsp_sample_adapter<float, double>(dsp);
    }
    
    // Possibly create polyphonic DSP
    if (nvoices > 0) {
        dsp = new mydsp_poly(dsp, nvoices, true);
    }
    fLastVoices = nvoices;
    
    return dsp;
}

// Build a DSP using bitcode, source, or fallback default, then refresh JSON
::dsp* faustgen_factory::create_dsp_aux()
{
    ::dsp* dsp = nullptr;
    string error;
    
    // Factory already allocated
    if (fDSPfactory) {
        dsp = create_dsp_instance();
        post("Factory already allocated, %i input(s), %i output(s)", dsp->getNumInputs(), dsp->getNumOutputs());
        goto end;
    }
    
    // Tries to create from bitcode: the machine code already compiled from this source with
    // these options, kept in the disk cache by any faustgen~ (faustgen_cache.h)
    if ((fBitCodeSize > 0) || restore_from_cache()) {
        fDSPfactory = create_factory_from_bitcode();
        if (fDSPfactory) {
            dsp = create_dsp_instance();
            FaustPluginMeta meta(dsp);
            post("Compilation from bitcode succeeded, %i input(s), %i output(s)", dsp->getNumInputs(), dsp->getNumOutputs());
            goto end;
        } else {
            post("Compilation from bitcode failed...");
        }
    }
    
    // Otherwise tries to create from source code
    if (fSourceCodeSize > 0) {
        fDSPfactory = create_factory_from_sourcecode();
        if (fDSPfactory) {
            save_to_cache();
            dsp = create_dsp_instance();
            FaustPluginMeta meta(dsp);
            post("Compilation from source code succeeded, %i input(s), %i output(s)", dsp->getNumInputs(), dsp->getNumOutputs());
            goto end;
        } else {
            post("Compilation from source code failed...");
        }
    }
    
    // Otherwise creates default DSP keeping the same input/output number
#ifdef INTERP_BACKEND
    fDSPfactory = createInterpreterDSPFactoryFromString("default", DEFAULT_CODE, 0, 0, error);
#else
    fDSPfactory = createDSPFactoryFromString("default", DEFAULT_CODE, 0, 0, getTarget(), error, 0);
#endif
    
    if (fDSPfactory) {
        dsp = create_dsp_instance();
        post("Allocation of default DSP succeeded, %i input(s), %i output(s)", dsp->getNumInputs(), dsp->getNumOutputs());
    } else {
        // libfaust cannot compile anything: the object stays silent instead of crashing Max
        dsp = create_dsp_instance();
        post("Even the default DSP cannot be compiled : %s", error.c_str());
        post("The object stays silent, %i input(s), %i output(s) : check the libfaust and LLVM faustgen~ is built with",
             dsp->getNumInputs(), dsp->getNumOutputs());
    }
    
end:
    assert(dsp);
    m_siginlets = dsp->getNumInputs();
    m_sigoutlets = dsp->getNumOutputs();
    
    // Prepare JSON
    make_json(dsp);
    return dsp;
}

// Build and cache the JSON UI description for the DSP
void faustgen_factory::make_json(::dsp* dsp)
{
    // Prepare JSON
    JSONUI builder(m_siginlets, m_sigoutlets);
    dsp->buildUserInterface(&builder);
    dsp->metadata(&builder);
    fJSON = builder.JSON();
}

// Register an additional library search directory
void faustgen_factory::add_library_path(const string& library_path)
{
    fLibraryPath.insert(library_path);
}

// Add a key/value compiler option pair
void faustgen_factory::add_compile_option(const string& key, const string& value)
{
    if ((key != "") && (value != "")) {
        fCompileOptions.push_back(key);
        fCompileOptions.push_back(value);
    }
}

// Add a single compiler option token
void faustgen_factory::add_compile_option(const string& value)
{
    if (value != "") {
        fCompileOptions.push_back(value);
    }
}

// Post the current compiler option list to the Max console
void faustgen_factory::print_compile_options()
{
    if (fCompileOptions.size() > 0) {
        post("-----------------------------");
        for (const auto& it : fCompileOptions) {
            post("Compile option = %s", it.c_str());
        }
        post("-----------------------------");
    }
}

// Populate compile options with defaults plus user overrides
void faustgen_factory::default_compile_options()
{
    // Clear and set default value
    fCompileOptions.clear();
    fSampleFormat = kNone;
    fOptLevel = LLVM_OPTIMIZATION;
    
    // All library paths (the SVG diagram is drawn on demand only, by generate_svg)
    for (const auto& it1 : fLibraryPath) {
        add_compile_option("-I", it1);
    }
    
    // All options set in the 'compileoptions' message
    StringVectorIt it;
    for (it = fOptions.begin(); it != fOptions.end(); it++) {
        // '-opt v' : parsed for LLVM optimization level
        if (*it == "-opt") {
            if (++it != fOptions.end()) {
                fOptLevel = atoi((*it).c_str());
            } else {
                post("Missing value after -opt, using default optimization level");
                break;
            }
        } else if (*it == "-single") {
            fSampleFormat = kFloat;
            add_compile_option(*it);
        } else if (*it == "-double") {
            fSampleFormat = kDouble;
            add_compile_option(*it);
        } else {
            add_compile_option(*it);
        }
    }
    
    // By defaut -double is used
    if (fSampleFormat == kNone) {
        fSampleFormat = kDouble;
        add_compile_option("-double");
    }
  
    // Vector mode by default
    /*
     add_compile_option("-vec");
     add_compile_option("-lv");
     add_compile_option("1");
     */
    /*
     Seems not necessary...
     fCompileOptions.push_back("-vs");
     stringstream num;
     num << sys_getblksize();
     add_compile_option(num.str());
     */
}

void faustgen_factory::load_library_paths(t_dictionary* d)
{
    // Load fLibraryPath
    int i = 0;
    const char* read_library_path;
    char library_path[32];

    while (true) {
        snprintf(library_path, 32, "library_path%d", i++);
        t_max_err err = dictionary_getstring(d, gensym(library_path), &read_library_path);
        if (err == MAX_ERR_NONE) {
            fLibraryPath.insert(read_library_path);
        } else {
            break;
        }
    }
}

void faustgen_factory::load_compile_options(t_dictionary* d)
{
    // Load fOptions: options like '-pn <name>' define which DSP is compiled from the source,
    // so they are needed when the cache is ignored. Older patches have none.
    fOptions.clear();
    int i = 0;
    const char* read_compile_option;
    char compile_option[32];

    while (true) {
        snprintf(compile_option, 32, "compile_option%d", i++);
        t_max_err err = dictionary_getstring(d, gensym(compile_option), &read_compile_option);
        if (err == MAX_ERR_NONE) {
            fOptions.push_back(read_compile_option);
        } else {
            break;
        }
    }
}

void faustgen_factory::default_source_code()
{
    // Otherwise tries to create from default source code
    free_sourcecode();
    fSourceCodeSize = strlen(DEFAULT_SOURCE_CODE);
    fSourceCode = sysmem_newhandleclear(fSourceCodeSize + 1);
    sysmem_copyptr(DEFAULT_SOURCE_CODE, *fSourceCode, fSourceCodeSize);
}

void faustgen_factory::load_source_code(t_dictionary* d)
{
    // Load all library paths
    load_library_paths(d);

    // getfromdictionary can be called more than once on the same factory.
    free_sourcecode();
    
    // Read sourcecode size key
    t_atom_long source_code_size = 0;
    t_max_err err = dictionary_getlong(d, gensym("sourcecode_size"), &source_code_size);
    if ((err != MAX_ERR_NONE) || (source_code_size < 0)) {
        default_source_code();
        return;
    }
    
    // Read and validate the dictionary string before allocating/copying it.
    const char* sourcecode = nullptr;
    err = dictionary_getstring(d, gensym("sourcecode"), &sourcecode);   // The retrieved pointer references the string in the dictionary, it is not a copy.
    const size_t source_length = (sourcecode) ? strlen(sourcecode) : 0;
    if ((err == MAX_ERR_NONE) && sourcecode
        && ((source_length == static_cast<size_t>(source_code_size))
            || (source_length + 1 == static_cast<size_t>(source_code_size)))) {
        // Older file-import paths persisted the handle size, including the
        // terminator. Normalize both representations to the text byte count.
        fSourceCodeSize = static_cast<long>(source_length);
        fSourceCode = sysmem_newhandleclear(fSourceCodeSize + 1);        // Keep room for the null terminator.
        sysmem_copyptr(sourcecode, *fSourceCode, fSourceCodeSize);
        return;
    }
    
    // Falling back to default source
    default_source_code();
}

// Load factory settings from a saved Max dictionary: the source, the library paths and the
// compile options. The compiled code is not in the patch: create_dsp_aux finds it in the disk
// cache, or compiles the source ('machinecode' keys of older patches are ignored)
void faustgen_factory::getfromdictionary(t_dictionary* d)
{
    // A dictionary may be applied repeatedly to an existing named factory:
    // never keep the code compiled for the previous one, nor its diagram
    free_bitcode();
    fSVGReady = false;
    fSampleFormat = kNone;

    load_compile_options(d);
    load_source_code(d);

    // Rebuild the effective option list, shown by 'View compile options', used to generate
    // codebox, and giving the sample format of the code
    default_compile_options();
}

// Called when saving the Max patcher
// This function saves the necessary data inside the JSON file (Faust sourcecode)
// Persist factory version, paths, compile options and source into the patcher dictionary
// (the compiled code stays in the disk cache)
void faustgen_factory::appendtodictionary(t_dictionary* d)
{
    post("Saving object version, library_path, compile options and sourcecode...");

    // Write faustgen~ version
    dictionary_appendstring(d, gensym("version"), FAUSTGEN_VERSION);

    // Write fLibraryPath
    int i = 0;
    for (const auto &it : fLibraryPath) {
        char library_path[32];
        snprintf(library_path, 32, "library_path%d", i++);
        dictionary_appendstring(d, gensym(library_path), it.c_str());
    }
    
    // Write fOptions, one key per option since an option may contain spaces
    i = 0;
    for (const auto& it : fOptions) {
        char compile_option[32];
        snprintf(compile_option, 32, "compile_option%d", i++);
        dictionary_appendstring(d, gensym(compile_option), it.c_str());
    }
    
    // Write source code
    if (fSourceCode && (fSourceCodeSize > 0)) {
        dictionary_appendlong(d, gensym("sourcecode_size"), fSourceCodeSize);
        dictionary_appendstring(d, gensym("sourcecode"), *fSourceCode);
    }
}

// The key of the code compiled from fSourceCode with fOptions: everything the machine code
// depends on (faustgen~, libfaust and LLVM versions, machine and target, backend, source,
// options, library paths), each field preceded by its length, then hashed
string faustgen_factory::cache_key()
{
    stringstream key;
    auto field = [&key](const string& value) { key << value.size() << ':' << value << '\n'; };
    field(FAUSTGEN_VERSION);
    field(getCLibFaustVersion());
    field(getSerialNumber());
    field(getTarget());
#ifdef INTERP_BACKEND
    field("interpreter");
#else
    field("llvm");
#endif
    field(get_sourcecode());
    for (const auto& it : fOptions) {
        field(it);
    }
    key << "--\n";
    for (const auto& it : fLibraryPath) {
        field(it);
    }
    return generateSHA1(key.str());
}

// Use as fBitCode the machine code compiled from this source with fOptions, found in the cache
bool faustgen_factory::restore_from_cache()
{
    // The option list and the sample format of these options
    default_compile_options();
    string machine_code;
    if (!faustgen_cache::read(cache_key(), machine_code)) {
        return false;
    }
    free_bitcode();
    fBitCodeSize = machine_code.size();
    fBitCode = sysmem_newhandleclear(fBitCodeSize + 1);
    sysmem_copyptr(machine_code.c_str(), *fBitCode, fBitCodeSize);
    post("Machine code compiled with these compile options found in the cache, so no recompilation");
    return true;
}

// Keep in the cache the machine code of fDSPfactory, just compiled from source with fOptions
void faustgen_factory::save_to_cache()
{
#ifdef INTERP_BACKEND
    string machine_code = writeInterpreterDSPFactoryToBitcode(static_cast<interpreter_dsp_factory*>(fDSPfactory));
#else
    string machine_code = writeDSPFactoryToMachine(static_cast<llvm_dsp_factory*>(fDSPfactory), getTarget());
#endif
    if (!faustgen_cache::write(cache_key(), machine_code, fDSPfactory->getLibraryList())) {
        post("Compiled code cannot be written in the cache '%s'", faustgen_cache::directory().c_str());
    }
}

// Try to open a generated SVG diagram and report success
bool faustgen_factory::try_open_svg()
{
    if (!isSafePathSegment(fDrawPath)) {
        post("Unsafe draw path, cannot open SVG");
        return false;
    }
    // Open the svg diagram file inside a web browser
    char command[512];
#ifdef WIN32
    snprintf(command, 512, "type \"file:///%sfaustgen-%d-svg/process.svg\"", fDrawPath.c_str(), fFaustNumber);
#else
    snprintf(command, 512, "open \"file://%sfaustgen-%d-svg/process.svg\"", fDrawPath.c_str(), fFaustNumber);
#endif
    return (system(command) == 0);
}

// Launch the system viewer on the generated SVG diagram
void faustgen_factory::open_svg()
{
    if (!isSafePathSegment(fDrawPath)) {
        post("Unsafe draw path, refusing to open SVG");
        return;
    }
    // Open the svg diagram file inside a web browser
    char command[512];
#ifdef WIN32
    snprintf(command, 512, "start \"\" \"file:///%sfaustgen-%d-svg/process.svg\"", fDrawPath.c_str(), fFaustNumber);
#else
    snprintf(command, 512, "open \"file://%sfaustgen-%d-svg/process.svg\"", fDrawPath.c_str(), fFaustNumber);
#endif
    system(command);
}

// Remove generated SVG artifacts for this factory instance
void faustgen_factory::remove_svg()
{
    if (!isSafePathSegment(fDrawPath)) {
        post("Unsafe draw path, refusing to remove SVG");
        return;
    }
    // Possibly done by "compileoptions" or display_svg
    char command[512];
#ifdef WIN32
    snprintf(command, 512, "rmdir /S/Q \"%sfaustgen-%d-svg\"", fDrawPath.c_str(), fFaustNumber);
#else
    snprintf(command, 512, "rm -r \"%sfaustgen-%d-svg\"", fDrawPath.c_str(), fFaustNumber);
#endif
    system(command);
}

// Draw the block diagram of the current source in '<fDrawPath>faustgen-<n>-svg', without
// compiling it: with '-e', libfaust stops after the evaluation of 'process', where the diagram
// is drawn, and writes the expanded source, removed at once. A diagram may take hundreds of
// megabytes, so it is drawn only when asked (display_svg), never at each compilation
bool faustgen_factory::generate_svg()
{
    if (fDrawPath.empty() || !isSafePathSegment(fDrawPath)) {
        post("Unsafe or missing draw path, cannot generate SVG");
        return false;
    }
    if (!fSourceCode || fSourceCodeSize == 0) {
        post("No DSP source code to draw");
        return false;
    }
    // The name of the compilations (create_factory_from_sourcecode), which names the folder
    char name_app[64];
    snprintf(name_app, 64, "faustgen-%d", fFaustNumber);
    string expanded = string(name_app) + "-expanded.dsp";

    // The library paths and the 'compileoptions' options, but those only LLVM reads
    vector<string> options = {"-svg", "-e", "-O", fDrawPath, "-o", expanded};
    for (const auto& path : fLibraryPath) {
        options.push_back("-I");
        options.push_back(path);
    }
    for (size_t i = 0; i < fOptions.size(); i++) {
        if (fOptions[i] == "-opt") {
            i++;
            continue;
        }
        options.push_back(fOptions[i]);
    }
    vector<const char*> argv;
    for (const auto& option : options) argv.push_back(option.c_str());
    argv.push_back(nullptr);

    string error;
    generateAuxFilesFromString(name_app, *fSourceCode, int(options.size()), argv.data(), error);
    remove((fDrawPath + expanded).c_str());

    // With '-e' libfaust returns no factory: the diagram itself tells whether it was drawn
    if (!ifstream(fDrawPath + name_app + "-svg/process.svg")) {
        post("SVG diagram cannot be generated : %s", error.c_str());
        return false;
    }
    return true;
}

// Draw the SVG diagram if it is not drawn yet for the current DSP, then open it
void faustgen_factory::display_svg()
{
    // Drawn for this DSP and still there: opened as it is
    if (fSVGReady && try_open_svg()) {
        return;
    }
    remove_svg();
    fSVGReady = generate_svg();
    if (fSVGReady) {
        open_svg();
    }
}

// Open a file from any known library path with the default OS handler
bool faustgen_factory::open_file(const char* file)
{
    char command[512];
    for (const auto& it : fLibraryPath) {
        if (!isSafePathSegment(it)) {
            post("Unsafe library path skipped: %s", it.c_str());
            continue;
        }
    #ifdef WIN32
        snprintf(command, 512, "start \"\" \"%s%s\"", it.c_str(), file);
    #else
        snprintf(command, 512, "open \"%s%s\"", it.c_str(), file);
    #endif
        if (system(command) == 0) return true;
    }
    return false;
}

// Open a file from any known library path with a specific application
bool faustgen_factory::open_file(const char* appl, const char* file)
{
    char command[512];
    for (const auto& it : fLibraryPath) {
        if (!isSafePathSegment(it)) {
            post("Unsafe library path skipped: %s", it.c_str());
            continue;
        }
    #ifdef WIN32
        snprintf(command, 512, "start \"\" %s \"%s%s\"", appl, it.c_str(), file);
    #else
        snprintf(command, 512, "open -a %s \"%s%s\"", appl, it.c_str(), file);
    #endif
        if (system(command) == 0) return true;
    }
    return false;
}

// Open the online Faust documentation
void faustgen_factory::display_documentation()
{
    // Open the Web documentation
    char command[512];
#ifdef WIN32
    snprintf(command, 512, "start \"\" \"https://faustdoc.grame.fr/manual/introduction\"");
#else
    snprintf(command, 512, "open \"https://faustdoc.grame.fr/manual/introduction\"");
#endif
    system(command);
}

// Try to open a library file with a preferred text editor
void faustgen_factory::display_libraries_aux(const char* lib)
{
    const char* appl;
    int i = 0;
    
    while ((appl = TEXT_APPL_LIST[i++]) && (strcmp(appl, "") != 0)) {
        if (open_file(appl, lib)) break;
    }
}

// Browse the bundled Faust library collection
void faustgen_factory::display_libraries()
{
    // Open the libraries
#ifdef WIN32
    #define OPEN_FILE open_file
    OPEN_FILE(FAUST_PDF_LIBRARY);
#else
    #define OPEN_FILE display_libraries_aux
#endif
    OPEN_FILE("all.lib");
    OPEN_FILE("aanl.lib");
    OPEN_FILE("analyzers.lib");
    OPEN_FILE("basics.lib");
    OPEN_FILE("compressors.lib");
    OPEN_FILE("delays.lib");
    OPEN_FILE("demos.lib");
    OPEN_FILE("double.lib");
    OPEN_FILE("dx7.lib");
    OPEN_FILE("envelopes.lib");
    OPEN_FILE("filters.lib");
    OPEN_FILE("fds.lib");
    OPEN_FILE("hoa.lib");
    OPEN_FILE("instruments.lib");
    OPEN_FILE("interpolators.lib");
    OPEN_FILE("maths.lib");
    OPEN_FILE("maxmsp.lib");
    OPEN_FILE("mi.lib");
    OPEN_FILE("misceffects.lib");
    OPEN_FILE("motion.lib");
    OPEN_FILE("noises.lib");
    OPEN_FILE("oscillators.lib");
    OPEN_FILE("phaflangers.lib");
    OPEN_FILE("physmodels.lib");
    OPEN_FILE("platform.lib");
    OPEN_FILE("quantizers.lib");
    OPEN_FILE("reducemaps.lib");
    OPEN_FILE("reverbs.lib");
    OPEN_FILE("routes.lib");
    OPEN_FILE("runtime.lib");
    OPEN_FILE("sf.lib");
    OPEN_FILE("signals.lib");
    OPEN_FILE("soundfiles.lib");
    OPEN_FILE("spats.lib");
    OPEN_FILE("stdfaust.lib");
    OPEN_FILE("synths.lib");
    OPEN_FILE("tonestacks.lib");
    OPEN_FILE("tubes.lib");
    OPEN_FILE("vaeffects.lib");
    OPEN_FILE("version.lib");
    OPEN_FILE("wdmodels.lib");
    OPEN_FILE("webaudio.lib");
}

// Replace stored source code and propagate changes to every instance
void faustgen_factory::update_sourcecode(int size, char* source_code)
{
    // Recompile only if text has been changed
    if (!fSourceCode || strcmp(source_code, *fSourceCode) != 0) {
        
        // Delete the existing Faust module
        free_dsp_factory();
        
        // Free the memory allocated for fSourceCode
        free_sourcecode();
        
        // Free the memory allocated for fBitCode
        free_bitcode();
        
        // Allocate the right memory for fSourceCode
        fSourceCode = sysmem_newhandleclear(size + 1);
        sysmem_copyptr(source_code, *fSourceCode, size);
        fSourceCodeSize = size;
        
        // Prepare compile options
        string error_msg;
        std::vector<const char*> argv;
        // Add user-defined compile options
        for (const auto& opt : fCompileOptions) {
            argv.push_back(opt.c_str());
        }
        // Append fixed options
        argv.insert(argv.end(), {"-lang", "codebox", "-o", "string", nullptr});  // Null-terminate the array
        
        // Compile codebox
        string codebox = generateAuxFilesFromString2("Codebox", *fSourceCode, argv.size() - 1, argv.data(), error_msg);
        if (codebox == "") {
            post("Generate codebox error : %s", error_msg.c_str());
        }
        
        // Update all instances
        for (const auto& it : fInstances) {
            it->update_sourcecode(codebox);
        }
        
    } else {
        post("DSP code has not been changed...");
    }
}

// Update the library search paths based on a Max message
void faustgen_factory::librarypath(long inlet, t_symbol* s)
{
    if (s == gensym("")) {
        fLibraryPath.clear();
        // fResourcePath has to stay
        fLibraryPath.insert(fResourcePath);
    } else {
        add_library_path(getFolderFromPath(s->s_name));
    }
}

// Check whether a given file differs from the cached source code
bool faustgen_factory::is_new(t_filehandle file_handle, char* file_name)
{
    char** texthandle = sysmem_newhandle(0);
    t_max_err err = sysfile_readtextfile(file_handle, texthandle, 0, (t_sysfile_text_flags)(TEXT_LB_UNIX | TEXT_NULL_TERMINATE));
    
    bool res;
    if (err) {
        post("Faust DSP file '%s' cannot be read", file_name);
        res = false;
    } else {
        res = (generateSHA1(*texthandle) != generateSHA1(get_sourcecode()));
    }
    // Reset file at beginning
    sysfile_setpos(file_handle, SYSFILE_FROMSTART, 0);
    sysmem_freehandle(texthandle);
    return res;
}

// Read a Faust source file, add its include path, and rebuild instances
void faustgen_factory::compile_file(t_filehandle file_handle, short path, char* file_name)
{
    // Delete the existing Faust module
    free_dsp_factory();
    
    // Free the memory allocated for fBitCode
    free_bitcode();
    
    // Always works here since 'is_new' returned true
    if (!fSourceCode) {
        fSourceCode = sysmem_newhandleclear(1);
    }
    sysfile_readtextfile(file_handle, fSourceCode, 0, (t_sysfile_text_flags)(TEXT_LB_UNIX | TEXT_NULL_TERMINATE));
    sysfile_setpos(file_handle, SYSFILE_FROMSTART, 0);
    
    // sysmem_handlesize may include the trailing byte added by
    // TEXT_NULL_TERMINATE; persisted source sizes count text bytes only.
    fSourceCodeSize = strlen(*fSourceCode);
    
    // Add DSP file enclosing folder pathname in the '-I' list
    char full_path[MAX_FILENAME_CHARS];
    t_max_err err;
    if ((err = path_topathname(path, file_name, full_path)) == 0) {
        add_library_path(getFolderFromFilename(full_path));
    } else {
        post("path_topathname %s err = %d", file_name, err);
    }
    
    // Update all instances
    for (const auto& it : fInstances) {
        it->update_sourcecode();
    }
}

// Load a Faust DSP file via dialog or provided path and recompile if changed
void faustgen_factory::read(long inlet, t_symbol* s)
{
    long type = 'TEXT';
    t_filehandle file_handle = 0;
    char file_name[MAX_FILENAME_CHARS];
    short path;
    
    // No filename, so open load dialog
    if (s == gensym("")) {
        file_name[0] = 0;
        if (open_dialog(file_name, &path, (t_fourcc*)&type, (t_fourcc*)&type, 1)) {
            post("Faust DSP file not found");
            return;
        }
        // Otherwise locate the file
    } else {
        strncpy_zero(file_name, s->s_name, MAX_FILENAME_CHARS);
        // Set default path with saved value
        path_setdefault(fDefaultPath, 0);
        if (locatefile_extended(file_name, &path, (t_fourcc*)&type, (t_fourcc*)&type, 1)) {
            post("Faust DSP file '%s' not found", file_name);
            return;
        }
    }
    
    // File found, open it and recompile DSP
    t_max_err err = path_opensysfile(file_name, path, &file_handle, READ_PERM);
    if (err) {
        post("Faust DSP file '%s' cannot be opened", file_name);
    } else {
        if (is_new(file_handle, file_name)) {
            compile_file(file_handle, path, file_name);
        }
        sysfile_close(file_handle);
    }
}

// Save current Faust source code to disk using dialog or provided path
void faustgen_factory::write(long inlet, t_symbol* s)
{
    char file_name[MAX_FILENAME_CHARS];
    short path = 0;
    long type = 'TEXT';
    t_max_err err;
    t_filehandle file_handle;
    
    // No filename, so open save dialog
    if (s == gensym("")) {
        file_name[0] = 0;
        if (saveas_dialog(file_name, &path, NULL)) {
            post("Faust DSP file not found");
            return;
        } else {
            err = path_createsysfile(file_name, path, type, &file_handle);
            if (err) {
                post("Faust DSP file '%s' cannot be created", file_name);
                return;
            }
        }
        // Otherwise locate or create the file
    } else {
        strncpy_zero(file_name, s->s_name, MAX_FILENAME_CHARS);
        // Set default path with saved value
        path_setdefault(fDefaultPath, 0);
        if (locatefile_extended(file_name, &path, (t_fourcc*)&type, (t_fourcc*)&type, 1)) {
            post("Faust DSP file '%s' not found, so tries to create it", file_name);
            err = path_createsysfile(file_name, path, type, &file_handle);
            if (err) {
                post("Faust DSP file '%s' cannot be created", file_name);
                return;
            }
        } else {
            err = path_opensysfile(file_name, path, &file_handle, WRITE_PERM);
            if (err) {
                post("Faust DSP file '%s' cannot be opened", file_name);
                return;
            }
        }
    }
    
    err = sysfile_writetextfile(file_handle, fSourceCode, (t_sysfile_text_flags)(TEXT_LB_UNIX | TEXT_NULL_TERMINATE));
    if (err) {
        post("Faust DSP file '%s' cannot be written", file_name);
    }
    sysfile_close(file_handle);
}

// Update user-specified compiler options and optionally trigger recompilation
void faustgen_factory::compileoptions(long inlet, t_symbol* s, long argc, t_atom* argv)
{
    post("Compiler options modified for faustgen");
    
    if (argc == 0) {
        post("No argument entered, no additional compilation option will be used");
    }
    
    // Clear options
    fOptions.clear();
    int i;
    t_atom* ap;
    bool compilation = true;
    
    // Increment ap each time to get to the next atom
    for (i = 0, ap = argv; i < argc; i++, ap++) {
        switch (atom_gettype(ap)) {
                
            case A_LONG: {
                fOptions.push_back(to_string(atom_getlong(ap)).c_str());
                break;
            }
                
            case A_FLOAT:
                post("Invalid compiler option argument - float");
                break;
                
            case A_SYM:
                // Check compilation mode
                if (strcmp(atom_getsym(ap)->s_name, "nc") == 0) {
                    compilation = false;
                } else {
                    // Add options to default ones
                    fOptions.push_back(atom_getsym(ap)->s_name);
                }
                break;
                
            default:
                post("Invalid compiler option argument - unknown");
                break;
        }
    }
   
    if (compilation) {
        // Delete the existing Faust module
        free_dsp_factory();
        
        // Free the memory allocated for fBitCode
        free_bitcode();
        
        // Update all instances
        for (const auto& it : fInstances) {
            it->update_sourcecode();
        }
    }
}
