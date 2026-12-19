#!/usr/bin/env python3
"""How many instances of a spectral process run in real time : spectral(N, R, d, P) spread over the
instants, against FFTW at the end of each frame, and against FFTW in a background thread at the
same latency.

The processes are those of spectral-processes.py. Each one is built four times :

- spread : the Faust program spectral(N, R, d, P), -lang ocpp -double ;
- oneblock : the same Faust program compiled under FAUST_OPT=FAUST_SPECTRAL_ONE_BLOCK : our transforms,
  the whole frame at the instant of P, in the audio thread ; against block, the cost of our FFT,
  against spread, what the spreading alone brings ;
- block : FFTW at the end of each frame, in the audio thread (the reference of spectral-processes.py) ;
- thread : the same work in a background thread. At each instant the audio thread writes the sample
  of each input into a ring and reads the sample of the output from another ring ; at the end of a
  frame it posts the frame. One worker thread windows every posted frame, runs the FFT, P, the
  inverse and the window, and adds the frame into the ring of the output, in the order the frames
  were posted. The audio thread reads the output of a frame d instants after its end. The latency
  is that of spectral(N, R, d, P), and the output is the output of block, d - 1 instants later,
  bit for bit (the frames are added in the same order, from 0). When the newest frame of an output
  is not done at the instant it is read, the frame is late and the miss is counted ; the check
  waits for it, a paced run goes on (one miss already fails the run).

The worker has the policy SCHED_IDLE : it runs when the audio thread waits. It runs on the core
of the audio thread (thread-same) or on another core (thread-other).

The check of block and thread is built with -ffp-contract=off : the multiply-add of the window
into the sum of the frames would otherwise round one of them differently.

The run : K instances, all in the audio thread (policy SCHED_OTHER), on the same inputs ; a block
of B instants every B / rate seconds, the wake-up at an absolute date (clock_nanosleep). A block
is over when its work takes longer than the period, late when it ends after the date of the next
one, its wake-up counted. K runs when no block is over and no frame is late ; the blocks woken
late are counted apart : without the rights of real time, they come from the system. The first
half second of a run is not counted. Between two blocks the core sleeps, and the deeper its sleep
the colder the caches and the clock at the next block ; with --spin the audio thread waits for the
date by spinning, and the core stays awake (the form thread-same is then meaningless : its worker
runs only when the audio thread waits).

With --stagger, the instance k first runs k h / K instants (rounded down to a block) before the
run : the ends of the frames of the K instances spread over the hop. Without it, the K instances
run in phase, and their peaks fall in the same block.

With --trace DIR, the run at the K of the table also writes the time of each counted block, in us, one
per line, in the order of the blocks : the raw series behind the median, the percentile and the maximum.

With --fixed-k K, there is no search : each form runs K instances once, and the table says whether it
holds, with the times of its callbacks over the period. With K = 1 and growing --sizes, it gives the
largest spectral process that each form holds in real time.

The search : K doubles from 1 until a run has a block over (or a late frame), then the largest K
without one, by bisection, each K run for --seconds seconds. The table gives that K for each form,
and, at the K of the spread form, the time of the blocks : the median, the 99.9th percentile and
the largest, in us, over the period of a block.

The check first : one instance of each form, unpaced, on the same inputs, the plans of FFTW
chosen without measure (FFTW_ESTIMATE) so that the two forms with FFTW run the same algorithm ;
thread against block d - 1 instants later, bit for bit ; spread and oneblock against block at -250 dB, as in
spectral-processes.py.
"""

import argparse
import importlib.util
import math
import os
import platform
import subprocess
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("sp", HERE / "spectral-processes.py")
sp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sp)

