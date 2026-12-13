/*
 * 86Box    Early CPU sockets, component-side view in millimetres.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainterPath>
#include "qt_expansion_cpu.hpp"

namespace ProcessorArt::Early {
inline void plate(QPainter &p,QRectF rect,QColor color,double radius=.4)
{
    QLinearGradient g(rect.topLeft(),rect.bottomRight());
    g.setColorAt(0,color.lighter(145));
    g.setColorAt(.42,color);
    g.setColorAt(1,color.darker(125));
    p.setPen(QPen(color.darker(195),.16));
    p.setBrush(g);
    p.drawRoundedRect(rect,radius,radius);
}

inline void spring(QPainter &p,QRectF rect,QColor color)
{
    QLinearGradient g(rect.topLeft(),rect.bottomLeft());
    g.setColorAt(0,color.darker(195));
    g.setColorAt(.18,color.lighter(115));
    g.setColorAt(.4,color.darker(125));
    g.setColorAt(.75,color.lighter(155));
    g.setColorAt(1,color.darker(180));
    p.fillRect(rect,g);
}

inline void receptacle(QPainter &p,QPointF pt,double r)
{
    p.setPen(Qt::NoPen);
    QLinearGradient metal(pt-QPointF(r,r),pt+QPointF(r,r));
    metal.setColorAt(0,QColor("#926538"));
    metal.setColorAt(.37,QColor("#ffebb0"));
    metal.setColorAt(.65,QColor("#c39249"));
    metal.setColorAt(1,QColor("#fae2ad"));
    p.setBrush(QColor("#16171a"));
    p.drawEllipse(pt,r+.16,r+.16);
    p.setBrush(metal);
    p.drawEllipse(pt,r,r);
    p.setBrush(QColor("#57402e"));
    p.drawEllipse(pt,r*.68,r*.68);
    p.setBrush(QColor("#121116"));
    p.drawEllipse(pt,r*.49,r*.49);
}

inline void dip(QPainter &p,const Model &m)
{
    // Harwin D2840-42, 0.6 inch row spacing.
    const double w=m.w,h=m.h;
    QPainterPath frame,notch;
    frame.addRoundedRect(QRectF(.09,.09,w-.18,h-.18),.56,.56);
    notch.addEllipse(QPointF(w/2,0),1.5,1.45);
    for (int j=0;j<3;++j)
        notch.addRoundedRect(QRectF(3.2,2.4+j*16.1,w-6.4,13.8),.54,.54);
    const auto body=frame.subtracted(notch);
    p.setPen(QPen(QColor("#121316"),.16));
    p.setBrush(QColor("#303033"));
    p.drawPath(body);
    p.setClipPath(body,Qt::IntersectClip);
    for (double x : {1.2,w-1.2}) {
        p.fillRect(QRectF(x-.93,.35,1.86,h-.7),QColor("#49494c"));
        for (int j=0;j<20;++j)
            receptacle(p,{x,1.27+j*2.54},.76);
    }
    for (double y : {17.34,33.44})
        plate(p,{w/2-1.3,y-.64,2.6,1.28},QColor("#47474a"));
    p.setBrush(QColor("#d9c198"));
    p.drawPolygon(QPolygonF{{2.55,1.27},{3.74,.61},{3.74,1.93}});
}

inline QVector<QPointF> pgaContacts(int pins)
{
    // Intel 80286 figure 3-72, Intel386 DX figure 1-1.
    const int n=pins==68 ? 11 : 14;
    const int rows=pins==68 ? 2 : 3;
    QVector<QPointF> result;
    result.reserve(pins);
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        const int dx=std::min(x,n-1-x),dy=std::min(y,n-1-y);
        if (std::min(dx,dy)>=rows || (pins==68 && !dx && !dy))
            continue;
        result.append({(x-(n-1)*.5)*2.54,(y-(n-1)*.5)*2.54});
    }
    return result;
}

inline void pga(QPainter &p,const Model &m)
{
    const double half=m.w/2;
    const double gap=m.pins==68 ? 8.36 : 9.56;
    p.translate(half,half);
    QPainterPath frame,opening;
    frame.addRoundedRect(QRectF(-half+.12,-half+.12,m.w-.24,m.h-.24),1,1);
    opening.addRoundedRect(QRectF(-gap,-gap,2*gap,2*gap),.84,.84);
    const auto body=frame.subtracted(opening);
    p.setBrush(QColor("#333438"));
    p.setPen(QPen(QColor("#101113"),.22));
    p.drawPath(body);
    p.setClipPath(body,Qt::IntersectClip);
    p.setPen(QPen(QColor("#55575b"),.18));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(-half+.5,-half+.5,m.w-1,m.h-1),.76,.76);
    p.drawRoundedRect(QRectF(-gap-.4,-gap-.4,2*gap+.8,2*gap+.8),.94,.94);
    const auto points=pgaContacts(m.pins);
    for (const auto &pt : points)
        receptacle(p,pt,.77);
    p.setBrush(QColor("#efd384"));
    p.setPen(Qt::NoPen);
    if (m.pins==68)
        p.drawPolygon(QPolygonF{{-half+.9,half-.9},{-half+.9,half-3.1},{-half+3.1,half-.9}});
    else
        p.drawPolygon(QPolygonF{{half-.72,-half+.72},{half-2.8,-half+.72},{half-.72,-half+2.8}});
}

// Preci-Dip 540-88-044/068-24-008. The contact length is measured
// from the pocket wall so adjacent banks never enter the same corner.
inline void plcc(QPainter &p,const Model &m)
{
    const double h=m.w/2, pocket=(m.pins==44 ? 16.99 : 24.61)/2;
    const double span=(m.pins/4-1)*1.27;
    const QColor dark("#15161a"),polymer("#3c3e42");
    p.translate(h,h);
    plate(p,{-h+.12,-h+.12,m.w-.24,m.h-.24},polymer,.78);
    plate(p,{-pocket,-pocket,2*pocket,2*pocket},dark,.58);
    const double floor=pocket-1.22;
    plate(p,{-floor,-floor,2*floor,2*floor},QColor("#434449"));
    for (int j=0;j<4;++j) {
        const double a=floor*.36, r=floor*.23;
        p.setPen(QPen(QColor("#67696c"),.2));
        p.setBrush(QColor("#16171a"));
        p.drawEllipse(QPointF(a,a),r,r);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#292a2d"));
        p.drawEllipse(QPointF(a,a+.15),r*.78,r*.78);
        plate(p,{-floor+.96,-floor+.96,1.12,1.12},polymer,.24);
        if (j%2==0)
            plate(p,{-h+.65,-h+.65,2.5,2.5},dark,.42);
        for (int i=0;i<m.pins/4;++i) {
            double x=i*1.27-span/2;
            p.fillRect(QRectF(x-.43,-h+.83,.86,h-pocket+1.),dark);
            spring(p,{x-.22,-h+1.17,.44,h-pocket-.13},QColor("#c0c2bd"));
            spring(p,{x-.34,-pocket+.08,.68,1.01},QColor("#d7d9d4"));
        }
        p.rotate(90);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#ded5b3"));
    p.drawPolygon(QPolygonF{{-.56,-h+.37},{.56,-h+.37},{0.,-h+1.02}});
}

// 3M Textool TS-0359, 68-lead carrier with a removable sliding lid.
inline void clcc(QPainter &p,const Model &m,bool installed,const QString &variant)
{
    const double h=m.w/2,b=m.body/2;
    const QColor polymer("#424348"),ceramic("#605069"),metal("#b3b7b9"),gold("#dbad5c");
    p.translate(h,h);
    plate(p,{-h+.12,-h+.12,m.w-.24,m.w-.24},polymer,.58);
    plate(p,{-12.58,-12.58,25.16,25.16},QColor("#17171a"));
    for (double x : {-14.02,14.02}) {
        plate(p,{x-.78,-13.68,1.56,27.36},QColor("#222328"));
        for (double y : {-10.,0.,10.})
            plate(p,{x-.94,y-1.8,1.88,3.6},metal,.18);
    }
    if (!installed) {
        plate(p,{-9.5,-9.5,19,19},polymer);
        for (int j=0;j<4;++j) {
            for (int i=-8;i<=8;++i) {
                const double x=i*1.27;
                p.fillRect(QRectF(x-.46,-12.44,.92,1.66),QColor("#090a0d"));
                spring(p,{x-.29,-12.24,.58,1.55},gold);
            }
            plate(p,{-8.45,-8.45,2.04,2.04},QColor("#26282a"),.85);
            p.rotate(90);
        }
        plate(p,{-5.26,-5.26,10.52,10.52},QColor("#2a2b30"),.82);
    } else {
        QPainterPath chip;
        chip.moveTo(-b,-b);chip.lineTo(b,-b);chip.lineTo(b,b);
        chip.lineTo(-b+1.8,b);chip.lineTo(-b,b-1.8);chip.closeSubpath();
        p.setPen(QPen(QColor("#362938"),.24));
        p.setBrush(ceramic);
        p.drawPath(chip);
        for (int j=0;j<4;++j) {
            for (int i=-8;i<=8;++i)
                p.fillRect(QRectF(i*1.27-.32,-b,.64,.44),gold);
            p.rotate(90);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(gold);
        p.drawEllipse(QPointF(-8.9,9.3),.55,.55);
        if (variant=="clcc68_lid") {
            plate(p,{-13.85,-13.55,27.7,27.1},metal,.86);
            plate(p,{-10.4,-10.65,20.8,21.3},QColor("#898d92"),.95);
            plate(p,{-9.9,-10.15,19.8,20.3},metal,.75);
        } else {
            for (double x : {-12.15,12.15}) {
                plate(p,{x-1.65,-13.45,3.3,26.9},metal,.22);
                for (double y : {-8.,8.})
                    spring(p,{x-1.5,y-1.62,3.,3.24},metal);
            }
            plate(p,{-10.78,-13.47,21.56,3.03},metal,.12);
        }
    }
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#ead3a0"));
    p.drawPolygon(QPolygonF{{-11.3,14.77},{-9.2,14.77},{-10.25,13.74}});
}
}
