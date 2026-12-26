/************************** BEGIN QTUI.h *****************************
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
 ************************************************************************/

#ifndef __QTUI__
#define __QTUI__

#include <cassert>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <list>
#include <map>
#include <set>
#include <vector>
#include <stack>

#if defined(HTTPCTRL) && defined(QRCODECTRL)

#ifdef _WIN32
# include <winsock2.h>
# undef min
# undef max
# pragma warning (disable: 4100)
#else
# include <netdb.h>
# include <arpa/inet.h>
# include <unistd.h>
#endif

#include <QtNetwork>

#endif

#include <QtGlobal>
#include <QtGui>
#if QT_VERSION >= 0x050000
#include <QtWidgets>
#endif
#if QT_VERSION >= 0x060000
#define QTSetMargins(a) setContentsMargins(a, a, a, a)
#else
#define QTSetMargins(a) setMargin(a)
#endif
#include <QApplication>
#include <QLabel>
#include <QComboBox>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <sstream>

#include "faust/gui/GUI.h"
#include "faust/gui/ValueConverter.h"
#include "faust/gui/SimpleParser.h"
#include "faust/gui/MetaDataUI.h"

// RemoteUI prints its pairing link as a QR code: under faust -i, a header is
// inlined once, where it first appears, so this condition must cover it too
#if (defined(HTTPCTRL) && defined(QRCODECTRL)) || defined(REMOTECTRL)
#include "faust/gui/qrcodegen.h"
#endif

#if QT_VERSION >= 0x040300
  #define QTColorLighter	lighter
  #define QTColorDarker		darker
#else
  #define QTColorLighter	light
  #define QTColorDarker		dark
#endif

// for compatibility
#define minValue minimum
#define maxValue maximum

//==============================BEGIN QSYNTHKNOB=====================================
//
//   qsynthknob and qsynthDialVokiStyle borrowed from qsynth-0.3.3 by Rui Nuno Capela
//   This widget is based on a design by Thorsten Wilms,
//   implemented by Chris Cannam in Rosegarden,
//   adapted for QSynth by Pedro Lopez-Cabanillas,
//   improved for Qt4 by David Garcia Garzon.
//

#define DIAL_MIN       (0.25 * M_PI)
#define DIAL_MAX       (1.75 * M_PI)
#define DIAL_RANGE     (DIAL_MAX - DIAL_MIN)
#define DIAL_WRAPPING  false

class qsynthDialVokiStyle : public QCommonStyle
{
    
public:
    qsynthDialVokiStyle() {}
    virtual ~qsynthDialVokiStyle() {}
    
    virtual void drawComplexControl(ComplexControl cc, const QStyleOptionComplex* opt, QPainter* p, const QWidget* widget = NULL) const
    {
        if (cc != QStyle::CC_Dial) {
            QCommonStyle::drawComplexControl(cc, opt, p, widget);
            return;
        }
        
        const QStyleOptionSlider* dial = qstyleoption_cast<const QStyleOptionSlider*>(opt);
        if (dial == NULL) return;
        
        double angle = DIAL_MIN // offset
        + (DIAL_RANGE *
           (double(dial->sliderValue - dial->minimum) /
            (double(dial->maximum - dial->minimum))));
        int degrees = int(angle * 180.0 / M_PI);
        int side = dial->rect.width() < dial->rect.height() ? dial->rect.width() : dial->rect.height();
        int xcenter = dial->rect.width() / 2;
        int ycenter = dial->rect.height() / 2;
        int notchWidth   = 1 + side / 400;
        int pointerWidth = 2 + side / 30;
        int scaleShadowWidth = 1 + side / 100;
        int knobBorderWidth = 0;
        int ns = dial->tickInterval;
        int numTicks = 1 + (dial->maximum + ns - dial->minimum) / ns;
        int indent = int(0.15 * side) + 2;
        int knobWidth = side - 2 * indent;
        int shineFocus = knobWidth / 4;
        int shineCenter = knobWidth / 5;
        int shineExtension = shineCenter * 4;
        int shadowShift = shineCenter * 2;
        int meterWidth = side - 2 * scaleShadowWidth;
        
        QPalette pal = opt->palette;
        QColor knobColor = pal.mid().color();
        QColor borderColor = knobColor.QTColorLighter();
        QColor meterColor = (dial->state & State_Enabled) ?
        QColor("orange") : pal.mid().color();
        // pal.highlight().color() : pal.mid().color();
        QColor background = pal.window().color();
        
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        
        // The bright metering bit...
        QConicalGradient meterShadow(xcenter, ycenter, -90);
        meterShadow.setColorAt(0, meterColor.QTColorDarker());
        meterShadow.setColorAt(0.5, meterColor);
        meterShadow.setColorAt(1.0, meterColor.QTColorLighter().QTColorLighter());
        p->setBrush(meterShadow);
        p->setPen(Qt::transparent);
        p->drawPie(xcenter - meterWidth / 2, ycenter - meterWidth / 2,
                   meterWidth, meterWidth, (180 + 45) * 16, -(degrees - 45) * 16);
        
        // Knob projected shadow
        QRadialGradient projectionGradient(xcenter + shineCenter, ycenter + shineCenter,
                                           shineExtension,	xcenter + shadowShift, ycenter + shadowShift);
        projectionGradient.setColorAt(0, QColor(  0, 0, 0, 100));
        projectionGradient.setColorAt(1, QColor(200, 0, 0,  10));
        QBrush shadowBrush(projectionGradient);
        p->setBrush(shadowBrush);
        p->drawEllipse(xcenter - shadowShift, ycenter - shadowShift,
                       knobWidth, knobWidth);
        
        // Knob body and face...
        QPen pen;
        pen.setColor(knobColor);
        pen.setWidth(knobBorderWidth);
        p->setPen(pen);
        
        QRadialGradient gradient(xcenter - shineCenter, ycenter - shineCenter,
                                 shineExtension,	xcenter - shineFocus, ycenter - shineFocus);
        gradient.setColorAt(0.2, knobColor.QTColorLighter().QTColorLighter());
        gradient.setColorAt(0.5, knobColor);
        gradient.setColorAt(1.0, knobColor.QTColorDarker(150));
        QBrush knobBrush(gradient);
        p->setBrush(knobBrush);
        p->drawEllipse(xcenter - knobWidth / 2, ycenter - knobWidth / 2,
                       knobWidth, knobWidth);
        
        // Tick notches...
        p->setBrush(Qt::NoBrush);
        
        if (dial->subControls & QStyle::SC_DialTickmarks) {
            pen.setColor(pal.dark().color());
            pen.setWidth(notchWidth);
            p->setPen(pen);
            double hyp = double(side - scaleShadowWidth) / 2.0;
            double len = hyp / 4;
            for (int i = 0; i < numTicks; ++i) {
                int div = numTicks;
                if (div > 1) --div;
                bool internal = (i != 0 && i != numTicks - 1);
                double angle = DIAL_MIN
                + (DIAL_MAX - DIAL_MIN) * i / div;
                double dir = (internal ? -1 : len);
                double sinAngle = sin(angle);
                double cosAngle = cos(angle);
                double x0 = xcenter - (hyp - len) * sinAngle;
                double y0 = ycenter + (hyp - len) * cosAngle;
                double x1 = xcenter - (hyp + dir) * sinAngle;
                double y1 = ycenter + (hyp + dir) * cosAngle;
                p->drawLine(QLineF(x0, y0, x1, y1));
            }
        }
        
        // Shadowing...
        
        // Knob shadow...
        if (knobBorderWidth > 0) {
            QLinearGradient inShadow(xcenter - side / 4, ycenter - side / 4,
                                     xcenter + side / 4, ycenter + side / 4);
            inShadow.setColorAt(0.0, borderColor.QTColorLighter());
            inShadow.setColorAt(1.0, borderColor.QTColorDarker());
            p->setPen(QPen(QBrush(inShadow), knobBorderWidth * 7 / 8));
            p->drawEllipse(xcenter - side / 2 + indent,
                           ycenter - side / 2 + indent,
                           side - 2 * indent, side - 2 * indent);
        }
        
        // Scale shadow...
        QLinearGradient outShadow(xcenter - side / 3, ycenter - side / 3,
                                  xcenter + side / 3, ycenter + side / 3);
        outShadow.setColorAt(0.0, background.QTColorDarker().QTColorDarker());
        outShadow.setColorAt(1.0, background.QTColorLighter().QTColorLighter());
        p->setPen(QPen(QBrush(outShadow), scaleShadowWidth));
        p->drawArc(xcenter - side / 2 + scaleShadowWidth / 2,
                   ycenter - side / 2 + scaleShadowWidth / 2,
                   side - scaleShadowWidth, side - scaleShadowWidth, -45 * 16, 270 * 16);
        
        // Pointer notch...
        double hyp = double(side) / 2.0;
        double len = hyp - indent - 1;
        
        double x = xcenter - len * sin(angle);
        double y = ycenter + len * cos(angle);
        
        QColor pointerColor = pal.dark().color();
        pen.setColor((dial->state & State_Enabled) ? pointerColor.QTColorDarker(140) : pointerColor);
        pen.setWidth(pointerWidth + 2);
        p->setPen(pen);
        p->drawLine(QLineF(xcenter, ycenter, x, y));
        pen.setColor((dial->state & State_Enabled) ? pointerColor.QTColorLighter() : pointerColor.QTColorLighter(140));
        pen.setWidth(pointerWidth);
        p->setPen(pen);
        p->drawLine(QLineF(xcenter - 1, ycenter - 1, x - 1, y - 1));
        
        // done
        p->restore();
    }
    
};

//===============================END QSYNTHKNOB======================================

//==============================BEGIN DISPLAYS===================================
//
// This section constains displays, passive QT widgets that displays values in
// different ways, in particular bargraphs
//

/**
 * An abstract widget that display a value in a range
 */
class AbstractDisplay : public QWidget
{
    
protected:
    
    FAUSTFLOAT fMin;
    FAUSTFLOAT fMax;
    FAUSTFLOAT fValue;
    
public:
    
    AbstractDisplay(FAUSTFLOAT lo, FAUSTFLOAT hi) : fMin(lo), fMax(hi), fValue(lo)
    {}
    
    /**
     * set the range of displayed values
     */
    virtual void setRange(FAUSTFLOAT lo, FAUSTFLOAT hi)
    {
        fMin = lo;
        fMax = hi;
    }
    
    /**
     * set the value to be displayed
     */
    virtual void setValue(FAUSTFLOAT v)
    {
        if (v < fMin)       v = fMin;
        else if (v > fMax)  v = fMax;
        
        if (v != fValue) {
            fValue = v;
            update();
        }
    }
};

/**
 * Displays dB values using a scale of colors
 */
class dbAbstractDisplay : public AbstractDisplay
{
    
protected:
    
    FAUSTFLOAT fScaleMin;
    FAUSTFLOAT fScaleMax;
    std::vector<int>     fLevel;
    std::vector<QBrush>  fBrush;
    
    /**
     * Create the scale of colors used to paint the bargraph in relation to the levels
     * The parameter x indicates the direction of the gradient. x=1 means an horizontal
     * gradient typically used by a vertical bargraph, and x=0 a vertical gradient.
     */
    void initLevelsColors(int x)
    {
        int alpha = 200;
        { // level until -10 dB
            QColor c(40, 160, 40, alpha);
            QLinearGradient g(0,0,x,1-x);
            g.setCoordinateMode(QGradient::ObjectBoundingMode);
            g.setColorAt(0.0, c.lighter());
            g.setColorAt(0.2, c);
            g.setColorAt(0.8, c);
            g.setColorAt(0.9, c.darker(120));
            
            fLevel.push_back(-10);
            fBrush.push_back(QBrush(g));
        }
        
        { // level until -6 dB
            QColor c(160, 220, 20, alpha);
            QLinearGradient g(0,0,x,1-x);
            g.setCoordinateMode(QGradient::ObjectBoundingMode);
            g.setColorAt(0.0, c.lighter());
            g.setColorAt(0.2, c);
            g.setColorAt(0.8, c);
            g.setColorAt(0.9, c.darker(120));
            
            fLevel.push_back(-6);
            fBrush.push_back(QBrush(g));
        }
        
        { // level until -3 dB
            QColor c(220, 220, 20, alpha);
            QLinearGradient g(0,0,x,1-x);
            g.setCoordinateMode(QGradient::ObjectBoundingMode);
            g.setColorAt(0.0, c.lighter());
            g.setColorAt(0.2, c);
            g.setColorAt(0.8, c);
            g.setColorAt(0.9, c.darker(120));
            
            fLevel.push_back(-3);
            fBrush.push_back(QBrush(g));
        }
        
        { // level until -0 dB
            QColor c(240, 160, 20, alpha);
            QLinearGradient g(0,0,x,1-x);
            g.setCoordinateMode(QGradient::ObjectBoundingMode);
            g.setColorAt(0.0, c.lighter());
            g.setColorAt(0.2, c);
            g.setColorAt(0.8, c);
            g.setColorAt(0.9, c.darker(120));
            
            fLevel.push_back(0);
            fBrush.push_back(QBrush(g));
        }
        
        { // until 10 dB (and over because last one)
            QColor c(240,  0, 20, alpha);   // ColorOver
            QLinearGradient g(0,0,x,1-x);
            g.setCoordinateMode(QGradient::ObjectBoundingMode);
            g.setColorAt(0.0, c.lighter());
            g.setColorAt(0.2, c);
            g.setColorAt(0.8, c);
            g.setColorAt(0.9, c.darker(120));
            
            fLevel.push_back(+10);
            fBrush.push_back(QBrush(g));
        }
    }
    
public:
    
    dbAbstractDisplay(FAUSTFLOAT lo, FAUSTFLOAT hi) : AbstractDisplay(lo, hi), fScaleMin(0), fScaleMax(0)
    {}
    
    /**
     * set the range of displayed values
     */
    virtual void setRange(FAUSTFLOAT lo, FAUSTFLOAT hi)
    {
        AbstractDisplay::setRange(lo, hi);
        fScaleMin = dB2Scale(fMin);
        fScaleMax = dB2Scale(fMax);
    }
};

/**
 * Small rectangular LED display which color changes with the level in dB
 */
class dbLED : public dbAbstractDisplay
{
    
protected:
    
    /**
     * Draw the LED using a color depending of its value in dB
     */
    virtual void paintEvent(QPaintEvent*)
    {
        QPainter painter(this);
        painter.drawRect(rect());
        
        if (fValue <= fLevel[0]) {
            // interpolate the first color on the alpha channel
            QColor c(40, 160, 40) ;
            FAUSTFLOAT a = (fValue-fMin)/(fLevel[0]-fMin);
            c.setAlphaF(a);
            painter.fillRect(rect(), c);
            
        } else {
            // find the minimal level > value
            size_t l = fLevel.size()-1; while (fValue < fLevel[l] && l > 0) l--;
            painter.fillRect(rect(), fBrush[l]);
        }
    }
    
public:
    
    dbLED(FAUSTFLOAT lo, FAUSTFLOAT hi) : dbAbstractDisplay(lo,hi)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        initLevelsColors(1);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(16, 8);
    }
};

/**
 * Small rectangular LED display which intensity (alpha channel) changes according to the value
 */
class LED : public AbstractDisplay
{
    
protected:
    
    QColor fColor;
    
    /**
     * Draw the LED using a transparency depending of its value
     */
    virtual void paintEvent(QPaintEvent*)
    {
        QPainter painter(this);
        painter.drawRect(rect());
        // interpolate the first color on the alpha channel
        QColor c = fColor ;
        FAUSTFLOAT a = (fValue-fMin)/(fMax-fMin);
        c.setAlphaF(a);
        painter.fillRect(rect(), c);
    }
    
public:
    
    LED(FAUSTFLOAT lo, FAUSTFLOAT hi) : AbstractDisplay(lo, hi), fColor("yellow")
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(16, 8);
    }
};

/**
 * A simple bargraph that detect automatically its direction
 */
class linBargraph : public AbstractDisplay
{
    
protected:
    
    QBrush fBrush;
    
    /**
     * No scale implemented yet
     */
    void paintScale(QPainter* painter) const
    {
        painter->drawRect(0, 0, width(), height());
    }
    
    /**
     * The length of the rectangle is proportional to the value
     */
    void paintContent(QPainter* painter) const
    {
        int w = width();
        int h = height();
        FAUSTFLOAT v = (fValue-fMin)/(fMax-fMin);
        
        if (h > w) {
            // draw vertical rectangle
            painter->fillRect(0, (1-v)*h, w, v*h, fBrush);
        } else {
            // draw horizontal rectangle
            painter->fillRect(0, 0, v*w, h, fBrush);
        }
    }
    
    virtual void paintEvent(QPaintEvent*)
    {
        QPainter painter(this);
        paintContent(&painter);
        paintScale(&painter);
    }
    
public:
    
    linBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : AbstractDisplay(lo, hi)
    {
        // compute the brush that will be used to
        // paint the value
        QColor c(0xffa500);                 // orange
        int x = int(height() < width());    // gradient direction
        QLinearGradient g(0,0,x,1-x);
        g.setCoordinateMode(QGradient::ObjectBoundingMode);
        g.setColorAt(0.0, c.lighter());
        g.setColorAt(0.2, c);
        g.setColorAt(0.8, c);
        g.setColorAt(0.9, c.darker(120));
        fBrush = QBrush(g);
    }
};

/**
 * A simple vertical bargraph
 */
class linVerticalBargraph : public linBargraph
{
    
public:
    
    linVerticalBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : linBargraph(lo, hi)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(16, 128);
    }
};

/**
 * A simple horizontal bargraph
 */
class linHorizontalBargraph : public linBargraph
{
    
public:
    
    linHorizontalBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : linBargraph(lo, hi)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(128, 16);
    }
};

/**
 * A dB Bargraph with a scale of colors
 */
class dbBargraph : public dbAbstractDisplay
{
    
protected:
    
    QBrush fBackColor;
    
    // These two abstract methods are implemented
    // according to the vertical or horizontal direction
    // in dbVerticalBargraph and dbHorizontalBargraph
    virtual void paintMark(QPainter* painter, FAUSTFLOAT v) const = 0;
    virtual int paintSegment(QPainter* painter, int pos, FAUSTFLOAT v, const QBrush& b) const = 0;
    
    /**
     * Draw the logarithmic scale
     */
    void paintScale(QPainter* painter) const
    {
        painter->fillRect(0,0,width(),height(), fBackColor);
        painter->save();
        painter->setPen(QColor(0x6699aa)); //0xffa500));
        for (FAUSTFLOAT v = -10; v > fMin; v -= 10) paintMark(painter, v);
        for (FAUSTFLOAT v = -6; v < fMax; v += 3) paintMark(painter, v);
        painter->restore();
    }
    
