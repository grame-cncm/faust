/************************** BEGIN poly-dsp.h *************************
FAUST Architecture File
Copyright (C) 2003-2022 GRAME, Centre National de Creation Musicale
---------------------------------------------------------------------
This program is free software; you can redistribute it and/or modify
it under the terms of the GNU Lesser General Public License as published by
the Free Software Foundation; either version 2.1 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU Lesser General Public License for more details.

You should have received a copy of the GNU Lesser General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.

EXCEPTION : As a special exception, you may create a larger work
that contains this FAUST architecture section and distribute
that work under terms of your choice, so long as this FAUST
architecture section is not modified.
*********************************************************************/

#ifndef __poly_dsp__
#define __poly_dsp__

#ifndef _WIN32
#include <alloca.h>
#endif
#include <stdio.h>
#include <string>
#include <cmath>
#include <algorithm>
#include <functional>
#include <ostream>
#include <sstream>
#include <map>
#include <utility>
#include <vector>
#include <limits.h>
#include <float.h>
#include <assert.h>

#include "faust/midi/midi.h"
#include "faust/dsp/dsp-combiner.h"
#include "faust/dsp/dsp-adapter.h"
#include "faust/dsp/proxy-dsp.h"

#include "faust/gui/DecoratorUI.h"
#include "faust/gui/GUI.h"
#include "faust/gui/MapUI.h"
#include "faust/gui/MidiUI.h"
#include "faust/gui/JSONControl.h"

#define kActiveVoice    0
#define kFreeVoice     -1
#define kReleaseVoice  -2
#define kLegatoVoice   -3
#define kNoVoice       -4

#define VOICE_STOP_LEVEL 0.00003162  // -90 db
#define MIX_BUFFER_SIZE  4096

/**
 * Groups host-written controls across all voices of a polyphonic DSP.
 *
 * Its first UI pass receives zones from the non-computing proxy DSP.  Each
 * following pass receives the corresponding zones from a real voice.  A
 * uiGroupItem keeps the proxy zone as its input and copies a host change to
 * every real-voice zone.  Consequently this class handles active widgets
 * only: a bargraph is written by DSP computation, not by the host, and the
 * proxy zone of a bargraph is never updated.
 */
class GroupUI : public GUI, public PathBuilder {

    private:

        // Map to associate labels with UI group items
        std::map<std::string, uiGroupItem*> fLabelZoneMap;

        // Insert a zone into the map based on the label folloing the freq/gain/gate polyphonic convention
        void insertMap(std::string label, FAUSTFLOAT* zone)
        {
            if (!MapUI::endsWith(label, "/gate")
                && !MapUI::endsWith(label, "/freq")
                && !MapUI::endsWith(label, "/key")
                && !MapUI::endsWith(label, "/gain")
                && !MapUI::endsWith(label, "/vel")
                && !MapUI::endsWith(label, "/velocity")) {

                // Groups all controllers except 'freq/key', 'gate', and 'gain/vel|velocity'
                if (fLabelZoneMap.find(label) != fLabelZoneMap.end()) {
                    fLabelZoneMap[label]->addZone(zone);
                } else {
                    fLabelZoneMap[label] = new uiGroupItem(this, zone);
                }
            }
        }

        uiCallbackItem* fPanic;

    public:

        GroupUI(FAUSTFLOAT* zone, uiCallback cb, void* arg)
        {
            fPanic = new uiCallbackItem(this, zone, cb, arg);
        }
    
        virtual ~GroupUI()
        {
            // 'fPanic' is kept and deleted in GUI, so do not delete here
        }

        // -- widget's layouts
        void openTabBox(const char* label)
        {
            pushLabel(label);
        }
        void openHorizontalBox(const char* label)
        {
            pushLabel(label);
        }
        void openVerticalBox(const char* label)
        {
            pushLabel(label);
        }
        void closeBox()
        {
            popLabel();
        }

        // -- active widgets
        void addButton(const char* label, FAUSTFLOAT* zone)
        {
            insertMap(buildPath(label), zone);
        }
        void addCheckButton(const char* label, FAUSTFLOAT* zone)
        {
            insertMap(buildPath(label), zone);
        }
        void addVerticalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT fmin, FAUSTFLOAT fmax, FAUSTFLOAT step)
        {
            insertMap(buildPath(label), zone);
        }
        void addHorizontalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT fmin, FAUSTFLOAT fmax, FAUSTFLOAT step)
        {
            insertMap(buildPath(label), zone);
        }
        void addNumEntry(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT fmin, FAUSTFLOAT fmax, FAUSTFLOAT step)
        {
            insertMap(buildPath(label), zone);
        }

        // Passive widgets must keep a zone from a computing voice when the
        // public UI is built; they cannot be grouped as host controls here.
        void addHorizontalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT fmin, FAUSTFLOAT fmax) {}
        void addVerticalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT fmin, FAUSTFLOAT fmax) {}

};

/**
 * Builds one public polyphonic UI from two DSP UI descriptions.
 *
 * The UI description is built once through the proxy DSP for active widgets:
 * their zones are the GroupUI inputs, so a host change is distributed to all
 * voices.  It is built again through one real voice for passive widgets:
 * those zones are written by compute(), while the proxy DSP never computes.
 * This filter forwards only the widget type selected by Mode, so the host
 * receives each widget once while preserving its original box hierarchy.
 *
 * Zone metadata is emitted before its widget.  It is therefore buffered until
 * the widget is accepted, then applied to that widget's zone; metadata for a
 * filtered widget is discarded rather than leaking to the next widget.
 */
class PolyphonicUI : public GenericUI {

    public:

        enum class Mode {
            kControls,
            kBargraphs
        };

    private:

        UI* fUI;
        Mode fMode;
        std::vector<std::pair<std::string, std::string>> fMetadata;
        const std::map<Convolve*, Convolve*>* fConvolveGroups;  // the zone of a voice -> the zone of its group

        void clearMetadata()
        {
            fMetadata.clear();
        }

        void applyMetadata(FAUSTFLOAT* zone)
        {
            for (const auto& it : fMetadata) {
                fUI->declare(zone, it.first.c_str(), it.second.c_str());
            }
            clearMetadata();
        }

    public:

        PolyphonicUI(UI* ui, Mode mode, const std::map<Convolve*, Convolve*>* convolve_groups = nullptr)
        : fUI(ui), fMode(mode), fConvolveGroups(convolve_groups)
        {}

