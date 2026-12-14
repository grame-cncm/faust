// A stand-in for audioeffectx.h of the VST 2.4 SDK: the names vst.cpp and
// faust/vst/*.h use, enough to compile the architecture and drive its plugin
// from a test. The host side does nothing: a plugin created without
// audioMaster never calls it.

#ifndef VST_STUB_AUDIOEFFECTX_H
#define VST_STUB_AUDIOEFFECTX_H

#include <cstdint>
#include <cstring>

typedef int32_t VstInt32;
typedef intptr_t VstIntPtr;

enum {
    kVstMaxProgNameLen   = 24,
    kVstMaxParamStrLen   = 8,
    kVstMaxVendorStrLen  = 64,
    kVstMaxProductStrLen = 64,
    kVstMaxEffectNameLen = 32,
    kVstMaxLabelLen      = 64,
    kVstMaxShortLabelLen = 8
};

enum { kVstMidiType = 1 };
enum { kVstParameterIsSwitch = 1 << 0 };
enum { kVstPinIsActive = 1 << 0, kVstPinIsStereo = 1 << 1 };

struct AEffect {
    VstInt32 initialDelay = 0;
};

typedef VstIntPtr (*audioMasterCallback)(AEffect* effect, VstInt32 opcode, VstInt32 index,
                                         VstIntPtr value, void* ptr, float opt);

struct VstEvent {
    VstInt32 type;
    VstInt32 byteSize;
    VstInt32 deltaFrames;
    VstInt32 flags;
    char data[16];
};

struct VstMidiEvent {
    VstInt32 type;
    VstInt32 byteSize;
    VstInt32 deltaFrames;
    VstInt32 flags;
    VstInt32 noteLength;
    VstInt32 noteOffset;
    char midiData[4];
    char detune;
    char noteOffVelocity;
    char reserved1;
    char reserved2;
};

struct VstEvents {
    VstInt32 numEvents;
    VstIntPtr reserved;
    VstEvent* events[2];
};

struct VstParameterProperties {
    float stepFloat;
    float smallStepFloat;
    float largeStepFloat;
    char label[kVstMaxLabelLen];
    VstInt32 flags;
    VstInt32 minInteger;
    VstInt32 maxInteger;
    VstInt32 stepInteger;
    VstInt32 largeStepInteger;
    char shortLabel[kVstMaxShortLabelLen];
};

struct VstPinProperties {
    char label[kVstMaxLabelLen];
    VstInt32 flags;
    VstInt32 arrangementType;
    char shortLabel[kVstMaxShortLabelLen];
};

struct MidiProgramName {
    VstInt32 thisProgramIndex;
    char name[kVstMaxProgNameLen];
    char midiProgram;
    char midiBankMsb;
    char midiBankLsb;
    char reserved;
    VstInt32 parentCategoryIndex;
    VstInt32 flags;
};

struct MidiProgramCategory {
    VstInt32 thisCategoryIndex;
    char name[kVstMaxProgNameLen];
    VstInt32 parentCategoryIndex;
    VstInt32 flags;
};

inline char* vst_strncpy(char* dst, const char* src, VstInt32 maxLen)
{
    std::strncpy(dst, src, maxLen);
    dst[maxLen] = 0;
    return dst;
}

class AudioEffect {
  protected:
    audioMasterCallback audioMaster;
    AEffect cEffect;
    float sampleRate;
    VstInt32 numPrograms;
    VstInt32 numParams;
    VstInt32 curProgram;

  public:
    AudioEffect(audioMasterCallback master, VstInt32 programs, VstInt32 params)
        : audioMaster(master), sampleRate(44100.f), numPrograms(programs), numParams(params), curProgram(0)
    {}
    virtual ~AudioEffect() {}

    virtual void setSampleRate(float rate) { sampleRate = rate; }
    float getSampleRate() { return sampleRate; }
    void setInitialDelay(VstInt32 delay) { cEffect.initialDelay = delay; }
    void setNumInputs(VstInt32) {}
    void setNumOutputs(VstInt32) {}
    void setUniqueID(VstInt32) {}
    void canProcessReplacing(bool = true) {}
    virtual void suspend() {}
    virtual void resume() {}
};

class AudioEffectX : public AudioEffect {
  public:
    AudioEffectX(audioMasterCallback master, VstInt32 numPrograms, VstInt32 numParams)
        : AudioEffect(master, numPrograms, numParams)
    {}
    void isSynth(bool = true) {}
    bool ioChanged() { return false; }
};

#endif
