// The adapters must compute blocks longer than their intermediate buffers: dsp_sample_adapter,
// dsp_adapter when the DSP has more channels than the host, and mydsp_poly, alone or followed by
// an effect. Each case checks every sample, and that the DSP never received more frames at once
// than the buffers of the adapter hold; a block without a date must reach the DSP without one.
#include <algorithm>
#include <iostream>
#include <memory>
#include <type_traits>
#include <vector>

#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/dsp-tools.h"

std::list<GUI*> GUI::fGuiList;
ztimedmap       GUI::gTimedZoneMap;

// What the DSP saw: the longest block, and the date and length of each dated call
struct Trace {
    int                 fLongest = 0;
    std::vector<double> fDates;
    std::vector<int>    fCounts;
};

// Adds a running frame counter to its first input (1 without inputs), on each of its outputs
struct Counter : default_dsp {
    int    fInputs;
    int    fOutputs;
    Trace* fTrace;
    int    fFrame = 0;

    Counter(int inputs, int outputs, Trace* trace) : fInputs(inputs), fOutputs(outputs), fTrace(trace) {}

    int getNumInputs() override { return fInputs; }
    int getNumOutputs() override { return fOutputs; }
    int getSampleRate() override { return 48000; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        fTrace->fLongest = (std::max)(fTrace->fLongest, count);
        for (int i = 0; i < count; ++i, ++fFrame) {
            FAUSTFLOAT in = (fInputs > 0) ? inputs[0][i] : FAUSTFLOAT(1);
            for (int chan = 0; chan < fOutputs; ++chan) {
                outputs[chan][i] = in + FAUSTFLOAT(fFrame);
            }
        }
    }

    void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        fTrace->fDates.push_back(date_usec);
        fTrace->fCounts.push_back(count);
        compute(count, inputs, outputs);
    }

    Counter* clone() override { return new Counter(fInputs, fOutputs, fTrace); }
};

static const int kCount  = 10000;
static int       gCases    = 0;
static int       gFailures = 0;

static void fail(const char* name, const char* what)
{
    ++gFailures;
    std::cout << name << ": " << what << '\n';
}

// An input that changes with the frame, so that a slice reading the wrong frames is seen
template <typename REAL>
static std::vector<REAL> makeInput()
{
    std::vector<REAL> input(kCount);
    for (int i = 0; i < kCount; ++i) {
        input[i] = REAL(1 + i % 5);
    }
    return input;
}

// Checks 'kCount' host samples against 'scale' * (input + i) + 'ramp' * i
template <typename REAL>
static void checkSamples(const char* name, const std::vector<REAL>& output, const std::vector<REAL>& input,
                         REAL scale, REAL ramp = REAL(0))
{
    for (int i = 0; i < kCount; ++i) {
        ++gCases;
        REAL expected = scale * (input[i] + REAL(i)) + ramp * REAL(i);
        if (output[i] != expected) {
            ++gFailures;
            std::cout << name << " sample " << i << ": expected " << expected << ", actual " << output[i] << '\n';
            return;
        }
    }
}

// The slices of a dated block of 'kCount' frames at 1000 usec, in buffers of 'size' frames
static void checkDates(const char* name, const Trace& trace, double date, int size)
{
    std::vector<double> dates;
    std::vector<int>    counts;
    for (int offset = 0; offset < kCount; offset += size) {
        dates.push_back((date == -1 || offset == 0) ? date : date + offset * 1000000. / 48000);
        counts.push_back((std::min)(size, kCount - offset));
    }
    ++gCases;
    if (trace.fDates != dates || trace.fCounts != counts) {
        fail(name, "wrong dates or lengths of the dated slices");
    }
}

// A block computed without a date reaches the DSP without one: a timed_dsp dates such a call
// with its clock
static void checkUndated(const char* name, const Trace& trace)
{
    ++gCases;
    if (!trace.fDates.empty()) {
        fail(name, "a block without a date reached the DSP with one");
    }
}

static void checkLongest(const char* name, const Trace& trace, int size)
{
    ++gCases;
    if (trace.fLongest > size) {
        fail(name, "the DSP received a block longer than the buffers");
    }
}