        void openTabBox(const char* label) { fUI->openTabBox(label); }
        void openHorizontalBox(const char* label) { fUI->openHorizontalBox(label); }
        void openVerticalBox(const char* label) { fUI->openVerticalBox(label); }
        void closeBox() { fUI->closeBox(); }

        void addButton(const char* label, FAUSTFLOAT* zone)
        {
            if (fMode == Mode::kControls) {
                applyMetadata(zone);
                fUI->addButton(label, zone);
            } else {
                clearMetadata();
            }
        }

        void addCheckButton(const char* label, FAUSTFLOAT* zone)
        {
            if (fMode == Mode::kControls) {
                applyMetadata(zone);
                fUI->addCheckButton(label, zone);
            } else {
                clearMetadata();
            }
        }

        void addVerticalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
        {
            if (fMode == Mode::kControls) {
                applyMetadata(zone);
                fUI->addVerticalSlider(label, zone, init, min, max, step);
            } else {
                clearMetadata();
            }
        }

        void addHorizontalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
        {
            if (fMode == Mode::kControls) {
                applyMetadata(zone);
                fUI->addHorizontalSlider(label, zone, init, min, max, step);
            } else {
                clearMetadata();
            }
        }

        void addNumEntry(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
        {
            if (fMode == Mode::kControls) {
                applyMetadata(zone);
                fUI->addNumEntry(label, zone, init, min, max, step);
            } else {
                clearMetadata();
            }
        }

        void addHorizontalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max)
        {
            if (fMode == Mode::kBargraphs) {
                applyMetadata(zone);
                fUI->addHorizontalBargraph(label, zone, min, max);
            } else {
                clearMetadata();
            }
        }

        void addVerticalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max)
        {
            if (fMode == Mode::kBargraphs) {
                applyMetadata(zone);
                fUI->addVerticalBargraph(label, zone, min, max);
            } else {
                clearMetadata();
            }
        }

        void addSoundfile(const char* label, const char* filename, Soundfile** sf_zone)
        {
            clearMetadata();
            if (fMode == Mode::kControls) {
                fUI->addSoundfile(label, filename, sf_zone);
            }
        }

        // A convolution is published once, in the pass of a real voice, through the zone of its group:
        // the proxy DSP of the first pass has no zone to prepare
        void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
        {
            if (fMode == Mode::kBargraphs) {
                if (fConvolveGroups) {
                    auto it = fConvolveGroups->find(zone);
                    if (it != fConvolveGroups->end()) {
                        zone = it->second;
                    }
                }
                applyMetadata(reinterpret_cast<FAUSTFLOAT*>(zone));
                fUI->addConvolve(label, url, channels, length, bytes, zone);
            } else {
                clearMetadata();
            }
        }

        void declare(FAUSTFLOAT* zone, const char* key, const char* value)
        {
            if (zone) {
                fMetadata.emplace_back(key, value);
            } else {
                fUI->declare(zone, key, value);
            }
        }
};

/**
 * One voice of polyphony.
 */
struct dsp_voice : public MapUI, public decorator_dsp {
    
    typedef std::function<double(int)> TransformFunction;
  
    // Convert MIDI note to frequency
    static double midiToFreq(double note)
    {
        return 440.0 * std::pow(2.0, (note-69.0)/12.0);
    }
    
    // Voice state and properties
    int fCurNote;                       // Current playing note pitch
    int fNextNote;                      // In kLegatoVoice state, next note to play
    int fNextVel;                       // In kLegatoVoice state, next velocity to play
    int fChannel;                       // MIDI channel in [0..15] of the current note (of the next one in kLegatoVoice state)
    int fDate;                          // KeyOn date
    FAUSTFLOAT fLevel;                  // Last audio block level
    std::vector<std::string> fGatePath; // Paths of 'gate' control
    std::vector<std::string> fGainPath; // Paths of 'gain/vel|velocity' control
    std::vector<std::string> fFreqPath; // Paths of 'freq/key' control
    TransformFunction        fKeyFun;   // MIDI key to freq conversion function
    TransformFunction        fVelFun;   // MIDI velocity to gain conversion function
    
    FAUSTFLOAT** fInputsSlice;
    FAUSTFLOAT** fOutputsSlice;
 
    dsp_voice(::dsp* dsp):decorator_dsp(dsp)
    {
        // Default conversion functions
        fVelFun = [](int velocity) { return double(velocity)/127.0; };
        fKeyFun = [](int pitch) { return midiToFreq(pitch); };
        dsp->buildUserInterface(this);
        fCurNote = kFreeVoice;
        fNextNote = fNextVel = -1;
        fChannel = 0;
        fLevel = FAUSTFLOAT(0);
        fDate = 0;
        extractPaths(fGatePath, fFreqPath, fGainPath);
    }
    virtual ~dsp_voice()
    {}
    
