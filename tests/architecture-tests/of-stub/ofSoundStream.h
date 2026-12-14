// A stand-in for ofSoundStream.h of openFrameworks: a stream that opens no
// device. The test calls audioIn and audioOut of ofaudio itself.

#pragma once

#include "ofBaseTypes.h"

struct ofSoundStreamSettings {
    int sampleRate        = 0;
    int numOutputChannels = 0;
    int numInputChannels  = 0;
    int bufferSize        = 0;
    void setInListener(ofBaseSoundInput*) {}
    void setOutListener(ofBaseSoundOutput*) {}
};

class ofSoundStream {
  public:
    void setInput(ofBaseSoundInput*) {}
    void setOutput(ofBaseSoundOutput*) {}
    bool setup(const ofSoundStreamSettings&) { return true; }
    void stop() {}
    void close() {}
    int  getBufferSize() { return 0; }
    int  getSampleRate() { return 0; }
    int  getNumInputChannels() { return 0; }
    int  getNumOutputChannels() { return 0; }
};
