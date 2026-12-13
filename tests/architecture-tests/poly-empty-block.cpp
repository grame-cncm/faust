// An empty block (compute with count = 0) must leave a mydsp_poly as it was: a released voice keeps
// its tail, a legato transition still crossfades on the next block, and the state of every voice
// (note, next note, level, date) is unchanged. Each case compares, sample for sample, the same
// sequence of blocks played with and without an empty block between two of them.
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "faust/dsp/poly-dsp.h"
#include "faust/dsp/dsp-tools.h"

std::list<GUI*> GUI::fGuiList;
ztimedmap       GUI::gTimedZoneMap;

// A voice: while 'gate' is on its envelope is 1, then it decays by 0.995 per frame (a release of
// about 2000 frames before -90 dB). The output is the envelope scaled by 'gain' and by 'freq'.
struct Voice : default_dsp {
    FAUSTFLOAT fFreq = FAUSTFLOAT(440);
    FAUSTFLOAT fGain = FAUSTFLOAT(1);
    FAUSTFLOAT fGate = FAUSTFLOAT(0);
    double     fEnv  = 0.;

    int getNumInputs() override { return 0; }
    int getNumOutputs() override { return 1; }
    int getSampleRate() override { return 48000; }

    void buildUserInterface(UI* ui) override
    {
        ui->openVerticalBox("voice");
        ui->addHorizontalSlider("freq", &fFreq, FAUSTFLOAT(440), FAUSTFLOAT(20), FAUSTFLOAT(20000), FAUSTFLOAT(1));
        ui->addHorizontalSlider("gain", &fGain, FAUSTFLOAT(1), FAUSTFLOAT(0), FAUSTFLOAT(1), FAUSTFLOAT(0.01));
        ui->addButton("gate", &fGate);
        ui->closeBox();
    }

    void instanceClear() override { fEnv = 0.; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i) {
            fEnv = (fGate > FAUSTFLOAT(0)) ? 1. : fEnv * 0.995;
            outputs[0][i] = FAUSTFLOAT(fEnv * double(fGain) * double(fFreq) / 440.);
        }
    }

    Voice* clone() override { return new Voice(); }
};

// Passes its input through: the effect of a polyphonic instrument
struct Effect : default_dsp {
    int getNumInputs() override { return 1; }
    int getNumOutputs() override { return 1; }
    int getSampleRate() override { return 48000; }

    void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs) override
    {
        for (int i = 0; i < count; ++i) {
            outputs[0][i] = inputs[0][i];
        }
    }

    Effect* clone() override { return new Effect(); }
};

static const int kBlock = 64;
static int       gCases    = 0;
static int       gFailures = 0;

static void fail(const std::string& name, const std::string& what)
{
    ++gFailures;
    std::cout << name << ": " << what << '\n';
}

// What a voice is doing
struct VoiceState {
    int        fCurNote;
    int        fNextNote;
    int        fNextVel;
    int        fDate;
    FAUSTFLOAT fLevel;

    bool operator==(const VoiceState& other) const
    {
        return fCurNote == other.fCurNote && fNextNote == other.fNextNote && fNextVel == other.fNextVel &&
               fDate == other.fDate && std::memcmp(&fLevel, &other.fLevel, sizeof(fLevel)) == 0;
    }
};

static std::vector<VoiceState> voiceStates(mydsp_poly* poly)
{
    std::vector<VoiceState> states;
    for (dsp_voice* voice : poly->fVoiceTable) {
        states.push_back({voice->fCurNote, voice->fNextNote, voice->fNextVel, voice->fDate, voice->fLevel});
    }
    return states;
}

// An event of a sequence: a note on or off, a block of 'kBlock' frames, or an empty block (plain
// or dated)
enum Event { kOn60, kOn64, kOff60, kOff64, kBlockEvent, kEmpty, kEmptyDated };

