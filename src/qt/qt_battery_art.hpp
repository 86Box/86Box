/*
 * 86Box    Top-view CMOS batteries, holders and RTC modules.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace Expansion {
enum class BatteryStyle {
    CoinCell,
    VartaBlue,
    VartaGreen,
    VartaMempac,
    DallasRtc,
    LithiumCylinder,
    ExternalPack
};

namespace BatteryArt {
// Local drawings are 100 units high. All features scale with the footprint.
inline QLinearGradient metal()
{
    QLinearGradient g(0, 0, 0, 100);
    g.setColorAt(0, QColor("#72777a"));
    g.setColorAt(.32, QColor("#f0eee3"));
    g.setColorAt(.56, QColor("#b6b9b6"));
    g.setColorAt(.78, QColor("#deded5"));
    g.setColorAt(1, QColor("#777c80"));
    return g;
}

inline void mould(QPainter &p, const QRectF &r, double radius, QColor face)
{
    p.setBrush(QColor("#121519"));
    p.drawRoundedRect(r, radius, radius);
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, face.lighter(175));
    g.setColorAt(.14, face.lighter(110));
    g.setColorAt(.85, face.darker(110));
    g.setColorAt(1, face.darker(155));
    p.setBrush(g);
    p.drawRoundedRect(r.adjusted(2, 2, -2, -3), radius * .75, radius * .75);
}

inline void coin(QPainter &p, bool installed)
{
    const QPointF c(50, 50);
    auto disc = [&](double r, const QBrush &brush) {
        p.setBrush(brush);
        p.drawEllipse(c, r, r);
    };
    disc(50, QColor("#131519"));
    disc(48, QColor("#3b3e40"));
    disc(44, QColor("#111417"));
    if (installed) {
        QLinearGradient steel(17, 14, 86, 90);
        steel.setColorAt(0, QColor("#929b9f"));
        steel.setColorAt(.36, QColor("#f3f2e9"));
        steel.setColorAt(.61, QColor("#d1d3cf"));
        steel.setColorAt(1, QColor("#989fa0"));
        disc(42, metal());
        disc(39, QColor("#888f8f"));
        disc(37.5, steel);
        p.fillRect(QRectF(40, 48, 20, 4), QColor("#676c6b"));
        p.fillRect(QRectF(48, 40, 4, 20), QColor("#676c6b"));
    } else {
        disc(39, QColor("#272a2d"));
        disc(29, QColor("#191b20"));
        p.save();
        p.translate(c);
        p.rotate(-32);
        p.setBrush(metal());
        p.drawRoundedRect(QRectF(-9, -31, 18, 54), 4, 4);
        p.fillRect(QRectF(-2, -32, 4, 39), QColor("#1c2023"));
        p.setBrush(QColor("#ad904e"));
        p.drawEllipse(QPointF(0, 15), 5, 5);
        p.restore();
    }
    // Spring latch and the two opposing moulded retaining lips.
    mould(p, {33, 1, 34, 13}, 3, QColor("#36393b"));
    p.setBrush(metal());
    p.drawRoundedRect(QRectF(39, 3, 22, 16), 3, 3);
    p.fillRect(QRectF(42, 8, 16, 3), QColor("#717878"));
    for (double angle : {-46., 46.}) {
        p.save();
        p.translate(c);
        p.rotate(angle);
        mould(p, {-10, 35, 20, 13}, 3, QColor("#34373a"));
        p.restore();
    }
}

inline void sleeve(QPainter &p, const QRectF &r, QColor colour)
{
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, colour.darker(175));
    g.setColorAt(.13, colour);
    g.setColorAt(.32, colour.lighter(134));
    g.setColorAt(.63, colour);
    g.setColorAt(1, colour.darker(190));
    p.setBrush(g);
    p.drawRoundedRect(r, 7, 7);
}

inline void rechargeable(QPainter &p, BatteryStyle style, bool installed)
{
    const bool pack = style == BatteryStyle::VartaMempac;
    const QRectF body(21, 1, 148, 98);
    const double inset = pack ? 43 : 10;
    for (QPointF pad : {QPointF(inset, 50), QPointF(190-inset, 26), QPointF(190-inset, 74)}) {
        p.setBrush(QColor("#806131"));
        p.drawEllipse(pad, 9, 9);
        p.setBrush(QColor("#d8bb7e"));
        p.drawEllipse(pad, 7, 7);
        p.setBrush(installed ? QColor("#c2c6c6") : QColor("#252723"));
        p.drawEllipse(pad, 4, 4);
        if (installed && !pack)
            p.fillRect(QRectF(pad.x() < 95 ? 8 : 161, pad.y()-5, 21, 10), metal());
    }
    if (!installed) {
        p.setPen(QPen(QColor(241, 238, 210, 178), 2.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(body.adjusted(1, 1, -1, -1), 8, 8);
        return;
    }
    if (pack) {
        mould(p, body, 11, QColor("#353f4b"));
        mould(p, body.adjusted(8, 9, -8, -9), 6, QColor("#303844"));
        for (double x : {70., 120.}) {
            p.fillRect(QRectF(x, 12, 3, 75), QColor("#1b2028"));
            p.fillRect(QRectF(x+3, 12, 2, 75), QColor("#49515c"));
        }
        p.setBrush(QColor("#181e23"));
        p.drawEllipse(QPointF(44, 27), 6, 6);
        return;
    }

    p.setBrush(metal());
    p.drawRoundedRect(QRectF(16, 10, 158, 80), 4, 4);
    const QColor colour(style == BatteryStyle::VartaGreen ? "#24785a" : "#255d95");
    p.setBrush(colour.darker(205));
    p.drawRoundedRect(body, 9, 9);
    sleeve(p, body.adjusted(2, 2, -2, -2), colour);
    for (double x : {29., 70., 118., 157.}) {
        p.fillRect(QRectF(x, 6, 3, 88), QColor(0, 0, 0, 58));
        p.fillRect(QRectF(x+3, 7, 2, 86), QColor(255, 255, 255, 54));
    }
}

inline void rtc(QPainter &p, bool installed)
{
    // Match the DIP artwork, with the taller potted body of the clock module.
    if (!installed) {
        for (double x : {3., 63., 125., 185.})
            p.fillRect(QRectF(x, 20, 12, 60), QColor("#202329"));
    }
    for (int row = 0; row < 2; ++row) {
        const double y = row ? 77 : 0;
        mould(p, {1, y, 198, 23}, 4, QColor("#34373b"));
        for (int i = 0; i < 12; ++i) {
            const double x = 12 + i*16;
            p.fillRect(QRectF(x-5, y+5, 10, 13), metal());
            if (!installed)
                p.fillRect(QRectF(x-3, y+8, 6, 7), QColor("#141619"));
        }
    }
    if (!installed) return;
    mould(p, {0, 10, 200, 80}, 6, QColor("#303338"));
    p.setBrush(QColor("#5e6267"));
    p.drawEllipse(QPointF(15, 74), 5, 5);
    p.setBrush(QColor("#15171a"));
    p.drawEllipse(QPointF(15, 72.5), 5, 5);
    p.fillRect(QRectF(8, 18, 184, 1.5), QColor(255, 255, 255, 30));
}

inline void lithium(QPainter &p, bool installed)
{
    mould(p, {0, 0, 210, 100}, 9, QColor("#373a3d"));
    p.setBrush(QColor("#16181b"));
    p.drawRoundedRect(QRectF(8, 9, 194, 82), 5, 5);
    p.fillRect(QRectF(10, 25, 6, 50), metal());
    p.fillRect(QRectF(193, 22, 7, 56), metal());
    if (installed) {
        p.fillRect(QRectF(16, 15, 10, 70), metal());
        p.fillRect(QRectF(180, 33, 14, 34), metal());
        sleeve(p, {21, 10, 164, 80}, QColor("#c9c4b4"));
        p.fillRect(QRectF(124, 10, 8, 80), QColor("#c96a34"));
        sleeve(p, {132, 10, 32, 80}, QColor("#257454"));
    } else {
        QPainterPath spring(QPointF(15, 50));
        for (int i = 0; i < 4; ++i) {
            const double x = 18 + 10*i;
            spring.lineTo(x, 28 + i*2);
            spring.lineTo(x+6, 72 - i*2);
        }
        spring.lineTo(56, 50);
        p.setPen(QPen(QColor("#c1b590"), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(spring);
        p.setPen(Qt::NoPen);
    }
    for (double y : {1., 85.})
        for (double x : {32., 152.})
            mould(p, {x, y, 26, 14}, 3, QColor("#33363c"));
}

inline void external(QPainter &p, bool installed)
{
    mould(p, {0, 12, 22, 76}, 3, QColor("#27292e"));
    if (!installed) {
        for (int i = 0; i < 4; ++i)
            p.fillRect(QRectF(7, 19 + 18*i, 8, 8), QColor("#d9b364"));
        return;
    }
    mould(p, {0, 13, 26, 74}, 4, QColor("#c1baa7"));
    for (int i = 0; i < 4; ++i)
        p.fillRect(QRectF(7, 19 + 18*i, 9, 8), QColor("#8c877a"));
    for (int sign : {-1, 1}) {
        const double y = 50 + sign*26;
        QPainterPath lead(QPointF(20, y));
        lead.cubicTo(42, y, 36, 50+sign*10, 61, 50+sign*10);
        p.setPen(QPen(QColor("#15171b"), 7));
        p.drawPath(lead);
        p.setPen(QPen(QColor(sign < 0 ? "#cb4938" : "#3e4144"), 5));
        p.drawPath(lead);
    }
    p.setPen(Qt::NoPen);
    mould(p, {54, 35, 12, 30}, 3, QColor("#282b30"));
    mould(p, {62, 1, 98, 98}, 9, QColor("#25292e"));
    for (int i = 0; i < 4; ++i)
        sleeve(p, {67, 5 + i*23., 88, 21}, QColor("#343a42"));
    mould(p, {95, 1, 22, 98}, 2, QColor("#26292e"));
}
} // namespace BatteryArt

inline void drawBattery(QPainter &p, const QRectF &box, BatteryStyle style, bool installed)
{
    if (box.isEmpty()) return;
    const bool vertical = box.height() > box.width() && style != BatteryStyle::CoinCell;
    const double w = vertical ? box.height() : box.width();
    const double h = vertical ? box.width() : box.height();
    const double width = style == BatteryStyle::CoinCell ? 100 :
                         style == BatteryStyle::ExternalPack ? 160 :
                         style == BatteryStyle::DallasRtc ? 200 :
                         style == BatteryStyle::LithiumCylinder ? 210 : 190;
    const double scale = std::min(w/width, h/100);
    p.save();
    p.setClipRect(box, Qt::IntersectClip);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.translate(box.center());
    if (vertical) p.rotate(90);
    p.scale(scale, scale);
    p.translate(-width/2, -50);
    switch (style) {
        case BatteryStyle::CoinCell:
            BatteryArt::coin(p, installed);
            break;
        case BatteryStyle::VartaBlue:
        case BatteryStyle::VartaGreen:
        case BatteryStyle::VartaMempac:
            BatteryArt::rechargeable(p, style, installed);
            break;
        case BatteryStyle::DallasRtc:
            BatteryArt::rtc(p, installed);
            break;
        case BatteryStyle::LithiumCylinder:
            BatteryArt::lithium(p, installed);
            break;
        case BatteryStyle::ExternalPack:
            BatteryArt::external(p, installed);
            break;
    }
    p.restore();
}
} // namespace Expansion
