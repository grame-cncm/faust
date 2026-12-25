/************************** BEGIN ConvolveUI.h **************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU Lesser General Public License as published by
 the Free Software Foundation; either version 2.1 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU Lesser General Public License for more details.

 You should have received a copy of the GNU Lesser General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

 EXCEPTION : As a special exception, you may create a larger work
 that contains this FAUST architecture section and distribute
 that work under terms of your choice, so long as this FAUST
 architecture section is not modified.
 ************************************************************************/

#ifndef __ConvolveUI_H__
#define __ConvolveUI_H__

/*
 The responses of the convolve("label", N, M) elements of a DSP, read from files.

 For each element, the files are the list of the 'url' metadata of its label ({'a.wav';'b.wav'}), or
 the label itself : K files give K responses. ConvolveUI reads them with the soundfile reader of the
 configuration (the one SoundUI uses), on an instance of its own that never resamples, then, at the
 rate f of the element, the rate of the host multiplied by its "clock_ratio" metadata, when it is in an
 upsampling or a downsampling :

 - resamples each response from the rate of its file, by a windowed sinc ;
 - multiplies it by f_file / f : a sampled response approaches h(t) dt, so that the gain of the
   convolution does not depend on the rate ;
 - brings it to M coefficients, a short fade ending a longer response and zeros completing a shorter
   one, and to N channels, the channel c of the element reading the channel c % C of a file of C ;
 - writes it by dsp::prepare into one of K blocks of the bytes given by addConvolve, 64-aligned ;
 - installs the blocks in the zone, then frees the blocks it replaces.

 load is called with the host's rate, out of real time, before the driver starts or at an init after a
 change of rate. addMenu publishes the menu of an element, a numerical entry of style 'menu' under the
 label of the element, with its other metadata (tooltip, midi...) ; updateChoices writes the numbers
 chosen to the zones. convolve_dsp, below, does both around a DSP, and ConvolveMenuUI puts each menu at
 the place of its element in the user interface.
*/

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef __linux__
#include <limits.h>
#include <unistd.h>
#endif

#include "faust/dsp/dsp.h"
#include "faust/gui/DecoratorUI.h"
#include "faust/gui/UI.h"
#include "faust/gui/PathBuilder.h"
#include "faust/gui/SoundUI.h"
#include "faust/midi/midi.h"

/**
 * A response resampled from the rate 'from' to the rate 'to' : y(n) = sum_k x(k) g(n from/to - k), with
 * g a sinc of cutoff min(1, to/from) (relative to the Nyquist frequency of 'from') under a Kaiser window
 * of 32 zero crossings on each side. The gain is 1 in the passband.
 */
static std::vector<double> convolveResample(const std::vector<double>& x, double from, double to)
{
    if (from == to || x.empty()) {
        return x;
    }
    const double ratio  = to / from;
    const double fc     = std::min(1.0, ratio) * 0.97;  // a margin below the lower Nyquist frequency
    const int    zeros  = 32;
    const double half   = zeros / fc;                   // the half width of the window, in input samples
    const double beta   = 8.6;
    auto         bessel = [](double v) {                // I0, by its series
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 64; k++) {
            term *= (v / (2.0 * k)) * (v / (2.0 * k));
            sum += term;
            if (term < 1e-17 * sum) break;
        }
        return sum;
    };
    const double i0beta = bessel(beta);
    const long   ny     = long(std::ceil(double(x.size()) * ratio));
    std::vector<double> y(ny, 0.0);
    for (long n = 0; n < ny; n++) {
        const double t  = double(n) / ratio;  // the instant of n, in input samples
        const long   k0 = std::max(0L, long(std::ceil(t - half)));
        const long   k1 = std::min(long(x.size()) - 1, long(std::floor(t + half)));
        double       s  = 0.0;
        for (long k = k0; k <= k1; k++) {
            const double u   = t - double(k);
            const double arg = fc * u;
            const double sc  = (arg == 0.0) ? 1.0 : std::sin(M_PI * arg) / (M_PI * arg);
            const double r   = u / half;
            const double w   = (std::fabs(r) >= 1.0) ? 0.0 : bessel(beta * std::sqrt(1.0 - r * r)) / i0beta;
            s += x[k] * fc * sc * w;
        }
        y[n] = s;
    }
    return y;
}

class ConvolveUI : public GenericUI, public PathBuilder {

