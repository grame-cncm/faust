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

#include <algorithm>

#include "exception.hh"
#include "frameSchema.h"

using namespace std;

//------------------------------- small frames --------------------------------

const double cellsSchema::fLead(10);
const double cellsSchema::fCell(11);

schema* makeCellsSchema(unsigned int signals, unsigned int k, bool split)
{
    return new cellsSchema(signals, k, split);
}

/**
 * The columns are apart by the height of a cell
 */
cellsSchema::cellsSchema(unsigned int signals, unsigned int k, bool split)
    : regionSchema(split ? signals : signals * k, split ? signals * k : signals,
                   fLead + fCell + dHorz, (signals * (k + 1) - 1) * dWire + 2 * dVert),
      fSignals(signals),
      fSize(k),
      fSplit(split)
{
}

double cellsSchema::cellV(unsigned int i) const
{
    return dVert + (i + i / fSize + 0.5) * dWire;
}

double cellsSchema::signalV(unsigned int e) const
{
    return (cellV(e * fSize) + cellV((e + 1) * fSize - 1)) / 2;
}

double cellsSchema::cellsU() const
{
    return fSplit ? fLead : dHorz;
}

void cellsSchema::place(double ox, double oy, int orientation)
{
    beginPlace(ox, oy, orientation);
    for (unsigned int i = 0; i < inputs(); i++) {
        fInputPoint[i] = at(0, fSplit ? signalV(i) : cellV(i));
    }
    for (unsigned int i = 0; i < outputs(); i++) {
        fOutputPoint[i] = at(width(), fSplit ? cellV(i) : signalV(i));
    }
    endPlace();
}

void cellsSchema::draw(device& dev)
{
    faustassert(placed());
    const double u = cellsU();
    for (unsigned int i = 0; i < fSignals * fSize; i++) {
        const double v = cellV(i), h = dWire / 2;
        shape(dev, {{u, v - h}, {u + fCell, v - h}, {u + fCell, v + h}, {u, v + h}}, regioncolor);
        caption(dev, u + fCell / 2, v, to_string(i % fSize));
    }
    for (unsigned int i = 0; i < inputs(); i++) {
        arrow(dev, u, localV(inputPoint(i)));
    }
}

void cellsSchema::collectTraits(collector& c)
{
    faustassert(placed());
    collectWires(c, cellsU(), cellsU() + fCell);
}

//------------------------------- large frames --------------------------------

const double wideFrameSchema::fLane(38);
const double wideFrameSchema::fLead(10);
const double wideFrameSchema::fBundle(30);

// a multiplexer : its width, the half heights of its two sides
static const double kMux    = 27;
static const double kNarrow = 7;
static const double kWide   = 16;

schema* makeWideFrameSchema(unsigned int n, unsigned int m, unsigned int k, const string& name,
                            const string& color, const string& link)
{
    return new wideFrameSchema(n, m, k, name, color, link, kMux, kMux);
}

static double blockWidth(const string& name)
{
    return max(30.0, double(name.size() + 2) * dLetter);
}

wideFrameSchema::wideFrameSchema(unsigned int n, unsigned int m, unsigned int size,
                                 const string& name, const string& color, const string& link,
                                 double entry, double exit)
    : regionSchema(n, m, 2 * (fLead + fBundle) + entry + blockWidth(name) + exit,
                   max(n, m) * fLane),
      fSize(size),
      fName(name),
      fColor(color),
      fLink(link),
      fEntry(entry),
      fExit(exit),
      fBlock(blockWidth(name))
{
}

double wideFrameSchema::lane(unsigned int i, unsigned int count) const
{
    return height() / 2 + (i - (count - 1) / 2.0) * fLane;
}

void wideFrameSchema::place(double ox, double oy, int orientation)
{
    beginPlace(ox, oy, orientation);
    for (unsigned int i = 0; i < inputs(); i++) {
        fInputPoint[i] = at(0, lane(i, inputs()));
    }
    for (unsigned int i = 0; i < outputs(); i++) {
        fOutputPoint[i] = at(width(), lane(i, outputs()));
    }
    endPlace();
}

void wideFrameSchema::drawEntry(device& dev, double u, double v) const
{
    shape(dev, {{u, v - kNarrow}, {u + kMux, v - kWide}, {u + kMux, v + kWide}, {u, v + kNarrow}},
          regioncolor);
    caption(dev, u + kMux / 2, v, "demux");
}

void wideFrameSchema::drawExit(device& dev, double u, double v) const
{
    shape(dev, {{u, v - kWide}, {u + kMux, v - kNarrow}, {u + kMux, v + kNarrow}, {u, v + kWide}},
          regioncolor);
    caption(dev, u + kMux / 2, v, "mux");
}

void wideFrameSchema::draw(device& dev)
{
    faustassert(placed());
    const double block = fLead + fEntry + fBundle;

    for (unsigned int i = 0; i < inputs(); i++) {
        const double v = lane(i, inputs());
        arrow(dev, fLead, v);
        drawEntry(dev, fLead, v);
        bundle(dev, fLead + fEntry, block, v, fSize);
    }
    for (unsigned int i = 0; i < outputs(); i++) {
        const double v = lane(i, outputs());
        drawExit(dev, width() - fLead - fExit, v);
        bundle(dev, block + fBlock, width() - fLead - fExit, v, fSize);
    }

    // the circuit
    const point p = at(block, dVert);
    const point q = at(block + fBlock, height() - dVert);
    dev.rect(min(p.x, q.x), min(p.y, q.y), fBlock, height() - 2 * dVert, fColor.c_str(),
             fLink.c_str());
    dev.text((p.x + q.x) / 2, (p.y + q.y) / 2, fName.c_str(), fLink.c_str());
    dev.markSens(p.x, p.y, orientation());
}

void wideFrameSchema::collectTraits(collector& c)
{
    faustassert(placed());
    collectWires(c, fLead, width() - fLead);
}