HARNESS = r"""
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <vector>
#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <unistd.h>
// macOS has no unnamed POSIX semaphores
struct Sem { dispatch_semaphore_t s; void init() { s = dispatch_semaphore_create(0); } void post() { dispatch_semaphore_signal(s); } void wait() { dispatch_semaphore_wait(s, DISPATCH_TIME_FOREVER); } };
#else
struct Sem { sem_t s; void init() { sem_init(&s, 0, 0); } void post() { sem_post(&s); } void wait() { sem_wait(&s); } };
#endif
// the flush to zero of ftz.h, in a thread that the program did not start with it : on arm64 the
// FPCR is per thread, and a new thread starts without FZ
static inline void ftz_here() {
#if defined(__aarch64__)
    uint64_t fpcr; __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr)); __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (uint64_t(1) << 24)));
#endif
}
static double now_ns() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
// SPECTRAL_TRACE=path : the time of each counted block, in us, in the order of the blocks
static void dump_trace(const std::vector<float>& t) {
    const char* p = getenv("SPECTRAL_TRACE");
    if (!p) return;
    FILE* f = fopen(p, "w");
    if (!f) { fprintf(stderr, "cannot write %s\n", p); exit(12); }
    for (float x : t) fprintf(f, "%.3f\n", x);
    fclose(f);
}
static double input_sample(long n) {
    unsigned long s = (unsigned long)n * 2654435761UL + 12345UL;
    s ^= s >> 13; s *= 0x5bd1e995UL; s ^= s >> 15;
    long v = (long)(s & 0xFFFFFFUL) - 0x800000L;
    return (double)v / 8388608.0;
}
extern "C" {
typedef double fftw_complex[2];
typedef struct fftw_plan_s* fftw_plan;
void fftw_execute(const fftw_plan p);
void* fftw_malloc(size_t n);
fftw_plan fftw_plan_dft_r2c_1d(int n, double* in, fftw_complex* out, unsigned flags);
fftw_plan fftw_plan_dft_c2r_1d(int n, fftw_complex* in, double* out, unsigned flags);
}
CONSTANTS
// the flags of the plans of FFTW : FFTW_MEASURE (0) in the paced runs ; FFTW_ESTIMATE (1 << 6) in the
// check, where the forms must choose the same algorithms to give the same samples
static unsigned plan_flags = 0;
// a late frame : the check waits for it ; a paced run counts it and goes on, since one late frame
// already fails the run, and an audio thread that spins on the core of a SCHED_IDLE worker would
// keep the worker from ever finishing it
static bool wait_late = true;
// the frames posted to the worker : one ring, one producer (the audio thread), one consumer
struct Job { struct Threaded* owner; int slot; long frame; };
struct Worker {
    static const int CAP = 1 << 16;
    Job ring[CAP]; std::atomic<long> head{0}, tail{0}; Sem sem; pthread_t th; int cpu = -1; std::atomic<bool> stop{false};
    // false when the ring is full : the worker is too late, and the frame is dropped
    bool post(const Job& j) {
        long h = head.load(std::memory_order_relaxed);
        if (h - tail.load(std::memory_order_acquire) >= CAP) return false;
        ring[h & (CAP - 1)] = j; head.store(h + 1, std::memory_order_release); sem.post();
        return true;
    }
    void start();
    void finish() { stop = true; sem.post(); pthread_join(th, nullptr); }
};
static Worker worker;
struct Threaded {
    static const int N = SIZE, H = HOP, M = N / 2, D = DELAY;
    // the rings of the inputs and of the output, in instants : the worker reads a frame at most D
    // instants after its end, and writes the output of the instants up to N after the current one,
    // which the audio thread reads D - 1 instants later than the block reference
    static const int IR = RINGS, OR = RINGS;
    double* x[NIN1]; fftw_complex* z[NIN1]; fftw_plan pf[NIN1], pb;
    double inr[NIN1][IR], outr[OR]; std::atomic<long> lastDone{-1};
    double wa[N], ws[N]; long now = 0; long misses = 0;
    STATE
    Threaded() {
        for (int c = 0; c < NIN1; c++) {
            x[c] = (double*)fftw_malloc(sizeof(double) * N); z[c] = (fftw_complex*)fftw_malloc(sizeof(fftw_complex) * (M + 1));
            pf[c] = fftw_plan_dft_r2c_1d(N, x[c], z[c], plan_flags);
        }
        pb = fftw_plan_dft_c2r_1d(N, z[0], x[0], plan_flags);
        for (int c = 0; c < NIN1; c++) for (int k = 0; k < IR; k++) inr[c][k] = 0;
        for (int k = 0; k < OR; k++) outr[k] = 0;
        for (int k = 0; k < N; k++) { wa[k] = H == N ? 1.0 : sqrt(0.5 - 0.5 * cos(2 * M_PI * k / N)) * sqrt(2.0 * H / N); ws[k] = wa[k] / N; }
    }
    void P(double* const* zr, double* const* zi, int s) { PBODY }
    // in the worker : the frame q, which ends at the instant (q + 1) H - 1. Its sample j is the
    // output of the instant (q + 1) H + j of the block reference, kept at that place of the output
    // ring ; the places not covered by the frame q - 1 (j >= N - H) start from 0, the others add, so
    // that each output is the sum of its frames, the oldest first, from 0, as the reference adds them
    void run(int, long q) {
        const long s = (q + 1) * H - N;
        double* zr[NIN1]; double* zi[NIN1];
        for (int c = 0; c < NIN1; c++) {
            for (int k = 0; k < N; k++) x[c][k] = (s + k < 0 ? 0.0 : inr[c][(s + k) & (IR - 1)]) * wa[k];
            fftw_execute(pf[c]); zr[c] = &z[c][0][0]; zi[c] = &z[c][0][1];
        }
        P(zr, zi, 2);
        fftw_execute(pb);
        const long t0 = (q + 1) * H;
        for (int j = 0; j < N; j++) {
            double& o = outr[(t0 + j) & (OR - 1)];
            const double v = x[0][j] * ws[j];
            if (j >= N - H) o = 0.0 + v; else o += v;
        }
        lastDone.store(q, std::memory_order_release);
    }
    // in the audio thread : one sample of each input written, one sample of the output read
    void compute(int n, const double* const* in, double* out) {
        for (int i = 0; i < n; i++, now++) {
            for (int c = 0; c < NIN1; c++) inr[c][now & (IR - 1)] = in[c][i];
            // the instant t of the block reference : its newest frame, t / H - 1, must be done
            const long t = now - D + 1;
            double y = 0;
            if (t >= H) {
                const long q = t / H - 1;
                if (t % H == 0 && lastDone.load(std::memory_order_acquire) < q) {
                    misses++;
                    while (wait_late && lastDone.load(std::memory_order_acquire) < q) {}
                }
                y = outr[t & (OR - 1)];
            }
            out[i] = y;
            if ((now + 1) % H == 0 && !worker.post({this, 0, (now + 1) / H - 1})) misses++;
        }
    }
};
static void* worker_main(void*) {
    ftz_here();
#ifdef __linux__
    if (worker.cpu >= 0) { cpu_set_t s; CPU_ZERO(&s); CPU_SET(worker.cpu, &s); pthread_setaffinity_np(pthread_self(), sizeof(s), &s); }
    sched_param p{}; p.sched_priority = 0;
    if (pthread_setschedparam(pthread_self(), SCHED_IDLE, &p) != 0) { fprintf(stderr, "SCHED_IDLE refused\n"); exit(5); }
#endif
    for (;;) {
        worker.sem.wait();
        long t = worker.tail.load(std::memory_order_relaxed);
        if (t == worker.head.load(std::memory_order_acquire)) { if (worker.stop) return nullptr; continue; }
        Job j = worker.ring[t & (Worker::CAP - 1)];
        j.owner->run(j.slot, j.frame);
        worker.tail.store(t + 1, std::memory_order_release);
    }
}
void Worker::start() { sem.init(); pthread_create(&th, nullptr, worker_main, nullptr); }
FORM_BODY
#ifdef __APPLE__
// the host CoreAudio : the render callback of the default output device, on the real-time thread
// of the system, calls compute on the K instances, keeps its own time, and writes silence
struct CAHost {
    std::vector<PROC*> procs; std::vector<std::vector<double>>* in = nullptr; long L = 0;
    std::vector<std::vector<double>> out; long o = 0;
    std::vector<float> times; std::atomic<long> n{0}; std::atomic<bool> counting{false};
    double tick_ns = 1; std::atomic<long> overloads{0};
};
static OSStatus ca_render(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io)
{
    ftz_here();
    CAHost& h = *(CAHost*)ref;
    const uint64_t a = mach_absolute_time();
    if (frames <= 4096) {
        for (size_t k = 0; k < h.procs.size(); k++) {
            const double* ins[NIN]; double* outs[NOUT];
            for (int c = 0; c < NIN; c++) ins[c] = &(*h.in)[c][h.o];
            for (int c = 0; c < NOUT; c++) outs[c] = h.out[k * NOUT + c].data();
            h.procs[k]->compute(frames, ins, outs);
        }
        h.o = (h.o + frames) % (h.L - 4096);
    }
    const uint64_t e = mach_absolute_time();
    if (h.counting.load(std::memory_order_relaxed)) {
        const long i = h.n.fetch_add(1, std::memory_order_relaxed);
        if (i < (long)h.times.size()) h.times[i] = (float)((e - a) * h.tick_ns / 1000.0);
    }
    for (UInt32 b = 0; b < io->mNumberBuffers; b++) memset(io->mBuffers[b].mData, 0, io->mBuffers[b].mDataByteSize);
    return noErr;
}
static OSStatus ca_overload(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* ref)
{
    CAHost& h = *(CAHost*)ref;
    if (h.counting.load()) h.overloads++;
    return noErr;
}
// coreaudio K seconds block stagger -> callbacks, callbacks over the period, late frames, overloads
// of the device, times of the callbacks
static int coreaudio(char** argv, std::vector<std::vector<double>>& in, long L)
{
    const int K = atoi(argv[2]); const double seconds = atof(argv[3]); const UInt32 block = atoi(argv[4]); const bool stagger = atoi(argv[5]);
    AudioObjectID dev = 0; UInt32 sz = sizeof(dev);
    AudioObjectPropertyAddress pa = {kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &pa, 0, nullptr, &sz, &dev) != noErr) { fprintf(stderr, "no output device\n"); return 6; }
    pa.mSelector = kAudioDevicePropertyBufferFrameSize;
    UInt32 fs = block;
    AudioObjectSetPropertyData(dev, &pa, 0, nullptr, sizeof(fs), &fs);
    sz = sizeof(fs); AudioObjectGetPropertyData(dev, &pa, 0, nullptr, &sz, &fs);
    if (fs != block) { fprintf(stderr, "the device takes buffers of %u frames, not %u\n", (unsigned)fs, (unsigned)block); return 7; }
    Float64 rate = 0; pa.mSelector = kAudioDevicePropertyNominalSampleRate; sz = sizeof(rate);
    AudioObjectGetPropertyData(dev, &pa, 0, nullptr, &sz, &rate);
    CAHost h; h.in = &in; h.L = L;
    mach_timebase_info_data_t tb; mach_timebase_info(&tb); h.tick_ns = (double)tb.numer / tb.denom;
    for (int k = 0; k < K; k++) h.procs.push_back(new PROC());
    h.out.assign(K * NOUT, std::vector<double>(4096));
    if (stagger) {
        for (int k = 0; k < K; k++) {
            const long pre = (long)k * HOP / K / block * block;
            for (long o = 0; o < pre; o += block) {
                const double* ins[NIN]; double* outs[NOUT];
                for (int c = 0; c < NIN; c++) ins[c] = &in[c][o % (L - 4096)];
                for (int c = 0; c < NOUT; c++) outs[c] = h.out[k * NOUT + c].data();
                h.procs[k]->compute(block, ins, outs);
            }
        }
    }
    h.times.assign((size_t)(seconds * rate / block) + 1000, 0.f);
    AudioComponentDescription d = {kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    AudioUnit au;
    if (!comp || AudioComponentInstanceNew(comp, &au) != noErr) { fprintf(stderr, "no HAL output unit\n"); return 8; }
    AudioUnitSetProperty(au, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev, sizeof(dev));
    AURenderCallbackStruct cb = {ca_render, &h};
    AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb));
    if (AudioUnitInitialize(au) != noErr) { fprintf(stderr, "the output unit does not initialize\n"); return 9; }
    AudioObjectPropertyAddress po = {kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectAddPropertyListener(dev, &po, ca_overload, &h);
    if (AudioOutputUnitStart(au) != noErr) { fprintf(stderr, "the output unit does not start\n"); return 10; }
    // the first half second is not counted
    usleep(500000);
    h.counting = true;
    usleep((useconds_t)(seconds * 1e6));
    h.counting = false;
    AudioOutputUnitStop(au);
    AudioObjectRemovePropertyListener(dev, &po, ca_overload, &h);
    AudioUnitUninitialize(au);
    AudioComponentInstanceDispose(au);
    std::vector<PROC*>& procs = h.procs;
    long misses = 0;
    MISSES
    if (THREADED) worker.finish();
    const long n = std::min(h.n.load(), (long)h.times.size());
    const double period = block * 1e6 / rate;
    std::vector<float> t(h.times.begin(), h.times.begin() + n);
    long over = 0;
    for (float x : t) over += x > period;
    dump_trace(t);
    std::sort(t.begin(), t.end());
    auto pc = [&](double p) { return t.empty() ? 0.0 : (double)t[std::min(t.size() - 1, (size_t)(p * t.size()))]; };
    printf("%ld %ld %ld %ld %.2f %.2f %.2f %.2f\n", n, over, misses, h.overloads.load(), pc(0.5), pc(0.999), t.empty() ? 0.0 : (double)t.back(), period);
    return 0;
}
#endif
int main(int argc, char** argv) {
    // check : total  -> one instance, unpaced, the output in hexadecimal
    // pace : K seconds block rate worker_cpu stagger spin -> late blocks, late frames, times of the blocks
    const bool check = !strcmp(argv[1], "check");
    if (check) plan_flags = 1U << 6;
    wait_late = check;
    worker.cpu = !strcmp(argv[1], "pace") ? atoi(argv[6]) : -1;
    if (THREADED) worker.start();
    const long L = 1 << 16;
    std::vector<std::vector<double>> in(NIN, std::vector<double>(L));
    for (int c = 0; c < NIN; c++) for (long n = 0; n < L; n++) in[c][n] = input_sample(n + 1000003L * c);
#ifdef __APPLE__
    if (!strcmp(argv[1], "coreaudio")) { const int r = coreaudio(argv, in, L); return r; }
#endif
    if (check) {
        long total = atol(argv[2]);
        PROC* p = new PROC();
        std::vector<double> o(NOUT * 64);
        for (long b = 0; b * 64 < total; b++) {
            const double* ins[NIN]; double* outs[NOUT];
            std::vector<std::vector<double>> tmp(NIN, std::vector<double>(64));
            for (int c = 0; c < NIN; c++) { for (int i = 0; i < 64; i++) tmp[c][i] = input_sample(b * 64 + i + 1000003L * c); ins[c] = tmp[c].data(); }
            for (int c = 0; c < NOUT; c++) outs[c] = &o[c * 64];
            p->compute(64, ins, outs);
            for (int i = 0; i < 64 && b * 64 + i < total; i++) for (int c = 0; c < NOUT; c++) printf("%a\n", o[c * 64 + i]);
        }
        if (THREADED) worker.finish();
        return 0;
    }
#ifdef __linux__
    const int K = atoi(argv[2]); const double seconds = atof(argv[3]); const int block = atoi(argv[4]); const double rate = atof(argv[5]);
    std::vector<PROC*> procs(K);
    for (int k = 0; k < K; k++) procs[k] = new PROC();
    std::vector<std::vector<double>> out(K * NOUT, std::vector<double>(block));
    const bool spin = atoi(argv[8]);
    // stagger : the instance k first runs k h / K instants, rounded down to a block, so that the
    // ends of the frames of the K instances spread over the hop instead of falling in one block
    if (atoi(argv[7])) {
        for (int k = 0; k < K; k++) {
            const long pre = (long)k * HOP / K / block * block;
            for (long o = 0; o < pre; o += block) {
                const double* ins[NIN]; double* outs[NOUT];
                for (int c = 0; c < NIN; c++) ins[c] = &in[c][o % L];
                for (int c = 0; c < NOUT; c++) outs[c] = out[k * NOUT + c].data();
                procs[k]->compute(block, ins, outs);
            }
        }
    }
    const long nb = (long)(seconds * rate / block);
    const double period = block * 1e9 / rate;
    // the first half second is not counted : the first touch of the buffers, the first frames
    const long warm = std::min(nb / 2, (long)(0.5 * rate / block));
    std::vector<float> times(nb);
    long over = 0, late = 0;
    timespec next; clock_gettime(CLOCK_MONOTONIC, &next);
    double release = next.tv_sec * 1e9 + next.tv_nsec;
    for (long b = 0; b < nb; b++) {
        release += period;
        next.tv_sec = (time_t)(release / 1e9); next.tv_nsec = (long)(release - next.tv_sec * 1e9);
        if (spin) {
            while (now_ns() < release) {
            }
        } else {
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, nullptr);
        }
        const double a = now_ns();
        const long o = (b * block) % L;
        for (int k = 0; k < K; k++) {
            const double* ins[NIN]; double* outs[NOUT];
            for (int c = 0; c < NIN; c++) ins[c] = &in[c][o];
            for (int c = 0; c < NOUT; c++) outs[c] = out[k * NOUT + c].data();
            procs[k]->compute(block, ins, outs);
        }
        const double e = now_ns();
        times[b] = (float)((e - a) / 1000.0);
        if (b >= warm && e - a > period) over++;
        if (b >= warm && e > release + period) late++;
    }
    long misses = 0;
    MISSES
    if (THREADED) worker.finish();
    std::vector<float> t(times.begin() + warm, times.end());
    dump_trace(t);
    std::sort(t.begin(), t.end());
    auto pc = [&](double p) { return t.empty() ? 0.0 : (double)t[std::min(t.size() - 1, (size_t)(p * t.size()))]; };
    printf("%ld %ld %ld %ld %.2f %.2f %.2f %.2f\n", nb, over, misses, late, pc(0.5), pc(0.999), t.empty() ? 0.0 : (double)t.back(), period / 1000.0);
    return 0;
#else
    fprintf(stderr, "the paced host is Linux only\n");
    return 11;
#endif
}
"""