    /**
     * Draw the content using colored segments
     */
    void paintContent(QPainter* painter) const
    {
        size_t l = fLevel.size();
        
        FAUSTFLOAT p = -1;   // fake value indicates to start from border
        size_t n = 0;
        // paint all the full segments < fValue
        for (n = 0; (n < l) && (fValue > fLevel[n]); n++) {
            p = paintSegment(painter, p, fLevel[n], fBrush[n]);
        }
        // paint the last segment
        if (n == l) n = n-1;
        p=paintSegment(painter, p, fValue, fBrush[n]);
        
        painter->drawRect(0,0,width(),height());
    }
    
    virtual void paintEvent(QPaintEvent*)
    {
        QPainter painter(this);
        paintScale(&painter);
        paintContent(&painter);
    }
    
public:
    
    dbBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : dbAbstractDisplay(lo,hi)
    {
        QFont f = this->font();
        f.setPointSize(6);
        this->setFont(f);
        fBackColor = QBrush(QColor(20,20,20));
    }
};

/**
 * Vertical dB Bargraph
 */
class dbVerticalBargraph : public dbBargraph
{
    
protected:
    /**
     * Convert a dB value into a vertical position
     */
    FAUSTFLOAT dB2y(FAUSTFLOAT dB) const
    {
        FAUSTFLOAT s0 = fScaleMin;
        FAUSTFLOAT s1 = fScaleMax;
        FAUSTFLOAT sx = dB2Scale(dB);
        int h = height();
        return h - h*(s0-sx)/(s0-s1);
    }
    
    /**
     * Paint a vertical graduation mark
     */
    virtual void paintMark(QPainter* painter, FAUSTFLOAT v) const
    {
        int n = 10;
        int y = dB2y(v);
        QRect r(0,y-n,width()-1,2*n);
        if (v > 0.0) {
            painter->drawText(r, Qt::AlignRight|Qt::AlignVCenter, QString::number(v).prepend('+'));
        } else {
            painter->drawText(r, Qt::AlignRight|Qt::AlignVCenter, QString::number(v));
        }
    }
    
    /**
     * Paint a color segment
     */
    virtual int paintSegment(QPainter* painter, int pos, FAUSTFLOAT v, const QBrush& b) const
    {
        if (pos == -1) pos = height();
        FAUSTFLOAT y = dB2y(v);
        painter->fillRect(0, y, width(), pos-y+1, b);
        return y;
    }
    
public:
    
    dbVerticalBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : dbBargraph(lo,hi)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        initLevelsColors(1);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(18, 256);
    }
};

/**
 * Horizontal dB Bargraph
 */
class dbHorizontalBargraph : public dbBargraph
{
    
protected:
    
    /**
     * Convert a dB value into an horizontal position
     */
    FAUSTFLOAT dB2x(FAUSTFLOAT dB) const
    {
        FAUSTFLOAT s0 = fScaleMin;
        FAUSTFLOAT s1 = fScaleMax;
        FAUSTFLOAT sx = dB2Scale(dB);
        int    w = width();
        return w - w*(s1-sx)/(s1-s0);
    }
    
    /**
     * Paint an horizontal graduation mark
     */
    void paintMark(QPainter* painter, FAUSTFLOAT v) const
    {
        int n = 10;
        int x = dB2x(v);
        QRect r(x-n, 0, 2*n, height());
        painter->drawText(r, Qt::AlignHCenter|Qt::AlignVCenter, QString::number(v));
    }
    
    /**
     * Paint a horizontal color segment
     */
    int paintSegment(QPainter* painter, int pos, FAUSTFLOAT v, const QBrush& b) const
    {
        if (pos == -1) pos = 0;
        FAUSTFLOAT x = dB2x(v);
        painter->fillRect(pos, 0, x-pos, height(), b);
        return x;
    }
    
public:
    
    dbHorizontalBargraph(FAUSTFLOAT lo, FAUSTFLOAT hi) : dbBargraph(lo, hi)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        initLevelsColors(0);
    }
    
    virtual QSize sizeHint() const
    {
        return QSize(256, 18);
    }
    
};

//===============================END DISPLAYS====================================

//==========================BEGIN HARDWARE LOOK==================================
//
// The look of a rack unit: a brushed metal front panel with printed labels, spun
// aluminium knobs, faders, toggle switches, lit push buttons, amber readouts and
// LED meters. These widgets only paint: the values, the mouse and the keyboard are
// those of the Qt classes they derive from.
//
// The resource linked in the application chooses the look: Styles/Hardware.qrc for
// this one, Styles/Modular.qrc for the modules of a synthesizer rack (modLook), another
// one (Styles/Grey.qrc...) for the widgets drawn by its style sheet.
//

struct hwLook
{
    static bool enabled()
    {
        static const bool res = QFile::exists(":/Hardware.qss") || modular();
        return res;
    }

    static bool modular()
    {
        static const bool res = QFile::exists(":/Modular.qss");
        return res;
    }

    // the printed labels
    static QColor ink()   { return modular() ? QColor(34, 35, 40) : QColor(226, 223, 212); }
    static QColor faint() { return modular() ? QColor(34, 35, 40, 110) : QColor(226, 223, 212, 120); }
    // the control that has the focus
    static QColor focus() { return modular() ? QColor(0, 118, 190) : amber(); }
    static QColor amber() { return QColor(255, 176, 40); }

    static QFont font(int pixels, bool bold = false, qreal spacing = 0)
    {
        QFont f = QApplication::font();
        f.setPixelSize(pixels);
        f.setBold(bold);
        if (spacing != 0) f.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
        return f;
    }

    static int textWidth(const QFont& f, const QString& text)
    {
#if QT_VERSION >= 0x050B00
        return QFontMetrics(f).horizontalAdvance(text);
#else
        return QFontMetrics(f).width(text);
#endif
    }

    // A tile of horizontally brushed metal: a noise averaged along each row, that wraps around
    static const QImage& brushedMetal()
    {
        static const QImage tile = makeBrushedMetal(512, 256, 48);
        return tile;
    }

    static QImage makeBrushedMetal(int w, int h, int blur)
    {
        QImage img(w, h, QImage::Format_RGB32);
        std::vector<double> noise(w);
        unsigned int seed = 12345;
        for (int y = 0; y < h; y++) {
            double sum = 0;
            for (int x = 0; x < w; x++) {
                seed = seed * 1103515245u + 12345u;
                noise[x] = double((seed >> 16) & 0x7fff) / 32767.0 - 0.5;
            }
            for (int x = 0; x < blur; x++) sum += noise[x];
            const double row = noise[0] * 3;
            for (int x = 0; x < w; x++) {
                const int v = int(50.5 + row + 34 * sum / blur);
                img.setPixel(x, y, qRgb(v, v + 1, v + 4));
                sum += noise[(x + blur) % w] - noise[x];
            }
        }
        return img;
    }

    // The front panel: the metal, the light that falls from above, the bevel and the screws
    static void paintPanel(QPainter* p, const QRect& r)
    {
        p->fillRect(r, QBrush(brushedMetal()));
        QLinearGradient light(r.topLeft(), r.bottomLeft());
        light.setColorAt(0.0, QColor(255, 255, 255, 34));
        light.setColorAt(0.35, QColor(255, 255, 255, 6));
        light.setColorAt(1.0, QColor(0, 0, 0, 80));
        p->fillRect(r, light);
        p->setPen(QColor(255, 255, 255, 70));
        p->drawLine(r.left(), r.top(), r.right(), r.top());
        p->setPen(QColor(255, 255, 255, 30));
        p->drawLine(r.left(), r.top(), r.left(), r.bottom());
        p->setPen(QColor(0, 0, 0, 160));
        p->drawLine(r.left(), r.bottom(), r.right(), r.bottom());
        p->drawLine(r.right(), r.top(), r.right(), r.bottom());
        const int d = 13;
        paintScrew(p, QPointF(r.left() + d, r.top() + d), 25);
        paintScrew(p, QPointF(r.right() - d, r.top() + d), 70);
        paintScrew(p, QPointF(r.left() + d, r.bottom() - d), -15);
        paintScrew(p, QPointF(r.right() - d, r.bottom() - d), 40);
    }

    static void paintScrew(QPainter* p, const QPointF& c, qreal angle)
    {
        const qreal r = 5.5;
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->translate(c);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(0, 0, 0, 150));
        p->drawEllipse(QPointF(0, 0.8), r + 1.2, r + 1.2);
        QLinearGradient g(0, -r, 0, r);
        g.setColorAt(0, QColor(205, 207, 210));
        g.setColorAt(1, QColor(95, 97, 102));
        p->setBrush(g);
        p->drawEllipse(QPointF(0, 0), r, r);
        p->rotate(angle);
        p->setPen(QPen(QColor(25, 25, 28), 1.5));
        p->drawLine(QPointF(-r * 0.62, 0), QPointF(r * 0.62, 0));
        p->drawLine(QPointF(0, -r * 0.62), QPointF(0, r * 0.62));
        p->restore();
    }

    // A window or a slot cut in the panel
    static void paintRecess(QPainter* p, const QRectF& r, qreal radius, const QColor& bottom)
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        QLinearGradient edge(r.topLeft(), r.bottomLeft());
        edge.setColorAt(0, QColor(0, 0, 0, 220));
        edge.setColorAt(1, QColor(255, 255, 255, 75));
        p->setPen(Qt::NoPen);
        p->setBrush(edge);
        p->drawRoundedRect(r, radius, radius);
        p->setBrush(bottom);
        p->drawRoundedRect(r.adjusted(1, 1, -1, -1), radius - 0.5, radius - 0.5);
        p->restore();
    }

    // A round LED, from off (0) to fully lit (1)
    static void paintLed(QPainter* p, const QPointF& c, qreal r, const QColor& color, qreal level)
    {
        level = qBound(qreal(0), level, qreal(1));
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(Qt::NoPen);
        if (level > 0) {
            QRadialGradient halo(c, r * 2.4);
            QColor h = color;
            h.setAlphaF(0.55 * level);
            halo.setColorAt(0.3, h);
            h.setAlphaF(0);
            halo.setColorAt(1, h);
            p->setBrush(halo);
            p->drawEllipse(c, r * 2.4, r * 2.4);
        }
        p->setBrush(QColor(12, 12, 13));
        p->drawEllipse(c, r + 1.2, r + 1.2);
        const QColor off = color.darker(430);
        const QColor on(int(off.red() + level * (color.red() - off.red())),
                        int(off.green() + level * (color.green() - off.green())),
                        int(off.blue() + level * (color.blue() - off.blue())));
        QRadialGradient lens(c, r, c - QPointF(r * 0.3, r * 0.35));
        lens.setColorAt(0, on.lighter(level > 0.5 ? 170 : 150));
        lens.setColorAt(0.6, on);
        lens.setColorAt(1, on.darker(140));
        p->setBrush(lens);
        p->drawEllipse(c, r, r);
        p->setBrush(QColor(255, 255, 255, 110));
        p->drawEllipse(c - QPointF(r * 0.3, r * 0.4), r * 0.28, r * 0.2);
        p->restore();
    }

    // The color of a level in dB
    static QColor levelColor(double dB)
    {
        if (dB <= -10) return QColor(60, 215, 80);
        if (dB <= -6)  return QColor(165, 225, 45);
        if (dB <= -3)  return QColor(245, 215, 40);
        if (dB <= 0)   return QColor(255, 150, 30);
        return QColor(255, 50, 40);
    }

    // The arrow of a menu or of a numerical entry
    static void paintArrow(QPainter* p, const QPointF& c, qreal s, bool up, const QColor& color)
    {
        const qreal d = up ? -s : s;
        QPolygonF t;
        t << QPointF(c.x() - s, c.y() - d / 2) << QPointF(c.x() + s, c.y() - d / 2) << QPointF(c.x(), c.y() + d / 2);
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(Qt::NoPen);
        p->setBrush(color);
        p->drawPolygon(t);
        p->restore();
    }
};

/**
 * The modules of a synthesizer rack: light panels screwed on their rails, black knobs with
 * a white line, sliders with the same line on their cap, round buttons, lit keys, black displays. Flat
 * drawings, where hwLook imitates the materials.
 */
struct modLook
{
    // the width unit of the modules, the height of a rail, the space on both sides of a control
    enum { kHP = 15, kRail = 15, kPad = 7 };

    static QColor light()   { return QColor(255, 205, 40); }
    static QColor display() { return QColor(18, 18, 20); }

    // The colors of the panels depend on their level only: 0 for a module, 1 for a group printed
    // on it, 2 for a group of this group... Each level is 5% darker than the one around it.
    // They are plain and opaque, the same everywhere
    static QColor area(int level)
    {
        const double k = std::pow(0.95, level);
        return QColor(qRound(233 * k), qRound(233 * k), qRound(231 * k));
    }

    // The area of a group, a little narrower than the one around it. It stays in the space on
    // both sides of the controls, that no group enlarges
    static void paintArea(QPainter* p, const QRectF& r, int level)
    {
        const int d = qMin(2 * level, kPad - 1);
        p->setPen(Qt::NoPen);
        p->setBrush(area(level));
        p->drawRoundedRect(r.adjusted(d, 0, -d, 0), 6, 6);
    }

    static void ellipse(QPainter* p, const QPointF& c, qreal r, const QBrush& b)
    {
        p->setPen(Qt::NoPen);
        p->setBrush(b);
        p->drawEllipse(c, r, r);
    }

    // The soft shadow of a round control
    static void shadow(QPainter* p, const QPointF& c, qreal r)
    {
        const QPointF   d = c + QPointF(0, r * 0.14);
        QRadialGradient g(d, r * 1.14);
        g.setColorAt(0.75, QColor(0, 0, 0, 100));
        g.setColorAt(1.0, QColor(0, 0, 0, 0));
        ellipse(p, d, r * 1.14, g);
    }

    // The marks printed around the knobs and along the sliders
    static QPen scalePen(bool major, bool active)
    {
        QColor c = active ? hwLook::focus() : hwLook::ink();
        c.setAlpha(major ? 200 : 115);
        return QPen(c, major ? 1.3 : 1, Qt::SolidLine, Qt::FlatCap);
    }

    // A rail and its threaded holes, one per width unit
    static void paintRail(QPainter* p, int y, int width)
    {
        p->fillRect(QRect(0, y, width, kRail), QColor(172, 174, 178));
        p->fillRect(QRect(0, y, width, 1), QColor(214, 216, 219));
        p->fillRect(QRect(0, y + kRail - 1, width, 1), QColor(92, 93, 97));
        p->setRenderHint(QPainter::Antialiasing, true);
        for (int x = kHP / 2; x < width; x += kHP) ellipse(p, QPointF(x + 0.5, y + kRail / 2.0), 3.2, QColor(38, 38, 41));
    }

    static void paintScrew(QPainter* p, const QPointF& c, qreal angle)
    {
        ellipse(p, c + QPointF(0, 0.8), 5.6, QColor(0, 0, 0, 70));
        ellipse(p, c, 5.2, QColor(150, 152, 157));
        ellipse(p, c, 4.5, QColor(218, 220, 223));
        p->save();
        p->translate(c);
        p->rotate(angle);
        p->setPen(QPen(QColor(78, 79, 84), 1.7, Qt::SolidLine, Qt::FlatCap));
        p->drawLine(QPointF(-2.9, 0), QPointF(2.9, 0));
        p->drawLine(QPointF(0, -2.9), QPointF(0, 2.9));
        p->restore();
    }

    // The front panel of a module
    static void paintPanel(QPainter* p, const QRect& r)
    {
        p->setRenderHint(QPainter::Antialiasing, false);
        p->fillRect(r, area(0));
        p->fillRect(QRect(r.left(), r.top(), r.width(), 1), QColor(255, 255, 255));
        p->fillRect(QRect(r.left(), r.top(), 1, r.height()), QColor(255, 255, 255));
        p->fillRect(QRect(r.right(), r.top(), 1, r.height()), QColor(150, 150, 150));
        p->fillRect(QRect(r.left(), r.bottom(), r.width(), 1), QColor(150, 150, 150));
        p->setRenderHint(QPainter::Antialiasing, true);
        const int dx = kHP, dy = 8;
        paintScrew(p, QPointF(r.left() + dx, r.top() + dy), 20);
        paintScrew(p, QPointF(r.right() - dx, r.top() + dy), 65);
        paintScrew(p, QPointF(r.left() + dx, r.bottom() - dy), -10);
        paintScrew(p, QPointF(r.right() - dx, r.bottom() - dy), 40);
    }

    // A knob of radius R centered on the origin
    static void paintKnob(QPainter* p, qreal R, double v, bool active)
    {
        const qreal angle = -150 + 300 * v;
        const qreal r = R * 0.76;
        shadow(p, QPointF(0, 0), r);
        // the printed scale: ten divisions, halved around a large knob
        const int n = (R > 40) ? 20 : 10;
        for (int i = 0; i <= n; i++) {
            const bool  major = (i % (n / 2) == 0);
            const bool  half  = (n == 20) && (i % 2 == 1);
            const qreal len   = (major ? 4.2 : (half ? 2 : 3)) * std::sqrt(R / 30);
            p->save();
            p->rotate(-150 + 300.0 * i / n);
            p->setPen(scalePen(major, active));
            p->drawLine(QPointF(0, -r - 2.2), QPointF(0, -r - 2.2 - len));
            p->restore();
        }
        ellipse(p, QPointF(0, 0), r, QColor(16, 16, 18));
        QLinearGradient side(0, -r, 0, r);
        side.setColorAt(0, QColor(88, 89, 94));
        side.setColorAt(0.5, QColor(44, 44, 48));
        side.setColorAt(1, QColor(28, 28, 31));
        ellipse(p, QPointF(0, 0), r - 1, side);
        QLinearGradient face(0, -r * 0.8, 0, r * 0.8);
        face.setColorAt(0, QColor(42, 42, 46));
        face.setColorAt(1, QColor(58, 58, 63));
        ellipse(p, QPointF(0, 0), r * 0.8, face);
        p->save();
        p->rotate(angle);
        p->setPen(QPen(QColor(255, 255, 255), qMax(qreal(2), R * 0.095), Qt::SolidLine, Qt::FlatCap));
        p->drawLine(QPointF(0, -r + 0.5), QPointF(0, -r * 0.32));
        p->restore();
    }