int main()
{
    // The host samples have the other precision
    typedef std::conditional<std::is_same<FAUSTFLOAT, float>::value, double, float>::type HOST;

    for (int dated = 0; dated < 2; ++dated) {
        const char* name = dated ? "dated sample adapter" : "sample adapter";
        Trace       trace;
        std::unique_ptr<dsp> adapter(new dsp_sample_adapter<FAUSTFLOAT, HOST>(new Counter(1, 1, &trace)));
        std::vector<HOST> input = makeInput<HOST>(), output(kCount, HOST(-1));
        HOST* inputs[]  = {input.data()};
        HOST* outputs[] = {output.data()};
        adapter->init(48000);
        if (dated) {
            adapter->compute(1000., kCount, reinterpret_cast<FAUSTFLOAT**>(inputs), reinterpret_cast<FAUSTFLOAT**>(outputs));
            checkDates(name, trace, 1000., 4096);
        } else {
            adapter->compute(kCount, reinterpret_cast<FAUSTFLOAT**>(inputs), reinterpret_cast<FAUSTFLOAT**>(outputs));
            checkUndated(name, trace);
        }
        checkSamples(name, output, input, HOST(1));
        checkLongest(name, trace, 4096);
    }

    std::vector<FAUSTFLOAT> input = makeInput<FAUSTFLOAT>();
    std::vector<FAUSTFLOAT> output(kCount);
    FAUSTFLOAT*             inputs[]  = {input.data()};
    FAUSTFLOAT*             outputs[] = {output.data()};

    // A DSP with 2 inputs and 2 outputs on a host with 1 of each: the second input and output
    // are buffers of the adapter, of 4096 frames as in juce-dsp.h
    for (int dated = 0; dated < 3; ++dated) {
        const char* name = (dated == 0) ? "channel adapter" : (dated == 1) ? "dated channel adapter" : "channel adapter dated -1";
        Trace       trace;
        std::unique_ptr<dsp> adapter(new dsp_adapter(new Counter(2, 2, &trace), 1, 1, 4096));
        std::fill(output.begin(), output.end(), FAUSTFLOAT(-1));
        adapter->init(48000);
        if (dated) {
            double date = (dated == 1) ? 1000. : -1.;
            adapter->compute(date, kCount, inputs, outputs);
            checkDates(name, trace, date, 4096);
        } else {
            adapter->compute(kCount, inputs, outputs);
            checkUndated(name, trace);
        }
        checkSamples(name, output, input, FAUSTFLOAT(1));
        checkLongest(name, trace, 4096);
    }

    // A buffer size of 0 is taken as 1 frame: the block is computed frame by frame
    {
        Trace trace;
        std::unique_ptr<dsp> adapter(new dsp_adapter(new Counter(2, 2, &trace), 1, 1, 0));
        std::fill(output.begin(), output.end(), FAUSTFLOAT(-1));
        adapter->init(48000);
        adapter->compute(kCount, inputs, outputs);
        checkSamples("channel adapter, buffer size 0", output, input, FAUSTFLOAT(1));
        checkLongest("channel adapter, buffer size 0", trace, 1);
        checkUndated("channel adapter, buffer size 0", trace);
    }

    // Without channels in buffers of the adapter, the block is passed whole
    {
        Trace trace;
        std::unique_ptr<dsp> adapter(new dsp_adapter(new Counter(1, 1, &trace), 2, 2, 4096));
        std::vector<FAUSTFLOAT> input2(kCount, FAUSTFLOAT(0)), output2(kCount);
        FAUSTFLOAT* inputs2[]  = {input.data(), input2.data()};
        FAUSTFLOAT* outputs2[] = {output.data(), output2.data()};
        std::fill(output.begin(), output.end(), FAUSTFLOAT(-1));
        adapter->init(48000);
        adapter->compute(kCount, inputs2, outputs2);
        checkSamples("channel adapter without buffers", output, input, FAUSTFLOAT(1));
        ++gCases;
        if (trace.fLongest != kCount) {
            fail("channel adapter without buffers", "the block was sliced");
        }
        checkUndated("channel adapter without buffers", trace);
    }

    // Polyphony, every voice always on: 2 voices of a counter, alone then followed by a counter
    for (int effect = 0; effect < 2; ++effect) {
        const char* name = effect ? "poly + effect" : "poly";
        Trace       trace;
        mydsp_poly* poly = new mydsp_poly(new Counter(1, 1, &trace), 2, false, true);
        std::unique_ptr<dsp> combined(effect ? static_cast<dsp*>(new dsp_sequencer(poly, new Counter(1, 1, &trace)))
                                             : static_cast<dsp*>(poly));
        std::fill(output.begin(), output.end(), FAUSTFLOAT(-1));
        combined->init(48000);
        combined->compute(kCount, inputs, outputs);
        // 2 voices give 2 * (input + i), the effect adds i
        checkSamples(name, output, input, FAUSTFLOAT(2), FAUSTFLOAT(effect ? 1 : 0));
        checkLongest(name, trace, 4096);
    }

    std::cout << gCases << " cases, " << gFailures << " failures\n";
    return gFailures ? 1 : 0;
}