SPREAD = sp.FAUST_BODY
# the same program compiled under FAUST_OPT=FAUST_SPECTRAL_ONE_BLOCK : our transforms, the whole frame at
# the instant of P
ONEBLOCK = SPREAD.replace('#include "generated.cpp"', '#include "generated-oneblock.cpp"')
if ONEBLOCK == SPREAD:
    raise SystemExit("the Faust body of spectral-processes.py does not include generated.cpp")

BLOCK = ("struct Reference {" + sp.REF_FFTW.split("struct Reference {", 1)[1]).replace(", 0U);", ", plan_flags);")
if BLOCK.count("plan_flags") != 2:
    raise SystemExit("the plans of the reference of spectral-processes.py are not where they were")

THREAD = r"""
struct Channels {
    Threaded r[NOUT];
    void compute(int n, const double* const* in, double* const* out) { for (int c = 0; c < NOUT; c++) r[c].compute(n, in + c * NIN1, out[c]); }
};
"""


def source(form, N, R, d, nin, cs, pbody, state, C):
    H = N // R
    rings = 1
    while rings < 2 * N + d + H:
        rings <<= 1
    body = {"spread": SPREAD, "oneblock": ONEBLOCK, "block": BLOCK, "thread": THREAD}[form]
    proc = {"spread": "Faust", "oneblock": "Faust", "block": "Channels", "thread": "Channels"}[form]
    misses = "for (int k = 0; k < K; k++) for (int c = 0; c < NOUT; c++) misses += procs[k]->r[c].misses;" if form == "thread" else ""
    src = HARNESS.replace("FORM_BODY", body).replace("MISSES", misses).replace("THREADED", "1" if form == "thread" else "0")
    return (src.replace("PROC", proc).replace("NIN1", str(nin)).replace("NIN", str(nin * C)).replace("NOUT", str(C))
            .replace("CONSTANTS", sp.cpp_constants(cs)).replace("STATE", state).replace("PBODY", pbody)
            .replace("SIZE", str(N)).replace("HOP", str(H)).replace("DELAY", str(d)).replace("RINGS", str(rings)))


