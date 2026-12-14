// A stand-in for ofBaseTypes.h of openFrameworks: the listener classes
// ofaudio-dsp.h derives from.

#pragma once

class ofSoundBuffer;

class ofBaseSoundInput {
  public:
    virtual ~ofBaseSoundInput() {}
    virtual void audioIn(ofSoundBuffer&) {}
};

class ofBaseSoundOutput {
  public:
    virtual ~ofBaseSoundOutput() {}
    virtual void audioOut(ofSoundBuffer&) {}
};