    // Compute a slice of audio
    void computeSlice(int offset, int slice, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
    {
        FAUSTFLOAT** inputsSlice = static_cast<FAUSTFLOAT**>(alloca(sizeof(FAUSTFLOAT*) * getNumInputs()));
        for (int chan = 0; chan < getNumInputs(); chan++) {
            inputsSlice[chan] = &(inputs[chan][offset]);
        }
        FAUSTFLOAT** outputsSlice = static_cast<FAUSTFLOAT**>(alloca(sizeof(FAUSTFLOAT*) * getNumOutputs()));
        for (int chan = 0; chan < getNumOutputs(); chan++) {
            outputsSlice[chan] = &(outputs[chan][offset]);
        }
        compute(slice, inputsSlice, outputsSlice);
    }
    
    // Compute audio in legato mode
    void computeLegato(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
    {
        int slice = count/2;
        
        // Reset envelops
        for (size_t i = 0; i < fGatePath.size(); i++) {
            setParamValue(fGatePath[i], FAUSTFLOAT(0));
        }
        
        // Compute current voice on half buffer
        computeSlice(0, slice, inputs, outputs);
         
        // Start next keyOn
        keyOn(fNextNote, fNextVel);
        
        // Compute on second half buffer (the remainder, for an odd count)
        computeSlice(slice, count - slice, inputs, outputs);
    }

    // Extract control paths from fullpath map
    void extractPaths(std::vector<std::string>& gate, std::vector<std::string>& freq, std::vector<std::string>& gain)
    {
        // Keep gain/vel|velocity, freq/key and gate labels
        for (const auto& it : getFullpathMap()) {
            std::string path = it.first;
            if (endsWith(path, "/gate")) {
                gate.push_back(path);
            } else if (endsWith(path, "/freq")) {
                fKeyFun = [](int pitch) { return midiToFreq(pitch); };
                freq.push_back(path);
            } else if (endsWith(path, "/key")) {
                fKeyFun = [](int pitch) { return pitch; };
                freq.push_back(path);
            } else if (endsWith(path, "/gain")) {
                fVelFun = [](int velocity) { return double(velocity)/127.0; };
                gain.push_back(path);
            } else if (endsWith(path, "/vel") || endsWith(path, "/velocity")) {
                fVelFun = [](int velocity) { return double(velocity); };
                gain.push_back(path);
            }
        }
    }
    
    // Reset voice
    void reset()
    {
        init(getSampleRate());
    }
 
    // Clear instance state
    void instanceClear()
    {
        decorator_dsp::instanceClear();
        fCurNote = kFreeVoice;
        fNextNote = fNextVel = -1;
        fChannel = 0;
        fLevel = FAUSTFLOAT(0);
        fDate = 0;
    }
    
    // Keep 'pitch' and 'velocity' to fadeOut the current voice and start next one in the next buffer
    void keyOn(int pitch, int velocity, bool legato = false)
    {
        if (legato) {
            fNextNote = pitch;
            fNextVel = velocity;
        } else {
            keyOn(pitch, fVelFun(velocity));
        }
    }

    // KeyOn with normalized MIDI velocity [0..1]
    void keyOn(int pitch, double velocity)
    {
        for (size_t i = 0; i < fFreqPath.size(); i++) {
            setParamValue(fFreqPath[i], fKeyFun(pitch));
        }
        for (size_t i = 0; i < fGatePath.size(); i++) {
            setParamValue(fGatePath[i], FAUSTFLOAT(1));
        }
        for (size_t i = 0; i < fGainPath.size(); i++) {
            setParamValue(fGainPath[i], velocity);
        }
        
        fCurNote = pitch;
    }

    void keyOff(bool hard = false)
    {
        // No use of velocity for now...
        for (size_t i = 0; i < fGatePath.size(); i++) {
            setParamValue(fGatePath[i], FAUSTFLOAT(0));
        }
        
        if (hard) {
            // Immediately stop voice
            fCurNote = kFreeVoice;
        } else {
            // Release voice
            fCurNote = kReleaseVoice;
        }
    }

};

/**
 * A group of voices.
 */
struct dsp_voice_group {

    // GUI group for controlling voice parameters
    GroupUI fGroups;

    std::vector<dsp_voice*> fVoiceTable; // Individual voices
    ::dsp* fVoiceGroup;                  // Voices group to be used for GUI grouped control

    FAUSTFLOAT fPanic;  // Panic button value

    bool fVoiceControl; // Voice control mode
    bool fGroupControl; // Group control mode

    /*
        The convolutions of the voices. Each convolve element of a voice has its zone, and the
        architecture sees one zone per element, the zone of its group: prepared once, through the
        first voice, since the voices are clones of one class and a prepared block is read only;
        copied to the zone of every voice at the start of each block.
    */
    struct ConvolveGroup {
        Convolve fZone;                 // the zone published to the architecture
        std::vector<Convolve*> fVoices; // the zone of this element in each voice
    };
    std::vector<ConvolveGroup*> fConvolveGroups;
    std::map<Convolve*, Convolve*> fConvolveOfVoice;  // the zone of the first voice -> the zone of its group

    // The convolve zones of a DSP, in the order of its buildUserInterface
    struct ConvolveCollector : public GenericUI {
        std::vector<Convolve*> fZones;
        void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
        {
            fZones.push_back(zone);
        }
    };

    // Forwards the UI of one voice without its convolutions, which are published by their group
    struct NoConvolveUI : public DecoratorUI {
        NoConvolveUI(UI* ui):DecoratorUI(ui) {}
        virtual ~NoConvolveUI() { fUI = nullptr; }  // the decorated UI is not owned
        void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone) {}
        void declare(FAUSTFLOAT* zone, const char* key, const char* value)
        {
            // the metadata of a convolution goes with it
            if (std::string(key) != "clock_ratio") fUI->declare(zone, key, value);
        }
    };

    dsp_voice_group(uiCallback cb, void* arg, bool control, bool group)
        :fGroups(&fPanic, cb, arg),
        fVoiceGroup(0), fPanic(FAUSTFLOAT(0)),
        fVoiceControl(control), fGroupControl(group)
    {}

    virtual ~dsp_voice_group()
    {
        for (size_t i = 0; i < fVoiceTable.size(); i++) {
            delete fVoiceTable[i];
        }
        delete fVoiceGroup;
        for (size_t i = 0; i < fConvolveGroups.size(); i++) {
            delete fConvolveGroups[i];
        }
    }

    // Add a voice to the group
    void addVoice(dsp_voice* voice)
    {
        fVoiceTable.push_back(voice);
    }
        
    // Return the number of voices still sounding: playing, in their release or in legato.
    // Exact on the audio thread; an indication only when read from another thread.
    int getNumActiveVoices() const
    {
        int count = 0;
        for (size_t i = 0; i < fVoiceTable.size(); i++) {
            count += (fVoiceTable[i]->fCurNote != kFreeVoice);
        }
        return count;
    }

    // Clear all voices from the group
    void clearVoices()
    {
        fVoiceTable.clear();
    }

    // Initialize the voice group
    void init()
    {
        // Groups all uiItem for a given path
        fVoiceGroup = new proxy_dsp(fVoiceTable[0]);
        fVoiceGroup->buildUserInterface(&fGroups);
        for (size_t i = 0; i < fVoiceTable.size(); i++) {
            fVoiceTable[i]->buildUserInterface(&fGroups);
        }
        // Groups the convolutions, when several voices share them
        if (fVoiceTable.size() > 1) {
            std::vector<ConvolveCollector> zones(fVoiceTable.size());
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->buildUserInterface(&zones[i]);
            }
            for (size_t k = 0; k < zones[0].fZones.size(); k++) {
                ConvolveGroup* group = new ConvolveGroup();
                group->fZone = {0, 0, nullptr};
                for (size_t i = 0; i < fVoiceTable.size(); i++) {
                    group->fVoices.push_back(zones[i].fZones[k]);
                }
                fConvolveGroups.push_back(group);
                fConvolveOfVoice[zones[0].fZones[k]] = &group->fZone;
            }
        }
    }