    // A vertical fader: the ends a (maximum) and b of the travel, the place pos of the cap.
    // The painter is turned for a horizontal one: down is given for the shadow
    static void paintFader(QPainter* p, qreal c, qreal a, qreal b, qreal pos, qreal len, const QPointF& down, bool active)
    {
        for (int i = 0; i <= 10; i++) {
            const bool  major = (i % 5 == 0);
            const qreal y = a + (b - a) * i / 10;
            p->setPen(scalePen(major, active));
            p->drawLine(QPointF(c - (major ? 16 : 14), y), QPointF(c - 11, y));
            p->drawLine(QPointF(c + 11, y), QPointF(c + (major ? 16 : 14), y));
        }
        // the rail: a shallow cut in the panel, whose upper edge casts a small shadow
        const QRectF rail(c - 6, a - len / 2 - 4, 12, b - a + len + 7);
        QPainterPath cut, below;
        cut.addRoundedRect(rail, 5, 5);
        below.addRoundedRect(rail.translated(down), 5, 5);
        p->setPen(Qt::NoPen);
        p->fillPath(below.subtracted(cut), QColor(255, 255, 255, 230));
        p->fillPath(cut, QColor(0, 0, 0, 13));
        for (int i = 1; i <= 3; i++) {
            QPainterPath lit;
            lit.addRoundedRect(rail.adjusted(0.35 * i, 0.35 * i, -0.35 * i, -0.35 * i).translated(down * (0.65 * i)), 5, 5);
            p->fillPath(cut.subtracted(lit), QColor(0, 0, 0, 26));
        }
        p->setBrush(QColor(74, 75, 80));
        p->drawRoundedRect(QRectF(c - 1.5, a - 3, 3, b - a + 6), 1.5, 1.5);
        // the cap, its grips and its white line
        const QRectF r(c - 11, pos - len / 2, 22, len);
        p->setBrush(QColor(0, 0, 0, 45));
        p->drawRoundedRect(r.translated(down * 3).adjusted(-0.7, -0.7, 0.7, 0.7), 4, 4);
        p->setBrush(QColor(0, 0, 0, 60));
        p->drawRoundedRect(r.translated(down * 1.7), 3.5, 3.5);
        p->setBrush(QColor(20, 20, 22));
        p->drawRoundedRect(r, 3.5, 3.5);
        // the light falls from above, whatever the direction of the slider
        const QPointF   edge = down * ((down.y() > 0) ? len / 2 : 11);
        QLinearGradient g(r.center() - edge, r.center() + edge);
        g.setColorAt(0, QColor(96, 97, 102));
        g.setColorAt(0.5, QColor(62, 63, 67));
        g.setColorAt(1, QColor(44, 44, 48));
        p->setBrush(g);
        p->drawRoundedRect(r.adjusted(1, 1, -1, -1), 2.7, 2.7);
        for (int i = 0; i < 2; i++) {
            const qreal d = 5.5 + 3 * i;
            p->setPen(QPen(QColor(16, 16, 18, 170), 1));
            p->drawLine(QPointF(c - 7, pos - d), QPointF(c + 7, pos - d));
            p->drawLine(QPointF(c - 7, pos + d), QPointF(c + 7, pos + d));
        }
        p->setPen(Qt::NoPen);
        p->fillRect(QRectF(c - 8, pos - 1.4, 16, 2.8), QColor(255, 255, 255));
    }

    // A round button and its light
    static void paintButton(QPainter* p, const QPointF& c, qreal r, bool on, bool active, const QColor& color)
    {
        shadow(p, c, r);
        ellipse(p, c, r, active ? hwLook::focus() : QColor(120, 122, 127));
        ellipse(p, c, r - 1.3, QColor(26, 26, 29));
        if (on) {
            QRadialGradient halo(c, r * 1.28);
            QColor h = color;
            h.setAlpha(190);
            halo.setColorAt(0.75, h);
            h.setAlpha(0);
            halo.setColorAt(1, h);
            ellipse(p, c, r * 1.28, halo);
        }
        QRadialGradient g(c - QPointF(0, r * 0.3), r * 1.3);
        g.setColorAt(0, on ? color.lighter(135) : QColor(250, 250, 250));
        g.setColorAt(1, on ? color : QColor(188, 189, 193));
        ellipse(p, c, r * 0.72, g);
    }

    // A square key, that a light behind it fills when it is on
    static void paintKey(QPainter* p, const QPointF& c, bool on, bool active, const QColor& color)
    {
        const QRectF r(c.x() - 12, c.y() - 12, 24, 24);
        p->setPen(Qt::NoPen);
        for (int i = 3; i > 0; i--) {
            p->setBrush(QColor(0, 0, 0, 26));
            p->drawRoundedRect(r.adjusted(-i * 0.6, 1, i * 0.6, 1 + i), 5, 5);
        }
        for (int i = 4; on && i > 0; i--) {
            QColor halo = color;
            halo.setAlpha(40);
            p->setBrush(halo);
            p->drawRoundedRect(r.adjusted(-i, -i, i, i), 5 + i, 5 + i);
        }
        p->setBrush(active ? hwLook::focus() : QColor(120, 122, 127));
        p->drawRoundedRect(r, 5, 5);
        p->setBrush(QColor(26, 26, 29));
        p->drawRoundedRect(r.adjusted(1.2, 1.2, -1.2, -1.2), 4, 4);
        const QRectF k = r.adjusted(3.2, 3.2, -3.2, -3.2);
        if (on) {
            QRadialGradient g(k.center(), 13);
            g.setColorAt(0, color.lighter(140));
            g.setColorAt(1, color);
            p->setBrush(g);
        } else {
            QLinearGradient g(k.topLeft(), k.bottomLeft());
            g.setColorAt(0, QColor(112, 113, 118));
            g.setColorAt(1, QColor(70, 71, 76));
            p->setBrush(g);
        }
        p->drawRoundedRect(k, 2.6, 2.6);
        p->setBrush(QColor(255, 255, 255, on ? 90 : 36));
        p->drawRoundedRect(QRectF(k.left() + 1, k.top() + 1, k.width() - 2, 2), 1, 1);
    }
};

/**
 * A group: a printed frame, interrupted by the title. The first group has no frame,
 * its title is the name of the unit.
 *
 * In a synthesizer rack a group is the rack itself, one of its modules, or a tinted area
 * printed on a module or on the area of another group, darker at each level.
 */
class hwGroup : public QWidget
{

protected:

    QString fTitle;
    bool    fUnit;
    bool    fRack;      // it contains modules
    bool    fModule;
    int     fLevel;     // 1 for a group of a module, 2 for a group of this group...

    QFont titleFont() const
    {
        if (fModule) return hwLook::font(14, true, 0.5);
        if (fRack) return hwLook::font(14, true, 2);
        if (hwLook::modular()) return hwLook::font(12, true);
        return fUnit ? hwLook::font(17, true, 2.5) : hwLook::font(11, true, 1);
    }

    void paintModular(QPainter* p)
    {
        p->setFont(titleFont());
        if (fRack) {
            p->setPen(QColor(205, 206, 210));
            p->drawText(QRect(0, 0, width(), 24), Qt::AlignCenter, fTitle);
        } else if (fModule) {
            modLook::paintPanel(p, rect());
            p->setPen(hwLook::ink());
            p->drawText(QRect(0, 14, width(), 24), Qt::AlignCenter, fTitle);
        } else {
            modLook::paintArea(p, rect(), fLevel);
            p->setPen(hwLook::ink());
            p->drawText(QRect(0, fLevel > 1 ? 3 : 5, width(), 17), Qt::AlignCenter, fTitle);
        }
    }

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (hwLook::modular()) {
            paintModular(&p);
            return;
        }
        const QFont f = titleFont();
        p.setFont(f);
        const int tw = hwLook::textWidth(f, fTitle);
        if (fUnit) {
            // engraved: the lower edge of the letters catches the light
            const QRect r(0, 0, width(), 26);
            p.setPen(QColor(0, 0, 0, 200));
            p.drawText(r.translated(0, -1), Qt::AlignCenter, fTitle);
            p.setPen(hwLook::ink());
            p.drawText(r, Qt::AlignCenter, fTitle);
            return;
        }
        const qreal   top = fTitle.isEmpty() ? 1.5 : 8.5;
        const QRectF  r(1.5, top, width() - 3, height() - top - 1.5);
        const qreal   x0 = (width() - tw) / 2.0;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 38));
        p.drawRoundedRect(r, 6, 6);
        if (!fTitle.isEmpty()) {
            QPainterPath all, gap;
            all.addRect(QRectF(rect()));
            gap.addRect(QRectF(x0 - 7, 0, tw + 14, 17));
            p.setClipPath(all.subtracted(gap));
        }
        p.setPen(QPen(hwLook::faint(), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r, 6, 6);
        p.setClipping(false);
        p.setPen(hwLook::ink());
        p.drawText(QRectF(x0 - 7, 0, tw + 14, 17), Qt::AlignCenter, fTitle);
    }

public:

    hwGroup(const QString& title, bool unit, QWidget* parent = 0) : QWidget(parent), fTitle(title), fUnit(unit), fRack(false), fModule(false), fLevel(1)
    {
        if (unit) {
            setContentsMargins(4, 32, 4, 2);
        } else if (hwLook::modular()) {
            setContentsMargins(0, title.isEmpty() ? 9 : 27, 0, 9);
        } else {
            setContentsMargins(9, title.isEmpty() ? 9 : 22, 9, 9);
        }
    }

    bool isModule() const { return fModule; }

    void setModule()
    {
        fModule = true;
        setContentsMargins(5, fTitle.isEmpty() ? 22 : 44, 5, 24);
    }

    void setLevel(int level)
    {
        fLevel = level;
        if (level > 1) setContentsMargins(0, fTitle.isEmpty() ? 0 : 24, 0, 6);
    }

    void setRack()
    {
        fRack = true;
        setContentsMargins(0, fTitle.isEmpty() ? 0 : 30, 0, 0);
        layout()->setSpacing(1);
    }

    // the width that the title asks for
    int titleWidth() const
    {
        return fTitle.isEmpty() ? 0 : hwLook::textWidth(titleFont(), fTitle) + (fModule ? 24 : 40);
    }

    // the size of the content, at least the width of the title
    virtual QSize sizeHint() const { return widen(QWidget::sizeHint()); }
    virtual QSize minimumSizeHint() const { return widen(QWidget::minimumSizeHint()); }

private:

    QSize widen(const QSize& size) const
    {
        QSize res = size.expandedTo(QSize(hwLook::textWidth(titleFont(), fTitle) + (fModule ? 24 : 40), 0));
        if (fModule) res.setWidth((res.width() + modLook::kHP - 1) / modLook::kHP * modLook::kHP);
        return res;
    }
};

/**
 * A knob: a knurled black skirt with a white index, under a spun aluminium cap.
 * It turns by 300 degrees, the angle that QDial gives to the mouse.
 */
class hwKnob : public QDial
{

protected:

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal   side = qMin(width(), height());
        const qreal   R = side / 2;
        const double  v = (maximum() > minimum()) ? double(sliderPosition() - minimum()) / (maximum() - minimum()) : 0;
        p.translate(width() / 2.0, height() / 2.0);

        // the printed scale
        const bool active = hasFocus() || isSliderDown();
        if (hwLook::modular()) {
            modLook::paintKnob(&p, R, v, active);
            return;
        }
        for (int i = 0; i <= 10; i++) {
            const bool major = (i % 5 == 0);
            p.save();
            p.rotate(-150 + 30 * i);
            p.setPen(QPen(active ? hwLook::amber() : (major ? hwLook::ink() : hwLook::faint()), major ? 1.6 : 1.1));
            p.drawLine(QPointF(0, -R * 0.98), QPointF(0, -R * (major ? 0.82 : 0.86)));
            p.restore();
        }

        // the shadow on the panel
        const qreal skirt = R * 0.74;
        const qreal cap   = R * 0.52;
        QRadialGradient shadow(QPointF(0, R * 0.16), skirt * 1.22);
        shadow.setColorAt(0.70, QColor(0, 0, 0, 170));
        shadow.setColorAt(1.00, QColor(0, 0, 0, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(shadow);
        p.drawEllipse(QPointF(0, R * 0.16), skirt * 1.22, skirt * 1.22);

        // the skirt and its knurls
        QLinearGradient body(0, -skirt, 0, skirt);
        body.setColorAt(0, QColor(86, 87, 91));
        body.setColorAt(0.4, QColor(38, 38, 41));
        body.setColorAt(1, QColor(14, 14, 16));
        p.setBrush(body);
        p.drawEllipse(QPointF(0, 0), skirt, skirt);
        p.save();
        p.rotate(-150 + 300 * v);
        p.setPen(QPen(QColor(0, 0, 0, 150), qMax(qreal(0.8), R * 0.035)));
        const int knurls = 36;
        for (int i = 0; i < knurls; i++) {
            if (i > 0) p.drawLine(QPointF(0, -skirt), QPointF(0, -skirt * 0.86));
            p.rotate(360.0 / knurls);
        }
        // the index
        p.setPen(QPen(QColor(250, 249, 244), qMax(qreal(1.8), R * 0.085), Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(0, -skirt * 0.98), QPointF(0, -cap));
        p.restore();

        // the cap: the reflections of spun metal do not turn with the knob
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 130));
        p.drawEllipse(QPointF(0, R * 0.03), cap * 1.07, cap * 1.07);
        QConicalGradient spun(QPointF(0, 0), 20);
        const int shades[9] = {150, 226, 158, 120, 170, 222, 150, 112, 150};
        for (int i = 0; i < 9; i++) spun.setColorAt(i / 8.0, QColor(shades[i], shades[i] + 1, shades[i] + 4));
        p.setBrush(spun);
        p.drawEllipse(QPointF(0, 0), cap, cap);
        QLinearGradient rim(0, -cap, 0, cap);
        rim.setColorAt(0, QColor(255, 255, 255, 200));
        rim.setColorAt(1, QColor(0, 0, 0, 120));
        p.setPen(QPen(QBrush(rim), 1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(0, 0), cap - 0.5, cap - 0.5);
        // the notch of the cap
        p.rotate(-150 + 300 * v);
        p.setPen(QPen(QColor(24, 24, 27), qMax(qreal(1.6), R * 0.075), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(0, -cap * 0.88), QPointF(0, -cap * 0.42));
    }

public:

    hwKnob(int side)
    {
        setFixedSize(side, side);
    }
};

/**
 * A fader: a slot in the panel, its printed scale and the cap. The style sheet sets
 * the size of the slot and of the cap, that the mouse uses too.
 */
class hwFader : public QSlider
{

protected:

    QRectF handleRect(int position) const
    {
        QStyleOptionSlider opt;
        initStyleOption(&opt);
        opt.sliderPosition = position;
        return QRectF(style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderHandle, this));
    }

    virtual void paintEvent(QPaintEvent*)
    {
        // the places of the cap: now, and at both ends
        const bool   vert   = (orientation() == Qt::Vertical);
        const QRectF handle = handleRect(sliderPosition());
        const QRectF first  = handleRect(minimum());
        const QRectF last   = handleRect(maximum());
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        // painted as a vertical fader, turned for a horizontal one
        qreal W = width(), pos = handle.center().y(), a = last.center().y(), b = first.center().y(), len = handle.height();
        if (!vert) {
            // the top of the vertical one is the right of the horizontal one
            W = height();
            p.translate(width(), 0);
            p.rotate(90);
            pos = width() - handle.center().x();
            a   = width() - last.center().x();
            b   = width() - first.center().x();
            len = handle.width();
        }
        const qreal c = W / 2;
        if (hwLook::modular()) {
            modLook::paintFader(&p, c, a, b, pos, len, vert ? QPointF(0, 1) : QPointF(1, 0), hasFocus() || isSliderDown());
            return;
        }

        // the scale
        for (int i = 0; i <= 10; i++) {
            const bool  major = (i % 5 == 0);
            const qreal y = a + (b - a) * i / 10;
            const qreal d = major ? 9 : 6;
            p.setPen(QPen(major ? hwLook::ink() : hwLook::faint(), major ? 1.4 : 1));
            p.drawLine(QPointF(c - 7 - d, y), QPointF(c - 7, y));
            p.drawLine(QPointF(c + 7, y), QPointF(c + 7 + d, y));
        }
        hwLook::paintRecess(&p, QRectF(c - 3, a - len / 2, 6, b - a + len), 3, QColor(6, 6, 7));

        // the cap and its shadow
        const qreal  w = 24;
        const QRectF r(c - w / 2, pos - len / 2 + 1, w, len - 2);
        p.setPen(Qt::NoPen);
        for (int i = 4; i > 0; i--) {
            p.setBrush(QColor(0, 0, 0, 38));
            p.drawRoundedRect(r.adjusted(-i * 0.7, 2 - i * 0.4, i * 0.7, 2 + i), 4, 4);
        }
        QLinearGradient body(r.topLeft(), r.bottomLeft());
        body.setColorAt(0.00, QColor(150, 152, 156));
        body.setColorAt(0.10, QColor(98, 99, 103));
        body.setColorAt(0.46, QColor(34, 34, 37));
        body.setColorAt(0.54, QColor(52, 52, 56));
        body.setColorAt(0.90, QColor(104, 105, 110));
        body.setColorAt(1.00, QColor(30, 30, 33));
        p.setBrush(body);
        p.drawRoundedRect(r, 3, 3);
        p.setPen(QPen(QColor(0, 0, 0, 90), 1));
        for (int i = 1; i <= 3; i++) {
            const qreal d = len * (0.12 + 0.09 * i);
            p.drawLine(QPointF(r.left() + 2, pos - d), QPointF(r.right() - 2, pos - d));
            p.drawLine(QPointF(r.left() + 2, pos + d), QPointF(r.right() - 2, pos + d));
        }
        p.setPen(QPen(hasFocus() || isSliderDown() ? hwLook::amber() : QColor(250, 249, 244), 2));
        p.drawLine(QPointF(r.left() + 1, pos), QPointF(r.right() - 1, pos));
    }

public:

    hwFader(Qt::Orientation o) : QSlider(o)
    {
        if (o == Qt::Vertical) {
            setMinimumSize(44, 170);
            // it shares the height of a column with the meters, that are not expanding
            if (hwLook::modular()) setSizePolicy(sizePolicy().horizontalPolicy(), QSizePolicy::Preferred);
        } else {
            setMinimumSize(170, 38);
        }
    }
};

/**
 * A control placed in a row of the modular look: its name on the line of the names, and
 * below it the control itself, on the axis of the row.
 */
struct hwCell
{
    // the height of the line of the names, the space below it, the space on both sides of a
    // control: it belongs to the control, so that a group does not add any
    enum { kTitle = 17, kGap = 2, kPad = modLook::kPad };

    virtual ~hwCell() {}
    virtual bool isTitled() const = 0;
    virtual void reserveTitle() = 0;            // an empty name, when another one of the row has a name
    // the heights of the control above and below its axis, 0 and 0 for one that is not on the
    // axis of the row
    struct Body
    {
        int fUp;
        int fDown;
        Body(int up, int down) : fUp(up), fDown(down) {}
        Body expandedTo(const Body& b) const { return Body(qMax(fUp, b.fUp), qMax(fDown, b.fDown)); }
    };
    virtual Body body() const = 0;
    // the heights of the row, at least the ones of the control
    virtual void setRow(const Body& row) = 0;
    // the space above the name, for the titles of the groups around, and below the control
    virtual void setSpace(int above, int below) = 0;

    // The width of the box of a control is even: once centered in the box, then with it in a
    // column, all the controls have the same axis, without any rounding between them
    static int evenWidth(int w) { return w + (w & 1); }

    // The name of any control, on the base line of the values
    static void paintTitle(QPainter* p, int y, int width, const QString& text, Qt::Alignment a = Qt::AlignHCenter)
    {
        p->setFont(hwLook::font(11, true));
        p->setPen(hwLook::ink());
        p->drawText(QRect(0, y, width, kTitle), a | Qt::AlignVCenter | Qt::TextDontClip, text);
    }
};

/**
 * The name of a control
 */
class hwTitle : public QWidget
{

protected:

    QString         fText;
    Qt::Alignment   fAlignment;

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        hwCell::paintTitle(&p, 0, width(), fText, fAlignment);
    }

public:

    hwTitle(const QString& text) : fText(text), fAlignment(Qt::AlignHCenter)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    void setAlignment(Qt::Alignment a) { fAlignment = a; }

    virtual QSize sizeHint() const { return QSize(hwLook::textWidth(hwLook::font(11, true), fText) + 2, hwCell::kTitle); }
    virtual QSize minimumSizeHint() const { return sizeHint(); }
};

/**
 * A push button, lit while it is pressed
 */
class hwButton : public QPushButton, public hwCell
{

protected:

    bool fTitled;
    Body fRow;
    int  fTop;
    int  fBottom;

    int top() const { return fTop + (fTitled ? kTitle + kGap : 0); }

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const bool   on = isDown() || isChecked();
        if (hwLook::modular()) {
            modLook::paintButton(&p, QPointF(width() / 2.0, top() + fRow.fUp), 14, on, hasFocus(), modLook::light());
            paintTitle(&p, fTop, width(), text());
            return;
        }
        const QRectF r  = QRectF(rect()).adjusted(3, 3, -3, -3);
        if (on) {
            p.setPen(Qt::NoPen);
            for (int i = 3; i > 0; i--) {
                p.setBrush(QColor(255, 176, 40, 34));
                p.drawRoundedRect(r.adjusted(-i, -i, i, i), 5 + i, 5 + i);
            }
        }
        hwLook::paintRecess(&p, r, 5, QColor(8, 8, 9));
        const QRectF    k = r.adjusted(2, 2, -2, -2);
        QLinearGradient g(k.topLeft(), k.bottomLeft());
        if (on) {
            g.setColorAt(0, QColor(255, 200, 90));
            g.setColorAt(0.5, QColor(255, 178, 45));
            g.setColorAt(1, QColor(225, 135, 15));
        } else {
            const int d = (underMouse() || hasFocus()) ? 14 : 0;
            g.setColorAt(0, QColor(104 + d, 105 + d, 109 + d));
            g.setColorAt(0.08, QColor(78 + d, 79 + d, 83 + d));
            g.setColorAt(1, QColor(48 + d, 48 + d, 52 + d));
        }
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(k, 3.5, 3.5);
        p.setFont(hwLook::font(11, true, 0.5));
        p.setPen(on ? QColor(50, 25, 0) : hwLook::ink());
        p.drawText(k, Qt::AlignCenter, text());
    }

public:

    hwButton(const QString& label) : QPushButton(label), fTitled(!label.isEmpty()), fRow(18, 18), fTop(0), fBottom(0)
    {
        setAttribute(Qt::WA_Hover, true);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    }

    virtual QSize sizeHint() const
    {
        if (hwLook::modular()) return QSize(evenWidth(qMax(36, hwLook::textWidth(hwLook::font(11, true), text())) + 2 * kPad), top() + fRow.fUp + fRow.fDown + fBottom);
        return QSize(qMax(64, hwLook::textWidth(hwLook::font(11, true, 0.5), text()) + 30), 36);
    }

    virtual QSize minimumSizeHint() const { return sizeHint(); }

    virtual bool isTitled() const { return fTitled; }
    virtual void reserveTitle() { fTitled = true; updateGeometry(); }
    virtual Body body() const { return fRow; }
    virtual void setRow(const Body& row) { fRow = fRow.expandedTo(row); updateGeometry(); }
    virtual void setSpace(int above, int below) { fTop = above; fBottom = below; updateGeometry(); }
};

/**
 * A toggle switch and its LED. In the modular look, a lit key: its name is above it, as for
 * the other controls, or on its right in a list of switches.
 */
class hwSwitch : public QCheckBox, public hwCell
{

protected:

    bool fNameAbove;
    bool fTitled;
    Body fRow;
    int  fTop;
    int  fBottom;

    int top() const { return fTop + (fTitled ? kTitle + kGap : 0); }

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const bool  on = isChecked();
        const qreal y  = height() / 2.0;
        if (hwLook::modular() && fNameAbove) {
            const QPointF c(width() / 2.0, top() + fRow.fUp);
            modLook::paintKey(&p, c, on, hasFocus(), QColor(255, 70, 50));
            paintTitle(&p, fTop, width(), text());
            return;
        }
        if (hwLook::modular()) {
            modLook::paintKey(&p, QPointF(kPad + 12, y), on, hasFocus(), QColor(255, 70, 50));
            p.setFont(hwLook::font(11, true));
            p.setPen(hwLook::ink());
            p.drawText(QRectF(kPad + 32, 0, width() - kPad - 32, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
            return;
        }
        hwLook::paintLed(&p, QPointF(12, y), 4.2, QColor(255, 60, 40), on ? 1 : 0);

        // the nut, then the lever, to the left or to the right
        const QPointF c(43, y);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 120));
        p.drawEllipse(c + QPointF(0, 1.5), 10.5, 10.5);
        QPolygonF nut;
        for (int i = 0; i < 6; i++) nut << c + QPointF(10 * std::cos(i * M_PI / 3), 10 * std::sin(i * M_PI / 3));
        QLinearGradient metal(c - QPointF(0, 10), c + QPointF(0, 10));
        metal.setColorAt(0, QColor(205, 207, 211));
        metal.setColorAt(1, QColor(98, 100, 105));
        p.setBrush(metal);
        p.drawPolygon(nut);
        p.setBrush(QColor(20, 20, 22));
        p.drawEllipse(c, 5.2, 5.2);
        const qreal     d = on ? 1 : -1;
        const QPointF   tip = c + QPointF(d * 14, 0);
        QLinearGradient lever(c - QPointF(0, 5), c + QPointF(0, 5));
        lever.setColorAt(0, QColor(250, 250, 252));
        lever.setColorAt(0.5, QColor(178, 180, 185));
        lever.setColorAt(1, QColor(88, 90, 95));
        QPainterPath bat;
        bat.moveTo(c + QPointF(0, -2.6));
        bat.lineTo(tip + QPointF(0, -4.6));
        bat.arcTo(QRectF(tip.x() - 4.6, tip.y() - 4.6, 9.2, 9.2), 90, -180 * d);
        bat.lineTo(c + QPointF(0, 2.6));
        bat.closeSubpath();
        p.setBrush(QColor(0, 0, 0, 110));
        p.drawPath(bat.translated(0, 2.5));
        p.setBrush(lever);
        p.drawPath(bat);

        p.setFont(hwLook::font(11, true));
        p.setPen(hasFocus() ? hwLook::focus() : hwLook::ink());
        p.drawText(QRectF(68, 0, width() - 68, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
    }

    virtual bool hitButton(const QPoint& pos) const { return rect().contains(pos); }

public:

    hwSwitch(const QString& label) : QCheckBox(label), fNameAbove(false), fTitled(!label.isEmpty()), fRow(16, 16), fTop(0), fBottom(0)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    virtual QSize sizeHint() const
    {
        if (fNameAbove) return QSize(evenWidth(qMax(32, hwLook::textWidth(hwLook::font(11, true), text())) + 2 * kPad), top() + fRow.fUp + fRow.fDown + fBottom);
        if (hwLook::modular()) return QSize(2 * kPad + 34 + hwLook::textWidth(hwLook::font(11, true), text()), 34);
        return QSize(72 + hwLook::textWidth(hwLook::font(11, true), text()), 30);
    }

    virtual QSize minimumSizeHint() const { return sizeHint(); }

    void setNameAbove()
    {
        fNameAbove = true;
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        updateGeometry();
    }

    virtual bool isTitled() const { return fTitled; }
    virtual void reserveTitle() { fTitled = true; updateGeometry(); }
    virtual Body body() const { return fRow; }
    virtual void setRow(const Body& row) { fRow = fRow.expandedTo(row); updateGeometry(); }
    virtual void setSpace(int above, int below) { fTop = above; fBottom = below; updateGeometry(); }
};

/**
 * One of the positions of a selector: a small key with its LED
 */
class hwRadio : public QRadioButton
{

protected:

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal  y = height() / 2.0;
        if (hwLook::modular()) {
            modLook::ellipse(&p, QPointF(12, y), 7.5, hasFocus() ? hwLook::focus() : QColor(120, 122, 127));
            modLook::ellipse(&p, QPointF(12, y), 6.4, QColor(26, 26, 29));
            hwLook::paintLed(&p, QPointF(12, y), 3.6, modLook::light(), isChecked() ? 1 : 0);
            p.setFont(hwLook::font(11));
            p.setPen(hwLook::ink());
            p.drawText(QRectF(26, 0, width() - 26, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
            return;
        }
        const QRectF r(2, y - 8, 24, 16);
        hwLook::paintRecess(&p, r, 3.5, QColor(8, 8, 9));
        QLinearGradient g(r.topLeft(), r.bottomLeft());
        g.setColorAt(0, QColor(98, 99, 103));
        g.setColorAt(1, QColor(50, 50, 54));
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawRoundedRect(r.adjusted(1.5, 1.5, -1.5, -1.5), 2.5, 2.5);
        hwLook::paintLed(&p, r.center(), 2.8, hwLook::amber(), isChecked() ? 1 : 0);
        p.setFont(hwLook::font(11));
        p.setPen(hasFocus() ? hwLook::focus() : hwLook::ink());
        p.drawText(QRectF(33, 0, width() - 33, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
    }

    virtual bool hitButton(const QPoint& pos) const { return rect().contains(pos); }

public:

    hwRadio(const QString& label, QWidget* parent) : QRadioButton(label, parent) {}

    virtual QSize sizeHint() const
    {
        return QSize(40 + hwLook::textWidth(hwLook::font(11), text()), 22);
    }

    virtual QSize minimumSizeHint() const { return sizeHint(); }
};

/**
 * A numerical entry: an amber readout with its two arrows
 */
class hwSpinBox : public QDoubleSpinBox
{

protected:

    virtual void paintEvent(QPaintEvent* e)
    {
        QDoubleSpinBox::paintEvent(e);
        QPainter     p(this);
        const qreal  x = width() - 10;
        hwLook::paintArrow(&p, QPointF(x, height() * 0.30), 3.5, true, hwLook::amber());
        hwLook::paintArrow(&p, QPointF(x, height() * 0.70), 3.5, false, hwLook::amber());
    }
};

/**
 * A column or a row of LEDs behind a dark glass, with its printed scale
 */
class hwMeter : public AbstractDisplay
{

protected:

    bool fVertical;
    bool fdB;

public:

    // width of the glass, step of the LEDs, margin at both ends, place of the texts of the
    // scale, width of a sign
    enum { kBar = 14, kPitch = 5, kEnd = 6, kMark = 7, kSign = 5 };

protected:

    // The position of a value, 0..1
    double position(double v) const
    {
        const double lo = fdB ? dB2Scale(fMin) : fMin;
        const double hi = fdB ? dB2Scale(fMax) : fMax;
        const double x  = fdB ? dB2Scale(FAUSTFLOAT(v)) : v;
        return (hi != lo) ? qBound(0.0, (x - lo) / (hi - lo), 1.0) : 0.0;
    }

    // The width of the column of the signs, 0 without any, and the one of the numbers
    int fSigns;
    int fNumbers;

    static QString number(double v) { return QString::number(std::fabs(v), 'g', 4); }

    bool hasSign(double v) const { return v < 0 || (fdB && v > 0); }

    void addMark(double v)
    {
        if (hasSign(v)) fSigns = kSign + 2;
        fNumbers = qMax(fNumbers, hwLook::textWidth(hwLook::font(9), number(v)));
    }

    // The strokes of small digits are smoothed, and look paler than a plain line of the same
    // color: their mean opacity on this screen, 0..1
    static double textOpacity(double ratio)
    {
        static double last = 0, res = 1;
        if (ratio == last) return res;
        last = ratio;
        QImage img(int(80 * ratio), int(16 * ratio), QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        QPainter p(&img);
        p.scale(ratio, ratio);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setFont(hwLook::font(9));
        p.setPen(Qt::black);
        p.drawText(QPointF(2, 12), "0123456789");
        p.end();
        double sum = 0, squares = 0;
        for (int y = 0; y < img.height(); y++) {
            for (int x = 0; x < img.width(); x++) {
                const double a = qAlpha(img.pixel(x, y)) / 255.0;
                sum += a;
                squares += a * a;
            }
        }
        res = (sum > 0) ? squares / sum : 1;
        return res;
    }

    // A sign whose horizontal line is at the height y, exactly
    static void paintSign(QPainter* p, double x, double y, bool plus, const QColor& color)
    {
        p->fillRect(QRectF(x, y - 0.5, kSign, 1), color);
        if (plus) {
            p->fillRect(QRectF(x + kSign / 2.0 - 0.5, y - kSign / 2.0, 1, (kSign - 1) / 2.0), color);
            p->fillRect(QRectF(x + kSign / 2.0 - 0.5, y + 0.5, 1, (kSign - 1) / 2.0), color);
        }
    }

    // A mark, its sign and its number, of the same color. Along a vertical meter: a column of
    // marks, a column of signs in line with them, a column of numbers aligned on their left
    void paintMark(QPainter* p, double v, double length, std::vector<double>& used) const
    {
        const double  pos    = position(v) * length;
        const QString text   = number(v);
        const double  digits = hwLook::textWidth(hwLook::font(9), text);
        const double  sign   = hasSign(v) ? kSign + 2 : 0;
        const double  size   = fVertical ? 10 : digits + 2 * sign + 6;
        for (size_t i = 0; i + 1 < used.size(); i += 2) {
            if (std::fabs(used[i] - pos) < (used[i + 1] + size) / 2) return;
        }
        used.push_back(pos);
        used.push_back(size);
        QColor color = hwLook::ink();
        color.setAlpha(165);
        p->setPen(color);
#if QT_VERSION >= 0x050600
        const double ratio = devicePixelRatioF();
#else
        const double ratio = 1;
#endif
        // the marks and the signs, as dark as the numbers
        color.setAlpha(qRound(165 * textOpacity(ratio)));
        const double high = QFontMetricsF(hwLook::font(9)).tightBoundingRect("0").height();
        if (fVertical) {
            // the middle of a pixel, for sharp lines
            const double y = std::floor(height() - kEnd - pos) + 0.5;
            const double x = kBar + kMark;
            p->fillRect(QRectF(kBar, y - 0.5, 3, 1), color);
            if (sign > 0) paintSign(p, x, y, v > 0, color);
            p->drawText(QPointF(x + fSigns, y + high / 2), text);
        } else {
            // the number is centered on its mark, the sign is before it. The ends stay inside
            const double x    = std::floor(kEnd + pos) + 0.5;
            const double left = qBound(sign, x - digits / 2, width() - digits);
            const double y    = kBar + 11.5;
            p->fillRect(QRectF(x - 0.5, kBar, 1, 3), color);
            if (sign > 0) paintSign(p, std::floor(left - sign), y, v > 0, color);
            p->drawText(QPointF(left, y + high / 2), text);
        }
    }

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter     p(this);
        const int    total  = fVertical ? height() : width();
        const double length = total - 2 * kEnd;
        if (fVertical && hwLook::modular()) p.translate((width() - kBar) / 2, 0);
        hwLook::paintRecess(&p, fVertical ? QRectF(0, 0, kBar, total) : QRectF(0, 0, total, kBar), 3, QColor(9, 9, 10));

        // the LEDs: one is lit when the value reaches its middle
        const int    n    = (std::max)(1, int(length / kPitch));
        const double step = length / n;
        const double lit  = (fValue > fMin) ? position(fValue) : -1;
        for (int i = 0; i < n; i++) {
            const double x = (i + 0.5) / n;
            QColor       c = hwLook::amber();
            if (fdB) c = hwLook::levelColor(level(x));
            const bool   on = (lit >= x);
            const double a  = kEnd + i * step + 0.5;
            const QRectF r  = fVertical ? QRectF(3, total - a - step + 1, kBar - 6, step - 1) : QRectF(a, 3, step - 1, kBar - 6);
            if (on) {
                QColor halo = c;
                halo.setAlpha(60);
                p.fillRect(r.adjusted(-1.5, -1, 1.5, 1), halo);
                p.fillRect(r, c);
                p.fillRect(fVertical ? r.adjusted(2, 0, -2, 0) : r.adjusted(0, 2, 0, -2), c.lighter(130));
            } else {
                p.fillRect(r, c.darker(520));
            }
        }

        // the scale
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setFont(hwLook::font(9));
        p.setPen(hwLook::ink());
        std::vector<double> used;
        if (fdB) {
            if (fMin <= 0 && fMax >= 0) paintMark(&p, 0, length, used);
            paintMark(&p, fMax, length, used);
            paintMark(&p, fMin, length, used);
            for (double v = -10; v > fMin; v -= 10) paintMark(&p, v, length, used);
            for (double v = -6; v < fMax; v += 3) if (v > fMin) paintMark(&p, v, length, used);
        } else {
            paintMark(&p, fMin, length, used);
            paintMark(&p, fMax, length, used);
            paintMark(&p, (double(fMin) + fMax) / 2, length, used);
        }
    }

    // The level in dB of a position: the inverse of the increasing function position
    double level(double x) const
    {
        double lo = fMin, hi = fMax;
        for (int i = 0; i < 20; i++) {
            const double m = (lo + hi) / 2;
            if (position(m) < x) lo = m; else hi = m;
        }
        return (lo + hi) / 2;
    }

public:

    hwMeter(FAUSTFLOAT lo, FAUSTFLOAT hi, bool vertical, bool dB) : AbstractDisplay(lo, hi), fVertical(vertical), fdB(dB), fSigns(0), fNumbers(0)
    {
        addMark(lo);
        addMark(hi);
        if (!dB) addMark((double(lo) + hi) / 2);
        if (dB && lo < -10) addMark(-10);
        if (vertical) {
            setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
            setMinimumHeight(100);
        } else {
            setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            setMinimumWidth(100);
        }
    }

    virtual QSize sizeHint() const
    {
        if (!fVertical) return QSize(220, kBar + 18);
        const int scale = kMark + fSigns + fNumbers + 1;
        // in the modular look the bar is on the vertical axis of the control, as the slot of a
        // slider: the same space on both sides of it
        return QSize(kBar + (hwLook::modular() ? 2 : 1) * scale, 170);
    }
};

/**
 * A round LED, whose light, or color for a level in dB, follows the value
 */
class hwLed : public AbstractDisplay
{

protected:

    bool fdB;

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter     p(this);
        const double v = (fMax != fMin) ? (fValue - fMin) / (fMax - fMin) : 0;
        QColor       c = hwLook::amber();
        double       a = v;
        if (fdB) {
            c = hwLook::levelColor(fValue);
            a = (fValue > -10 || fMin >= -10) ? (v > 0 ? 1 : 0) : (fValue - fMin) / (-10 - fMin);
        }
        hwLook::paintLed(&p, QPointF(width() / 2.0, height() / 2.0), 5.5, c, a);
    }

public:

    hwLed(FAUSTFLOAT lo, FAUSTFLOAT hi, bool dB) : AbstractDisplay(lo, hi), fdB(dB)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    virtual QSize sizeHint() const { return QSize(28, 28); }
};

/**
 * The scroll area of the window: it asks for the whole panel, within the screen
 */
class hwScrollArea : public QScrollArea
{

public:

    hwScrollArea(QWidget* parent) : QScrollArea(parent) { setFrameShape(QFrame::NoFrame); }

    virtual QSize sizeHint() const
    {
        if (!widget()) return QScrollArea::sizeHint();
#if QT_VERSION >= 0x050000
        const QSize screen = QGuiApplication::primaryScreen()->availableSize();
#else
        const QSize screen = QApplication::desktop()->availableGeometry().size();
#endif
        const QSize panel = widget()->sizeHint();
        const QSize most  = screen * 0.9;
        // a scroll bar takes its place on the other dimension
        const int w = panel.width() + (panel.height() > most.height() ? verticalScrollBar()->sizeHint().width() : 0);
        const int h = panel.height() + (panel.width() > most.width() ? horizontalScrollBar()->sizeHint().height() : 0);
        return QSize(w, h).boundedTo(most);
    }
};

/**
 * A column of the modular look: its items start from the top. It takes the height of its
 * content, or, when a part of it can grow, all the height up to a maximum.
 */
class hwColumn : public QVBoxLayout
{

protected:

    int fMaxHeight;

public:

    hwColumn(QWidget* parent = 0) : QVBoxLayout(parent), fMaxHeight(QWIDGETSIZE_MAX) {}

    // 0 for the height of the content
    void setMaxHeight(int h) { fMaxHeight = h; }

    virtual void setGeometry(const QRect& r)
    {
        const int h = (fMaxHeight > 0) ? fMaxHeight : sizeHint().height();
        QVBoxLayout::setGeometry(QRect(r.x(), r.y(), r.width(), qMin(h, r.height())));
    }
};

/**
 * The box of a control in the modular look: its name, then its widgets, the control first
 */
class hwControl : public QWidget, public hwCell
{

protected:

    hwTitle*    fTitle;
    QWidget*    fContent;
    bool        fValueLine;     // the value is on the line of the name

    QWidget* control() const
    {
        for (int i = 0; i < fContent->layout()->count(); i++) {
            if (QWidget* w = fContent->layout()->itemAt(i)->widget()) return w;
        }
        return 0;
    }

public:

    hwControl(const QString& title, QBoxLayout* layout) : fTitle(0), fContent(new QWidget()), fValueLine(false)
    {
        hwColumn* rows = new hwColumn(this);
        rows->QTSetMargins(0);
        rows->setSpacing(kGap);
        setContentsMargins(kPad, 0, kPad, 0);
        if (!title.isEmpty()) {
            fTitle = new hwTitle(title);
            rows->addWidget(fTitle);
        }
        layout->QTSetMargins(0);
        layout->setSpacing(kGap);
        fContent->setLayout(layout);
        rows->addWidget(fContent);
    }

    QWidget* content() const { return fContent; }

    virtual QSize sizeHint() const
    {
        const QSize s = QWidget::sizeHint();
        return QSize(evenWidth(s.width()), s.height());
    }

    // The control keeps its width, on the axis of its box, even under a longer name: a menu, an
    // entry or a display would fill the box
    void keepWidth()
    {
        QLayout* l = fContent->layout();
        for (int i = 0; i < l->count(); i++) {
            if (l->itemAt(i)->widget() == control()) l->itemAt(i)->setAlignment(l->itemAt(i)->alignment() | Qt::AlignHCenter);
        }
        l->invalidate();
    }

    // The name above the left end of a horizontal control
    void setTitleLeft()
    {
        if (fTitle) fTitle->setAlignment(Qt::AlignLeft);
    }

    // The value of a horizontal slider on the line of its name, above the right end
    void setValueLine(QDoubleSpinBox* value)
    {
        QVBoxLayout* rows = static_cast<QVBoxLayout*>(layout());
        QHBoxLayout* line = new QHBoxLayout();
        line->setSpacing(8);
        if (fTitle) {
            rows->removeWidget(fTitle);
            line->addWidget(fTitle);
        }
        line->addStretch(1);
        fContent->layout()->removeWidget(value);
        value->setProperty("line", true);       // for the style sheet
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        value->setFixedHeight(kTitle);
        line->addWidget(value);
        rows->insertLayout(0, line);
        setTitleLeft();
        fValueLine = true;
    }

    // The vertical sliders and meters take the height of their group
    bool canGrow() const
    {
        if (QSlider* s = dynamic_cast<QSlider*>(control())) return s->orientation() == Qt::Vertical;
        hwMeter* m = dynamic_cast<hwMeter*>(control());
        return m && m->sizePolicy().verticalPolicy() == QSizePolicy::Preferred;
    }

    virtual bool isTitled() const { return fTitle || fValueLine; }

    virtual void setSpace(int above, int below) { setContentsMargins(kPad, above, kPad, below); }

    virtual void reserveTitle()
    {
        if (!isTitled()) static_cast<QVBoxLayout*>(layout())->insertSpacing(0, kTitle + kGap);
    }

    virtual Body body() const
    {
        // the positions of a vertical selector start under its name
        const bool selector = dynamic_cast<QGroupBox*>(control()) && dynamic_cast<QVBoxLayout*>(control()->layout());
        if (!control() || canGrow() || selector) return Body(0, 0);
        const int h = control()->sizeHint().expandedTo(control()->minimumSize()).boundedTo(control()->maximumSize()).height();
        // the axis of a meter is the one of its bar, not of its scale
        const int up = dynamic_cast<hwMeter*>(control()) ? hwMeter::kBar / 2 : h / 2;
        return Body(up, h - up);
    }

    virtual void setRow(const Body& row)
    {
        const Body b = body();
        if (b.fUp + b.fDown == 0) return;
        const int before = qMax(0, row.fUp - b.fUp);
        const int after  = qMax(0, row.fDown - b.fDown);
        QBoxLayout* l = static_cast<QBoxLayout*>(fContent->layout());
        if (l->direction() == QBoxLayout::TopToBottom) {
            l->insertSpacing(1, after);
            l->insertSpacing(0, before);
        } else {
            l->setContentsMargins(0, before, 0, after);
        }
    }
};

/**
 * The tabs of the modular look. Their page is a tinted area, as the one of a group.
 */
class hwTabs : public QTabWidget
{

protected:

    int fLevel;

    virtual void paintEvent(QPaintEvent*)
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const int y = tabBar()->geometry().bottom();
        modLook::paintArea(&p, QRectF(0, y, width(), height() - y), fLevel);
    }

public:

    hwTabs(QWidget* parent = 0) : QTabWidget(parent), fLevel(1)
    {
        // they share the height of a column with the other parts, that are not expanding
        setSizePolicy(sizePolicy().horizontalPolicy(), QSizePolicy::Preferred);
    }

    void setLevel(int level) { fLevel = level; }

    // the bar and the highest page, without the space that some styles add around the pages
    virtual QSize sizeHint() const
    {
        QSize pages(0, 0);
        for (int i = 0; i < count(); i++) pages = pages.expandedTo(widget(i)->sizeHint());
        return addBar(pages);
    }

    virtual QSize minimumSizeHint() const
    {
        QSize pages(0, 0);
        for (int i = 0; i < count(); i++) pages = pages.expandedTo(widget(i)->minimumSizeHint());
        return addBar(pages);
    }

private:

    // kBar is the place of the tab bar in the style sheet
    enum { kBar = 8 };

    // at least the width of the bar and of the space on both sides of it
    QSize addBar(const QSize& pages) const
    {
        const QSize bar = tabBar()->sizeHint();
        return QSize(qMax(pages.width(), bar.width() + 2 * kBar), pages.height() + bar.height());
    }
};

/**
 * A row of the modular look. The width that remains is shared between the controls and not
 * between the items, so that a group of controls takes the place that they would take
 * without it: (A,B),C,(D,E) is laid out as A,B,C,D,E. Only a title wider than its group
 * changes that.
 */
class hwRow : public QHBoxLayout
{

protected:

    static hwRow* rowOf(QWidget* w)
    {
        hwGroup* g = dynamic_cast<hwGroup*>(w);
        return (w && !(g && g->isModule())) ? dynamic_cast<hwRow*>(w->layout()) : 0;
    }

    // The number of controls side by side
    static int weight(QWidget* w)
    {
        int res = 0;
        if (QTabWidget* tab = dynamic_cast<QTabWidget*>(w)) {
            for (int i = 0; i < tab->count(); i++) res = qMax(res, weight(tab->widget(i)));
        } else if (w && w->layout() && !dynamic_cast<hwControl*>(w)) {
            const bool row = dynamic_cast<hwRow*>(w->layout());
            for (int i = 0; i < w->layout()->count(); i++) {
                QLayoutItem* item = w->layout()->itemAt(i);
                if (item->isEmpty()) continue;
                res = row ? res + weight(item->widget()) : qMax(res, weight(item->widget()));
            }
        }
        return qMax(res, 1);
    }

    // The sizes of an item, read once for each layout: the style sheet makes them slow to get
    struct Item
    {
        double            fHint;        // of a control, or of the title of a group
        double            fMinimum;
        int               fWeight;
        std::vector<Item> fItems;       // of a group

        // The width when each control has the width x, or more when it needs it
        double widthAt(double x, bool hints) const
        {
            if (fItems.empty()) return qMax(hints ? fHint : fMinimum, x * fWeight);
            return qMax(fHint, totalAt(fItems, x, hints));
        }
    };

    static double totalAt(const std::vector<Item>& items, double x, bool hints)
    {
        double res = 0;
        for (size_t i = 0; i < items.size(); i++) res += items[i].widthAt(x, hints);
        return res;
    }

    std::vector<Item> readItems() const
    {
        std::vector<Item> res;
        for (int i = 0; i < count(); i++) {
            QLayoutItem* item = itemAt(i);
            if (item->isEmpty()) continue;
            Item r;
            if (hwRow* row = rowOf(item->widget())) {
                hwGroup* g = dynamic_cast<hwGroup*>(item->widget());
                r.fItems   = row->readItems();
                r.fHint    = g ? g->titleWidth() : 0;
                r.fMinimum = r.fHint;
                r.fWeight  = 1;
            } else {
                r.fHint    = item->sizeHint().width();
                r.fMinimum = item->minimumSize().width();
                r.fWeight  = weight(item->widget());
            }
            res.push_back(r);
        }
        return res;
    }

public:

    virtual void setGeometry(const QRect& r)
    {
        QLayout::setGeometry(r);
        const std::vector<Item> items = readItems();
        const int    gaps  = spacing() * (std::max)(0, int(items.size()) - 1);
        const double width = r.width() - gaps;
        // the width of the controls that fills the row: the total increases with it
        const bool hints = totalAt(items, 0, true) <= width;
        double lo = 0, hi = r.width();
        for (int i = 0; i < 40; i++) {
            const double m = (lo + hi) / 2;
            if (totalAt(items, m, hints) <= width) lo = m; else hi = m;
        }
        double x = r.x();
        size_t n = 0;
        for (int i = 0; i < count(); i++) {
            QLayoutItem* item = itemAt(i);
            if (item->isEmpty()) continue;
            const double w = items[n++].widthAt(lo, hints);
            const int    a = qRound(x), b = qRound(x + w);
            item->setGeometry(QRect(a, r.y(), b - a, r.height()));
            x += w + spacing();
        }
    }
};

/**
 * The alignment of the controls of the modular look, once they are all created and the
 * style sheet gives them their size:
 * - in a row, the names are on one line, the controls are centered on another one, and
 *   the values are below them, also when some of these controls are in a group;
 * - a column starts from the top, and only the vertical sliders and meters use the height
 *   that remains;
 * - the rows of a column that have the same number of controls form a grid, whatever the
 *   groups of these controls;
 * - a column that has one element is a row.
 */
struct hwAlign
{
    enum { kMaxHeight = 400 };      // of a vertical slider and its name

    static QList<QWidget*> items(QWidget* w)
    {
        QList<QWidget*> res;
        if (QTabWidget* tab = dynamic_cast<QTabWidget*>(w)) {
            for (int i = 0; i < tab->count(); i++) res << tab->widget(i);
        } else if (w->layout() && !dynamic_cast<hwControl*>(w)) {
            for (int i = 0; i < w->layout()->count(); i++) {
                if (QWidget* c = w->layout()->itemAt(i)->widget()) res << c;
            }
        }
        return res;
    }

    static bool canGrow(QWidget* w)
    {
        if (hwControl* c = dynamic_cast<hwControl*>(w)) return c->canGrow();
        foreach (QWidget* c, items(w)) {
            if (canGrow(c)) return true;
        }
        return false;
    }

    // A group without any control, as when they are all driven by the notes of a voice
    static bool isEmpty(QWidget* w)
    {
        const bool group = dynamic_cast<hwRow*>(w->layout()) || dynamic_cast<hwColumn*>(w->layout());
        if (!group || dynamic_cast<hwCell*>(w)) return false;
        foreach (QWidget* c, items(w)) {
            if (!isEmpty(c)) return false;
        }
        return true;
    }

    // A first group: a rack when it only contains groups with a name, that are its modules, else
    // a module
    static void setRack(hwGroup* root)
    {
        QList<hwGroup*> modules;
        foreach (QWidget* c, items(root)) {
            if (isEmpty(c)) continue;
            hwGroup* g = dynamic_cast<hwGroup*>(c);
            if (!g) {
                root->setModule();
                return;
            }
            modules << g;
        }
        if (modules.isEmpty()) {
            root->setModule();
            return;
        }
        root->setRack();
        foreach (hwGroup* g, modules) g->setModule();
    }

    // Hide the empty groups, and make a row of each column that has one element: it is then laid
    // out with the elements around it, by the rules of the rows
    static void simplify(QWidget* w)
    {
        QList<QWidget*> visible;
        foreach (QWidget* c, items(w)) {
            simplify(c);
            if (isEmpty(c)) {
                if (!dynamic_cast<QTabWidget*>(w)) c->hide();
            } else {
                visible << c;
            }
        }
        hwColumn* column = dynamic_cast<hwColumn*>(w->layout());
        if (!column || dynamic_cast<hwCell*>(w) || visible.size() != 1 || dynamic_cast<QTabWidget*>(visible[0])) return;
        const QList<QWidget*> all = items(w);
        while (QLayoutItem* item = column->takeAt(0)) delete item;
        delete column;
        hwRow* row = new hwRow();
        row->QTSetMargins(0);
        row->setSpacing(0);
        w->setLayout(row);
        foreach (QWidget* c, all) row->addWidget(c);
    }

    // The groups inside the group w, of the level given. The page of a tab is a tinted area
    static void setLevels(QWidget* w, int level)
    {
        foreach (QWidget* c, items(w)) {
            hwGroup* g = dynamic_cast<hwGroup*>(c);
            if (g && !g->isModule()) {
                g->setLevel(level);
                setLevels(g, level + 1);
            } else if (g) {
                setLevels(g, 1);
            } else {
                hwTabs* tabs = dynamic_cast<hwTabs*>(c);
                if (tabs) tabs->setLevel(qMax(level, 1));
                setLevels(c, tabs ? qMax(level, 1) + 1 : level);
            }
        }
    }

    // The height that a widget can use
    static int maxHeight(QWidget* w)
    {
        if (!canGrow(w)) return w->sizeHint().height();
        if (dynamic_cast<hwControl*>(w)) return kMaxHeight;
        if (dynamic_cast<QTabWidget*>(w)) return QWIDGETSIZE_MAX;
        const bool column = dynamic_cast<hwColumn*>(w->layout());
        int res = 0, n = 0;
        foreach (QWidget* c, items(w)) {
            if (isEmpty(c)) continue;
            const int h = maxHeight(c);
            if (h == QWIDGETSIZE_MAX) return h;
            res = column ? res + h : qMax(res, h);
            n++;
        }
        if (column && n > 1) res += (n - 1) * w->layout()->spacing();
        const QMargins m = w->contentsMargins();
        return res + m.top() + m.bottom();
    }

    static bool hasFixedWidth(QWidget* w) { return w->sizePolicy().horizontalPolicy() == QSizePolicy::Maximum; }

    // inRow: w is a group of a row, that aligns its controls with the other ones
    static void arrange(QWidget* w, bool inRow = false)
    {
        if (hwControl* c = dynamic_cast<hwControl*>(w)) {
            static_cast<hwColumn*>(c->layout())->setMaxHeight(c->canGrow() ? int(kMaxHeight) : 0);
            if (hasFixedWidth(c)) c->keepWidth();
            return;
        }
        const bool row = dynamic_cast<hwRow*>(w->layout());
        foreach (QWidget* c, items(w)) arrange(c, row && isRow(c));
        if (dynamic_cast<QTabWidget*>(w)) {
            // a control that is a page by itself has the margins of the other pages
            foreach (QWidget* c, items(w)) {
                if (hwSwitch* s = dynamic_cast<hwSwitch*>(c)) s->setNameAbove();
                if (hwCell* cell = dynamic_cast<hwCell*>(c)) cell->setSpace(10, 10);
            }
            return;
        }
        if (hwColumn* column = dynamic_cast<hwColumn*>(w->layout())) {
            arrangeColumn(w, column);
        } else if (QHBoxLayout* row = dynamic_cast<QHBoxLayout*>(w->layout())) {
            arrangeRow(w, row);
            if (!inRow) alignRow(w);
        }
    }

    // A row, and not a module: its controls are laid out with the ones around it
    static bool isRow(QWidget* w)
    {
        hwGroup* g = dynamic_cast<hwGroup*>(w);
        return !(g && g->isModule()) && !dynamic_cast<hwCell*>(w) && dynamic_cast<hwRow*>(w->layout());
    }

    static void arrangeRow(QWidget* w, QHBoxLayout* row)
    {
        foreach (QWidget* c, items(w)) {
            if (!dynamic_cast<hwCell*>(c)) continue;
            if (hwSwitch* s = dynamic_cast<hwSwitch*>(c)) s->setNameAbove();
            Qt::Alignment a;
            if (hasFixedWidth(c)) a |= Qt::AlignHCenter;
            if (!canGrow(c)) a |= Qt::AlignTop;
            row->setAlignment(c, a);
        }
    }

    static void alignRow(QWidget* w)
    {
        QList<hwCell*> cells;
        bool titled = false;
        hwCell::Body row(0, 0);
        foreach (QWidget* c, controls(w)) {
            hwCell* cell = dynamic_cast<hwCell*>(c);
            if (!cell) continue;
            cells << cell;
            titled = titled || cell->isTitled();
            row = row.expandedTo(cell->body());
        }
        foreach (hwCell* cell, cells) {
            if (titled) cell->reserveTitle();
            cell->setRow(row);
        }
        int above = 0, below = 0;
        foreach (QWidget* c, items(w)) {
            above = qMax(above, spaceAround(c, true));
            below = qMax(below, spaceAround(c, false));
        }
        foreach (QWidget* c, items(w)) setSpace(c, above, below);
    }