    public:

        struct Element {
            std::string fPath;                // the path of the element
            std::string fLabel;               // its label
            std::vector<std::string> fFiles;  // its K files
            int fChannels;                    // N
            int fLength;                      // M
            size_t fBytes;                    // the bytes of one prepared response
            Convolve* fZone;                  // its zone
            void* fData;                      // the K blocks installed in the zone
            FAUSTFLOAT fChoice;               // the number chosen in the menu
            double fRatio;                    // its rate, as a factor of the rate of the host
            std::vector<std::pair<std::string, std::string>> fMetadata;  // that of its label, for its menu
        };

    private:

        Soundfile::Directories fDirectories;
        decltype(gReader) fReader;  // the reader of the configuration, never resampling
        std::vector<Element> fElements;
        std::map<const void*, double> fRatios;  // zone -> the clock_ratio declared
        std::map<const void*, std::vector<std::pair<std::string, std::string>>> fMetadata;  // zone -> the rest
        int fSampleRate;

        static void* allocateBlocks(size_t bytes)
        {
            void* p = nullptr;
            if (bytes == 0 || posix_memalign(&p, 64, bytes) != 0) {
                return nullptr;
            }
            return p;
        }

        // The N x M coefficients of one response from the file 'path' (an empty path : silence)
        bool readResponse(const std::string& path, const Element& e, double sample_rate, std::vector<double>& h)
        {
            h.assign(size_t(e.fChannels) * size_t(e.fLength), 0.0);
            if (path == "__empty_sound__") {
                return false;
            }
            std::vector<std::string> one(1, path);
            Soundfile* sf = fReader.createSoundfile(one, true);
            if (!sf) {
                return false;
            }
            const int file_channels = std::max(1, sf->fChannels);
            const int length = sf->fLength[0];
            const int file_sr = sf->fSR[0];
            const double scale = double(file_sr) / sample_rate;
            // a fade of 1 ms ends a response longer than M
            const int fade = std::max(1, std::min(e.fLength, int(sample_rate / 1000)));
            double** buffers = static_cast<double**>(sf->fBuffers);
            for (int c = 0; c < e.fChannels; c++) {
                const double* src = buffers[c % file_channels] + sf->fOffset[0];
                std::vector<double> x(src, src + length);
                std::vector<double> r = convolveResample(x, file_sr, sample_rate);
                const bool longer = long(r.size()) > long(e.fLength);
                for (long k = 0; k < std::min<long>(long(r.size()), e.fLength); k++) {
                    double g = scale;
                    if (longer && k >= e.fLength - fade) {
                        g *= 0.5 * (1.0 + std::cos(M_PI * double(k - (e.fLength - fade) + 1) / double(fade)));
                    }
                    h[size_t(c) * size_t(e.fLength) + size_t(k)] = r[k] * g;
                }
            }
            delete sf;
            return true;
        }

    public:

        ConvolveUI(const Soundfile::Directories& directories):fDirectories(directories), fSampleRate(-1)
        {
            fReader.setSampleRate(-1);
        }

        ConvolveUI(const std::string& directory = ""):ConvolveUI(Soundfile::Directories(1, directory)) {}

        virtual ~ConvolveUI()
        {
            for (Element& e : fElements) {
                free(e.fData);
            }
        }

        // -- widget's layouts
        void openTabBox(const char* label) { pushLabel(label); }
        void openHorizontalBox(const char* label) { pushLabel(label); }
        void openVerticalBox(const char* label) { pushLabel(label); }
        void closeBox() { popLabel(); }

        // -- metadata
        void declare(FAUSTFLOAT* zone, const char* key, const char* value)
        {
            if (zone && std::string(key) == "clock_ratio") {
                std::istringstream text(value);
                text.imbue(std::locale::classic());  // the decimal point, whatever the language of the host
                double ratio = 0;
                if (text >> ratio && ratio > 0) {
                    fRatios[zone] = ratio;
                }
            } else if (zone && std::string(key) != "style") {
                fMetadata[zone].push_back(std::make_pair(std::string(key), std::string(value)));
            }
        }

