/************************************************************************
 ************************************************************************
    FAUST compiler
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
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 ************************************************************************
 ************************************************************************/

#include <cmath>

#include "spectrumSchema.h"

using namespace std;

static const double kHalf    = 10;    // half the height of the blocks
static const double kWindow  = 16;    // width of a window
static const double kFFT     = 24;    // width of an FFT
static const double kOverlap = 24;    // length of the bundle of the overlapping frames
static const double kAdd     = 5;     // radius of the addition
static const double kPi      = 3.14159265358979323846;

schema* makeSpectrumSchema(unsigned int n, unsigned int m, unsigned int size, unsigned int overlap,
                           const string& name, const string& color, const string& link)
{
    return new spectrumSchema(n, m, size, overlap, name, color, link);
}

spectrumSchema::spectrumSchema(unsigned int n, unsigned int m, unsigned int size,
                               unsigned int overlap, const string& name, const string& color,
                               const string& link)
    : wideFrameSchema(n, m, size, name, color, link, kWindow + kFFT,
                      kFFT + kWindow + ((overlap > 1) ? kOverlap + 2 * kAdd : 0)),
      fOverlap(overlap)
{
}

void spectrumSchema::drawWindow(device& dev, double u, double v) const
{
    const double h = kHalf;
    shape(dev, {{u, v - h}, {u + kWindow, v - h}, {u + kWindow, v + h}, {u, v + h}}, "#FFFFFF");
    // a bell, upright whatever the orientation
    const int    steps = 12;
    const point  o     = at(u + kWindow / 2, v);
    const double w     = kWindow - 4;
    point        p(o.x - w / 2, o.y + 6);
    for (int i = 1; i <= steps; i++) {
        const double s = sin(kPi * i / steps);
        const point  q(o.x - w / 2 + i * w / steps, o.y + 6 - 12 * s * s);
        dev.trait(p.x, p.y, q.x, q.y);
        p = q;
    }
}

void spectrumSchema::drawEntry(device& dev, double u, double v) const
{
    const double f = u + kWindow, h = kHalf;
    drawWindow(dev, u, v);
    shape(dev, {{f, v - h}, {f + kFFT, v - h}, {f + kFFT, v + h}, {f, v + h}}, regioncolor);
    caption(dev, f + kFFT / 2, v, "FFT");
}

void spectrumSchema::drawExit(device& dev, double u, double v) const
{
    const double w = u + kFFT, h = kHalf;
    shape(dev, {{u, v - h}, {w, v - h}, {w, v + h}, {u, v + h}}, regioncolor);
    caption(dev, u + kFFT / 2, v, "IFFT");
    drawWindow(dev, w, v);
    if (fOverlap > 1) {
        const double a = w + kWindow;
        bundle(dev, a, a + kOverlap, v, fOverlap);
        const double                 c = a + kOverlap + kAdd;
        vector<pair<double, double>> circle;
        for (int i = 0; i < 24; i++) {
            circle.push_back(
                make_pair(c + kAdd * cos(kPi * i / 12), v + kAdd * sin(kPi * i / 12)));
        }
        shape(dev, circle, "#FFFFFF");
        line(dev, c - 3, v, c + 3, v);
        line(dev, c, v - 3, c, v + 3);
    }
}