    // The space that the groups of w take above their controls, or below them; -1 for a module
    // and for a column, that has several lines of controls
    static int spaceAround(QWidget* w, bool above)
    {
        if (dynamic_cast<hwCell*>(w)) return 0;
        if (!isRow(w) || isEmpty(w)) return -1;
        int res = -1;
        foreach (QWidget* c, items(w)) res = qMax(res, spaceAround(c, above));
        const QMargins m = w->contentsMargins();
        return (res < 0) ? res : res + (above ? m.top() : m.bottom());
    }

    static void setSpace(QWidget* w, int above, int below)
    {
        if (spaceAround(w, true) < 0) return;
        if (hwCell* cell = dynamic_cast<hwCell*>(w)) {
            cell->setSpace(above, canGrow(w) ? below : 0);
        } else {
            const QMargins m = w->contentsMargins();
            foreach (QWidget* c, items(w)) setSpace(c, above - m.top(), below - m.bottom());
        }
    }

    static void arrangeColumn(QWidget* w, hwColumn* column)
    {
        const bool grows = canGrow(w);
        QList<QWidget*> rows;
        QList<hwSwitch*> switches;
        bool centered = false;
        foreach (QWidget* c, items(w)) {
            if (hwSwitch* s = dynamic_cast<hwSwitch*>(c)) {
                switches << s;
            } else if (dynamic_cast<hwCell*>(c)) {
                centered = centered || hasFixedWidth(c);
            }
            // what a part cannot use is for the other ones
            if (canGrow(c)) c->setMaximumHeight(maxHeight(c));
            if (dynamic_cast<hwCell*>(c)) continue;
            if (grows && !canGrow(c)) c->setSizePolicy(c->sizePolicy().horizontalPolicy(), QSizePolicy::Maximum);
            if (isGridRow(c)) rows << c;
        }
        // one switch among controls on the axis of the column
        if (switches.size() == 1 && centered) {
            switches[0]->setNameAbove();
            column->setAlignment(switches[0], Qt::AlignHCenter);
        }
        // once the place of the name of a switch is known
        if (!grows) {
            column->setMaxHeight(0);
        } else if (maxHeight(w) < QWIDGETSIZE_MAX) {
            const QMargins m = w->contentsMargins();
            column->setMaxHeight(maxHeight(w) - m.top() - m.bottom());
        }
        // the grid: the cells of a column have the same width
        while (!rows.isEmpty()) {
            const int n = controls(rows[0]).size();
            QList<QList<QWidget*> > same;
            for (int i = rows.size() - 1; i >= 0; i--) {
                if (controls(rows[i]).size() == n) same << controls(rows.takeAt(i));
            }
            for (int i = 0; same.size() > 1 && i < n; i++) {
                int width = 0;
                for (int r = 0; r < same.size(); r++) width = qMax(width, same[r][i]->sizeHint().width());
                for (int r = 0; r < same.size(); r++) same[r][i]->setMinimumWidth(width);
            }
        }
    }

    // The controls of a row, inside its groups too
    static QList<QWidget*> controls(QWidget* w)
    {
        QList<QWidget*> res;
        foreach (QWidget* c, items(w)) {
            if (isEmpty(c)) continue;
            if (isRow(c)) {
                res += controls(c);
            } else {
                res << c;
            }
        }
        return res;
    }

    static bool isGridRow(QWidget* w)
    {
        if (!dynamic_cast<hwRow*>(w->layout())) return false;
        const QList<QWidget*> all = controls(w);
        foreach (QWidget* c, all) {
            if (!dynamic_cast<hwCell*>(c) || !hasFixedWidth(c)) return false;
        }
        return all.size() > 1;
    }
};

//===========================END HARDWARE LOOK===================================

/******************************************************************************
 *******************************************************************************
 
 IMPLEMENTATION OF GUI ITEMS
 (QT 4.3 for FAUST)
 
 *******************************************************************************
 *******************************************************************************/


/**
 * A push button that controls/reflects the value (O/1)
 * of a zone.
 */
class uiButton : public QObject, public uiItem
{
    Q_OBJECT
    
public:
    
    QAbstractButton* fButton;
    
    uiButton(GUI* ui, FAUSTFLOAT* zone, QAbstractButton* b) : uiItem(ui, zone), fButton(b) {}
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        fButton->setDown(v > 0.0);
    }
    
    public slots :
    void pressed()		{ modifyZone(1.0); }
    void released()		{ modifyZone(0.0); }
};


/**
 * A checkbox that controls/reflects the value (O/1)
 * of a zone.
 */
class uiCheckButton : public QObject, public uiItem
{
    Q_OBJECT
    
public:
    
    QCheckBox* fCheckBox;
    
    uiCheckButton(GUI* ui, FAUSTFLOAT* zone, QCheckBox* b) : uiItem(ui, zone), fCheckBox(b) {}
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        fCheckBox->setCheckState((v < 0.5) ? Qt::Unchecked : Qt::Checked);
    }
    
    public slots :
    void setState(int v)		{ modifyZone(FAUSTFLOAT(v > 0)); }
};

/**
 * A slider that controls/reflects the value (min..max)
 * of a zone.
 */
class uiSlider : public QObject, public uiItem, public uiConverter
{
    Q_OBJECT
    
protected:
    
    QAbstractSlider* 	fSlider;
    FAUSTFLOAT			fCur;
    FAUSTFLOAT			fMin;
    FAUSTFLOAT			fMax;
    FAUSTFLOAT			fStep;
    bool				fReset;     // from a double click to the release of the button
    
    // A double click gives back its initial value to a control of the hardware looks
    virtual bool eventFilter(QObject* obj, QEvent* e)
    {
        if (e->type() == QEvent::MouseButtonDblClick && static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton) {
            fReset = true;
            modifyZone(fCur);
            reflectZone();
            return true;
        }
        if (fReset && (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonRelease)) {
            if (e->type() == QEvent::MouseButtonRelease) fReset = false;
            return true;
        }
        return QObject::eventFilter(obj, e);
    }
    
    // The value of the step grid closest to v, min + k*step, within [min, max] (as JuceGUI)
    FAUSTFLOAT quantize(double v)
    {
        if (fStep > 0) {
            v = fMin + std::round((v - fMin) / fStep) * fStep;
        }
        return FAUSTFLOAT(std::max<double>((std::min)(fMin, fMax), std::min<double>((std::max)(fMin, fMax), v)));
    }

public:
    
    uiSlider(GUI* ui, FAUSTFLOAT* zone, QAbstractSlider* slider, FAUSTFLOAT cur, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT step, MetaDataUI::Scale scale)
    : uiItem(ui, zone), uiConverter(scale, 0, 10000, lo, hi), fSlider(slider), fCur(cur), fMin(lo), fMax(hi), fStep(step), fReset(false)
    {
        if (hwLook::enabled()) fSlider->installEventFilter(this);
        fSlider->setMinimum(0);
        fSlider->setMaximum(10000);
        // With a linear scale, a keyboard or wheel move goes to the next step of the value
        if (scale == MetaDataUI::kLin && fStep > 0 && fMax > fMin) {
            fSlider->setSingleStep(std::max<int>(1, int(0.5+10000*fStep/(fMax-fMin))));
            // Qt bounds a wheel move by the page step, and a page step must reach the next step too
            fSlider->setPageStep((std::max)(fSlider->pageStep(), fSlider->singleStep()));
        }
        fSlider->setValue(int(0.5+fConverter->faust2ui(fCur)));
        *fZone = fCur;
    }
    
    virtual ~uiSlider()
    {}
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        const bool blocked = fSlider->blockSignals(true);
        fSlider->setValue(int(0.5+fConverter->faust2ui(v)));
        fSlider->blockSignals(blocked);
    }
    
    public slots :
    void setValue(int v)
    {
        FAUSTFLOAT value = quantize(fConverter->ui2faust(v));
        bool changed = value != *fZone;
        modifyZone(value);
        // The thumb goes to the position of the value, except after a keyboard or wheel move
        // that does not reach another step yet: the next moves add to it
        if (changed || fSlider->isSliderDown()) {
            int position = int(0.5+fConverter->faust2ui(value));
            if (position != v) {
                const bool blocked = fSlider->blockSignals(true);
                fSlider->setValue(position);
                fSlider->blockSignals(blocked);
            }
        }
    }
};


/**
 * A zone setter, an object that sets a zone with a predefined value
 * every time the set(bool) method is called. The boolean parameter
 * is here for compatibility with some signals and is ignored.
 */
class ZoneSetter : public QObject
{
    Q_OBJECT
    
protected:
    
    FAUSTFLOAT  fValue;
    FAUSTFLOAT* fZone;
    
public:
    explicit ZoneSetter(FAUSTFLOAT v, FAUSTFLOAT* z, QObject* parent = NULL):
    QObject(parent), fValue(v), fZone(z)
    {}
    
    public slots:
    void set(bool)
    {
        *fZone = fValue;
    }
};


/**
 * A set of mutually exclusive radio buttons vertically
 * layed out. The names and values used for the radio buttons
 * are described in the string mdescr with the following syntax
 * "{'foo':3.14; 'faa':-0.34; ... 'fii':10.5}"
 */
class uiRadioButtons : public QGroupBox, public uiItem
{
    Q_OBJECT
    
protected:
    
    std::vector<double>          fValues;
    std::vector<QRadioButton*>   fButtons;
    
public:
    
    uiRadioButtons(GUI* ui, FAUSTFLOAT* z, const char* label,
                   FAUSTFLOAT cur, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT /*step*/,
                   bool vertical, const char* mdescr, QWidget* parent)
    : QGroupBox(label, parent),  uiItem(ui, z)
    {
        std::vector<std::string>  names;
        std::vector<double>  values;
        
        if (parseMenuList(mdescr, names, values)) {
            
            QBoxLayout* l;
            if (vertical) {
                l = new QVBoxLayout(this);
            } else {
                l = new QHBoxLayout(this);
            }
            l->setSpacing((vertical && hwLook::modular()) ? 1 : 5);
            if (hwLook::modular()) l->QTSetMargins(0);
            if (hwLook::enabled()) setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
            
            QRadioButton*   defaultbutton = NULL;
            double          mindelta = FLT_MAX;
            
            for (unsigned int i = 0; i < names.size(); i++) {
                double v = values[i];
                if ((v >= lo) && (v <= hi)) {
                    
                    // It is a valid value included in slider's range
                    QString         name(names[i].c_str());
                    QRadioButton*   b = hwLook::enabled() ? new hwRadio(name, this) : new QRadioButton(name, this);
                    ZoneSetter*     s = new ZoneSetter(v,z,b);
                    fValues.push_back(v);
                    fButtons.push_back(b);
                    connect(b,SIGNAL(clicked(bool)), s, SLOT(set(bool)));
                    l->addWidget(b);
                    
                    // Check if this item is a good candidate to represent the current value
                    double delta = fabs(cur-v);
                    if (delta < mindelta) {
                        mindelta = delta;
                        defaultbutton = b;
                    }
                }
            }
            // check the best candidate to represent the current value
            if (defaultbutton) { defaultbutton->setChecked(true); }
            setLayout(l);
        } else {
            std::cerr << "parseMenuList : (" << mdescr << ") is not a menu !\n";
        }
        *fZone = cur;
    }
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        
        // select closest value
        int defaultitem = -1;
        double mindelta = FLT_MAX;
        
        for (unsigned int i = 0; i < fValues.size(); i++) {
            double delta = fabs(fValues[i]-v);
            if (delta < mindelta) {
                mindelta = delta;
                defaultitem = i;
            }
        }
        if (defaultitem > -1) { fButtons[defaultitem]->setChecked(true); }
    }
};

/**
 * A popup menu. The names and values used for the menu items
 * are described in the string mdescr with the following syntax
 * "{'foo':3.14; 'faa':-0.34; ... 'fii':10.5}"
 */
class uiMenu : public QComboBox, public uiItem
{
    Q_OBJECT
    
protected:
    
    std::vector<double>  fValues;
    
public:
    
    uiMenu(GUI* ui, FAUSTFLOAT* z, const char* /*label*/,
           FAUSTFLOAT cur, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT /*step*/,
           const char* mdescr, QWidget* parent)
    : QComboBox(parent),  uiItem(ui, z)
    {
        std::vector<std::string>  names;
        std::vector<double>  values;
        
        if (parseMenuList(mdescr, names, values)) {
            
            int defaultitem = -1;
            double mindelta = FLT_MAX;
            
            for (unsigned int i = 0; i < names.size(); i++) {
                double v = values[i];
                if ((v >= lo) && (v <= hi)) {
                    
                    // It is a valid value : add corresponding menu item
                    addItem(QString(names[i].c_str()), v);
                    fValues.push_back(v);
                    
                    // Check if this item is a good candidate to represent the current value
                    double delta = fabs(cur-v);
                    if (delta < mindelta) {
                        mindelta = delta;
                        defaultitem = count()-1;
                    }
                }
            }
            // check the best candidate to represent the current value
            if (defaultitem > -1) { setCurrentIndex(defaultitem); }
        } else {
            std::cerr << "parseMenuList : (" << mdescr << ") is not a menu !\n";
        }
        connect(this,SIGNAL(activated(int)), this, SLOT(updateZone(int)));
        *fZone = cur;
    }
    
    virtual void paintEvent(QPaintEvent* e)
    {
        QComboBox::paintEvent(e);
        if (hwLook::enabled()) {
            QPainter p(this);
            hwLook::paintArrow(&p, QPointF(width() - 12, height() / 2.0), 4.5, false, hwLook::amber());
        }
    }
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        
        // search closest value
        int defaultitem = -1;
        double mindelta = FLT_MAX;
        
        for (unsigned int i=0; i<fValues.size(); i++) {
            double delta = fabs(fValues[i]-v);
            if (delta < mindelta) {
                mindelta = delta;
                defaultitem = i;
            }
        }
        if (defaultitem > -1) { setCurrentIndex(defaultitem); }
    }
    
    public slots :
    
    void updateZone(int)
    {
        double x = itemData(currentIndex()).toDouble();
        *fZone = x;
    }
};

/**
 * A bargraph representing the value of a zone
 */
class uiBargraph : public QObject, public uiItem
{
    Q_OBJECT
    
protected:
    
    AbstractDisplay* fBar;
    
public:
    
    uiBargraph(GUI* ui, FAUSTFLOAT* zone, AbstractDisplay* bar, FAUSTFLOAT lo, FAUSTFLOAT hi)
    : uiItem(ui, zone), fBar(bar)
    {
        fBar->setRange(lo, hi);
        fBar->setValue(lo);
        *fZone = lo;
    }
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        fBar->setValue(v);
    }
};

/**
 * A numerical entry that controls/reflects the value (min..max)
 * of a zone.
 */
class uiNumEntry : public QObject, public uiItem
{
    Q_OBJECT
    
protected:
    
    QDoubleSpinBox* fNumEntry;
    FAUSTFLOAT fCur;
    FAUSTFLOAT fMin;
    FAUSTFLOAT fMax;
    FAUSTFLOAT fStep;
    
public:
    
    uiNumEntry(GUI* ui, FAUSTFLOAT* zone, QDoubleSpinBox* numEntry, FAUSTFLOAT cur, FAUSTFLOAT lo, FAUSTFLOAT hi, FAUSTFLOAT step)
    : uiItem(ui, zone), fNumEntry(numEntry), fCur(cur), fMin(lo), fMax(hi), fStep(step)
    {
        int decimals = (fStep >= 1.0 || fStep <= 0.0) ? 0 : int(0.5+log10(1.0/fStep));
        fNumEntry->setMinimum(fMin);
        fNumEntry->setMaximum(fMax);
        fNumEntry->setSingleStep(fStep);
        fNumEntry->setDecimals(decimals);
        fNumEntry->setValue(fCur);
        // See https://doc.qt.io/qt-6/qabstractspinbox.html#keyboardTracking-prop
        fNumEntry->setKeyboardTracking(false);
        *fZone = fCur;
    }
    
    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        const bool blocked = fNumEntry->blockSignals(true);
        fNumEntry->setValue(v);
        fNumEntry->blockSignals(blocked);
    }
    
    public slots :
    void setValue(double v)
    {
        modifyZone(FAUSTFLOAT(v));
    }
};

/**
 * The number of a bargraph with [style:numerical]: a read-only QDoubleSpinBox that shows the
 * value with the precision of FAUSTFLOAT (digits10 significant digits: 6 for float, 15 for
 * double), whatever the range of the bargraph. Decimals derived from the range, as for a
 * numerical entry, left none for a wide range: 0.000123 was shown as 0 in [-1e6, 1e6].
 */
class QValueDisplay : public QDoubleSpinBox
{

public:

    QValueDisplay()
    {
        // QDoubleSpinBox rounds the value to its decimals: keep it whole
        setDecimals(DBL_MAX_10_EXP + DBL_DIG);
        setReadOnly(true);
    }

    // in the locale of the widget, as the numerical entries
    virtual QString textFromValue(double value) const
    {
        QLocale loc = locale();
        loc.setNumberOptions(loc.numberOptions() | QLocale::OmitGroupSeparator);
        return loc.toString(value, 'g', std::numeric_limits<FAUSTFLOAT>::digits10);
    }

    // a display: its text is never read back (Return would interpret it again)
    virtual double valueFromText(const QString&) const { return value(); }
    virtual QValidator::State validate(QString&, int&) const { return QValidator::Acceptable; }

    virtual QSize sizeHint() const { return widen(QDoubleSpinBox::sizeHint()); }
    virtual QSize minimumSizeHint() const { return widen(QDoubleSpinBox::minimumSizeHint()); }

private:

    int textWidth(const QFontMetrics& fm, const QString& text) const
    {
        // the box adds its prefix, its suffix and a space, as QAbstractSpinBox::sizeHint
        const QString box = text + prefix() + suffix() + ' ';
#if QT_VERSION >= 0x050B00
        return fm.horizontalAdvance(box);
#else
        return fm.width(box);
#endif
    }

    // The widest text of the values of magnitude mlo..mhi with the given sign. Within a power
    // of ten, the texts of the values with all their digits have the same width: one such
    // value per power of ten is enough, and in scientific notation, one per number of digits
    // of the exponent. A range that reaches 0 has values down to the smallest denormal.
    int widest(const QFontMetrics& fm, double mlo, double mhi, double sign) const
    {
        // an infinite bound (FAUSTFLOAT(INFINITY) for a bound beyond FAUSTFLOAT, -INFINITY for
        // log(0)) has finite values: the conversion of log10(inf) to int is undefined
        mlo = qMin(mlo, double((std::numeric_limits<FAUSTFLOAT>::max)()));
        mhi = qMin(mhi, double((std::numeric_limits<FAUSTFLOAT>::max)()));
        if (mlo == 0) mlo = std::numeric_limits<FAUSTFLOAT>::denorm_min();
        const int digits = std::numeric_limits<FAUSTFLOAT>::digits10;
        const int elo = int(std::floor(std::log10(mlo)));
        int w = 0;
        for (int e = elo; e <= int(std::floor(std::log10(mhi))); e++) {
            // 'g' writes 10^e in scientific notation below 10^-4 and from 10^digits on: there,
            // the text changes only with the number of digits of the exponent
            if (e > elo && (e < -5 || e > digits)
                && QString::number(qAbs(e)).size() == QString::number(qAbs(e - 1)).size()) continue;
            const double a = qMax(mlo, std::pow(10.0, e));
            const double b = qMin(mhi, std::pow(10.0, e + 1));
            // not a round value, a round one loses its trailing zeros: an irrational fraction
            // of the interval (computed, to have all the digits of a double)
            const double v = (b > a) ? a + (b - a) * (std::sqrt(2.0) - 1.0) : a;
            w = qMax(w, textWidth(fm, textFromValue(sign * v)));
        }
        return w;
    }