        // -- convolutions
        void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
        {
            Element e;
            e.fPath = buildPath(label);
            e.fLabel = label;
            const char* p = url;
            if (!parseMenuList2(p, e.fFiles, true)) {
                e.fFiles.assign(1, url);
            }
            e.fChannels = channels;
            e.fLength = length;
            e.fBytes = bytes;
            e.fZone = zone;
            e.fData = nullptr;
            e.fChoice = FAUSTFLOAT(0);
            const auto r = fRatios.find(zone);
            e.fRatio = (r != fRatios.end()) ? r->second : 1.0;
            const auto m = fMetadata.find(zone);
            if (m != fMetadata.end()) e.fMetadata = m->second;
            fElements.push_back(e);
        }

        /**
         * Reads, resamples and prepares the responses of every element for the rate of the host, and
         * installs them. Out of real time, the driver stopped. A missing file gives a silent response.
         *
         * @return false when a block cannot be allocated or prepared
         */
        bool load(::dsp* d, int sample_rate)
        {
            bool ok = true;
            for (Element& e : fElements) {
                const int K = int(e.fFiles.size());
                std::vector<std::string> paths = fReader.checkFiles(fDirectories, e.fFiles);
                void* data = allocateBlocks(e.fBytes * size_t(K));
                if (!data) {
                    std::cerr << "ConvolveUI : no memory for " << e.fPath << std::endl;
                    ok = false;
                    continue;
                }
                std::vector<double> h;
                for (int q = 0; q < K; q++) {
                    if (!readResponse(paths[q], e, sample_rate * e.fRatio, h)) {
                        std::cerr << "ConvolveUI : " << e.fFiles[q] << " cannot be read, its response is silent" << std::endl;
                    }
                    if (!d->prepare(e.fZone, h.data(), static_cast<char*>(data) + e.fBytes * size_t(q))) {
                        std::cerr << "ConvolveUI : the DSP does not prepare " << e.fPath << std::endl;
                        ok = false;
                    }
                }
                void* old = e.fData;
                e.fZone->fData = data;
                e.fZone->fCount = K;
                e.fZone->fCurrent = std::max(0, std::min(int(e.fChoice), K - 1));
                e.fData = data;
                free(old);
            }
            fSampleRate = sample_rate;
            return ok;
        }

        int getSampleRate() const { return fSampleRate; }

        const std::vector<Element>& getElements() const { return fElements; }

        // The duration a response covers at the rate of its element : M / (f_host ratio)
        double getDuration(size_t element) const
        {
            return (fSampleRate > 0) ? double(fElements[element].fLength) / (double(fSampleRate) * fElements[element].fRatio) : 0.0;
        }

        // The element of a zone, nullptr when the zone is not one of them
        Element* findElement(const void* zone)
        {
            for (Element& e : fElements) {
                if (e.fZone == zone) return &e;
            }
            return nullptr;
        }

        // The menu of an element : its zone holds the number of the response, written by updateChoices
        void addMenu(Element& e, UI* ui)
        {
            std::stringstream menu;
            menu << "menu{";
            for (size_t q = 0; q < e.fFiles.size(); q++) {
                std::string name = e.fFiles[q];
                const size_t slash = name.find_last_of("/\\");
                if (slash != std::string::npos) name = name.substr(slash + 1);
                menu << (q ? ";" : "") << "'" << name << "':" << q;
            }
            menu << "}";
            for (const auto& m : e.fMetadata) {
                ui->declare(&e.fChoice, m.first.c_str(), m.second.c_str());
            }
            ui->declare(&e.fChoice, "style", menu.str().c_str());
            ui->addNumEntry(e.fLabel.c_str(), &e.fChoice, FAUSTFLOAT(0), FAUSTFLOAT(0),
                            FAUSTFLOAT(std::max<size_t>(1, e.fFiles.size()) - 1), FAUSTFLOAT(1));
        }

        void buildMenus(UI* ui)
        {
            for (Element& e : fElements) {
                addMenu(e, ui);
            }
        }

        /**
         * Where an application looks for the files, after the current directory : beside its binary, and
         * in the resources of its bundle on macOS.
         */
        static Soundfile::Directories getApplicationDirectories()
        {
            Soundfile::Directories directories;
        #ifdef __linux__
            char path[PATH_MAX];
            const ssize_t n = readlink("/proc/self/exe", path, sizeof(path));
            if (n > 0 && size_t(n) < sizeof(path)) {
                const std::string binary(path, size_t(n));
                directories.push_back(binary.substr(0, binary.find_last_of('/')));
            }
        #else
            directories.push_back(SoundUI::getBinaryPath() + "/Contents/Resources");
            directories.push_back(SoundUI::getBinaryPath());
        #endif
            return directories;
        }