    // Copies the zone of each group to its voices, once per block
    void updateConvolveZones()
    {
        for (size_t k = 0; k < fConvolveGroups.size(); k++) {
            const Convolve zone = fConvolveGroups[k]->fZone;
            for (Convolve* voice : fConvolveGroups[k]->fVoices) {
                *voice = zone;
            }
        }
    }

    // Prepares a response of a group through the first voice : false when the zone is not a group's
    bool prepareConvolveGroup(Convolve* zone, const double* coefficients, void* data)
    {
        for (size_t k = 0; k < fConvolveGroups.size(); k++) {
            if (zone == &fConvolveGroups[k]->fZone) {
                return fVoiceTable[0]->prepare(fConvolveGroups[k]->fVoices[0], coefficients, data);
            }
        }
        return false;
    }
    
    // Reset the user interface for each voice instance
    void instanceResetUserInterface()
    {
        for (size_t i = 0; i < fVoiceTable.size(); i++) {
            fVoiceTable[i]->instanceResetUserInterface();
        }
    }

    // Build the user interface for the voice group
    void buildUserInterface(UI* ui_interface)
    {
        if (fVoiceTable.size() > 1) {
            ui_interface->openTabBox("Polyphonic");

            // Grouped voices UI
            ui_interface->openVerticalBox("Voices");
            ui_interface->addButton("Panic", &fPanic);

            // First pass: publish active widgets through proxy zones. GroupUI
            // copies each host value from those zones to all real voices.
            PolyphonicUI controls(ui_interface, PolyphonicUI::Mode::kControls);
            fVoiceGroup->buildUserInterface(&controls);

            // Second pass: publish passive widgets through one real voice.
            // Its bargraph zones are updated by compute(); proxy zones are not.
            PolyphonicUI bargraphs(ui_interface, PolyphonicUI::Mode::kBargraphs, &fConvolveOfVoice);
            fVoiceTable[0]->buildUserInterface(&bargraphs);
            ui_interface->closeBox();

            // If not grouped, also add individual voices UI
#ifdef DAISY_NO_RTTI
            if (!fGroupControl || ui_interface->isSoundUI()) {
#else
            if (!fGroupControl || dynamic_cast<SoundUIInterface*>(ui_interface)) {
#endif
                for (size_t i = 0; i < fVoiceTable.size(); i++) {
                    char buffer[32];
                    snprintf(buffer, 32, ((fVoiceTable.size() < 8) ? "Voice%ld" : "V%ld"), long(i+1));
                    ui_interface->openHorizontalBox(buffer);
                    NoConvolveUI voice_ui(ui_interface);
                    fVoiceTable[i]->buildUserInterface(&voice_ui);
                    ui_interface->closeBox();
                }
            }

            ui_interface->closeBox();
        } else {
            fVoiceTable[0]->buildUserInterface(ui_interface);
        }
    }

};

/**
 * Base class for MIDI controllable polyphonic DSP.
 */
#ifdef EMCC
#include "faust/gui/JSONUI.h"
#include "faust/gui/MidiUI.h"
#endif

class dsp_poly : public decorator_dsp, public midi, public JSONControl {

    protected:
    
    #ifdef EMCC
        MapUI fMapUI;               // Map for UI control
        std::string fJSON;          // JSON representation of the UI
        midi_handler fMidiHandler;  // MIDI handler for the UI
        MidiUI fMIDIUI;             // MIDI UI for the DSP
    #endif
    
    public:
    
    #ifdef EMCC
        dsp_poly(::dsp* dsp):decorator_dsp(dsp), fMIDIUI(&fMidiHandler)
        {
            JSONUI jsonui(getNumInputs(), getNumOutputs());
            buildUserInterface(&jsonui);
            fJSON = jsonui.JSON(true);
            buildUserInterface(&fMapUI);
            buildUserInterface(&fMIDIUI);
        }
    #else
        dsp_poly(::dsp* dsp):decorator_dsp(dsp)
        {}
    #endif
    
        virtual ~dsp_poly() {}
    
        // Reimplemented for EMCC
    #ifdef EMCC
        virtual int getNumInputs() { return decorator_dsp::getNumInputs(); }
        virtual int getNumOutputs() { return decorator_dsp::getNumOutputs(); }
        virtual void buildUserInterface(UI* ui_interface) { decorator_dsp::buildUserInterface(ui_interface); }
        virtual int getSampleRate() { return decorator_dsp::getSampleRate(); }
        virtual void init(int sample_rate) { decorator_dsp::init(sample_rate); }
        virtual void instanceInit(int sample_rate) { decorator_dsp::instanceInit(sample_rate); }
        virtual void instanceConstants(int sample_rate) { decorator_dsp::instanceConstants(sample_rate); }
        virtual void instanceResetUserInterface() { decorator_dsp::instanceResetUserInterface(); }
        virtual void instanceClear() { decorator_dsp::instanceClear(); }
        virtual dsp_poly* clone() { return new dsp_poly(fDSP->clone()); }
        virtual void metadata(Meta* m) { decorator_dsp::metadata(m); }
    
        // Additional API
        std::string getJSON()
        {
            return fJSON;
        }
    
        virtual void setParamValue(const std::string& path, FAUSTFLOAT value)
        {
            fMapUI.setParamValue(path, value);
            GUI::updateAllGuis();
        }
        
        virtual FAUSTFLOAT getParamValue(const std::string& path) { return fMapUI.getParamValue(path); }

        virtual void computeJS(int count, uintptr_t inputs, uintptr_t outputs)
        {
            decorator_dsp::compute(count, reinterpret_cast<FAUSTFLOAT**>(inputs),reinterpret_cast<FAUSTFLOAT**>(outputs));
        }
    #endif
    
        // Polyphonic API
    
        // Terminate all active voices, gently or immediately (depending of 'hard' value)
        virtual void allNotesOff(bool hard = false) {}
    
        // Return the number of voices still sounding (see dsp_voice_group::getNumActiveVoices),
        // available to hosts that only hold a dsp_poly, like faustwasm IFaustPolyWebAudioDsp
        virtual int getNumActiveVoices() { return 0; }
    
