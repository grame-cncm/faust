// check-vst-voices: the polyphony of vst.cpp (faust2vst, faust2vsti) driven
// like a host does, MIDI events then processReplacing, block after block.
//
// The Makefile copies vst.cpp with the instrument of vst-voices-dsp.h in
// place of the class the compiler writes, and includes this file at its end;
// audioeffectx.h comes from vst-stub. Each case gives host blocks and notes,
// in frames from the start; every output frame must equal the sum of one
// independent voice per note, divided as vst.cpp does, and no frame past the
// end of the host buffers may be written.

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

struct Note {
    int on;        // frame of the note on
    int off;       // frame of the note off, -1 for none
    int key;
    int velocity;
};

struct Case {
    const char*       name;
    std::vector<int>  blocks;
    std::vector<Note> notes;
};

struct Midi {
    int  frame;
    char status;
    char key;
    char velocity;
};

// VstEvents with room for the events of a block
struct Events {
    VstInt32  numEvents;
    VstIntPtr reserved;
    VstEvent* events[16];
};

const float kSentinel = -1234.5f;
const int   kGuard    = 16;

// The MIDI events of the notes, in frame order; at the same frame, in the order of the notes
std::vector<Midi> midiEvents(const std::vector<Note>& notes)
{
    std::vector<Midi> events;
    for (const Note& n : notes) {
        events.push_back({n.on, char(0x90), char(n.key), char(n.velocity)});
        if (n.off >= 0) events.push_back({n.off, char(0x80), char(n.key), char(0)});
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const Midi& a, const Midi& b) { return a.frame < b.frame; });
    return events;
}

// One voice per note, computed frame by frame, summed in the order the notes start
std::vector<float> reference(const std::vector<Note>& notes, int total, int channel)
{
    std::vector<float> sum(total, 0.f);
    std::vector<const Note*> order;
    for (const Note& n : notes) order.push_back(&n);
    std::stable_sort(order.begin(), order.end(), [](const Note* a, const Note* b) { return a->on < b->on; });
    for (const Note* n : order) {
        mydsp voice;
        voice.init(44100);
        voice.fGain = FAUSTFLOAT(n->velocity / 127.0f);
        FAUSTFLOAT  out[2];
        FAUSTFLOAT* outs[2] = {&out[0], &out[1]};
        for (int frame = 0; frame < total; frame++) {
            voice.fGate = (frame >= n->on && (n->off < 0 || frame < n->off)) ? FAUSTFLOAT(1) : FAUSTFLOAT(0);
            voice.compute(1, nullptr, outs);
            sum[frame] += out[channel];
        }
    }
    for (float& s : sum) s /= (FAUSTFLOAT)sqrt(MAX_POLYPHONY);
    return sum;
}

int run(const Case& c)
{
    AudioEffect* effect = createEffectInstance(nullptr);
    Faust*       plugin = static_cast<Faust*>(effect);
    effect->setSampleRate(44100.f);

    int total = 0;
    for (int frames : c.blocks) total += frames;
    std::vector<float> got[2] = {std::vector<float>(total), std::vector<float>(total)};
    std::vector<Midi>  midi = midiEvents(c.notes);

    int failures = 0, start = 0;
    size_t next = 0;
    for (int frames : c.blocks) {
        std::vector<VstMidiEvent> block_midi;
        while (next < midi.size() && midi[next].frame < start + frames) {
            VstMidiEvent e;
            std::memset(&e, 0, sizeof(e));
            e.type        = kVstMidiType;
            e.byteSize    = sizeof(e);
            e.deltaFrames = midi[next].frame - start;
            e.midiData[0] = midi[next].status;
            e.midiData[1] = midi[next].key;
            e.midiData[2] = midi[next].velocity;
            block_midi.push_back(e);
            next++;
        }
        Events events;
        std::memset(&events, 0, sizeof(events));
        events.numEvents = VstInt32(block_midi.size());
        for (size_t i = 0; i < block_midi.size(); i++) {
            events.events[i] = reinterpret_cast<VstEvent*>(&block_midi[i]);
        }
        plugin->processEvents(reinterpret_cast<VstEvents*>(&events));

        std::vector<float> buffer[2] = {std::vector<float>(frames + kGuard, kSentinel),
                                        std::vector<float>(frames + kGuard, kSentinel)};
        float* outputs[2] = {buffer[0].data(), buffer[1].data()};
        plugin->processReplacing(nullptr, outputs, frames);

        for (int chan = 0; chan < 2; chan++) {
            for (int i = 0; i < kGuard; i++) {
                if (buffer[chan][frames + i] != kSentinel) {
                    if (failures++ < 5) {
                        std::printf("  %s: block at frame %d, channel %d written past its %d frames\n",
                                    c.name, start, chan, frames);
                    }
                    break;
                }
            }
            std::copy(buffer[chan].begin(), buffer[chan].begin() + frames, got[chan].begin() + start);
        }
        start += frames;
    }
    delete effect;

    for (int chan = 0; chan < 2; chan++) {
        std::vector<float> expected = reference(c.notes, total, chan);
        for (int frame = 0; frame < total; frame++) {
            if (got[chan][frame] != expected[frame]) {
                if (failures++ < 5) {
                    std::printf("  %s: frame %d, channel %d: %g, expected %g\n", c.name, frame, chan,
                                double(got[chan][frame]), double(expected[frame]));
                }
            }
        }
    }
    std::printf("%s %s (%d frames)\n", failures ? "FAIL" : "ok  ", c.name, total);
    return failures;
}

}  // namespace

int main()
{
    const int release = mydsp::kReleaseFrames;
    const std::vector<Case> cases = {
        // Blocks longer than the 1024 frames of the voice buffers, growing twice,
        // a note released across blocks, then a second note after the release
        {"long blocks", {4096, 1000, 10000, 20000, 4096},
         {{0, 8096, 60, 100}, {30096, 35196, 64, 64}}},
        // One block of 40000 frames cut by four events
        {"one long block cut by its events", {40000},
         {{0, 5000, 60, 100}, {5000 + release + 100, 30000, 62, 90}}},
        // Short blocks after a long one: the buffers stay large enough
        {"short blocks after a long one", {12000, 64, 64, 1, 511, 1025, 3000},
         {{100, 12100, 60, 127}}},
        // Empty slices while a voice is released: a note on the first frame of a block,
        // then a chord, two events on the same frame; the released voice keeps its tail
        {"empty slices during a release", {4096, 4096, 8192},
         {{0, 1000, 60, 100}, {4096, 6000, 62, 90}, {7000, 9000, 64, 80}, {7000, 9000, 67, 80}}},
    };

    int failed = 0;
    for (const Case& c : cases) {
        if (run(c)) failed++;
    }
    std::printf("%d cases, %d failed\n", int(cases.size()), failed);
    return failed ? 1 : 0;
}
