/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "provenance.h"

#include <limits.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "faust/dsp/llvm-dsp.h"

// Written by the Makefile when what it says changes: FAUSTPROBE_VERSION,
// FAUSTPROBE_COMMIT (empty outside a Git checkout) and FAUSTPROBE_MODIFIED
// (whether `git status` lists a change under tools/faustprobe).
#include "build/provenance.h"

// See provenance.h. The commit is the checkout's when the tool was built, and the
// libfaust version is that of the library linked, which may come from another one.
Json provenanceJson()
{
    std::string commit = FAUSTPROBE_COMMIT;
    return Json::object()
        .set("implementation", "c++")
        .set("version", FAUSTPROBE_VERSION)
        .set("commit", commit.empty() ? Json() : Json(commit))
        .set("modified", commit.empty() ? Json() : Json(FAUSTPROBE_MODIFIED))
        .set("engine", "llvm")
        .set("libfaust", getCLibFaustVersion());
}

// See provenance.h.
std::string executablePath()
{
    char path[PATH_MAX];
#if defined(__APPLE__)
    uint32_t size = sizeof(path);
    return _NSGetExecutablePath(path, &size) == 0 ? path : "";
#else
    ssize_t size = readlink("/proc/self/exe", path, sizeof(path));
    return size > 0 && size < ssize_t(sizeof(path)) ? std::string(path, size_t(size)) : "";
#endif
}