        // MIDI API
        virtual MapUI* keyOn(int channel, int pitch, int velocity)
        {
            return midi::keyOn(channel, pitch, velocity);
        }
        virtual void keyOff(int channel, int pitch, int velocity)
        {
            midi::keyOff(channel, pitch, velocity);
        }
        virtual void keyPress(int channel, int pitch, int press)
        {
            midi::keyPress(channel, pitch, press);
        }
        virtual void chanPress(int channel, int press)
        {
            midi::chanPress(channel, press);
        }
        virtual void ctrlChange(int channel, int ctrl, int value)
        {
            midi::ctrlChange(channel, ctrl, value);
        }
        virtual void ctrlChange14bits(int channel, int ctrl, int value)
        {
            midi::ctrlChange14bits(channel, ctrl, value);
        }
        virtual void pitchWheel(int channel, int wheel)
        {
        #ifdef EMCC
            fMIDIUI.pitchWheel(0., channel, wheel);
            GUI::updateAllGuis();
        #else
            midi::pitchWheel(channel, wheel);
        #endif
        }
        virtual void progChange(int channel, int pgm)
        {
            midi::progChange(channel, pgm);
        }
     
};

/**
 * Polyphonic DSP: groups a set of DSP to be played together or triggered by MIDI.
 *
 * All voices are preallocated by cloning the single DSP voice given at creation time.
 * Dynamic voice allocation is done in 'getFreeVoice'
 */
class mydsp_poly : public dsp_voice_group, public dsp_poly {

    private:

        FAUSTFLOAT** fMixBuffer;        // Intermediate buffer for mixing voices
        FAUSTFLOAT** fOutBuffer;        // Intermediate buffer for output
        FAUSTFLOAT** fSliceInputs;      // Inputs of the current slice, for blocks longer than MIX_BUFFER_SIZE
        FAUSTFLOAT** fSliceOutputs;     // Outputs of the current slice
        midi_interface* fMidiHandler;   // The midi_interface the DSP is connected to
        int fDate;                      // Current date for managing voices
        FAUSTFLOAT fStopLevel;          // Stop level threshold
    
        // Fade out the audio in the buffer
        void fadeOut(int count, FAUSTFLOAT** outBuffer)
        {
			if (count <= 0)
				return;
			
            // FadeOut on half buffer
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                double factor = 1., step = 1./double(count);
                for (int frame = 0; frame < count; frame++) {
                    outBuffer[chan][frame] *= factor;
                    factor -= step;
                }
            }
        }
    
