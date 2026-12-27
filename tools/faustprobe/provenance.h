/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// Which tool made a JSON document: the "provenance" object of every document,
// and the document of -v --format json.

#ifndef __faustprobe_provenance__
#define __faustprobe_provenance__

#include <string>

#include "json.h"

// implementation "c++"; the version of the Faust checkout the tool was built
// in; its Git commit and whether the tool's sources differed from it (null both
// outside a checkout); engine "llvm"; and the version of the libfaust it runs on.
Json provenanceJson();

// The file of this executable, "" when the system does not say.
std::string executablePath();

#endif