    // QDoubleSpinBox sizes itself after the texts of its minimum and maximum (cut at 18
    // characters), which can be much shorter than the one of a value between them (-100 and
    // 100 for 0.000123457): widen it to the widest text that a value of the range can have.
    QSize widen(QSize size) const
    {
        ensurePolished();  // the style sheet sets the font
        const QFontMetrics fm(fontMetrics());
        const double lo = minimum();
        const double hi = maximum();
        const int used = qMax(textWidth(fm, textFromValue(lo).left(18)), textWidth(fm, textFromValue(hi).left(18)));
        int needed = used;
        if (lo < 0) needed = qMax(needed, widest(fm, (hi < 0) ? -hi : 0, -lo, -1));
        if (hi > 0) needed = qMax(needed, widest(fm, (lo > 0) ? lo : 0, hi, 1));
        if (needed > used) size.setWidth(size.width() + needed - used);
        return size;
    }
};

/**
 * Reflects the value of a zone in a QValueDisplay.
 */
class uiValueDisplay : public uiItem
{

protected:

    QValueDisplay* fDisplay;

public:

    uiValueDisplay(GUI* ui, FAUSTFLOAT* zone, QValueDisplay* display, FAUSTFLOAT init)
    : uiItem(ui, zone), fDisplay(display)
    {
        // a bargraph zone is only written by compute: until then, show init
        // rather than whatever the zone holds
        fDisplay->setValue(init);
        *fZone = init;
    }

    virtual void reflectZone()
    {
        FAUSTFLOAT v = *fZone;
        fCache = v;
        fDisplay->setValue(v);
    }
};

/******************************************************************************
 *******************************************************************************
 
 IMPLEMENTATION OF THE USER INTERFACE
 (QT 4.3 for FAUST)
 
 *******************************************************************************
 *******************************************************************************/
#if defined(HTTPCTRL) && defined(QRCODECTRL)
// a simple utility to retrieve an abstract qr code
// introduced to remove the dependency to qrencode
static QImage getQRCode(const QString& url, int padding)
{
    qrcodegen_Ecc errCorLvl = qrcodegen_Ecc_HIGH; //qrcodegen_Ecc_MEDIUM qrcodegen_Ecc_LOW Error correction level
    uint8_t qrcode[qrcodegen_BUFFER_LEN_MAX];
    uint8_t tempBuffer[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(url.toStdString().c_str(), tempBuffer, qrcode, errCorLvl, qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true))
        return QImage(1, 1, QImage::Format_RGB32);
    
    int size = qrcodegen_getSize(qrcode);
    QRgb colors[2];
    colors[0] = qRgb(255, 255, 255); 	// 0 is white
    colors[1] = qRgb(0, 0, 0); 			// 1 is black
    // build the QRCode image
    QImage image(size+2*padding, size+2*padding, QImage::Format_RGB32);
    // clear the image
    for (int y=0; y<size + 2*padding; y++) {
        for (int x=0; x<size + 2*padding; x++) {
            image.setPixel(x, y, colors[0]);
        }
    }
    // copy the qrcode inside
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            image.setPixel(x+padding, y+padding, colors[qrcodegen_getModule(qrcode, x, y) & 1]);
        }
    }
    return image;
}
#endif

class QTGUI : public QWidget, public GUI, public MetaDataUI
{
    Q_OBJECT
    
protected:
    
    QTimer*                 fTimer;
    std::stack<QWidget* > 	fGroupStack;
    
    QMainWindow*            fMainWindow;
    bool                    fAligned;
    QVBoxLayout*            fGeneralLayout;
    
    QPixmap                 fQrCode;
    
    bool isTabContext()
    {
        //return fGroupStack.empty() || ((!fGroupStack.empty()) && (dynamic_cast<QTabWidget*>(fGroupStack.top()) != 0));
        return ((!fGroupStack.empty()) && (dynamic_cast<QTabWidget*>(fGroupStack.top()) != NULL));
    }
    
    /**
     * Insert a widget into the parent widget (the top of
     * the stack group). The label is used if this group is
     * a tab.
     */
    
    void insert(const char* label, QWidget* widget)
    {
        if (!fGroupStack.empty()) {
            QWidget* mother = fGroupStack.top();
            QTabWidget*	tab = dynamic_cast<QTabWidget*>(mother);
            if (tab) {
                tab->addTab(widget, label);
            } else {
                widget->setParent(mother);
                mother->layout()->addWidget(widget);
            }
        }
    }
    
    /**
     * Analyses a full label and activates the relevant options. Returns a simplified
     * label (without options) and an amount of stack adjustement (in case additional
     * containers were pushed on the stack).
     */
    
    int checkLabelOptions(QWidget* widget, const std::string& fullLabel, std::string& simplifiedLabel)
    {
        std::map<std::string, std::string> metadata;
        extractMetadata(fullLabel, simplifiedLabel, metadata);
        
        if (metadata.count("tooltip")) {
            widget->setToolTip(metadata["tooltip"].c_str());
        }
        if (metadata["option"] == "detachable") {
            //openHandleBox(simplifiedLabel.c_str());
            return 1;
        }
        
        // no adjustement of the stack needed
        return 0;
    }
    
    /**
     * Check if a tooltip is associated to a zone and add it to the corresponding widget
     */
    void checkForTooltip(FAUSTFLOAT* zone, QWidget* widget)
    {
        if (fTooltip.count(zone)) {
            widget->setToolTip(fTooltip[zone].c_str());
        }
    }
    
    virtual void paintEvent(QPaintEvent* e)
    {
        if (hwLook::enabled()) {
            QPainter painter(this);
            if (hwLook::modular()) {
                paintRack(&painter);
            } else {
                hwLook::paintPanel(&painter, rect());
            }
        } else {
            QWidget::paintEvent(e);
        }
    }
    
    // The rack behind the modules: two rails for each row
    void paintRack(QPainter* p)
    {
        p->fillRect(rect(), QColor(31, 31, 34));
        QList<int> rails;
        foreach (QWidget* w, findChildren<QWidget*>()) {
            hwGroup* g = dynamic_cast<hwGroup*>(w);
            if (!g || !g->isModule()) continue;
            const int top = g->mapTo(this, QPoint(0, 0)).y();
            if (!rails.contains(top)) rails << top;
            const int bottom = top + g->height() - modLook::kRail;
            if (!rails.contains(bottom)) rails << bottom;
        }
        foreach (int y, rails) modLook::paintRail(p, y, width());
    }
    
    void openBox(const char* fulllabel, QLayout* layout)
    {
        std::map<std::string, std::string> metadata;
        std::string label;
        extractMetadata(fulllabel, label, metadata);
        layout->QTSetMargins(5);
        QWidget* box;
        
        label = startWith(label, "0x") ? "" : label;
        
        if (hwLook::enabled()) {
            layout->QTSetMargins(0);
            layout->setSpacing((hwLook::modular() && dynamic_cast<QHBoxLayout*>(layout)) ? 0 : 10);
            const bool unit = fGroupStack.empty();
            if ((label.size() > 0 && !isTabContext()) || (unit && hwLook::modular())) {
                box = new hwGroup(label.c_str(), unit);
            } else {
                box = new QWidget();
                // the page of a tab
                if (isTabContext()) {
                    const int side = hwLook::modular() ? 0 : 10;
                    box->setContentsMargins(side, 10, side, 10);
                }
            }
            box->setLayout(layout);
            if (unit) fGeneralLayout->addWidget(box);
            if (fGroupTooltip != "") {
                box->setToolTip(fGroupTooltip.c_str());
                fGroupTooltip = "";
            }
            insert(label.c_str(), box);
            fGroupStack.push(box);
            return;
        }
        
        if (fGroupStack.empty()) {
            if (isTabContext()) {
                box = new QWidget(this);
                // set background color
                QPalette pal = box->palette();
                pal.setColor(box->backgroundRole(), QColor::fromRgb(150, 150, 150));
                box->setPalette(pal);
                
            } else if (label.size() > 0) {
                QGroupBox* group = new QGroupBox(this);
                group->setTitle(label.c_str());
                box = group;
                
            } else {
                // no label here we use simple widget
                layout->QTSetMargins(0);
                box = new QWidget(this);
            }
            
            box->setLayout(layout);
            fGeneralLayout->addWidget(box);
            if (fGroupTooltip != "") {
                box->setToolTip(fGroupTooltip.c_str());
                fGroupTooltip = "";
            }
        } else {
            if (isTabContext()) {
                box = new QWidget();
                // set background color
                QPalette pal = box->palette();
                pal.setColor(box->backgroundRole(), QColor::fromRgb(150, 150, 150));
                box->setPalette(pal);
                
            } else if (label.size()>0) {
                QGroupBox* group = new QGroupBox();
                group->setTitle(label.c_str());
                box = group;
                
            } else {
                // no label here we use simple widget
                layout->QTSetMargins(0);
                box = new QWidget;
            }
            
            box->setLayout(layout);
            if (fGroupTooltip != "") {
                box->setToolTip(fGroupTooltip.c_str());
                fGroupTooltip = "";
            }
        }
        insert(label.c_str(), box);
        fGroupStack.push(box);
    }
    
    /**
     * Open the box of a control, closed by closeBox: its label, and below it the widgets
     * laid out by the layout
     */
    void openControlBox(const char* fulllabel, QBoxLayout* layout)
    {
        if (!hwLook::enabled()) {
            openBox(fulllabel, layout);
            return;
        }
        std::map<std::string, std::string> metadata;
        std::string label;
        extractMetadata(fulllabel, label, metadata);
        const bool vertical = (layout->direction() == QBoxLayout::TopToBottom);
        
        if (hwLook::modular()) {
            const bool titled = !startWith(label, "0x") && !isTabContext();
            hwControl* box = new hwControl(titled ? QString(label.c_str()) : QString(), layout);
            insert(label.c_str(), box);
            fGroupStack.push(box->content());
            return;
        }
        QWidget* box = new QWidget();
        QVBoxLayout* rows = new QVBoxLayout(box);
        rows->QTSetMargins(0);
        rows->setSpacing(4);
        if (label.size() > 0 && !startWith(label, "0x") && !isTabContext()) {
            QLabel* title = new QLabel(label.c_str());
            title->setTextFormat(Qt::PlainText);
            title->setFont(hwLook::font(11, true));
            title->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
            title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            rows->addWidget(title);
        }
        QWidget* content = new QWidget();
        layout->QTSetMargins(0);
        layout->setSpacing(vertical ? 4 : 8);
        content->setLayout(layout);
        rows->addWidget(content);
        insert(label.c_str(), box);
        fGroupStack.push(content);
    }
    
    // Center the last widget of the current box, and keep its size
    void centerLast(QWidget* w)
    {
        if (hwLook::enabled() && !fGroupStack.empty() && fGroupStack.top()->layout()) {
            fGroupStack.top()->layout()->setAlignment(w, Qt::AlignHCenter);
        }
    }
    
    // The box of the current control, in the modular look
    hwControl* currentControl() { return static_cast<hwControl*>(fGroupStack.top()->parentWidget()); }
    
    // The box of the current control keeps its height, and takes the width of its group
    void fixControlHeight()
    {
        if (hwLook::enabled()) fGroupStack.top()->parentWidget()->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    }
    
    // The box of the current control keeps its width, or its size, and its group centers it
    void fixControlBox(QSizePolicy::Policy vertical)
    {
        if (!hwLook::enabled()) return;
        QWidget* box = fGroupStack.top()->parentWidget();
        box->setSizePolicy(QSizePolicy::Maximum, vertical);
        if (vertical != QSizePolicy::Maximum && !hwLook::modular()) box->setMaximumHeight(400);   // a fader does not fill a high tab
        if (box->parentWidget() && box->parentWidget()->layout()) {
            box->parentWidget()->layout()->setAlignment(box, Qt::AlignHCenter);
        }
    }
    
    void openTab(const char* label)
    {
        QTabWidget* group;
        
        if (fGroupStack.empty() && hwLook::modular()) {
            // the tabs are the content of a module
            hwGroup* module = new hwGroup("", true);
            module->setLayout(new hwColumn());
            module->layout()->QTSetMargins(0);
            module->setModule();
            group = new hwTabs();
            module->layout()->addWidget(group);
            fGeneralLayout->addWidget(module);
        } else if (fGroupStack.empty()) {
            group = new QTabWidget(this);
            fGeneralLayout->addWidget(group);
        } else {
            group = hwLook::modular() ? new hwTabs() : new QTabWidget();
        }
        
        insert(label, group);
        fGroupStack.push(group);
    }
    
    public slots:
    
    void update()
    {
        updateAllGuis();
    }
    
    // Align the controls, whose sizes are known once the style sheet is applied
    void alignControls()
    {
        if (fAligned) return;
        fAligned = true;
        foreach (QWidget* w, findChildren<QWidget*>()) {
            // some styles, as the one of macOS, shift the native controls in their layout
            w->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            w->ensurePolished();
            // a menu keeps the size read before the style sheet, as when it is the first page of tabs
            if (qobject_cast<QComboBox*>(w)) {
                QEvent change(QEvent::StyleChange);
                QApplication::sendEvent(w, &change);
            }
            // the layouts forget the sizes read before
            w->updateGeometry();
            if (w->layout()) w->layout()->invalidate();
        }
        // several first groups, as the presets and the voices, are placed as in a column
        QList<QWidget*> groups;
        bool grows = false;
        for (int i = 0; i < fGeneralLayout->count(); i++) {
            QWidget* w = fGeneralLayout->itemAt(i)->widget();
            if (!w) continue;
            hwGroup* g = dynamic_cast<hwGroup*>(w);
            if (g && !g->isModule()) hwAlign::setRack(g);
            hwAlign::simplify(w);
            hwAlign::setLevels(w, 1);
            hwAlign::arrange(w);
            groups << w;
            grows = grows || hwAlign::canGrow(w);
        }
        foreach (QWidget* w, groups) {
            if (grows && !hwAlign::canGrow(w)) w->setSizePolicy(w->sizePolicy().horizontalPolicy(), QSizePolicy::Maximum);
        }
        fGeneralLayout->setSpacing(1);
    }
    
    // Give to the window the size of the panel, known once the style sheet is applied
    void fitWindow()
    {
        if (fMainWindow) fMainWindow->resize(fMainWindow->centralWidget()->sizeHint());
    }
    
public:
    
    QTGUI(QWidget* parent) : QWidget(parent)
    {
        fGeneralLayout = new QVBoxLayout;
        // room for the screws of the front panel
        if (hwLook::enabled()) fGeneralLayout->setContentsMargins(26, 14, 26, 22);
        if (hwLook::modular()) fGeneralLayout->setContentsMargins(modLook::kHP, 10, modLook::kHP, 12);
        setLayout(fGeneralLayout);
        QWidget::show();
        fAligned = false;
        
        fMainWindow = NULL;
        fTimer = NULL;
    }
    
    QTGUI():QWidget()
    {
        fGeneralLayout = new QVBoxLayout;
        // room for the screws of the front panel
        if (hwLook::enabled()) fGeneralLayout->setContentsMargins(26, 14, 26, 22);
        if (hwLook::modular()) fGeneralLayout->setContentsMargins(modLook::kHP, 10, modLook::kHP, 12);
        setLayout(fGeneralLayout);
        QWidget::show();
        fAligned = false;
        
        fTimer = NULL;
        
        fMainWindow = new QMainWindow;
        QScrollArea *sa = hwLook::enabled() ? new hwScrollArea(fMainWindow) : new QScrollArea(fMainWindow);
        
        sa->setWidgetResizable(true);
        sa->setWidget(this);
        
        fMainWindow->setCentralWidget(sa);
    }
    
    virtual ~QTGUI()
    {
        delete fGeneralLayout;
    }
    
    QString styleSheet()
    {
        QString styleSheet("");
        // the one of the resources of the application
        const char* names[] = {"Modular", "Hardware", "Grey", "Blue", "Salmon", "Default"};
        
        for (int i = 0; i < 5; i++) {
            QFile file(QString(":/%1.qss").arg(names[i]));
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                styleSheet = QLatin1String(file.readAll());
                file.close();
                break;
            }
        }
        
        return styleSheet;
    }
    
    /**
     * Analyses the widget zone metadata declarations and takes
     * appropriate actions
     */
    virtual void declare(FAUSTFLOAT* zone, const char* key, const char* value)
    {
        MetaDataUI::declare(zone, key, value);
    }
    
