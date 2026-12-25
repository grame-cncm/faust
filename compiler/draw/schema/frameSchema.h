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

#ifndef __FRAMESCHEMA__
#define __FRAMESCHEMA__

#include <string>

#include "regionSchema.h"

/**
 * The samples of the frames of interleaved(n, m, C), k small : for each signal a column of k
 * cells, numbered from the oldest sample of the frame. On the side of the inputs each signal
 * fills a column, and each cell has an output. On the side of the outputs each cell has an
 * input, and each signal reads a column. The size of the cells does not depend on C : the
 * wires of the sequential composition join them to C.
 */

class cellsSchema : public regionSchema {
    static const double fLead;  // length of the wires of the signals
    static const double fCell;  // width of a cell

    unsigned int fSignals;  // the number of columns
    unsigned int fSize;     // k
    bool         fSplit;    // true on the side of the inputs of C

   public:
    friend schema* makeCellsSchema(unsigned int signals, unsigned int k, bool split);

    virtual void place(double ox, double oy, int orientation);
    virtual void draw(device& dev);
    virtual void collectTraits(collector& c);

   private:
    cellsSchema(unsigned int signals, unsigned int k, bool split);
    double cellV(unsigned int i) const;    // the middle of the cell i
    double signalV(unsigned int e) const;  // the middle of the column e
    double cellsU() const;                 // the left side of the cells
};

/**
 * The inside of interleaved(n, m, C) for large frames : a demultiplexer per input, a
 * multiplexer per output, and bundles of k wires. C is a block, drawn in its own file.
 */

class wideFrameSchema : public regionSchema {
   protected:
    static const double fLane;    // height of an input or of an output
    static const double fLead;    // length of the wires
    static const double fBundle;  // length of a bundle

    unsigned int fSize;       // the number of wires of a bundle
    std::string  fName;       // the name of the circuit
    std::string  fColor;      // the color of its block
    std::string  fLink;       // the file of the circuit
    double       fEntry;      // the width of what an input goes through
    double       fExit;       // the width of what an output comes from
    double       fBlock;      // the width of the block of the circuit

    wideFrameSchema(unsigned int n, unsigned int m, unsigned int size, const std::string& name,
                    const std::string& color, const std::string& link, double entry, double exit);

    // what an input goes through, what an output comes from : drawn from u on, the wire being at v
    virtual void drawEntry(device& dev, double u, double v) const;
    virtual void drawExit(device& dev, double u, double v) const;

   private:
    double lane(unsigned int i, unsigned int count) const;

   public:
    friend schema* makeWideFrameSchema(unsigned int n, unsigned int m, unsigned int k,
                                       const std::string& name, const std::string& color,
                                       const std::string& link);

    virtual void place(double ox, double oy, int orientation);
    virtual void draw(device& dev);
    virtual void collectTraits(collector& c);
};

#endif
