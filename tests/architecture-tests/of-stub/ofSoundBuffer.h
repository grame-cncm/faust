// A stand-in for ofSoundBuffer.h of openFrameworks: interleaved float
// samples, read and written by index, as ofaudio-dsp.h does.

#pragma once

#include <cstddef>
#include <vector>

class ofSoundBuffer {
    std::vector<float> fData;
    std::size_t        fChannels;

  public:
    ofSoundBuffer(std::size_t frames = 0, std::size_t channels = 1) : fData(frames * channels), fChannels(channels) {}

    float&       operator[](std::size_t i) { return fData.at(i); }
    const float& operator[](std::size_t i) const { return fData.at(i); }

    std::size_t getNumFrames() const { return fChannels ? fData.size() / fChannels : 0; }
    std::size_t getNumChannels() const { return fChannels; }
};
