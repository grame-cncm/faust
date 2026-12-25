/************************************************************************
 ************************************************************************
    FAUST compiler
    Copyright (C) 2003-2004 GRAME, Centre National de Creation Musicale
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

// SVGDev.h

#if !defined SVGDEV_H
#define SVGDEV_H

#include <string>

#include "device.h"

class SVGDev : public device {
   public:
    SVGDev(const char*, double, double);
    // Used by -sst : <top> extra units above the diagram (negative y) for the
    // stepping controls, and <minWidth> the smallest width of the drawing.
    SVGDev(const char*, double, double, double top, double minWidth);
    ~SVGDev();
    // Writes raw SVG text (used by -sst for its annotations and script)
    void raw(const std::string& text);
    void rect(double x, double y, double l, double h, const char* color, const char* link);
    void triangle(double x, double y, double l, double h, const char* color, const char* link,
                  bool leftright);
    void rond(double x, double y, double rayon);
    void carre(double x, double y, double cote);
    void fleche(double x, double y, double rotation, int sens);
    void trait(double x1, double y1, double x2, double y2);
    void dasharray(double x1, double y1, double x2, double y2);
    void text(double x, double y, const char* name, const char* link);
    void label(double x, double y, const char* name);
    void markSens(double x, double y, int sens);
    void polygon(const std::vector<std::pair<double, double>>& points, const char* color);
    void thick(double x1, double y1, double x2, double y2);
    void caption(double x, double y, const char* name);
    void Error(const char* message, const char* reason, int nb_error, double x, double y,
               double largeur);
};

#endif