#if defined(HTTPCTRL) && defined(QRCODECTRL)
    
    //
    // Returns the IP address of the machine (to be qrcoded)
    //
    QString extractIPnum()
    {
        QList<QHostAddress> ipAdresses = QNetworkInterface::allAddresses();
        QList<QHostAddress>::iterator it;
        QString localhost("localhost");
        
        for (it = ipAdresses.begin(); it != ipAdresses.end(); it++) {
            if ((*it).protocol() == QAbstractSocket::IPv4Protocol && (*it) != QHostAddress::LocalHost) {
                return it->toString();
            } else if ((*it).protocol() == QAbstractSocket::IPv4Protocol && (*it) == QHostAddress::LocalHost) {
                localhost = it->toString();
            }
        }
        
        return localhost;
    }
    
    //
    // Used in HTTPD mode, display the QRCode of the URL of the application
    //
    void displayQRCode(int portnum)
    {
        QString url("http://");
        url += extractIPnum();
        url += ":";
        url += QString::number(portnum);
        displayQRCode(url, NULL);
    }
    
    void displayQRCode(const QString& url, QMainWindow* parent = NULL)
    {
        if (parent == NULL) {
            parent = new QMainWindow;
        }
        
        QWidget* centralWidget = new QWidget;
        parent->setCentralWidget(centralWidget);
        //    QTextEdit* httpdText = new QTextEdit(centralWidget);
        QTextBrowser* myBro = new QTextBrowser(centralWidget);
        
        //        //Construction of the flashcode
        //        const int padding = 5;
        //        QRcode* qrc = QRcode_encodeString(url.toLatin1().data(), 0, QR_ECLEVEL_H, QR_MODE_8, 1);
        //
        //        //   qDebug() << "QRcode width = " << qrc->width;
        //
        //        QRgb colors[2];
        //        colors[0] = qRgb(255, 255, 255); 	// 0 is white
        //        colors[1] = qRgb(0, 0, 0); 			// 1 is black
        //
        //        // build the QRCode image
        //        QImage image(qrc->width+2*padding, qrc->width+2*padding, QImage::Format_RGB32);
        //        // clear the image
        //        for (int y = 0; y < qrc->width+2*padding; y++) {
        //            for (int x = 0; x < qrc->width+2*padding; x++) {
        //                image.setPixel(x, y, colors[0]);
        //            }
        //        }
        //        // copy the qrcode inside
        //        for (int y = 0; y < qrc->width; y++) {
        //            for (int x = 0; x < qrc->width; x++) {
        //                image.setPixel(x+padding, y+padding, colors[qrc->data[y*qrc->width+x]&1]);
        //            }
        //        }
        
        const int padding = 5;
        QImage image = getQRCode (url, padding);
        //        QImage big = image.scaledToWidth(qrc->width*8);
        QImage big = image.scaledToWidth(image.width() * 8);
        QLabel* myLabel = new QLabel(centralWidget);
        
        fQrCode = QPixmap::fromImage(big);
        myLabel->setPixmap(fQrCode);
        
        //----Written Address
        
        QString sheet = QString::fromLatin1("a{ text-decoration: underline; color: white; font: Menlo; font-size: 14px }");
        //    myBro->document()->setDefaultStyleSheet(sheet);
        //    myBro->setStyleSheet("*{color: white; font: Menlo; font-size: 14px }");
        
        QString text("<br>Please connect to ");
        text += "<br><a href = " + url + ">"+ url+ "</a>";
        text += "<br>Or scan the QR code below";
        
        myBro->setOpenExternalLinks(true);
        myBro->setHtml(text);
        myBro->setAlignment(Qt::AlignCenter);
        myBro->setFixedWidth(big.width());
        //    myBro->setFixedHeight(myBro->minimumHeight());
        
        QGridLayout *mainLayout = new QGridLayout;
        mainLayout->addWidget(myBro, 0, 1);
        mainLayout->addWidget(myLabel, 1, 1);
        centralWidget->setLayout(mainLayout);
        centralWidget->show();
        centralWidget->adjustSize();
        parent->show();
    }
    
    bool toPNG(const QString& filename, QString& error)
    {
        QFile file(filename);
        if (file.open(QIODevice::WriteOnly)) {
            fQrCode.save(&file, "PNG");
            return true;
        } else {
            error = "Impossible to write file.";
            return false;
        }
    }
#endif
    
    virtual bool run()
    {
        if (!fTimer) {
            fTimer = new QTimer(this);
            QObject::connect(fTimer, SIGNAL(timeout()), this, SLOT(update()));
            fTimer->start(100);
        }
        
        if (hwLook::modular() && !fMainWindow) alignControls();
        if (fMainWindow) {
            // the size of the window depends on the style sheet
            if (hwLook::enabled()) qApp->setStyleSheet(styleSheet());
            if (hwLook::modular()) alignControls();
            fMainWindow->show();
            if (hwLook::enabled()) QTimer::singleShot(0, this, SLOT(fitWindow()));
        }
        return true;
    }
    
    virtual void stop()
    {
        if (fTimer) {
            fTimer->stop();
            delete fTimer;
            fTimer = NULL;
        }
        
        GUI::stop();
    }
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // OPEN AND CLOSE GROUPS
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void openHorizontalBox(const char* label)
    {
        openBox(label, hwLook::modular() ? new hwRow() : new QHBoxLayout());
    }
    
    virtual void openVerticalBox(const char* label)
    {
        openBox(label, hwLook::modular() ? new hwColumn() : new QVBoxLayout());
    }
    
    virtual void openFrameBox(const char*)
    {}
    
    virtual void openTabBox(const char* label)
    {
        openTab(label);
    }
    
    virtual void closeBox()
    {
        QWidget* group = fGroupStack.top();
        fGroupStack.pop();
        if (hwLook::enabled()) {
            // one switch is centered, several ones are aligned
            QList<hwSwitch*> switches;
            foreach (QObject* child, group->children()) {
                if (hwSwitch* w = dynamic_cast<hwSwitch*>(child)) switches << w;
            }
            if (switches.size() == 1 && group->layout()) group->layout()->setAlignment(switches[0], Qt::AlignHCenter);
        }
        if (fGroupStack.empty()) {
            group->show();
            group->adjustSize();
        }
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD BUTTONS AND CHECKBOX
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void addButton(const char* label, FAUSTFLOAT* zone)
    {
        if (MetaDataUI::isHidden(zone)) return;
        QAbstractButton* w = hwLook::enabled() ? new hwButton(shownName(label)) : new QPushButton(label);
//        w->setAttribute(Qt::WA_MacNoClickThrough); // obsolete at least since Qt 5.11
        uiButton* c = new uiButton(this, zone, w);
        
        insert(label, w);
        centerLast(w);
        QObject::connect(w, SIGNAL(pressed()), c, SLOT(pressed()));
        QObject::connect(w, SIGNAL(released()), c, SLOT(released()));
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addToggleButton(const char*, FAUSTFLOAT*)
    {}
    
    virtual void addCheckButton(const char* label, FAUSTFLOAT* zone)
    {
        if (MetaDataUI::isHidden(zone)) return;
        QCheckBox* w = hwLook::enabled() ? new hwSwitch(shownName(label)) : new QCheckBox(label);
        uiCheckButton* c = new uiCheckButton(this, zone, w);
        
        insert(label, w);
        QObject::connect(w, SIGNAL(stateChanged(int)), c, SLOT(setState(int)));
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD NUMERICAL ENTRY
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void addNumEntry(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (isKnob(zone)) {
            addVerticalKnob(label, zone, init, min, max, step);
            return;
        } else if (isRadio(zone)) {
            addVerticalRadioButtons(label, zone, init, min, max, step, fRadioDescription[zone].c_str());
            return;
        } else if (isMenu(zone)) {
            addMenu(label, zone, init, min, max, step, fMenuDescription[zone].c_str());
            return;
        }
        //insert(label, new QDoubleSpinBox());
        if (label && label[0]) openControlBox(label, new QVBoxLayout());
        QDoubleSpinBox* w = hwLook::enabled() ? new hwSpinBox() : new QDoubleSpinBox();
        uiNumEntry* c = new uiNumEntry(this, zone, w, init, min, max, step);
        insert(label, w);
        w->setSuffix(getSuffix(zone));
        QObject::connect(w, SIGNAL(valueChanged(double)), c, SLOT(setValue(double)));
        if (label && label[0]) {
            fixControlBox(QSizePolicy::Maximum);
            closeBox();
        }
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    // the name painted by a button or a switch: none for the "0x00" that the compiler gives to an
    // empty label, nor for the page of a tab, whose name is on the tab
    QString shownName(const char* label)
    {
        const bool onTab = hwLook::modular() && isTabContext();
        return (onTab || startWith(label, "0x")) ? QString() : QString(label);
    }
    
    // the unit after a number. The hardware look centers a number without unit
    QString getSuffix(FAUSTFLOAT* zone)
    {
        const std::string unit = fUnit[zone];
        return (unit.empty() && hwLook::enabled()) ? QString() : QString((" " + unit).c_str());
    }
    
    // the look of the number boxes (addNumDisplay, addValueDisplay)
    static void setNumDisplayStyle(QDoubleSpinBox* w)
    {
        w->setAlignment(Qt::AlignHCenter);
        if (hwLook::enabled()) {
            // the readouts, in the style sheet
            w->setObjectName("readout");
            w->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
            w->setButtonSymbols(QAbstractSpinBox::NoButtons);
            return;
        }
#if 1
        // With a border and NoButtons, some styles (Qt 6 on macOS) still reserve the
        // (hidden) button area, leaving the inner line edit about 1 pixel wide so the
        // value is not visible: place the buttons relative to the border and set an
        // explicit padding so that the line edit gets the whole width.
        w->setStyleSheet(
                         "QDoubleSpinBox {"
                         "border: 2px solid orange;"
                         "border-radius: 5px;"
                         "padding: 0px 3px;"
                         "font-size: 8pt;"
                         "}"
                         "QDoubleSpinBox::up-button, QDoubleSpinBox::down-button {"
                         "subcontrol-origin: border;"
                         "}"
                         );
#endif
        w->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }

    // special num entry without buttons
    virtual void addNumDisplay(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        //insert(label, new QDoubleSpinBox());
        if (label && label[0]) openControlBox(label, new QVBoxLayout());
        QDoubleSpinBox* w = new QDoubleSpinBox();
        setNumDisplayStyle(w);
        uiNumEntry* c = new uiNumEntry(this, zone, w, init, min, max, step);
        insert(label, w);
        w->setSuffix(getSuffix(zone));
        QObject::connect(w, SIGNAL(valueChanged(double)), c, SLOT(setValue(double)));
        if (label && label[0]) closeBox();
        checkForTooltip(zone, w);
        // Metadata is not cleared here, since it will be by the enclosing element calling addNumDisplay
    }

    // the number of a bargraph with [style:numerical], read-only, with the precision of
    // FAUSTFLOAT whatever the range (see QValueDisplay)
    virtual void addValueDisplay(FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max)
    {
        QValueDisplay* w = new QValueDisplay();
        setNumDisplayStyle(w);
        if (hwLook::modular()) w->setObjectName("display");
        w->setRange(min, max);
        new uiValueDisplay(this, zone, w, min);
        insert(0, w);
        w->setSuffix(getSuffix(zone));
        checkForTooltip(zone, w);
        // Metadata is not cleared here, since it will be by the enclosing bargraph
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD KNOBS
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    // a knob of the hardware look, its readout below it
    void addHardwareKnob(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        openControlBox(label, new QVBoxLayout());
        QDial* w = new hwKnob(int(60 * pow(2, fGuiSize[zone])));
        uiSlider* c = new uiSlider(this, zone, w, init, min, max, step, getScale(zone));
        insert(label, w);
        centerLast(w);
        w->setFocusPolicy(Qt::StrongFocus);
        w->setWrapping(DIAL_WRAPPING);
        QObject::connect(w, SIGNAL(valueChanged(int)), c, SLOT(setValue(int)));
        addNumDisplay(0, zone, init, min, max, step);
        fixControlBox(QSizePolicy::Maximum);
        closeBox();
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addVerticalKnob(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (hwLook::enabled()) {
            addHardwareKnob(label, zone, init, min, max, step);
            return;
        }
        openVerticalBox(label);
        QDial* w = new QDial(); //qsynthKnob();
        uiSlider* c = new uiSlider(this, zone, w, init, min, max, step, getScale(zone));
        insert(label, w);
        w->setStyle(new qsynthDialVokiStyle());
        w->setFocusPolicy(Qt::StrongFocus);
        w->setWrapping(DIAL_WRAPPING);
        QObject::connect(w, SIGNAL(valueChanged(int)), c, SLOT(setValue(int)));
        addNumDisplay(0, zone, init, min, max, step);
        
        // compute the size of the knob+display
        int width = int(64 * pow(2, fGuiSize[zone]));
        int height = int(100 * pow(2, fGuiSize[zone]));
        fGroupStack.top()->setMinimumSize(width, height);
        fGroupStack.top()->setMaximumSize(width, height);
        
        closeBox();
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addHorizontalKnob(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (hwLook::enabled()) {
            addHardwareKnob(label, zone, init, min, max, step);
            return;
        }
        openHorizontalBox(label);
        QDial* w = new QDial(); //new qsynthKnob();
        uiSlider* c = new uiSlider(this, zone, w, init, min, max, step, getScale(zone));
        insert(label, w);
        w->setStyle(new qsynthDialVokiStyle());
        w->setFocusPolicy(Qt::StrongFocus);
        w->setWrapping(DIAL_WRAPPING);
        QObject::connect(w, SIGNAL(valueChanged(int)), c, SLOT(setValue(int)));
        addNumDisplay(0, zone, init, min, max, step);
        closeBox();
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD SLIDERS
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void addVerticalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (isKnob(zone)) {
            addVerticalKnob(label, zone, init, min, max, step);
            return;
        } else if (isRadio(zone)) {
            addVerticalRadioButtons(label, zone, init, min, max, step, fRadioDescription[zone].c_str());
            return;
        } else if (isMenu(zone)) {
            addMenu(label, zone, init, min, max, step, fMenuDescription[zone].c_str());
            return;
        }
        openControlBox(label, new QVBoxLayout());
        QSlider* w;
        if (hwLook::enabled()) {
            w = new hwFader(Qt::Vertical);
        } else {
            w = new QSlider(Qt::Vertical);
            w->setMinimumHeight(160);
            w->setMinimumWidth(34);
        }
        //w->setTickPosition(QSlider::TicksBothSides);
        uiSlider* c = new uiSlider(this, zone, w, init, min, max, step, getScale(zone));
        insert(label, w);
        centerLast(w);
        QObject::connect(w, SIGNAL(valueChanged(int)), c, SLOT(setValue(int)));
        addNumDisplay(0, zone, init, min, max, step);
        fixControlBox(QSizePolicy::Preferred);
        closeBox();
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addHorizontalSlider(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min, FAUSTFLOAT max, FAUSTFLOAT step)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (isKnob(zone)) {
            addHorizontalKnob(label, zone, init, min, max, step);
            return;
        } else if (isRadio(zone)) {
            addHorizontalRadioButtons(label, zone, init, min, max, step, fRadioDescription[zone].c_str());
            return;
        } else if (isMenu(zone)) {
            addMenu(label, zone, init, min, max, step, fMenuDescription[zone].c_str());
            return;
        }
        openControlBox(label, new QHBoxLayout());
        QSlider* w;
        if (hwLook::enabled()) {
            w = new hwFader(Qt::Horizontal);
        } else {
            w = new QSlider(Qt::Horizontal);
            w->setMinimumHeight(34);
            w->setMinimumWidth(160);
        }
        //w->setTickPosition(QSlider::TicksBothSides);
        uiSlider* c = new uiSlider(this, zone, w, init, min, max, step, getScale(zone));
        insert(label, w);
        QObject::connect(w, SIGNAL(valueChanged(int)), c, SLOT(setValue(int)));
        addNumDisplay(0, zone, init, min, max, step);
        if (hwLook::enabled()) {
            // readouts of the same width in most cases, to align the faders of a group
            QLayout* row = fGroupStack.top()->layout();
            QWidget* readout = row->itemAt(row->count() - 1)->widget();
            if (hwLook::modular()) {
                currentControl()->setValueLine(static_cast<QDoubleSpinBox*>(readout));
            } else {
                readout->setMinimumWidth(82);
            }
            fixControlHeight();
        }
        closeBox();
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD RADIO-BUTTONS AND MENUS
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void addVerticalRadioButtons(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
                                         FAUSTFLOAT max, FAUSTFLOAT step, const char* mdescr)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (hwLook::modular()) openControlBox(label, new QVBoxLayout());
        uiRadioButtons* w = new uiRadioButtons(this, zone, hwLook::modular() ? "" : label, init, min, max, step, true, mdescr, 0);
        insert(label, w);
        centerLast(w);
        if (hwLook::modular()) {
            fixControlBox(QSizePolicy::Maximum);
            closeBox();
        }
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addHorizontalRadioButtons(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
                                           FAUSTFLOAT max, FAUSTFLOAT step, const char* mdescr)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (hwLook::modular()) openControlBox(label, new QVBoxLayout());
        uiRadioButtons* w = new uiRadioButtons(this, zone, hwLook::modular() ? "" : label, init, min, max, step, false, mdescr, 0);
        insert(label, w);
        centerLast(w);
        if (hwLook::modular()) {
            fixControlBox(QSizePolicy::Maximum);
            closeBox();
        }
        checkForTooltip(zone, w);
        clearMetadata();
    }
    
    virtual void addMenu(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT init, FAUSTFLOAT min,
                         FAUSTFLOAT max, FAUSTFLOAT step, const char* mdescr)
    {
        if (MetaDataUI::isHidden(zone)) return;
        if (label && label[0]) openControlBox(label, new QVBoxLayout());
        uiMenu* w = new uiMenu(this, zone, label, init, min, max, step, mdescr, 0);
        insert(label, w);
        checkForTooltip(zone, w);
        if (label && label[0]) {
            fixControlBox(QSizePolicy::Maximum);
            closeBox();
        }
        clearMetadata();
    }
    
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    //
    // ADD BARGRAPHS
    //
    //////////////////////////////////////////////////////////////////////////////////////////////////////////
    
    virtual void addHorizontalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max)
    {
        if (MetaDataUI::isHidden(zone)) return;
        openControlBox(label, new QVBoxLayout());
        if (isNumerical(zone)) {
            addValueDisplay(zone, min, max);
        } else {
            AbstractDisplay* bargraph;
            bool db = (fUnit[zone] == "dB");
            if (hwLook::enabled()) {
                if (isLed(zone)) {
                    bargraph = new hwLed(min, max, db);
                } else {
                    bargraph = new hwMeter(min, max, false, db);
                }
            } else if (isLed(zone)) {
                if (db) {
                    bargraph = new dbLED(min, max);
                } else {
                    bargraph = new LED(min, max);
                }
            } else {
                if (db) {
                    bargraph = new dbHorizontalBargraph(min, max);
                } else {
                    bargraph = new linHorizontalBargraph(min, max);
                }
            }
            
            new uiBargraph(this, zone, bargraph, min, max);
            insert(label, bargraph);
            if (isLed(zone)) centerLast(bargraph);
            checkForTooltip(zone, bargraph);
        }
        if (hwLook::modular() && (isLed(zone) || isNumerical(zone))) {
            fixControlBox(QSizePolicy::Maximum);
        } else {
            fixControlHeight();
            if (hwLook::modular()) currentControl()->setTitleLeft();
        }
        closeBox();
        clearMetadata();
    }
    
    virtual void addVerticalBargraph(const char* label, FAUSTFLOAT* zone, FAUSTFLOAT min, FAUSTFLOAT max)
    {
        if (MetaDataUI::isHidden(zone)) return;
        openControlBox(label, new QVBoxLayout());
        if (isNumerical(zone)) {
            addValueDisplay(zone, min, max);
        } else {
            AbstractDisplay* bargraph;
            bool db = (fUnit[zone] == "dB");
            if (hwLook::enabled()) {
                if (isLed(zone)) {
                    bargraph = new hwLed(min, max, db);
                } else {
                    bargraph = new hwMeter(min, max, true, db);
                }
            } else if (isLed(zone)) {
                if (db) {
                    bargraph = new dbLED(min, max);
                } else {
                    bargraph = new LED(min, max);
                }
            } else {
                if (db) {
                    bargraph = new dbVerticalBargraph(min, max);
                } else {
                    bargraph = new linVerticalBargraph(min, max);
                }
            }
            new uiBargraph(this, zone, bargraph, min, max);
            insert(label, bargraph);
            centerLast(bargraph);
            addNumDisplay(0, zone, min, min, max, (max-min)/1000.0);
            checkForTooltip(zone, bargraph);
        }
        fixControlBox(QSizePolicy::Preferred);
        closeBox();
        clearMetadata();
    }
};

#ifdef _WIN32
# pragma warning (default: 4100)
#endif

#endif
/**************************  END  QTUI.h **************************/
