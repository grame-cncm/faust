/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

#include "limit.h"

#include <unistd.h>

#include <algorithm>
#include <cstdio>

Watchdog::Watchdog(std::chrono::nanoseconds limit, const std::function<void()>& onExpiry)
    : fThread([this, limit, onExpiry]() {
          std::unique_lock<std::mutex> lock(fMutex);
          if (!fSignal.wait_for(lock, limit, [this]() { return fDisarmed; })) {
              lock.unlock();
              onExpiry();
          }
      })
{
}

Watchdog::~Watchdog()
{
    {
        std::lock_guard<std::mutex> lock(fMutex);
        fDisarmed = true;
    }
    fSignal.notify_all();
    // an action that has started is waited for here
    fThread.join();
}

// --timeout, set once before the first compilation.
static size_t gCompileTimeout = 0;

void setCompileTimeout(size_t seconds)
{
    gCompileTimeout = seconds;
}

// The text is the FRS-COMP-0008 diagnostic of faust-rs, whose tool this one follows.
std::unique_ptr<Watchdog> watchCompilation(const std::string& program, const std::function<void()>& cleanup)
{
    if (gCompileTimeout == 0) {
        return nullptr;
    }
    const std::string seconds = std::to_string(gCompileTimeout);
    const std::string message = "error [FRS-COMP-0008] compilation timeout (" + seconds +
                                "s limit exceeded)\n  = note: program: `" + program +
                                "`\n  = help: raise `--timeout`, or set it to 0 to disable it; a recursion whose "
                                "argument never becomes a constant can also run until the limit\n";
    auto expire = [message, cleanup]() {
        if (cleanup) {
            cleanup();
        }
        fflush(stdout);
        fputs(message.c_str(), stderr);
        fflush(stderr);
        // not exit(): the destructors of the static objects of libfaust and LLVM
        // would run under the compilation that uses them
        _exit(1);
    };
    // a century: more seconds would overflow the clock, and expire at once
    const size_t longest = size_t(100) * 366 * 24 * 3600;
    return std::unique_ptr<Watchdog>(
        new Watchdog(std::chrono::seconds(std::min(gCompileTimeout, longest)), expire));
}
