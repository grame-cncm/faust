/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "cache.h"

#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "faust/dsp/libfaust.h"  // generateSHA1
#include "faust/dsp/llvm-dsp.h"
#include "provenance.h"
#include "text.h"

namespace fs = std::filesystem;

extern char** environ;

// To be changed with the format of an entry, or with what its key is made of.
static const char* const kHeader = "faustprobe cache 1";

// --cache, set once before the first compilation; empty without one.
static std::string gCacheDir;

void setCompileCache(const std::string& dir)
{
    std::error_code error;
    fs::create_directories(dir, error);
    if (!fs::is_directory(dir)) {
        throw Failure("--cache: `" + dir + "` is not a directory and cannot be made one" +
                      (error ? ": " + error.message() : ""));
    }
    gCacheDir = dir;
}

bool compileCacheEnabled()
{
    return !gCacheDir.empty();
}

// ---------------------------------------------------------------- files

static bool readFile(const std::string& path, std::string& content)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    content = buffer.str();
    return !in.bad();
}

static bool exists(const std::string& path)
{
    struct stat info;
    return stat(path.c_str(), &info) == 0;
}

static double seconds(const struct timespec& time)
{
    return double(time.tv_sec) + double(time.tv_nsec) * 1e-9;
}

static double modificationTime(const struct stat& info)
{
#if defined(__APPLE__)
    return seconds(info.st_mtimespec);
#else
    return seconds(info.st_mtim);
#endif
}

// Its real path, as libfaust gives those of the libraries; "" when it is gone.
static std::string currentDirectory()
{
    std::error_code error;
    fs::path        path = fs::current_path(error);
    return error ? "" : fs::canonical(path, error).string();
}

static bool isUnder(const std::string& path, const std::string& dir)
{
    return path.compare(0, dir.size() + 1, dir + "/") == 0;
}

// Whether the file has been written since 'time', or is no longer there.
static bool changedSince(const std::string& path, double time)
{
    struct stat info;
    return stat(path.c_str(), &info) != 0 || modificationTime(info) >= time;
}

// ---------------------------------------------------------------- key

// This executable, which libfaust and LLVM are part of: a version would be the same
// from one commit to the next.
static std::string executableStamp()
{
    std::string path = executablePath();
    struct stat info;
    if (path.empty() || stat(path.c_str(), &info) != 0) {
        return "";
    }
    char time[64];
    snprintf(time, sizeof(time), "%.9f", modificationTime(info));
    return path + " " + std::to_string(info.st_size) + " " + time;
}

// The variables libfaust may read, FAUST_OPT and FAUST_LIB_PATH among them.
static std::string faustEnvironment()
{
    std::set<std::string> found;
    for (char** variable = environ; *variable != nullptr; variable++) {
        if (std::string(*variable).compare(0, 5, "FAUST") == 0) {
            found.insert(*variable);
        }
    }
    std::string all;
    for (const std::string& variable : found) {
        all += variable + "\n";
    }
    return all;
}

// A field with its length before it, so that two lists of fields never read the same.
static void addField(std::string& key, const std::string& field)
{
    key += std::to_string(field.size()) + ":" + field;
}

CacheEntry::CacheEntry(const std::string& name, const std::string& source, const std::vector<std::string>& argv,
                       int optLevel)
    : fSource(source)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    fStarted = seconds(now);

    std::string stamp = executableStamp();
    if (stamp.empty()) {
        return;  // without a path: neither read nor written
    }
    std::string key;
    addField(key, kHeader);
    addField(key, stamp);
    addField(key, getDSPMachineTarget());
    addField(key, faustEnvironment());
    addField(key, name);
    addField(key, source);
    addField(key, std::to_string(optLevel));
    for (size_t i = 0; i < argv.size(); i++) {
        std::error_code error;
        bool            isDir = i > 0 && argv[i - 1] == "-I";
        addField(key, isDir ? fs::absolute(argv[i], error).lexically_normal().string() : argv[i]);
    }
    fPath = (fs::path(gCacheDir) / (generateSHA1(key) + ".fpcache")).string();
}

// ---------------------------------------------------------------- entries