        // Fade in the audio in the buffer from 'offset' on (mirror of fadeOut)
        void fadeIn(int count, int offset, FAUSTFLOAT** outBuffer)
        {
            if (count <= 0)
                return;

            // FadeIn on second half buffer
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                double step = 1./double(count), factor = step;
                for (int frame = 0; frame < count; frame++) {
                    outBuffer[chan][offset + frame] *= factor;
                    factor += step;
                }
            }
        }

        FAUSTFLOAT mixCheckVoice(int count, FAUSTFLOAT** mixBuffer, FAUSTFLOAT** outBuffer)
        {
            FAUSTFLOAT sumSquares = 0;
            int numOutputs = getNumOutputs();
            
            for (int chan = 0; chan < numOutputs; chan++) {
                FAUSTFLOAT* mixChannel = mixBuffer[chan];
                FAUSTFLOAT* outChannel = outBuffer[chan];
                for (int frame = 0; frame < count; frame++) {
                    FAUSTFLOAT sample = mixChannel[frame];
                    sumSquares += sample * sample;
                    outChannel[frame] += sample;
                }
            }
            
            // Nothing computed: avoid a division by zero (NaN level would keep the voice alive forever)
            if (count <= 0 || numOutputs <= 0) {
                return FAUSTFLOAT(0);
            }
            
            // RMS is sqrt of mean of sum of squares across all samples in all channels
            FAUSTFLOAT meanSquare = sumSquares / (count * numOutputs);
            return std::sqrt(meanSquare);
        }
    
        // Mix the audio from the mix buffer to the output buffer
        void mixVoice(int count, FAUSTFLOAT** mixBuffer, FAUSTFLOAT** outBuffer)
        {
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                FAUSTFLOAT* mixChannel = mixBuffer[chan];
                FAUSTFLOAT* outChannel = outBuffer[chan];
                for (int frame = 0; frame < count; frame++) {
                    outChannel[frame] += mixChannel[frame];
                }
            }
        }
    
        // Copy the audio from one buffer to another
        void copy(int count, FAUSTFLOAT** mixBuffer, FAUSTFLOAT** outBuffer)
        {
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                memcpy(outBuffer[chan], mixBuffer[chan], count * sizeof(FAUSTFLOAT));
            }
        }

        // Clear the audio buffer
        void clear(int count, FAUSTFLOAT** outBuffer)
        {
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                memset(outBuffer[chan], 0, count * sizeof(FAUSTFLOAT));
            }
        }
    
        // Get the index of a voice currently playing a specific pitch on a specific channel:
        // the same pitch may be played on several channels at once
        int getPlayingVoice(int channel, int pitch)
        {
            int voice_playing = kNoVoice;
            int oldest_date_playing = INT_MAX;
            
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                if (fVoiceTable[i]->fChannel != channel) continue;
                int curNote = fVoiceTable[i]->fCurNote;
                int nextNote = fVoiceTable[i]->fNextNote;
                if ((curNote == pitch) || ((curNote == kLegatoVoice) && (nextNote == pitch))) {
                    // Keeps oldest playing voice
                    if (fVoiceTable[i]->fDate < oldest_date_playing) {
                        oldest_date_playing = fVoiceTable[i]->fDate;
                        voice_playing = int(i);
                    }
                }
            }
            
            return voice_playing;
        }
    
        // Allocate a voice with a given type
        int allocVoice(int voice, int type)
        {
            fVoiceTable[voice]->fDate = fDate++;
            fVoiceTable[voice]->fCurNote = type;
            return voice;
        }
    
        // Get a free voice for allocation, always returns a voice
        int getFreeVoice()
        {
            // Looks for the first available voice
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                if (fVoiceTable[i]->fCurNote == kFreeVoice) {
                    return allocVoice(int(i), kActiveVoice);
                }
            }

            // Otherwise steal one
            int voice_release = kNoVoice;
            int voice_playing = kNoVoice;
            int oldest_date_release = INT_MAX;
            int oldest_date_playing = INT_MAX;
        
            // Scan all voices
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                if (fVoiceTable[i]->fCurNote == kReleaseVoice) {
                    // Keeps oldest release voice
                    if (fVoiceTable[i]->fDate < oldest_date_release) {
                        oldest_date_release = fVoiceTable[i]->fDate;
                        voice_release = int(i);
                    }
                } else {
                    // Otherwise keeps oldest playing voice
                    if (fVoiceTable[i]->fDate < oldest_date_playing) {
                        oldest_date_playing = fVoiceTable[i]->fDate;
                        voice_playing = int(i);
                    }
                }
            }
        
            
            // Then decide which one to steal
            if (oldest_date_release != INT_MAX) {
            #ifdef POLY_DSP_DEBUG
                fprintf(stderr, "Steal release voice : voice_date = %d cur_date = %d voice = %d \n",
                        fVoiceTable[voice_release]->fDate,
                        fDate,
                        voice_release);
            #endif
                return allocVoice(voice_release, kLegatoVoice);
            } else if (oldest_date_playing != INT_MAX) {
            #ifdef POLY_DSP_DEBUG
                fprintf(stderr, "Steal playing voice : voice_date = %d cur_date = %d voice = %d \n",
                        fVoiceTable[voice_playing]->fDate,
                        fDate,
                        voice_playing);
            #endif
                return allocVoice(voice_playing, kLegatoVoice);
            } else {
                assert(false);
                return kNoVoice;
            }
        }

        // Callback for panic button
        static void panic(FAUSTFLOAT val, void* arg)
        {
            if (val == FAUSTFLOAT(1)) {
                static_cast<mydsp_poly*>(arg)->allNotesOff(true);
            }
        }

        // Check if the DSP is polyphonic
        bool checkPolyphony()
        {
            if (fVoiceTable.size() > 0) {
                return true;
            } else {
                fprintf(stderr, "DSP is not polyphonic...\n");
                return false;
            }
        }

    public:
    
        /**
         * Constructor.
         *
         * @param dsp - the dsp to be used for one voice. Beware: mydsp_poly will use and finally delete the pointer.
         * @param nvoices - number of polyphony voices, should be at least 1
         * @param control - whether voices will be dynamically allocated and controlled (typically by a MIDI controler).
         *                If false all voices are always running.
         * @param group - if true, voices are not individually accessible, a global "Voices" tab will automatically dispatch
         *                a given control on all voices, assuming GUI::updateAllGuis() is called.
         *                If false, all voices can be individually controlled.
         * @param stoplevel - level under which a released voice is freed, as a linear amplitude (10^(dB/20)).
         *                    It is compared to the RMS level of the voice, measured on each computed block
         *                    over all its output channels. Defaults to VOICE_STOP_LEVEL (-90 dB).
         *                    Accepted range is ]0, 0.01], that is up to -40 dB included: any other value
         *                    is rejected with a message, and the default is used.
         */
        mydsp_poly(::dsp* dsp,
                   int nvoices,
                   bool control = false,
                   bool group = true,
                   FAUSTFLOAT stoplevel = VOICE_STOP_LEVEL)
        : dsp_voice_group(panic, this, control, group), dsp_poly(dsp) // dsp parameter is deallocated by ~dsp_poly
        {
            fDate = 0;
            fMidiHandler = nullptr;

            // Verify and set stop level.  A -40dB bound should cover all practical cases
            if (!std::isfinite(stoplevel) || stoplevel <= FAUSTFLOAT(0) || stoplevel > FAUSTFLOAT(0.01)) {
                fprintf(stderr, "Invalid stop level %g, using default\n", double(stoplevel));
                fStopLevel = VOICE_STOP_LEVEL;
            } else {
                fStopLevel = stoplevel;
            }

            // Create voices
            assert(nvoices > 0);
            for (int i = 0; i < nvoices; i++) {
                addVoice(new dsp_voice(dsp->clone()));
            }

            // Init audio output buffers
            fMixBuffer = new FAUSTFLOAT*[getNumOutputs()];
            fOutBuffer = new FAUSTFLOAT*[getNumOutputs()];
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                fMixBuffer[chan] = new FAUSTFLOAT[MIX_BUFFER_SIZE];
                fOutBuffer[chan] = new FAUSTFLOAT[MIX_BUFFER_SIZE];
            }
            fSliceInputs = new FAUSTFLOAT*[getNumInputs()];
            fSliceOutputs = new FAUSTFLOAT*[getNumOutputs()];

            dsp_voice_group::init();
        }

        virtual ~mydsp_poly()
        {
            // Remove from fMidiHandler
            if (fMidiHandler) fMidiHandler->removeMidiIn(this);
            for (int chan = 0; chan < getNumOutputs(); chan++) {
                delete[] fMixBuffer[chan];
                delete[] fOutBuffer[chan];
            }
            delete[] fMixBuffer;
            delete[] fOutBuffer;
            delete[] fSliceInputs;
            delete[] fSliceOutputs;
        }

        // DSP API
        void buildUserInterface(UI* ui_interface)
        {
            // MidiUI ui_interface contains the midi_handler connected to the MIDI driver
            #ifdef DAISY_NO_RTTI
            if (ui_interface->isMidiInterface()) {
                fMidiHandler = reinterpret_cast<midi_interface*>(ui_interface);
                fMidiHandler->addMidiIn(this);
            }
            #else
            if (dynamic_cast<midi_interface*>(ui_interface)) {
                fMidiHandler = dynamic_cast<midi_interface*>(ui_interface);
                fMidiHandler->addMidiIn(this);
            }
            #endif
            dsp_voice_group::buildUserInterface(ui_interface);
        }

        void init(int sample_rate)
        {
            decorator_dsp::init(sample_rate);
            fVoiceGroup->init(sample_rate);
            fPanic = FAUSTFLOAT(0);
            
            // Init voices
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->init(sample_rate);
            }
        }
    
        void instanceInit(int samplingFreq)
        {
            instanceConstants(samplingFreq);
            instanceResetUserInterface();
            instanceClear();
        }

        void instanceConstants(int sample_rate)
        {
            decorator_dsp::instanceConstants(sample_rate);
            fVoiceGroup->instanceConstants(sample_rate);
            
            // Init voices
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->instanceConstants(sample_rate);
            }
        }

        void instanceResetUserInterface()
        {
            decorator_dsp::instanceResetUserInterface();
            fVoiceGroup->instanceResetUserInterface();
            fPanic = FAUSTFLOAT(0);
            
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->instanceResetUserInterface();
            }
        }

        void instanceClear()
        {
            decorator_dsp::instanceClear();
            fVoiceGroup->instanceClear();
            
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->instanceClear();
            }
        }

        virtual mydsp_poly* clone()
        {
            return new mydsp_poly(fDSP->clone(), int(fVoiceTable.size()), fVoiceControl, fGroupControl, fStopLevel);
        }

        // A zone of a group, then a zone of one voice, then a zone of the DSP the voices are cloned from
        bool prepare(Convolve* zone, const double* coefficients, void* data)
        {
            if (prepareConvolveGroup(zone, coefficients, data)) {
                return true;
            }
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                if (fVoiceTable[i]->prepare(zone, coefficients, data)) {
                    return true;
                }
            }
            return decorator_dsp::prepare(zone, coefficients, data);
        }

        /*
            Blocks longer than the mixing buffers are computed in slices of at most MIX_BUFFER_SIZE
            frames. A legato transition then crossfades over the first slice, not over the whole block.
            An empty block changes nothing: computed, it would measure a level of 0 for every voice,
            free the voices in release, and start a legato note without its crossfade.
        */
        void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            if (count <= 0) {
                return;
            }
            updateConvolveZones();
            if (count <= MIX_BUFFER_SIZE) {
                computeBlock(count, inputs, outputs);
                return;
            }
            for (int offset = 0; offset < count; offset += MIX_BUFFER_SIZE) {
                for (int chan = 0; chan < getNumInputs(); chan++) {
                    fSliceInputs[chan] = inputs[chan] + offset;
                }
                for (int chan = 0; chan < getNumOutputs(); chan++) {
                    fSliceOutputs[chan] = outputs[chan] + offset;
                }
                computeBlock((std::min)(MIX_BUFFER_SIZE, count - offset), fSliceInputs, fSliceOutputs);
            }
        }

        void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            compute(count, inputs, outputs);
        }

    private:

        // A block of at most MIX_BUFFER_SIZE frames
        void computeBlock(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            // First clear the intermediate fOutBuffer
            clear(count, fOutBuffer);

            if (fVoiceControl) {
                // Mix all playing voices
                for (size_t i = 0; i < fVoiceTable.size(); i++) {
                    dsp_voice* voice = fVoiceTable[i];
                    if (voice->fCurNote == kLegatoVoice) {
                        // Play from current note and next note
                        voice->computeLegato(count, inputs, fMixBuffer);
                        // FadeOut on first half buffer, FadeIn on second half buffer
                        fadeOut(count/2, fMixBuffer);
                        fadeIn(count/2, count/2, fMixBuffer);
                        // Mix it in result
                        voice->fLevel = mixCheckVoice(count, fMixBuffer, fOutBuffer);
                    } else if (voice->fCurNote != kFreeVoice) {
                        // Compute current note
                        voice->compute(count, inputs, fMixBuffer);
                        // Mix it in result
                        voice->fLevel = mixCheckVoice(count, fMixBuffer, fOutBuffer);
                        if ((voice->fCurNote == kReleaseVoice) && (voice->fLevel < fStopLevel)) {
                            voice->fCurNote = kFreeVoice;
                        }
                    }
                }
            } else {
                // Mix all voices
                for (size_t i = 0; i < fVoiceTable.size(); i++) {
                    fVoiceTable[i]->compute(count, inputs, fMixBuffer);
                    mixVoice(count, fMixBuffer, fOutBuffer);
                }
            }
            
            // Finally copy intermediate buffer to outputs
            copy(count, fOutBuffer, outputs);
        }

    public:
    
        // Terminate all active voices, gently or immediately (depending of 'hard' value)
        virtual void allNotesOff(bool hard = false)
        {
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                fVoiceTable[i]->keyOff(hard);
            }
        }
    
        // Terminate the active voices started on 'channel' in [0..15]
        void channelNotesOff(int channel, bool hard = false)
        {
            for (size_t i = 0; i < fVoiceTable.size(); i++) {
                if ((fVoiceTable[i]->fChannel == channel) && (fVoiceTable[i]->fCurNote != kFreeVoice)) {
                    fVoiceTable[i]->keyOff(hard);
                }
            }
        }

        // Both base classes declare it: the dsp_poly interface gets the dsp_voice_group count
        virtual int getNumActiveVoices()
        {
            return dsp_voice_group::getNumActiveVoices();
        }
 
        // Additional polyphonic API
        MapUI* newVoice()
        {
            return fVoiceTable[getFreeVoice()];
        }

        void deleteVoice(MapUI* voice)
        {
            auto it = find(fVoiceTable.begin(), fVoiceTable.end(), static_cast<dsp_voice*>(voice));
            if (it != fVoiceTable.end()) {
                dsp_voice* voice = *it;
                voice->keyOff();
                voice->reset();
            } else {
            #ifdef POLY_DSP_DEBUG
                fprintf(stderr, "Voice not found\n");
            #endif
            }
        }

        // MIDI API
        MapUI* keyOn(int channel, int pitch, int velocity)
        {
            if (checkPolyphony()) {
                int voice = getFreeVoice();
                fVoiceTable[voice]->fChannel = channel;
                fVoiceTable[voice]->keyOn(pitch, velocity, fVoiceTable[voice]->fCurNote == kLegatoVoice);
                return fVoiceTable[voice];
            } else {
                return 0;
            }
        }

        void keyOff(int channel, int pitch, int velocity = 127)
        {
            if (checkPolyphony()) {
                int voice = getPlayingVoice(channel, pitch);
                if (voice != kNoVoice) {
                    fVoiceTable[voice]->keyOff();
                } else {
                #ifdef POLY_DSP_DEBUG
                    fprintf(stderr, "Playing pitch = %d not found\n", pitch);
                #endif
                }
            }
        }

        void ctrlChange(int channel, int ctrl, int value)
        {
            // Channel mode messages only concern the voices started on their channel
            if (ctrl == ALL_NOTES_OFF) {
                // Release the voices
                channelNotesOff(channel, false);
            } else if (ctrl == ALL_SOUND_OFF) {
                // Mute the voices immediately, whatever their release time
                channelNotesOff(channel, true);
            }
        }

};