        // The numbers chosen in the menus, written to the zones : read by the DSP at its next block
        void updateChoices()
        {
            for (Element& e : fElements) {
                e.fZone->fCurrent = int(e.fChoice);
            }
        }

        // The number of an element, as the host or a test writes it
        void setChoice(size_t element, int number) { fElements[element].fChoice = FAUSTFLOAT(number); }
};

/**
 * Passes the user interface of a DSP to another UI, with the menu of its responses at the place of each
 * convolve element. The other UI receives no convolve element.
 */
class ConvolveMenuUI : public DecoratorUI {

    private:

        ConvolveUI* fConvolveUI;

    public:

        ConvolveMenuUI(UI* ui, ConvolveUI* convolve_ui):DecoratorUI(ui), fConvolveUI(convolve_ui) {}
        virtual ~ConvolveMenuUI() { fUI = nullptr; }  // the other UI belongs to the caller

        virtual void declare(FAUSTFLOAT* zone, const char* key, const char* value)
        {
            // the metadata of an element are given by addMenu to the zone of its menu
            if (!zone || !fConvolveUI->findElement(zone)) {
                fUI->declare(zone, key, value);
            }
        }

        virtual void addConvolve(const char* label, const char* url, int channels, int length, size_t bytes, Convolve* zone)
        {
            ConvolveUI::Element* e = fConvolveUI->findElement(zone);
            if (e) {
                fConvolveUI->addMenu(*e, fUI);
            }
        }
};

/**
 * A DSP whose convolve elements read their responses from files : they are prepared at each init for
 * the rate given, the user interface has the menu of the responses in the place of each element, and the
 * numbers chosen are written to the zones before each block.
 */
class convolve_dsp : public decorator_dsp {

    private:

        Soundfile::Directories fDirectories;
        ConvolveUI* fConvolveUI;

    public:

        convolve_dsp(::dsp* d, const Soundfile::Directories& directories)
        :decorator_dsp(d), fDirectories(directories), fConvolveUI(new ConvolveUI(directories))
        {
            d->buildUserInterface(fConvolveUI);
        }

        convolve_dsp(::dsp* d, const std::string& directory = "")
        :convolve_dsp(d, Soundfile::Directories(1, directory)) {}

        virtual ~convolve_dsp() { delete fConvolveUI; }

        ConvolveUI* getConvolveUI() { return fConvolveUI; }

        virtual void init(int sample_rate)
        {
            decorator_dsp::init(sample_rate);
            fConvolveUI->load(fDSP, sample_rate);
        }

        virtual void instanceInit(int sample_rate)
        {
            decorator_dsp::instanceInit(sample_rate);
            if (sample_rate != fConvolveUI->getSampleRate()) {
                fConvolveUI->load(fDSP, sample_rate);
            }
        }

        virtual void buildUserInterface(UI* ui_interface)
        {
            // A polyphonic DSP recognizes the interface that brings the MIDI events and the one that
            // loads the soundfiles by their types : they must be given as they are
        #ifdef DAISY_NO_RTTI
            const bool midi = ui_interface->isMidiInterface(), sound = ui_interface->isSoundUI();
        #else
            const bool midi = dynamic_cast<midi_interface*>(ui_interface), sound = dynamic_cast<SoundUIInterface*>(ui_interface);
        #endif
            if (midi || sound) {
                fDSP->buildUserInterface(ui_interface);
                if (midi) fConvolveUI->buildMenus(ui_interface);  // a menu may have a MIDI controller
            } else {
                ConvolveMenuUI menus(ui_interface, fConvolveUI);
                fDSP->buildUserInterface(&menus);
            }
        }

        virtual void compute(int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            fConvolveUI->updateChoices();
            fDSP->compute(count, inputs, outputs);
        }

        virtual void compute(double date_usec, int count, FAUSTFLOAT** inputs, FAUSTFLOAT** outputs)
        {
            fConvolveUI->updateChoices();
            fDSP->compute(date_usec, count, inputs, outputs);
        }

        virtual convolve_dsp* clone() { return new convolve_dsp(fDSP->clone(), fDirectories); }
};

#endif
/**************************  END  ConvolveUI.h **************************/
