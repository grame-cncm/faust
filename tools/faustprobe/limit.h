/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// The time limit of a compilation (--timeout): a watchdog armed for each program
// that is compiled, and disarmed when it is, so that a render is never limited.
//
// The limit libfaust has of its own (-t, gTimeout) limits nothing: the alarm that
// would apply it is an empty function in the library. Nothing can stop a thread from
// outside, so what ends the compilation is the end of the process.

#ifndef __faustprobe_limit__
#define __faustprobe_limit__

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

// A thread that acts when a limit runs out, unless it is destroyed first.
//
// The two cannot cross: once the action has started, the destructor waits for its
// end, so that an action which exits the process never races with what follows the
// watched work.
class Watchdog {
   public:
    Watchdog(std::chrono::nanoseconds limit, const std::function<void()>& onExpiry);
    ~Watchdog();
    Watchdog(const Watchdog&) = delete;
    Watchdog& operator=(const Watchdog&) = delete;

   private:
    std::mutex              fMutex;
    std::condition_variable fSignal;  // of fDisarmed
    bool                    fDisarmed = false;
    std::thread             fThread;  // last: it reads the others
};

// Limits every compilation from now on to 'seconds', 0 for no limit.
void setCompileTimeout(size_t seconds);

// Watches the compilation of 'program' until the value returned is destroyed; null
// without a limit. Beyond it, 'cleanup' is called from the watchdog's thread, the
// compilation still running, then the failure is said and the process exits with
// status 1.
std::unique_ptr<Watchdog> watchCompilation(const std::string&           program,
                                           const std::function<void()>& cleanup = nullptr);

#endif