// Plays a sequence on a new instrument of 'voices' voices (followed by an effect when 'effect'),
// returns its output, and checks that each empty block leaves the voices as they were
static std::vector<FAUSTFLOAT> play(const std::string& name, const std::vector<Event>& events, int voices, bool effect)
{
    mydsp_poly*          poly = new mydsp_poly(new Voice(), voices, true, true);
    std::unique_ptr<dsp> instrument(effect ? static_cast<dsp*>(new dsp_sequencer(poly, new Effect()))
                                           : static_cast<dsp*>(poly));
    instrument->init(48000);

    std::vector<FAUSTFLOAT> output;
    FAUSTFLOAT              buffer[kBlock];
    FAUSTFLOAT*             outputs[] = {buffer};
    for (Event event : events) {
        switch (event) {
            case kOn60: poly->keyOn(0, 60, 127); break;
            case kOn64: poly->keyOn(0, 64, 127); break;
            case kOff60: poly->keyOff(0, 60); break;
            case kOff64: poly->keyOff(0, 64); break;
            case kBlockEvent:
                instrument->compute(kBlock, nullptr, outputs);
                output.insert(output.end(), buffer, buffer + kBlock);
                break;
            case kEmpty:
            case kEmptyDated: {
                std::vector<VoiceState> before = voiceStates(poly);
                std::fill(buffer, buffer + kBlock, FAUSTFLOAT(-1));
                if (event == kEmpty) {
                    instrument->compute(0, nullptr, outputs);
                } else {
                    instrument->compute(1000., 0, nullptr, outputs);
                }
                ++gCases;
                if (!(voiceStates(poly) == before)) {
                    fail(name, "an empty block changed the state of a voice");
                }
                ++gCases;
                if (buffer[0] != FAUSTFLOAT(-1)) {
                    fail(name, "an empty block wrote its output");
                }
                break;
            }
        }
    }
    return output;
}

// Compares the sequence played with and without its empty blocks
static void check(const std::string& name, const std::vector<Event>& events, int voices)
{
    std::vector<Event> plain;
    for (Event event : events) {
        if (event != kEmpty && event != kEmptyDated) {
            plain.push_back(event);
        }
    }
    for (int effect = 0; effect < 2; ++effect) {
        std::string             label     = name + (effect ? " (poly + effect)" : " (poly)");
        std::vector<FAUSTFLOAT> reference = play(label, plain, voices, effect);
        std::vector<FAUSTFLOAT> output    = play(label, events, voices, effect);
        ++gCases;
        if (output.size() != reference.size()) {
            fail(label, "not the same number of frames");
            continue;
        }
        for (size_t i = 0; i < output.size(); ++i) {
            if (std::memcmp(&output[i], &reference[i], sizeof(FAUSTFLOAT)) != 0) {
                fail(label, "frame " + std::to_string(i) + " is " + std::to_string(double(output[i])) +
                                ", without the empty block " + std::to_string(double(reference[i])));
                break;
            }
        }
    }
}

int main()
{
    const Event B = kBlockEvent;

    // A released voice keeps its tail: 40 blocks cover its release
    std::vector<Event> release = {kOn60, B, kOff60, kEmpty};
    release.insert(release.end(), 40, B);
    check("release", release, 2);

    // The same, the empty block dated
    std::vector<Event> releaseDated = {kOn60, B, kOff60, kEmptyDated};
    releaseDated.insert(releaseDated.end(), 40, B);
    check("release, dated empty block", releaseDated, 2);

    // A voice still releasing from an earlier block
    std::vector<Event> releasing = {kOn60, B, kOff60, B, B, kEmpty};
    releasing.insert(releasing.end(), 40, B);
    check("release under way", releasing, 2);

    // One voice: the second note steals it, and the legato crossfades on the next block
    std::vector<Event> legato = {kOn60, B, B, kOn64, kEmpty, B, B, kOff64};
    legato.insert(legato.end(), 40, B);
    check("legato", legato, 1);

    // A voice playing, an empty block, then its note off
    std::vector<Event> playing = {kOn60, kOn64, B, kEmpty, kEmpty, B, kOff60, B, kEmpty, kOff64};
    playing.insert(playing.end(), 40, B);
    check("playing voices", playing, 2);

    std::cout << gCases << " cases, " << gFailures << " failures\n";
    return gFailures ? 1 : 0;
}
