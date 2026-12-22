/*
 * 86Box    Component-side artwork for generic motherboard layouts.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QPainter>
#include <QPainterPath>
#include <QString>

namespace Expansion {
namespace Templates {
namespace Connectors {

enum class Style {
    Idc, Scsi, Posts, Panel, Fan, At, Atx, Din, Ps2, Ps2Pair, Usb, Serial, Parallel, Vga, Audio, Lan, Hole,
    VrmLinear, VrmCompact, VrmSingle, VrmMulti, VrmSlot, VrmSocket
};

struct Footprint {
    const char *name;
    double      width, height;
    Style       style;
    int         columns = 0;
    int         missing = 0; // 1-based position of a polarising blank
};

inline const Footprint *lookup(const QString &kind)
{
    // Nominal component envelopes in mm, including latches. Rear I/O faces left.
    // IDC box headers use a 2.54 mm grid, high density SCSI uses 1.27 mm.
    static constexpr Footprint parts[] = {
        { "header_ide",         58.5,  8.8,  Style::Idc, 20, 20 },
        { "header_fdc",         50.9,  8.8,  Style::Idc, 17, 3 },
        { "header_scsi50",      71.2,  8.8,  Style::Idc, 25 },
        { "header_scsi68",      55,    8,    Style::Scsi, 34 },
        { "header_front_panel", 25.4,  5.08, Style::Panel, 10 },
        { "header_usb",         12.7,  5.08, Style::Posts, 5, 9 },
        { "header_cpu_fan",      8,    6,    Style::Fan, 3 },
        { "header_case_fan",     8,    6,    Style::Fan, 3 },
        { "header_ps2",          7.62, 5.08, Style::Posts, 3, 2 },
        { "header_com",         12.7,  5.08, Style::Posts, 5, 10 },
        { "header_lpt",         33.02, 5.08, Style::Posts, 13 },
        { "power_at",           48,   11,    Style::At, 12 },
        { "power_atx",          43,   11,    Style::Atx, 10 },
        { "power_atx12v",       10,   11,    Style::Atx, 2 },
        { "port_din",           15,   21,    Style::Din },
        { "port_ps2",           15,   14,    Style::Ps2 },
        { "port_ps2_pair",      15,   14,    Style::Ps2Pair },
        { "port_usb",           16,   15,    Style::Usb },
        { "port_com",           17,   31,    Style::Serial, 5 },
        { "port_lpt",           17,   54,    Style::Parallel, 13 },
        { "port_vga",           17,   31,    Style::Vga, 5 },
        { "port_audio",         15,   14,    Style::Audio },
        { "port_lan",           22,   16,    Style::Lan },
        { "vrm_linear",         32,   14,    Style::VrmLinear },
        { "vrm",                40,   13,    Style::VrmCompact },
        { "vrm_single",         46,   20,    Style::VrmSingle },
        { "vrm_split",          65,   27,    Style::VrmSocket },
        { "vrm_socket",         86,   29,    Style::VrmSocket, 1 },
        { "vrm_slot",           94,   31,    Style::VrmSlot },
        { "vrm_slot_long",     115,   31,    Style::VrmSlot, 1 },
        { "vrm_dual",           54,   27,    Style::VrmMulti, 2 },
        { "vrm_triple",         75,   27,    Style::VrmMulti, 3 },
        { "mounting_hole",       7,    7,    Style::Hole }
    };
    for (const auto &part : parts)
        if (kind == QLatin1String(part.name))
            return &part;
    return nullptr;
}

inline void header(QPainter &p, const Footprint &part, bool detail)
{
    const double w = part.width, h = part.height;
    const bool scsi = part.style == Style::Scsi;
    const double pitch = scsi ? 1.27 : 2.54;
    const double side = scsi ? 0.4 : 0.64;
    p.setBrush(QColor(35, 38, 40));
    p.drawRoundedRect(QRectF(0, 0, w, h), .4, .4);
    if (scsi || part.style == Style::Idc) {
        p.fillRect(QRectF(.4, .25, w-.8, .45), QColor(90, 93, 93));
        QPainterPath well;
        well.moveTo(2.4, 1.15);
        well.lineTo(w-2.4, 1.15);
        well.lineTo(w-(scsi ? 3.8 : 2.4), h-1.15);
        well.lineTo(scsi ? 3.8 : 2.4, h-1.15);
        p.fillPath(well, QColor(12, 14, 17));
        if (!scsi)
            p.fillRect(QRectF(w/2-2.25, 0, 4.5, 1.3), QColor(12, 14, 17));
        p.setBrush(QColor(151, 150, 141));
        const QPointF mark[] = { QPointF(.5, 1.6), QPointF(1.9, 1.6), QPointF(1.2, 2.7) };
        p.drawPolygon(mark, 3);
    } else if (part.style == Style::Panel) {
        // Separate the jumper blocks without adding silkscreen text.
        const QColor blocks[] = { QColor(72, 111, 81), QColor(131, 84, 64),
                                  QColor(66, 94, 122), QColor(160, 131, 72) };
        for (int row = 0; row < 2; ++row)
            for (int block = 0; block < 2; ++block)
                p.fillRect(QRectF(.12+block*5*pitch, .12+row*pitch, 5*pitch-.24, pitch-.24),
                           blocks[row*2+block]);
    } else if (part.style == Style::Fan) {
        p.fillRect(QRectF(0, 0, w, h), QColor(220, 215, 187));
        p.fillRect(QRectF(.6, .3, w-1.2, 1.4), QColor(161, 152, 125));
        p.fillRect(QRectF(.6, .3, w-1.2, .75), QColor(252, 248, 226));
    }
    const int rows = part.style == Style::Fan ? 1 : 2;
    for (int i = 0; i < part.columns; ++i) {
        const double x = w/2 + (i-(part.columns-1)*.5)*pitch;
        for (int row = 0; row < rows; ++row) {
            if (i*2+row+1 == part.missing)
                continue;
            const double y = rows == 1 ? 3.6 : h/2 + (row-.5)*(scsi ? 2.54 : pitch);
            if (detail && !scsi)
                p.fillRect(QRectF(x-.55, y-.55, 1.1, 1.1), QColor(110, 82, 43));
            p.fillRect(QRectF(x-side/2, y-side/2, side, side), QColor(249, 218, 147));
        }
    }
}

inline void power(QPainter &p, const Footprint &part)
{
    const double w = part.width;
    const QColor ivory(239, 232, 209), shade(154, 144, 117);
    p.setBrush(shade);
    p.drawRoundedRect(QRectF(0, 1.5, w, 9.5), .55, .55);
    p.fillRect(QRectF(.25, 1.65, w-.5, 9), ivory);
    if (part.style == Style::At) {
        // Two adjacent six-position P8/P9 friction locks (Molex 15-48-0106).
        for (int i = 0; i < 12; ++i) {
            const double x = w/2 + (i-5.5)*3.96;
            p.fillRect(QRectF(x-1.6, .35, 3.2, 3.1), shade);
            p.fillRect(QRectF(x-1.45, .35, 2.9, 1.45), ivory);
            p.fillRect(QRectF(x-.7, 5.3, 1.4, 1.4), shade);
            p.fillRect(QRectF(x-.57, 5.4, 1.14, 1.14), QColor(234, 239, 236));
        }
        p.fillRect(QRectF(w/2-.2, 1.5, .4, 9.5), shade);
        return;
    }
    // Molex SD-5566-002, sheet 1. Four and twenty circuits share this key pattern.
    p.fillRect(QRectF(w/2-2, 0, 4, 1.5), shade);
    p.fillRect(QRectF(w/2-2, 0, 4, .75), ivory);
    for (int row = 0; row < 2; ++row) {
        for (int i = 0; i < part.columns; ++i) {
            const double x = w/2 + (i-(part.columns-1)*.5)*4.2;
            const double y = 4.05 + row*4.2;
            const double chamfer = ((i+1)/2 + row)%2 == 1 ? 1 : 0;
            QPainterPath well;
            well.moveTo(x-1.72, y-1.72);
            well.lineTo(x+1.72, y-1.72);
            well.lineTo(x+1.72, y+1.72-chamfer);
            well.lineTo(x+1.72-chamfer, y+1.72);
            well.lineTo(x-1.72+chamfer, y+1.72);
            well.lineTo(x-1.72, y+1.72-chamfer);
            p.fillPath(well, QColor(117, 108, 87));
            p.fillRect(QRectF(x-.55, y-.55, 1.1, 1.1), QColor(214, 218, 210));
        }
    }
}

inline void rear(QPainter &p, const Footprint &part)
{
    const double w = part.width, h = part.height;
    const Style s = part.style;
    const QColor dark(36, 39, 43), steel(160, 165, 165), bright(225, 228, 223);
    QLinearGradient shell(0, 0, 0, h);
    shell.setColorAt(0, QColor(96, 103, 106));
    shell.setColorAt(.09, bright);
    shell.setColorAt(.68, steel);
    shell.setColorAt(.95, QColor(128, 132, 133));
    shell.setColorAt(1, dark);
    if (s == Style::Serial || s == Style::Parallel || s == Style::Vga) {
        const QColor plastic = s == Style::Parallel ? QColor(141, 65, 103) :
                               s == Style::Vga ? QColor(53, 78, 159) : QColor(53, 120, 132);
        const int rows = s == Style::Vga ? 3 : 2;
        for (int row = 0; row < rows; ++row) {
            const int count = part.columns - (rows == 2 ? row : 0);
            for (int i = 0; i < count; ++i) {
                const double y = h/2 + (i-(count-1)*.5)*(rows == 2 ? 2.77 : 2.29)
                                 + (rows == 3 ? (row == 1 ? .57 : -.57) : 0);
                const double x = 16.3 - row*(rows == 2 ? 2.84 : 1.98);
                p.fillRect(QRectF(10, y-.34, x-10, .68), steel);
                p.setBrush(bright);
                p.drawEllipse(QPointF(x, y), .58, .58);
            }
        }
        p.fillRect(QRectF(0, 5.6, 5.5, h-11.2), shell);
        p.fillRect(QRectF(5.5, 0, 1, h), bright);
        p.fillRect(QRectF(6.5, 4.3, 5, h-8.6), plastic);
        p.fillRect(QRectF(6.5, 4.3, .7, h-8.6), plastic.lighter(125));
        p.fillRect(QRectF(.25, 6, .9, h-12), plastic);
        for (double y : { 3., h-3. }) {
            p.fillRect(QRectF(1, y-1.95, 4.5, 3.9), steel);
            p.fillRect(QRectF(1, y-.9, 4.5, 1.25), bright);
            p.fillRect(QRectF(6.5, y-1.5, 8, 3), dark);
            p.fillRect(QRectF(8, y-.55, 7.5, 1.1), steel);
        }
        return;
    }
    if (s == Style::Din || s == Style::Audio) {
        p.setBrush(dark);
        p.drawRoundedRect(QRectF(2, 0, w-2, h), 1.2, 1.2);
        p.fillRect(QRectF(0, 1, 2.5, h-2), s == Style::Audio ? QColor(127, 175, 115) : dark);
        p.fillRect(QRectF(4, 1.5, w-6, .9), QColor(87, 91, 93));
        for (double y : { 3., h-5. })
            p.fillRect(QRectF(w-2.7, y, 2.7, 2), steel);
        return;
    }
    p.fillRect(QRectF(0, 0, w, h), shell);
    p.fillRect(QRectF(.4, 0, .7, h), bright);
    p.fillRect(QRectF(w-1, .6, 1, h-1.2), steel.darker(155));
    if (s == Style::Ps2 || s == Style::Ps2Pair) {
        p.fillRect(QRectF(.2, 1, 1.2, h-2), s == Style::Ps2Pair ? QColor(88, 153, 94) : QColor(125, 86, 145));
        p.fillRect(QRectF(3, h/2-1.5, 7, 3), dark);
        p.fillRect(QRectF(3, h/2-.9, 6, 1.8), steel);
    } else {
        for (double y : { 2.5, h-5.5 }) {
            p.fillRect(QRectF(3.5, y, 7, 3), dark);
            p.fillRect(QRectF(4, y+.45, 6.5, 2.1), bright);
            if (s == Style::Lan)
                p.fillRect(QRectF(.2, y, 1.5, 2.5), y < h/2 ? QColor(75, 120, 68) : QColor(175, 140, 62));
        }
    }
}

inline void capacitor(QPainter &p, double x, double y, double radius, bool detail)
{
    const QPointF center(x, y);
    p.setBrush(QColor(33, 38, 51));
    p.drawEllipse(center, radius, radius);
    const double r = radius * .78;
    if (detail) {
        p.setPen(QPen(QColor(147, 156, 169), radius * .17));
        p.drawArc(QRectF(x-.88*radius, y-.88*radius, 1.76*radius, 1.76*radius), -22*16, 44*16);
        p.setPen(Qt::NoPen);
        QLinearGradient can(x-r, y-r, x+r, y+r);
        can.setColorAt(0, QColor(227, 226, 218));
        can.setColorAt(.55, QColor(196, 198, 195));
        can.setColorAt(1, QColor(156, 158, 158));
        p.setBrush(can);
    } else {
        p.setBrush(QColor(198, 199, 193));
    }
    p.drawEllipse(center, r, r);
    if (radius > 3.5 || detail) {
        p.setPen(QPen(QColor(119, 124, 125), .33));
        const double a = .55*r;
        p.drawLine(QPointF(x-a, y-a), QPointF(x+a, y+a));
        p.drawLine(QPointF(x-a, y+a), QPointF(x+a, y-a));
        p.setPen(Qt::NoPen);
    }
}

inline void choke(QPainter &p, double x, double y, double radius, int turns)
{
    // Round enamel wire wraps over the top of a ferrite or powdered-iron core.
    p.save();
    p.translate(x, y);
    p.scale(radius, radius);
    p.setPen(QPen(QColor(43, 43, 36), .60));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(), .62, .62);
    p.setPen(QPen(QColor(149, 140, 81), .38));
    p.drawEllipse(QPointF(), .62, .62);
    const QPen copper(QColor(111, 55, 33), .26, Qt::SolidLine, Qt::RoundCap);
    const QPen glint(QColor(211, 132, 76), .14, Qt::SolidLine, Qt::RoundCap);
    for (int i = 0; i < turns; ++i) {
        p.setPen(copper);
        p.drawLine(QPointF(.39, -.045), QPointF(.85, .045));
        p.setPen(glint);
        p.drawLine(QPointF(.49, -.035), QPointF(.76, .015));
        p.rotate(360. / turns);
    }
    p.restore();
}

// Edge-on toroid. The winding covers the curved sides of the core.
// Coordinates are physical millimetres, independent of board zoom.
inline void uprightChoke(QPainter &p, QPointF center, double length, double width, int turns)
{
    p.save();
    p.translate(center);
    const QRectF toroid(-length/2,-width/2,length,width);
    const double r=width*.43;
    p.setBrush(QColor(21,24,17,150));
    p.drawRoundedRect(toroid.translated(.5,.7),r,r);
    QLinearGradient core(0,-width/2,0,width/2);
    core.setColorAt(0,QColor("#263b2b"));
    core.setColorAt(.27,QColor("#779a68"));
    core.setColorAt(.53,QColor("#9ab080"));
    core.setColorAt(1,QColor("#243d28"));
    p.setBrush(core);
    p.drawRoundedRect(toroid,r,r);
    QLinearGradient copper(0,-width/2,0,width/2);
    copper.setColorAt(0,QColor("#71351a"));
    copper.setColorAt(.22,QColor("#c57839"));
    copper.setColorAt(.39,QColor("#f3c383"));
    copper.setColorAt(.62,QColor("#b96c31"));
    copper.setColorAt(1,QColor("#5e301c"));
    const double pitch=(length-width*.86)/(turns-1);
    const double wire=std::min(1.7,pitch*.68);
    for (int i=0;i<turns;++i) {
        const double x=(i-(turns-1)*.5)*pitch;
        const QLineF loop(x-.55,-width*.455,x+.55,width*.455);
        p.setPen(QPen(QColor("#482613"),wire+.38,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(loop);
        p.setPen(QPen(copper,wire,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(loop);
    }
    p.restore();
}

inline void soic(QPainter &p, double x, double y, int pins, bool detail)
{
    const double halfWidth = pins == 20 ? 3.75 : 1.95;
    const double halfLength = (pins/2)*.635;
    const QColor tin(175, 177, 175);
    if (detail) {
        for (int i = 0; i < pins/2; ++i)
            p.fillRect(QRectF(x-halfWidth-1.1, y-halfLength+.41+1.27*i,
                              2*halfWidth+2.2, .45), tin);
    } else {
        p.fillRect(QRectF(x-halfWidth-1, y-halfLength+.25, 2*halfWidth+2, 2*halfLength-.5),
                   QColor(105, 108, 107));
    }
    p.fillRect(QRectF(x-halfWidth, y-halfLength, 2*halfWidth, 2*halfLength), QColor(37, 39, 43));
    p.fillRect(QRectF(x-halfWidth, y-halfLength, .36, 2*halfLength), QColor(70, 73, 78));
    if (detail) {
        p.setBrush(QColor(90, 92, 96));
        p.drawEllipse(QPointF(x-halfWidth+.95, y-halfLength+.85), .38, .38);
    }
}

inline void regulator(QPainter &p, const Footprint &part)
{
    const bool detail = p.deviceTransform().mapRect(QRectF(0, 0, 1, 1)).width() > 1.65;
    const QColor tin(180, 181, 176), epoxy(35, 37, 40);
    if (part.style == Style::VrmLinear) {
        // Upright TO-220 on a short extruded heatsink, typical of 3.3 V 486 boards.
        capacitor(p, 4.25, 7, 4, detail);
        capacitor(p, 27.75, 7, 4, detail);
        p.fillRect(QRectF(9, 5, 14, 2), epoxy);
        for (int i = 0; i < 7; ++i) {
            p.fillRect(QRectF(9.4+2*i, .8, 1.2, 4.4), epoxy);
            p.fillRect(QRectF(9.4+2*i, .8, .45, 4.4), QColor(93, 96, 99));
        }
        p.fillRect(QRectF(11, 7, 10, 1.2), tin);
        p.fillRect(QRectF(11, 8.2, 10, 3.3), epoxy);
        for (double x : { 13.46, 16., 18.54 })
            p.fillRect(QRectF(x-.45, 11.5, .9, 1.75), tin);
        return;
    }
    auto mosfet=[&](double x,double y) {
        p.fillRect(QRectF(x-4.6,y-6,9.2,3.8),tin);
        p.fillRect(QRectF(x-5,y-3.85,10,8.2),epoxy);
        p.fillRect(QRectF(x-4.7,y-3.65,9.4,.57),QColor(78,79,83));
        for (double dx : {-2.54,2.54})
            p.fillRect(QRectF(x+dx-.62,y+4.35,1.24,2.55),tin);
    };
    if (part.style == Style::VrmSlot) {
        // SE440BX-2 and AX6BC. The second toroid is input filtering,
        // not evidence of a second switching phase.
        for (double x : {7.,20.5,34.}) capacitor(p,x,7,6.35,detail);
        for (double x : {13.75,27.25}) capacitor(p,x,20,6.35,detail);
        uprightChoke(p,{52,7},20,10,part.columns ? 6 : 3);
        mosfet(46.5,22);
        mosfet(57.5,22);
        soic(p,71,22,16,detail);
        if (part.columns) {
            uprightChoke(p,{92,23},21,10,8);
            for (double x : {69.,79.,89.,99.,109.}) capacitor(p,x,7,4.7,detail);
        } else {
            capacitor(p,69,7,6.35,detail);
            capacitor(p,87,7,6.35,detail);
        }
        return;
    }
    if (part.style == Style::VrmSocket) {
        // Split-plane Socket 7 and a wider socket board with input LC.
        for (double x : {6.5,19.5}) {
            capacitor(p,x,6.5,6.1,detail);
            capacitor(p,x,20,6.1,detail);
        }
        uprightChoke(p,{37,7},19,9.5,5);
        mosfet(32,19);
        mosfet(43,19);
        soic(p,56,8,16,detail);
        capacitor(p,56,20.5,5.9,detail);
        if (part.columns) {
            uprightChoke(p,{75,20.5},18,9,7);
            capacitor(p,68.5,6.5,5.5,detail);
            capacitor(p,80,6.5,5.5,detail);
        }
        return;
    }
    if (part.style == Style::VrmSingle || part.style == Style::VrmCompact) {
        // One synchronous buck stage (HIP6004 topology), two tabbed DPAK switches.
        for (double x : { 3.6, 10.8 }) {
            p.fillRect(QRectF(x-3, .7, 6, 2), tin);
            p.fillRect(QRectF(x-3.25, 2.45, 6.5, 6.1), epoxy);
            p.fillRect(QRectF(x-3, 2.65, 6, .45), QColor(76, 80, 84));
            for (double dx : { -2.29, 2.29 })
                p.fillRect(QRectF(x+dx-.45, 8.55, .9, 2.5), tin);
        }
        if (part.style == Style::VrmCompact) {
            choke(p, 20.45, 6.5, 6, 8);
            for (double x : { 30., 36.6 })
                capacitor(p, x, 6.5, 3.15, detail);
        } else {
            p.save();
            p.translate(7.2, 15.65);
            p.rotate(90);
            soic(p, 0, 0, 16, detail);
            p.restore();
            choke(p, 21.7, 10, 7.3, 8);
            for (double x : { 33.25, 41.75 })
                for (double y : { 5., 15. })
                    capacitor(p, x, y, 4., detail);
        }
        return;
    }

    // One PWM controller per bank. Each 21 mm phase repeats a compact SO-8
    // switch group (Linear Technology DN234), one choke and two output cans.
    // Typical two/three-phase topologies: Intersil AN9961.1 and AN9906.
    soic(p, 6, 8, 20, detail);
    capacitor(p, 6, 21.65, 5., detail);
    for (int phase = 0; phase < part.columns; ++phase) {
        const double start = 12 + phase*21;
        for (double y : { 2.85, 8.25, 13.65 })
            soic(p, start+3.45, y, 8, detail);
        choke(p, start+13.9, 8.25, 6.85, 6);
        for (double dx : { 5.25, 15.75 })
            capacitor(p, start+dx, 21.65, 5., detail);
    }
}

} // namespace Connectors

inline QSizeF connectorSize(const QString &kind)
{
    const auto *part = Connectors::lookup(kind);
    return part ? QSizeF(part->width, part->height) : QSizeF();
}

inline bool drawConnector(QPainter &p, const QRectF &rect, const QString &kind)
{
    using Connectors::Style;
    const auto *part = Connectors::lookup(kind);
    if (!part || rect.isEmpty())
        return false;

    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.translate(rect.center());
    const bool vertical = part->style != Style::Hole && !kind.startsWith(QLatin1String("port_")) &&
                         (rect.width() < rect.height()) != (part->width < part->height);
    if (vertical)
        p.rotate(90);
    p.scale((vertical ? rect.height() : rect.width()) / part->width,
            (vertical ? rect.width() : rect.height()) / part->height);
    p.translate(-part->width/2, -part->height/2);
    switch (part->style) {
        case Style::Idc: case Style::Scsi: case Style::Posts: case Style::Panel: case Style::Fan:
            Connectors::header(p, *part, p.deviceTransform().mapRect(QRectF(0, 0, 1, 1)).width() > 3);
            break;
        case Style::At: case Style::Atx:
            Connectors::power(p, *part);
            break;
        case Style::VrmLinear: case Style::VrmCompact: case Style::VrmSingle: case Style::VrmMulti:
        case Style::VrmSlot: case Style::VrmSocket:
            Connectors::regulator(p, *part);
            break;
        case Style::Hole:
            p.setBrush(QColor(184, 159, 98));
            p.drawEllipse(QPointF(3.5, 3.5), 3.5, 3.5);
            p.setBrush(QColor(220, 202, 158));
            p.drawEllipse(QPointF(3.5, 3.5), 3.05, 3.05);
            p.setBrush(QColor(40, 42, 42));
            p.drawEllipse(QPointF(3.5, 3.5), 1.98, 1.98);
            break;
        default:
            Connectors::rear(p, *part);
            break;
    }
    p.restore();
    return true;
}

} // namespace Templates
} // namespace Expansion