def run(cwd, form, args, cpus, env=None):
    cmd = [f"./{form}", *map(str, args)]
    if cpus:
        cmd = ["taskset", "-c", cpus, *cmd]
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, env=env)
    if r.returncode != 0:
        raise SystemExit(f"{cwd / form} {' '.join(map(str, args))} fails ({r.returncode}) : {r.stderr[:500]}")
    return r.stdout


def main():
    repo = HERE.parents[1]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--faust", type=Path, default=repo / "build/bin/faust")
    ap.add_argument("--processes", default="identity,cross synthesis")
    ap.add_argument("--sizes", default="4096")
    ap.add_argument("--overlaps", default="1,4")
    ap.add_argument("--delays", default="N/4,N")
    ap.add_argument("--host", choices=["paced", "coreaudio"], default="coreaudio" if platform.system() == "Darwin" else "paced",
                    help="paced : a loop that wakes up at the date of each block (Linux) ; coreaudio : the render callback of the default output device (macOS)")
    ap.add_argument("--forms", default=None, help="paced : spread,oneblock,block,thread-same,thread-other ; coreaudio : spread,oneblock,block,thread")
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--cxxflags", default="-O3 -ffp-contract=fast -fno-math-errno")
    ap.add_argument("--block", type=int, default=64)
    ap.add_argument("--rate", type=float, default=48000)
    ap.add_argument("--seconds", type=float, default=10, help="per K, at least four hops, the first half second not counted")
    ap.add_argument("--cpu", default="2", help="the core of the audio thread")
    ap.add_argument("--other-cpu", default="3", help="the core of the worker in the form thread-other")
    ap.add_argument("--spin", action="store_true", help="paced : the audio thread waits for the date of the next block by spinning, the core stays awake")
    ap.add_argument("--stagger", action="store_true", help="the instance k starts k h / K instants later (rounded to a block)")
    ap.add_argument("--max", type=int, default=4096, help="the largest K tried")
    ap.add_argument("--fixed-k", type=int, default=0,
                    help="no search : each form runs K instances once ; the table says whether it holds (e.g. 1, with growing --sizes)")
    ap.add_argument("--trace", type=Path, default=None,
                    help="a directory : the run at the K of the table writes the time of each block, in us, one per line, in"
                         " <process>-N<N>-R<R>-d<d>-B<block>-K<K>-<form>.txt")
    ap.add_argument("--work", type=Path, required=True)
    args = ap.parse_args()
    if args.host == "paced" and platform.system() != "Linux":
        raise SystemExit("the paced host is Linux only (SCHED_IDLE, taskset)")
    if args.host == "coreaudio" and platform.system() != "Darwin":
        raise SystemExit("the host coreaudio is macOS only")
    if args.forms is None:
        args.forms = "spread,oneblock,block,thread-same,thread-other" if args.host == "paced" else "spread,oneblock,block,thread"
    fftw = Path("/usr/lib/x86_64-linux-gnu/libfftw3.so.3" if args.host == "paced" else "/opt/local/lib/libfftw3.dylib")
    libs = [str(fftw)] + ([] if args.host == "paced" else ["-framework", "CoreAudio", "-framework", "AudioToolbox"])
    flags = ["-std=c++17", *args.cxxflags.split(), "-include", str(HERE / "ftz.h"), "-I", str(repo / "architecture"), "-pthread"]
    env = dict(os.environ)
    env.setdefault("FAUST_LIB_PATH", str(repo / "libraries"))
    fv = subprocess.run([str(args.faust), "--version"], capture_output=True, text=True).stdout
    commit = next((line for line in fv.splitlines() if line.startswith("Source commit")), "?")
    cxxv = subprocess.run([args.cxx, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    forms = args.forms.split(",")
    print(f"# faust {args.faust} : {commit} ; C++ : {cxxv} ; {' '.join(flags)} ; {platform.platform()}")
    if args.host == "paced":
        print(f"# blocks of {args.block} at {args.rate:g} Hz (period {args.block * 1e6 / args.rate:.1f} us), {args.seconds:g} s per K ;"
              f" audio thread on cpu {args.cpu}, worker SCHED_IDLE on cpu {args.cpu} (thread-same) or {args.other_cpu} (thread-other) ;"
              f" instances {'staggered over the hop' if args.stagger else 'in phase'} ;"
              f" {'the audio thread spins between blocks' if args.spin else 'the core sleeps between blocks'}")
    else:
        print(f"# CoreAudio, the default output device, buffers of {args.block} frames, {args.seconds:g} s per K ; the render callback"
              f" on the real-time thread of the system ; the worker a thread of default priority, placed by the system ;"
              f" instances {'staggered over the hop' if args.stagger else 'in phase'} ; FFTW {fftw}")
    print("\t".join(["process", "N", "R", "d", "latency ms"] + [f"{f} holds at K={args.fixed_k}" if args.fixed_k else f"{f} K" for f in forms]
                    + [f"{f} at K={'{spread K}'} : p50 / p99.9 / max us" for f in forms] + ["check thread", "check spread dB", "check oneblock dB"]), flush=True)
    failures = 0
    for name in args.processes.split(","):
        body, nin, pbody, state = sp.PROCESSES[name]
        for N in map(int, args.sizes.split(",")):
            for R in map(int, args.overlaps.split(",")):
                cs = sp.constants(N, R)
                for ds in args.delays.split(","):
                    d = sp.delay_of(ds, N, R)
                    cwd = args.work / f"{name.replace(' ', '-')}-N{N}-R{R}-d{d}"
                    cwd.mkdir(parents=True, exist_ok=True)
                    (cwd / "p.dsp").write_text(sp.faust_text(N, R, d, body, cs, 1))
                    r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", "p.dsp", "-o", "generated.cpp"],
                                       cwd=cwd, capture_output=True, text=True, env=env)
                    if r.returncode != 0:
                        print(f"{name}\t{N}\t{R}\t{d}\tnot compiled : {r.stderr.strip()[:300]}", flush=True)
                        failures += 1
                        continue
                    oenv = dict(env)
                    oenv["FAUST_OPT"] = "FAUST_SPECTRAL_ONE_BLOCK"
                    r = subprocess.run([str(args.faust), "-lang", "ocpp", "-double", "p.dsp", "-o", "generated-oneblock.cpp"],
                                       cwd=cwd, capture_output=True, text=True, env=oenv)
                    if r.returncode != 0:
                        print(f"{name}\t{N}\t{R}\t{d}\tnot compiled under FAUST_SPECTRAL_ONE_BLOCK : {r.stderr.strip()[:300]}", flush=True)
                        failures += 1
                        continue
                    for form in ("spread", "oneblock", "block", "thread"):
                        sp.build(cwd, form, source(form, N, R, d, nin, cs, pbody, state, 1), args.cxx, flags, libs)
                    for form in ("block", "thread"):
                        sp.build(cwd, form + "-check", source(form, N, R, d, nin, cs, pbody, state, 1), args.cxx,
                                 flags + ["-ffp-contract=off"], libs)
                    small = 8 * N + 3 * (N // R) + d + 13
                    y = {f: np.array([float.fromhex(v) for v in run(cwd, f, ["check", small], "").split()])
                         for f in ("spread", "oneblock", "block", "block-check", "thread-check")}
                    # thread at t is block at t - d + 1, bit for bit ; spread at t is block at t - d + 1, at -250 dB
                    sh = d - 1
                    same = bool(np.array_equal(y["thread-check"][sh:], y["block-check"][:len(y["block-check"]) - sh]))
                    a, b = y["spread"][sh:], y["block"][:len(y["block"]) - sh]
                    err = float(np.max(np.abs(a - b))) / float(np.max(np.abs(b)))
                    edb = 20 * math.log10(err) if err > 0 else -math.inf
                    a1 = y["oneblock"][sh:]
                    err1 = float(np.max(np.abs(a1 - b))) / float(np.max(np.abs(b)))
                    edb1 = 20 * math.log10(err1) if err1 > 0 else -math.inf
                    if not same or not edb < -250 or not edb1 < -250:
                        failures += 1

                    # at least four hops per run, so that a large N has frames ending in it
                    seconds = max(args.seconds, 4 * (N // R) / args.rate)

                    def trial(form, K, trace=None):
                        exe = "thread" if form.startswith("thread") else form
                        tenv = None
                        if trace is not None:
                            tenv = dict(os.environ)
                            tenv["SPECTRAL_TRACE"] = str(trace / f"{name.replace(' ', '-')}-N{N}-R{R}-d{d}-B{args.block}-K{K}-{form}.txt")
                        if args.host == "paced":
                            wcpu = args.cpu if form == "thread-same" else args.other_cpu
                            out = run(cwd, exe, ["pace", K, seconds, args.block, args.rate, wcpu, int(args.stagger), int(args.spin)], args.cpu,
                                      tenv).split()
                            return int(out[1]) == 0 and int(out[2]) == 0, out
                        # coreaudio : no callback over its period, no late frame, no overload seen by the device
                        out = run(cwd, exe, ["coreaudio", K, seconds, args.block, int(args.stagger)], "", tenv).split()
                        return int(out[1]) == 0 and int(out[2]) == 0 and int(out[3]) == 0, out

                    kmax, stats = {}, {}
                    for form in forms if not args.fixed_k else []:
                        lo, hi = 0, 1
                        while hi <= args.max and trial(form, hi)[0]:
                            lo, hi = hi, hi * 2
                        hi = min(hi, args.max + 1)
                        while hi - lo > 1:
                            mid = (lo + hi) // 2
                            if trial(form, mid)[0]:
                                lo = mid
                            else:
                                hi = mid
                        kmax[form] = lo
                    k0 = args.fixed_k or max(1, kmax.get("spread", 1))
                    if args.trace is not None:
                        args.trace.mkdir(parents=True, exist_ok=True)
                    for form in forms:
                        ok, out = trial(form, k0, args.trace)
                        if args.fixed_k:
                            kmax[form] = "yes" if ok else "no"
                        period = float(out[7])
                        stats[form] = f"{out[4]} / {out[5]} / {out[6]}" + f" ({float(out[5]) / period:.0%} / {float(out[6]) / period:.0%} of the period)" \
                            + ("" if ok else f" (over {out[1]}, missed {out[2]})") \
                            + (f" ; {out[3]} {'woken late' if args.host == 'paced' else 'overloads'}" if out[3] != "0" else "")
                    lat = (N - 1 + d) * 1000 / args.rate
                    row = [name, str(N), str(R), str(d), f"{lat:.1f}"] + [str(kmax[f]) for f in forms] + [stats[f] for f in forms] \
                        + ["yes" if same else "NO", f"{edb:.0f}", f"{edb1:.0f}"]
                    print("\t".join(row).replace("{spread K}", str(k0)), flush=True)
    print(f"# {failures} failures (a check, or a program not compiled)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