// An entry is the header, then a line for each fact, then the code:
//
//   faustprobe cache 1
//   program KEY                 the key libfaust gave the program
//   library SHA1 PATH           a library it was compiled with
//   absent PATH                 where a file would have been found before a library
//   from PATH                   the current directory, when a library was found under it
//   code SIZE SHA1
llvm_dsp_factory* CacheEntry::read(std::string& shaKey) const
{
    std::string content;
    if (fPath.empty() || !readFile(fPath, content)) {
        return nullptr;
    }
    std::istringstream in(content);
    std::string        line, code, program;
    if (!std::getline(in, line) || line != kHeader) {
        return nullptr;
    }
    while (code.empty() && std::getline(in, line)) {
        size_t      space = line.find(' ');
        std::string word  = line.substr(0, space);
        std::string rest  = space == std::string::npos ? "" : line.substr(space + 1);
        size_t      next  = rest.find(' ');
        std::string first = rest.substr(0, next);
        if (word == "program") {
            program = rest;
        } else if (word == "library" && next != std::string::npos) {
            std::string library;
            if (!readFile(rest.substr(next + 1), library) || generateSHA1(library) != first) {
                return nullptr;
            }
        } else if (word == "absent") {
            if (exists(rest)) {
                return nullptr;
            }
        } else if (word == "from") {
            if (rest != currentDirectory()) {
                return nullptr;
            }
        } else if (word == "code" && next != std::string::npos) {
            code = content.substr(size_t(in.tellg()));
            if (std::to_string(code.size()) != first || generateSHA1(code) != rest.substr(next + 1)) {
                return nullptr;
            }
        } else {
            return nullptr;
        }
    }
    if (code.empty() || program.empty()) {
        return nullptr;
    }
    std::string       error;
    llvm_dsp_factory* factory = readDSPFactoryFromMachine(code, "", error);
    if (factory != nullptr) {
        shaKey = program;
    }
    return factory;
}

// Whether a text links an LLVM module (`ffunction(..., "code.ll")`): libfaust does not
// list it among the libraries, so its changes would go unseen.
static bool linksModule(const std::string& text)
{
    return text.find(".ll\"") != std::string::npos || text.find(".bc\"") != std::string::npos;
}

// The places libfaust looked at before 'library', for a file of that name: as it was
// written, from the current directory, then in each import directory.
static void addPlacesBefore(const std::string& library, const std::vector<std::string>& dirs,
                            std::set<std::string>& places)
{
    for (const std::string& dir : dirs) {
        // libfaust lists a library by its real path, a directory as it was given
        std::error_code error;
        std::string     real = fs::canonical(dir, error).string();
        if (error || !isUnder(library, real)) {
            continue;
        }
        std::string name = library.substr(real.size() + 1);
        places.insert(name);
        for (const std::string& before : dirs) {
            if (before == dir) {
                break;
            }
            places.insert(before + "/" + name);
        }
    }
}

void CacheEntry::write(llvm_dsp_factory* factory, const std::string& file) const
{
    if (fPath.empty() || linksModule(fSource) || (!file.empty() && changedSince(file, fStarted))) {
        return;
    }
    std::string entry = std::string(kHeader) + "\nprogram " + factory->getSHAKey() + "\n";

    std::vector<std::string> dirs = factory->getIncludePathnames();
    std::set<std::string>    places;
    std::string              current = currentDirectory();
    bool                     fromCurrent = false;
    for (const std::string& library : factory->getLibraryList()) {
        std::string content;
        if (!readFile(library, content) || changedSince(library, fStarted) || linksModule(content)) {
            return;
        }
        entry += "library " + generateSHA1(content) + " " + library + "\n";
        addPlacesBefore(library, dirs, places);
        fromCurrent = fromCurrent || isUnder(library, current);
    }
    if (fromCurrent) {
        entry += "from " + current + "\n";
    }
    for (const std::string& place : places) {
        // a file there has another name than the import's: it was not taken
        if (!exists(place)) {
            entry += "absent " + place + "\n";
        }
    }
    std::string code = writeDSPFactoryToMachine(factory, "");
    if (code.empty()) {
        return;
    }
    entry += "code " + std::to_string(code.size()) + " " + generateSHA1(code) + "\n" + code;

    // aside, then renamed: a run that reads it now has the old one or the new one
    std::string aside = fPath + "." + std::to_string(getpid());
    {
        std::ofstream out(aside, std::ios::binary | std::ios::trunc);
        out << entry;
        out.close();
        if (out && rename(aside.c_str(), fPath.c_str()) == 0) {
            return;
        }
    }
    remove(aside.c_str());
    fprintf(stderr, "warning: --cache: cannot write `%s`\n", fPath.c_str());
}
