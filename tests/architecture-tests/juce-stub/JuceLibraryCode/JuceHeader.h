// Stand-in for the JUCE header, with only what juce-dsp-adapter.h uses: the architecture tests
// compile FaustHostAdapter with it, without JUCE. Its include of "../JuceLibraryCode/JuceHeader.h"
// finds this file with -I juce-stub/JuceLibraryCode.

#ifndef __juce_stub_JuceHeader__
#define __juce_stub_JuceHeader__

#include <algorithm>
#include <memory>
#include <type_traits>
#include <vector>

namespace juce {

template <typename FloatType>
class AudioBuffer {

    private:

        std::vector<std::vector<FloatType>> fChannels;

    public:

        AudioBuffer(int channels, int frames):fChannels(channels, std::vector<FloatType>(frames)) {}

        int getNumChannels() const { return int(fChannels.size()); }
        int getNumSamples() const { return fChannels.empty() ? 0 : int(fChannels[0].size()); }

        const FloatType* getReadPointer(int chan, int start) const { return fChannels[chan].data() + start; }
        FloatType* getWritePointer(int chan, int start) { return fChannels[chan].data() + start; }

};

struct FloatVectorOperations {

    template <typename FloatType>
    static void clear(FloatType* dest, int count) { std::fill(dest, dest + count, FloatType(0)); }

};

}

#endif