/**
 * Polyphonic DSP with an integrated effect.
 */
class dsp_poly_effect : public dsp_poly {
    
    private:
    
        // fPolyDSP will respond to MIDI messages.
        dsp_poly* fPolyDSP;
        
    public:
        
        dsp_poly_effect(dsp_poly* voice, ::dsp* combined)
        :dsp_poly(combined), fPolyDSP(voice)
        {}
        
        virtual ~dsp_poly_effect()
        {
            // dsp_poly_effect is also a decorator_dsp, which will free fPolyDSP
        }
    
        // Polyphonic API
        void allNotesOff(bool hard = false)
        {
            fPolyDSP->allNotesOff(hard);
        }
    
        // The voices are in fPolyDSP: without this, the dsp_poly default would always return 0
        int getNumActiveVoices()
        {
            return fPolyDSP->getNumActiveVoices();
        }
    
        // MIDI API
        MapUI* keyOn(int channel, int pitch, int velocity)
        {
            return fPolyDSP->keyOn(channel, pitch, velocity);
        }
        void keyOff(int channel, int pitch, int velocity)
        {
            fPolyDSP->keyOff(channel, pitch, velocity);
        }
        void keyPress(int channel, int pitch, int press)
        {
            fPolyDSP->keyPress(channel, pitch, press);
        }
        void chanPress(int channel, int press)
        {
            fPolyDSP->chanPress(channel, press);
        }
        void ctrlChange(int channel, int ctrl, int value)
        {
            fPolyDSP->ctrlChange(channel, ctrl, value);
        }
        void ctrlChange14bits(int channel, int ctrl, int value)
        {
            fPolyDSP->ctrlChange14bits(channel, ctrl, value);
        }
        void pitchWheel(int channel, int wheel)
        {
            fPolyDSP->pitchWheel(channel, wheel);
        }
        void progChange(int channel, int pgm)
        {
            fPolyDSP->progChange(channel, pgm);
        }
      
};

