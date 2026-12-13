/*
 * 86Box    Cartridge coolers. All dimensions in mm.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include "qt_expansion_cpu.hpp"
#include <QPainterPath>
#include <QRadialGradient>
#include <cmath>

namespace ProcessorArt::Cooling {
inline Sink sink(const Model &m,const QString &variant)
{
    Sink s=m.cooler;
    if (variant.endsWith("passive")) s.fan=false;
    return s;
}

inline void fanFace(QPainter &p,const QPainterPath &blade)
{
    const QColor black("#111315"),plastic("#303338"),rim("#555960");
    QLinearGradient shroud(-25,-25,25,25);
    shroud.setColorAt(0,QColor("#4c5055"));
    shroud.setColorAt(.46,plastic);
    shroud.setColorAt(1,QColor("#212528"));
    p.setBrush(shroud);
    p.setPen(QPen(black,.6));
    p.drawRoundedRect(QRectF(-25,-25,50,50),2,2);
    p.setPen(QPen(QColor("#73777a"),.28));
    p.drawRoundedRect(QRectF(-24.4,-24.4,48.8,48.8),1.7,1.7);
    p.setBrush(black);
    p.setPen(QPen(QColor("#191a1d"),1.15));
    p.drawEllipse(QPointF(),23.65,23.65);
    p.setPen(QPen(rim,.4));
    p.drawEllipse(QPointF(),23.25,23.25);
    for (double x : {-21.,21.}) for (double y : {-21.,21.}) {
        p.setBrush(QColor("#a4a4a0"));
        p.setPen(QPen(black,.4));
        p.drawEllipse(QPointF(x,y),1.75,1.75);
        p.drawLine(QPointF(x-1,y),QPointF(x+1,y));
        p.drawLine(QPointF(x,y-1),QPointF(x,y+1));
    }
    p.save();
    QLinearGradient g(10,-6,18,4);
    g.setColorAt(0,QColor("#5b6065"));
    g.setColorAt(.38,QColor("#3a3f44"));
    g.setColorAt(.84,QColor("#202327"));
    g.setColorAt(1,QColor("#4a4e52"));
    p.setPen(QPen(QColor("#60636a"),.24));
    p.setBrush(g);
    for (int i=0;i<7;++i) {
        p.drawPath(blade);
        p.rotate(360./7);
    }
    p.restore();
    QRadialGradient hub(-2,-3,12);
    hub.setColorAt(0,QColor("#494e53"));
    hub.setColorAt(1,QColor("#1a1d20"));
    p.setBrush(hub);
    p.setPen(QPen(rim,.48));
    p.drawEllipse(QPointF(),8.7,8.7);
    p.setPen(QPen(QColor("#121416"),.26));
    p.drawEllipse(QPointF(),7,7);
}

inline void fins(QPainter &p,double w,double h,bool silver)
{
    const QColor dark=silver ? QColor("#41484e") : QColor("#15181b");
    const QColor face=silver ? QColor("#a4adb3") : QColor("#474e54");
    const int count=std::max(1,qRound(w/3.6));
    const double pitch=w/count;
    p.fillRect(QRectF(0,0,w,h),dark);
    QLinearGradient surface(0,0,0,h);
    surface.setColorAt(0,face.lighter(124));
    surface.setColorAt(.13,face);
    surface.setColorAt(.62,face.lighter(109));
    surface.setColorAt(1,face.darker(159));
    for (int i=0;i<count;++i) {
        const double x=i*pitch+.38;
        p.fillRect(QRectF(x,0,pitch*.61,h),surface);
        p.fillRect(QRectF(x,0,.49,h),face.lighter(159));
        p.fillRect(QRectF(x,0,pitch*.61,.62),face.lighter(150));
        p.fillRect(QRectF(x+pitch*.61,0,.45,h),face.darker(180));
    }
}

inline void clip(QPainter &p,double x,double start,double length)
{
    p.fillRect(QRectF(x-2.1,start,5.,length),QColor(0,0,0,86));
    QLinearGradient steel(x-1.8,0,x+1.8,0);
    steel.setColorAt(0,QColor("#62696d"));
    steel.setColorAt(.17,QColor("#e2e4df"));
    steel.setColorAt(.32,QColor("#a3a9aa"));
    steel.setColorAt(.77,QColor("#b9bdbb"));
    steel.setColorAt(1,QColor("#616568"));
    p.fillRect(QRectF(x-1.8,start,3.6,length),steel);
    for (double y : {start+1.7,start+length-3.1}) {
        p.fillRect(QRectF(x-1.8,y,3.6,.6),QColor("#e1e4df"));
        p.fillRect(QRectF(x-1.8,y+.6,3.6,.8),QColor("#626766"));
    }
}

// Side elevation for the package selector. The board sees this fan edge-on.
inline void front(QPainter &p,QRectF target,const Model &m,const QString &variant)
{
    const auto s=sink(m,variant);
    const double w=m.h,h=s.height+14;
    const auto k=std::min(target.width()/w,target.height()/h);
    p.save();
    p.translate(target.center());
    p.scale(k,k);
    p.translate(-w/2,-h/2);
    const bool exposed=variant.startsWith("secc2") || variant.startsWith("sepp");
    p.setPen(QPen(QColor("#101114"),.45));
    const QColor casing=variant.startsWith("secc2") ? QColor("#3b805e") :
                        exposed ? QColor("#32624e") : QColor("#303338");
    QLinearGradient shell(0,0,w,h);
    shell.setColorAt(0,casing.lighter(135));
    shell.setColorAt(.55,casing);
    shell.setColorAt(1,casing.darker(124));
    p.setBrush(shell);
    p.drawRoundedRect(QRectF(0,0,w,h-6),2,2);
    p.fillRect(QRectF(2,.65,w-4,.45),casing.lighter(176));
    // Intel 243657-002 figs 35–36: alternating lands on each face.
    // The thin tail of a lower land runs between two upper lands.
    const auto &edge=m.edge;
    const double left=(w-edge.substrate)*.5;
    QPainterPath tongue;
    tongue.addRect(QRectF(left,h-7,edge.substrate,7));
    edge.visit(w,[](double,int){},[&](double x) {
        QPainterPath cut;
        cut.addRoundedRect(QRectF(x-edge.notch/2,h-7,edge.notch,9),edge.notch/2,edge.notch/2);
        tongue=tongue.subtracted(cut);
    });
    p.save();
    p.setClipPath(tongue,Qt::IntersectClip);
    p.fillPath(tongue,QColor(variant.startsWith("sepp") ? "#193e32" : "#235d43"));
    p.fillRect(QRectF(left,h-1.14,edge.substrate,1.14),QColor("#928462"));
    QLinearGradient gold(0,h-6,0,h-1.14);
    gold.setColorAt(0,QColor("#bc8747"));
    gold.setColorAt(.38,QColor("#f4d284"));
    gold.setColorAt(.52,QColor("#c39247"));
    gold.setColorAt(.82,QColor("#e9bf65"));
    gold.setColorAt(1,QColor("#c09754"));
    int pin=0;
    edge.visit(w,[&](double x,int count) {
        for (int i=0;i<count;++i,x+=edge.pitch) {
            const bool lower=pin++%2;
            const double stem=.39*edge.pitch;
            p.fillRect(QRectF(x-stem/2,lower?h-6:h-3.75,stem,lower?2.68:2.61),gold);
            p.fillRect(QRectF(x-edge.pad/2,lower?h-3.50:h-6,edge.pad,lower?2.36:2.29),gold);
        }
    },[](double){});
    p.restore();
    for (double x:{3.6,w-3.6}) {
        p.setPen(QPen(casing.lighter(158),.24));
        p.setBrush(casing.darker(165));
        for (double y : {2.15,h-8.15})
            p.drawEllipse(QPointF(x,y),1.08,1.08);
    }
    p.translate(w/2,h/2-3);
    p.save();
    p.rotate(90);
    p.translate(-s.height/2,-s.width/2);
    fins(p,s.height,s.width,m.pins==330);
    p.restore();
    for (double x:{-s.width*.39,s.width*.39})
        clip(p,x,-s.height/2,s.height);
    if (s.fan) {
        p.fillRect(QRectF(-26,-24,53,51),QColor(0,0,0,85));
        fanFace(p,m.blade);
    }
    p.restore();
}

inline QRectF footprint(const QRectF &slot,const Model &m,const QString &variant,bool reverse)
{
    const auto s=sink(m,variant);
    const bool horizontal=slot.width()>slot.height();
    const double scale=(horizontal ? slot.width() : slot.height())/m.h;
    const double width=s.width*scale,depth=s.depth*scale;
    if (horizontal)
        return {slot.center().x()-width/2,reverse ? slot.bottom() : slot.top()-depth,width,depth};
    return {reverse ? slot.right() : slot.left()-depth,slot.center().y()-width/2,depth,width};
}

inline void top(QPainter &p,const QRectF &r,const Model &m,const QString &variant,bool reverse)
{
    const auto s=sink(m,variant);
    p.save();
    p.translate(r.center());
    if (r.height()>r.width()) p.rotate(-90);
    if (reverse) p.rotate(180);
    p.scale(std::max(r.width(),r.height())/s.width,std::min(r.width(),r.height())/s.depth);
    p.translate(-s.width/2,-s.depth/2);
    const double fanDepth=s.fan ? 11. : 0.;
    const double base=s.depth-3.6;
    p.fillRect(QRectF(0,base,s.width,3.6),QColor("#85898c"));
    p.fillRect(QRectF(0,base+1,s.width,.65),QColor("#dadee1"));
    p.save();
    p.translate(0,fanDepth);
    fins(p,s.width,base-fanDepth,m.pins==330);
    p.restore();
    for (double x:{s.width*.11,s.width*.89})
        clip(p,x,fanDepth,s.depth-fanDepth);
    if (s.fan) {
        p.translate(s.width/2,0);
        QLinearGradient shroud(0,0,0,fanDepth);
        shroud.setColorAt(0,QColor("#55595e"));
        shroud.setColorAt(.2,QColor("#26292c"));
        shroud.setColorAt(.75,QColor("#32363a"));
        shroud.setColorAt(1,QColor("#101113"));
        p.setPen(QPen(QColor("#101216"),.28));
        p.setBrush(shroud);
        p.drawRoundedRect(QRectF(-25,.15,50,fanDepth),.74,.74);
        p.fillRect(QRectF(-24,.7,48,.46),QColor("#878c90"));
        p.fillRect(QRectF(-24,fanDepth-1.2,48,.58),QColor("#53595d"));
        for (double x:{-22.,22.}) {
            p.fillRect(QRectF(x-1.55,0,3.1,fanDepth),QColor("#42464a"));
            p.fillRect(QRectF(x-1.33,0,2.66,1.05),QColor("#afb1b0"));
            p.fillRect(QRectF(x-.45,1.05,.9,fanDepth-1.05),QColor("#878b8c"));
        }
    }
    p.restore();
}
}
