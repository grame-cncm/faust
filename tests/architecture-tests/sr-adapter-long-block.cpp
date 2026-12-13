// The sample-rate adapters of dsp-adapter.h (dsp_down_sampler and dsp_up_sampler, made by
// createSRAdapter) on long blocks. A long block must give exactly the output of the same signal
// computed in short blocks, without allocating while it computes, and on a thread whose stack is
// far smaller than the block: buffers sized by the block, on the stack, overflow it.

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include <pthread.h>

#include "faust/dsp/dsp-adapter.h"

// Allocations counted while an adapter computes
static std::atomic<bool> gCounting(false);
static std::atomic<int>  gAllocations(0);

void* operator new(std::size_t size)
{
    if (gCounting) {
        gAllocations++;
    }
    if (void* ptr = std::malloc(size ? size : 1)) {
        return ptr;
    }
    throw std::bad_alloc();
}

void* operator new[](std::size_t size)
{
    return operator new(size);
}

void operator delete(void* ptr) noexcept
{
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept
{
    std::free(ptr);
}

// The largest block the wrapped DSP received
static int gMaxCount = 0;

// Two inputs, three outputs, each output with its own state: a slice computed with shifted
// buffers, or a state that does not carry from one slice to the next, changes the output.
struct StateDSP : dsp_bus {
    double fState[3];
    StateDSP() : dsp_bus(2) { instanceClear(); }
    int getNumOutputs() override { return 3; }
    void instanceClear() override { fState[0] = fState[1] = fState[2] = 0; }
    StateDSP* clone() override { return new StateDSP(); }
    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        gMaxCount = (std::max)(gMaxCount, count);
        for (int i = 0; i < count; ++i) {
            double in0 = inputs[0][i], in1 = inputs[1][i];
            fState[0] = 0.9 * fState[0] + in0;
            fState[1] = 0.5 * fState[1] - in1;
            fState[2] = 0.25 * fState[2] + in0 * in1;
            outputs[0][i] = FAUSTFLOAT(0.1 * fState[0]);
            outputs[1][i] = FAUSTFLOAT(fState[1]);
            outputs[2][i] = FAUSTFLOAT(fState[2] + in0 - in1);
        }
    }
};

typedef std::vector<std::vector<FAUSTFLOAT>> Channels;

enum Mode { kSeparate, kClone, kInPlace };

static const char* modeName(Mode mode)
{
    return mode == kSeparate ? "separate" : (mode == kClone ? "clone" : "in place");
}

static Channels makeInputs(int frames)
{
    Channels inputs(2, std::vector<FAUSTFLOAT>(frames));
    unsigned seed = 12345;
    for (int i = 0; i < frames; ++i) {
        for (int chan = 0; chan < 2; ++chan) {
            seed = seed * 1664525u + 1013904223u;
            inputs[chan][i] = FAUSTFLOAT(double(seed >> 8) / double(1 << 23) - 1.0);
        }
    }
    return inputs;
}

struct Render {
    Channels outputs;
    int      allocations;
    bool     inputs_unchanged;
};

// 'frames' frames of the inputs through a new adapter, after an empty block, in blocks of 'block'
// frames (0: a single block). In place, the first two outputs are the buffers of the inputs.
static Render render(int down, int factor, int filter, const Channels& source, int block, Mode mode)
{
    int                  frames = int(source[0].size());
    std::string          error;
    std::unique_ptr<dsp> adapter(createSRAdapter<FAUSTFLOAT>(
        new StateDSP(), error, down ? factor : 0, down ? 0 : factor, filter));
    if (mode == kClone) {
        adapter.reset(adapter->clone());
    }
    adapter->init(48000);

    Channels    inputs = source;
    Channels    outputs(3, std::vector<FAUSTFLOAT>(frames, FAUSTFLOAT(12345)));
    FAUSTFLOAT* ins[2];
    FAUSTFLOAT* outs[3];

    gAllocations = 0;
    gCounting    = true;
    adapter->compute(0, nullptr, nullptr);
    block = block ? block : frames;
    for (int offset = 0; offset < frames; offset += block) {
        for (int chan = 0; chan < 2; ++chan) {
            ins[chan] = inputs[chan].data() + offset;
        }
        for (int chan = 0; chan < 3; ++chan) {
            outs[chan] = (mode == kInPlace && chan < 2 ? inputs[chan].data() : outputs[chan].data()) + offset;
        }
        adapter->compute((std::min)(block, frames - offset), ins, outs);
    }
    gCounting = false;

    Render result;
    result.allocations      = gAllocations;
    result.inputs_unchanged = mode == kInPlace || inputs == source;
    if (mode == kInPlace) {
        outputs[0] = inputs[0];
        outputs[1] = inputs[1];
    }
    result.outputs = outputs;
    return result;
}

static int gCases = 0, gFailures = 0;

static void* run(void*)
{
    for (int down : {1, 0}) {
        for (int factor : {2, 3, 4, 8, 16, 32}) {
            for (int filter = 0; filter <= 4; ++filter) {
                for (int frames : {1, 4095, 4096, 4097, 8193, 13001, 40000}) {
                    Channels source = makeInputs(frames);
                    // Short blocks: a multiple of the factor when down-sampling, so that the
                    // decimation keeps the same frames as in a single block
                    Render reference = render(down, factor, filter, source, down ? 7 * factor : 37, kSeparate);
                    bool   signal    = false;
                    for (const auto& channel : reference.outputs) {
                        for (FAUSTFLOAT sample : channel) {
                            signal |= sample != 0;
                        }
                    }
                    for (Mode mode : {kSeparate, kClone, kInPlace}) {
                        gMaxCount     = 0;
                        Render result = render(down, factor, filter, source, 0, mode);
                        int    max    = gMaxCount;
                        int    wrong  = 0;
                        for (int chan = 0; chan < 3; ++chan) {
                            for (int i = 0; i < frames; ++i) {
                                wrong += result.outputs[chan][i] != reference.outputs[chan][i];
                            }
                        }
                        bool ok = wrong == 0 && result.allocations == 0 && result.inputs_unchanged &&
                                  (signal || frames < factor) && max <= 4096;
                        ++gCases;
                        if (!ok) {
                            ++gFailures;
                            std::cout << "FAIL " << (down ? "down" : "up") << " x" << factor
                                      << " filter " << filter << ", " << frames << " frames, "
                                      << modeName(mode) << ": " << wrong << " wrong samples, "
                                      << result.allocations << " allocations, inputs "
                                      << (result.inputs_unchanged ? "unchanged" : "changed")
                                      << (signal ? "" : ", silent")
                                      << ", the DSP received " << max << " frames at once\n";
                        }
                    }
                }
            }
        }
    }
    return nullptr;
}

int main()
{
    // The cases run on a thread with a stack of 256 KB, the stack of a secondary thread on
    // some systems is 512 KB: buffers of a long block on the stack overflow it.
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_t thread;
    if (pthread_create(&thread, &attr, run, nullptr) != 0) {
        std::cout << "FAIL cannot create the thread\n";
        return 1;
    }
    pthread_join(thread, nullptr);
    pthread_attr_destroy(&attr);
    std::cout << gCases << " cases, " << gFailures << " failures\n";
    return gFailures ? 1 : 0;
}
