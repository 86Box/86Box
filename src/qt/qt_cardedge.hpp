/*
 * 86Box    Component-side view of a moulded card-edge receptacle.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QPainter>
#include <QVarLengthArray>
#include <algorithm>
#include <cmath>

namespace Expansion {
// The bank spans the full housing height and one pitch per contact pair.
// Keep the spring windows in the side walls, separate from the card channel.
inline void drawContactBank(QPainter &p, const QRectF &bank, int count,
                            const QColor &plastic, qreal channelFraction,
                            bool staggered=false, int firstPin=0)
{
    if (bank.isEmpty() || count<1 || count>256)
        return;

    const qreal h=bank.height(), pitch=bank.width()/count;
    const qreal mouth=h*std::clamp(channelFraction,.14,.28);
    const qreal bevel=std::min(h*.064,pitch*.45);
    const qreal cy=bank.center().y();
    const QRectF channel(bank.left(),cy-mouth/2,bank.width(),mouth);
    const bool light=plastic.lightness()>120;
    const QColor shadow=light ? plastic.darker(181) : plastic.darker(170);
    const QColor recess=light ? QColor("#514d44") : QColor("#101115");
    const QColor spring=light ? QColor("#9c9178") : QColor("#b1a184");

    // Sloping lead-in, with a continuous dark opening behind it.
    QLinearGradient lip(bank.topLeft(),bank.bottomLeft());
    lip.setColorAt(.29,shadow);
    lip.setColorAt(.65,plastic.lighter(124));
    p.fillRect(channel.adjusted(-bevel,-bevel,bevel,bevel),lip);
    p.fillRect(channel,QColor("#101113"));

    // Use device-space pitch so a rotated or high-DPI slot keeps its detail.
    const auto t=p.deviceTransform();
    const qreal pixels=pitch*std::hypot(t.m11(),t.m12());
    if (pixels<1.35) {
        for (auto y : {bank.top()+h*.18,bank.bottom()-h*.27})
            p.fillRect(QRectF(bank.left(),y,bank.width(),h*.09),shadow);
        return;
    }

    QVarLengthArray<QRectF,192> windows, tips;
    const qreal width=std::min(pitch*.46,h*.086);
    const qreal depth=h*.125;
    for (int i=0;i<count;++i) {
        const qreal x=bank.left()+(i+.5)*pitch-width/2;
        const qreal offset=h*(staggered && (firstPin+i)%2 ? .215 : .16);
        const qreal top=bank.top()+offset, bottom=bank.bottom()-offset-depth;
        windows.append(QRectF(x,top,width,depth));
        windows.append(QRectF(x,bottom,width,depth));
        // Just the return bend is visible inside each pocket.
        tips.append(QRectF(x+width*.12,top+.52*depth,width*.76,depth*.34));
        tips.append(QRectF(x+width*.12,bottom+.14*depth,width*.76,depth*.34));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(recess);
    p.drawRects(windows.constData(),windows.size());
    p.setBrush(spring);
    p.drawRects(tips.constData(),tips.size());
}
}
