/************************************************************************
 FAUST Architecture File
 Copyright (C) 2026 GRAME, Centre National de Creation Musicale
 ---------------------------------------------------------------------
 This file is part of faustprobe, the offline probe of a Faust program.
 It is distributed under the same license as the Faust tools: see
 COPYING.txt at the root of the repository.
 ************************************************************************/

// What roughness and sharpness share: the frames they analyse, the sound
// pressure level a sample stands for, the critical-band rate. Nothing here
// knows a DSP. Port of the probe::psychoacoustics module of faust-rs's
// faustprobe, which gives the same values.
//
// Level: hearing depends on it and a render has none, 0 dBFS being as loud as
// the listener sets it. A signal whose RMS is 1 is taken to be 'spl' dB SPL
// (--describe-spl, default kDefaultSpl, which reads a sample as a pressure in
// pascals). loudness says where a render lies: at -20 dBFS it is heard at 74 dB.
//
// Frames: 200 ms, every 100 ms, Blackman window (Daniel & Weber 1997), whatever
// the sample rate: bins are 5 Hz apart at every rate, so that neither the
// resolution nor the result depends on it. A frame is therefore not a power of
// two, and its transform goes through fft() by Bluestein's chirp algorithm
// (L. Bluestein, A linear filtering approach to the computation of discrete
// Fourier transform, 1970). Bins from 20 Hz to 20 kHz are kept: what lies
// outside is not heard.

#ifndef __faustprobe_psychoacoustics__
#define __faustprobe_psychoacoustics__

#include <cstddef>
#include <utility>
#include <vector>

namespace psychoacoustics {

constexpr double kFrameSeconds = 0.2;   // length of a frame
constexpr double kDefaultSpl   = 94.0;  // the level of a signal whose RMS is 1, dB SPL: 1 Pa
// The equivalent noise bandwidth of the periodic Blackman window, bins: dividing a sum of
// |X|^2 by it gives a power.
constexpr double kNoiseBandwidth = 3046.0 / 1764.0;

// Samples of a frame at sr, at least one.
size_t frameSamples(double sr);

// Critical-band rate of hz, Bark (Zwicker & Terhardt, Analytical expressions for
// critical-band rate and critical bandwidth as a function of frequency, J. Acoust. Soc. Am.
// 68, 1980).
double bark(double hz);

// Abscissas, ascending, and their values.
typedef std::vector<std::pair<double, double>> Table;

// The table at x, linear between its points, its end values beyond them.
double interpolate(const Table& table, double x);

// The spectrum of one frame, scaled so that a sinusoid of L dB SPL on a bin has
// 10 log10(re^2 + im^2) = L there.
struct Spectrum {
    double binHz = 0.0;  // distance between bins: 5 when a frame is a whole number of samples
    size_t first = 0;    // the bin of re[0] and im[0]
    std::vector<double> re, im;
    // The frequency of element i, Hz.
    double hz(size_t i) const { return double(first + i) * binHz; }
};

// The frames of a signal at one sample rate.
class Analysis {
   private:
    size_t              fLength;  // samples of a frame
    size_t              fFirst;   // the bins kept, [fFirst, fEnd)
    size_t              fEnd;
    double              fBinHz;
    std::vector<double> fWindow;               // Blackman, times the scale of Spectrum
    std::vector<double> fChirpRe, fChirpIm;    // exp(-i pi n^2 / N)
    std::vector<double> fKernelRe, fKernelIm;  // the transform of the conjugate chirp

   public:
    // Frames at sr, a signal of RMS 1 being spl dB SPL.
    Analysis(double sr, double spl);
    // How many frames lie wholly within size samples, the first one at their start.
    size_t frames(size_t size) const;
    // The spectrum of frame k of a signal.
    Spectrum frame(const double* signal, size_t k) const;
};

// The inverse of fft(), without its 1/n: exchanging the real and imaginary parts
// conjugates the transform.
void inverseFft(std::vector<double>& re, std::vector<double>& im);

}  // namespace psychoacoustics

#endif
