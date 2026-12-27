/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// The compiled code kept from one run to the next (--cache DIR): a program compiled
// once is read back, as machine code, by the runs that compile it again the same way.
// Modelled on the cache of faustgen~ (embedded/faustgen/src/faustgen_cache.h).
//
// - An entry is the file KEY.fpcache of DIR. The key is the SHA1 of all that decides
//   the code: this executable, the processor, the FAUST* variables of the environment,
//   the name and the text of the program, the import directories, the compiler options.
//   The current directory is not part of it: a tool may run from a new one each time.
//
// - The entry also holds the SHA1 of every library the program was compiled with, and
//   the places looked at before them where no file was. A library that has changed,
//   or a new one that would now be found first, makes the entry stale: the program is
//   compiled again, and the entry replaced. So does another current directory, when a
//   library was found under it.
//
// - An entry is written aside then renamed, so that runs may share DIR at the same
//   time. One that is damaged is as good as none.
//
// - Nothing is ever removed: DIR belongs to whoever gives it. What it holds is run,
//   so it must be as trustworthy as this executable.

#ifndef __faustprobe_cache__
#define __faustprobe_cache__

#include <memory>
#include <string>
#include <vector>

class llvm_dsp_factory;

// Keeps every compilation from now on in 'dir', created if needed; a Failure when it
// cannot be.
void setCompileCache(const std::string& dir);

// The place of one compilation in the cache.
class CacheEntry {
   public:
    // For the program 'name', of text 'source', compiled with 'argv' at 'optLevel'. In
    // 'argv', a directory follows its -I.
    CacheEntry(const std::string& name, const std::string& source, const std::vector<std::string>& argv,
               int optLevel);

    // The program read back, and in 'shaKey' the key its compilation gave it; null when
    // it has to be compiled.
    llvm_dsp_factory* read(std::string& shaKey) const;

    // Keeps a program just compiled. 'file' is the one libfaust read the source from, ""
    // when it was given the text. Nothing is kept when a source has changed since this
    // entry was made: which text was compiled is not known.
    void write(llvm_dsp_factory* factory, const std::string& file) const;

   private:
    std::string fPath;
    std::string fSource;
    double      fStarted;  // seconds since the epoch, as the times of the files
};

// Whether --cache was given.
bool compileCacheEnabled();

#endif