/**
 * Polyphonic DSP factory class. Helper code to support polyphonic DSP source with an integrated effect.
 */
struct dsp_poly_factory : public dsp_factory {
    
    dsp_factory* fProcessFactory;
    dsp_factory* fEffectFactory;
    
    ::dsp* adaptDSP(::dsp* dsp, bool is_double)
    {
        return (is_double) ? new dsp_sample_adapter<double, float>(dsp) : dsp;
    }

    dsp_poly_factory(dsp_factory* process_factory = nullptr,
                     dsp_factory* effect_factory = nullptr):
    fProcessFactory(process_factory)
    ,fEffectFactory(effect_factory)
    {}

    virtual ~dsp_poly_factory()
    {}

    std::string getName() { return fProcessFactory->getName(); }
    std::string getSHAKey() { return fProcessFactory->getSHAKey(); }
    std::string getDSPCode() { return fProcessFactory->getDSPCode(); }
    std::string getCompileOptions() { return fProcessFactory->getCompileOptions(); }
    std::vector<std::string> getLibraryList() { return fProcessFactory->getLibraryList(); }
    std::vector<std::string> getIncludePathnames() { return fProcessFactory->getIncludePathnames(); }
    std::vector<std::string> getWarningMessages() { return fProcessFactory->getWarningMessages(); }
    std::string getJSON() { return fProcessFactory->getJSON(); }
   
    std::string getEffectCode(const std::string& dsp_content)
    {
        // 'adaptor' connects the process outputs to the effect inputs: split (<:) when the effect has
        // at least as many inputs, merge (:>) otherwise, so one count must be a multiple of the other
        std::stringstream effect_code;
        effect_code << "bus(n) = par(i,n,_); adapt(1,n,m) = bus(n) <: bus(m); adapt(0,n,m) = bus(n) :> bus(m);";
        effect_code << "adaptor(F,G) = adapt(outputs(F) <= inputs(G), outputs(F), inputs(G)); dsp_code = environment{ " << dsp_content << " };";
        effect_code << "process = adaptor(dsp_code.process, dsp_code.effect) : dsp_code.effect;";
        return effect_code.str();
    }

    virtual void setMemoryManager(dsp_memory_manager* manager)
    {
        fProcessFactory->setMemoryManager(manager);
        if (fEffectFactory) {
            fEffectFactory->setMemoryManager(manager);
        }
    }
    virtual dsp_memory_manager* getMemoryManager() { return fProcessFactory->getMemoryManager(); }

    /* Create a new polyphonic DSP instance with global effect, to be deleted with C++ 'delete'
     *
     * @param nvoices - number of polyphony voices, should be at least 1.
     * If -1 is used, the voice number found in the 'declare options "[nvoices:N]";' section will be used.
     * @param control - whether voices will be dynamically allocated and controlled (typically by a MIDI controler).
     *                If false all voices are always running.
     * @param group - if true, voices are not individually accessible, a global "Voices" tab will automatically dispatch
     *                a given control on all voices, assuming GUI::updateAllGuis() is called.
     *                If false, all voices can be individually controlled.
     * @param is_double - if true, internally allocated DSPs will be adapted to receive 'double' samples.
     * @param stoplevel - level under which a released voice is freed, as a linear amplitude (10^(dB/20)),
     *                    see the mydsp_poly constructor. Defaults to VOICE_STOP_LEVEL (-90 dB).
     */
    dsp_poly* createPolyDSPInstance(int nvoices, bool control, bool group, bool is_double = false, FAUSTFLOAT stoplevel = VOICE_STOP_LEVEL)
    {
        if (nvoices == -1) {
            // Get 'nvoices' from the metadata declaration
            ::dsp* dsp = fProcessFactory->createDSPInstance();
            bool midi_sync = false;
            bool midi = false;
            MidiMeta::analyse(dsp, midi, midi_sync, nvoices);
            delete dsp;
        }
        dsp_poly* dsp_poly = new mydsp_poly(adaptDSP(fProcessFactory->createDSPInstance(), is_double), nvoices, control, group, stoplevel);
        if (fEffectFactory) {
            // the 'dsp_poly' object has to be controlled with MIDI, so kept separated from new dsp_sequencer(...) object
            return new dsp_poly_effect(dsp_poly, new dsp_sequencer(dsp_poly, adaptDSP(fEffectFactory->createDSPInstance(), is_double)));
        } else {
            return new dsp_poly_effect(dsp_poly, dsp_poly);
        }
    }

    /* Create a new DSP instance, to be deleted with C++ 'delete' */
    ::dsp* createDSPInstance()
    {
        return fProcessFactory->createDSPInstance();
    }

};

#endif // __poly_dsp__
/************************** END poly-dsp.h **************************/
