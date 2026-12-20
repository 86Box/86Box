/*
 * 86Box    Component-side views of angled expansion-card memory.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "qt_board_art.hpp"

namespace Expansion {
namespace CardArt {
namespace AngledMemory {

// Dimensions in mm. A seated card leans towards the top (left on vertical
// sockets). Include the front lip in the projected depth of the assembly.
// SIMM outlines and pitches follow the OKI 1990 Memory Data Book, Packaging;
// the tall nine-package 30-pin module and open frame match CT2760 photos.
inline double depth(int pins,int chips)
{
    return pins==30 ? (chips==3 ? 16.5 : 20.5) : pins==72 ? 23.5 : 29.;
}

inline QRectF daughterboard(const QPointF &lower)
{
    // AWE64 J1 and J4 are 36 mm apart. A compact, parallel upgrade board
    // straddles the components in between, with its sockets underneath.
    return QRectF(lower.x()-18,lower.y()-40,36,44);
}

// Work in mm except when calling the shared IC painter, which decides
// whether individual leads are resolvable in screen pixels.
inline void chip(QPainter &p,double scale,const QRectF &r,int pins)
{
    p.save();
    p.translate(r.topLeft());
    p.scale(1/scale,1/scale);
    drawPackage(p,QRectF(QPointF(),r.size()*scale),pins==54 ? "tsop" : "soj",
                pins,-1,0,{},0,true);
    p.restore();
}

inline void awe64(QPainter &p,double scale,int pins,bool filled)
{
    const int columns=pins/2;
    if (!filled) {
        p.fillRect(QRectF(-columns,-2,2*columns,4),QColor("#181918"));
        for (int i=0;i<columns;++i) {
            for (int y : {-1,1}) {
                const double x=2*i-columns+1;
                p.setBrush(QColor("#333330"));
                p.drawRoundedRect(QRectF(x-.96,y-.96,1.92,1.92),.35,.35);
                p.fillRect(QRectF(x-.38,y-.27,.76,.82),QColor("#796044"));
                p.fillRect(QRectF(x-.29,y-.36,.58,.58),QColor("#ebd39b"));
            }
        }
        return;
    }
    // Draw the daughterboard once, on the second (lower) header.
    if (pins!=24) return;
    const auto pcb=daughterboard(QPointF());
    p.fillRect(pcb,QColor("#9a9761"));
    p.fillRect(pcb.adjusted(.3,.4,-.3,-.6),QColor("#236044"));
    p.setBrush(QColor("#b8bab0"));
    for (int y : {-36,0}) {
        const int n=y ? 13 : 12;
        for (int i=0;i<n;++i)
            for (int row : {-1,1})
                p.drawEllipse(QPointF(2*i-n+1,y+row),.62,.62);
    }
    for (int i=0;i<2;++i) {
        const double x=-15.8+i*17.6;
        chip(p,scale,QRectF(x,-32,14,9.5),26);
        chip(p,scale,QRectF(x,-13,14,9.5),26);
        for (int j=0;j<4;++j) {
            const QRectF pad(-15.6+i*27.6,-21+j*1.8,3.6,1.1);
            p.fillRect(pad,QColor("#b8bab0"));
            p.fillRect(pad.adjusted(.65,0,-.65,0),QColor("#ad8052"));
        }
    }
    chip(p,scale,QRectF(-8,-22,16,8),20);
}

// A pitched section ends at each moulded key. In particular the 72-pin
// centre gap is not another contact. A 168-pin DIMM has 84 per face.
inline void rail(QPainter &p,int pins,double length,bool filled)
{
    const bool dimm=pins==168;
    const QColor ivory(dimm ? "#535655" : "#ded6c1");
    const QColor edge(dimm ? "#898c85" : "#fff8e4");
    QLinearGradient wall(0,-6,0,0);
    wall.setColorAt(0,edge);
    wall.setColorAt(.21,ivory);
    wall.setColorAt(.78,ivory);
    wall.setColorAt(1,dimm ? QColor("#141615") : QColor("#928571"));
    p.fillRect(QRectF(-length/2,-6,length,6),wall);
    auto bank=[&](double first,int count) {
        const double pitch=pins==30 ? 2.54 : 1.27;
        const double start=first-pitch*.5;
        p.fillRect(QRectF(start,-5.15,pitch*count,3.8),QColor("#7c7568"));
        p.fillRect(QRectF(start,-4.75,pitch*count,1.9),QColor("#22221e"));
        QLinearGradient spring(0,-4.7,0,-.8);
        spring.setColorAt(0,QColor("#5b5950"));
        spring.setColorAt(.36,QColor("#e4e6df"));
        spring.setColorAt(.72,QColor("#84847c"));
        spring.setColorAt(1,QColor("#dfded5"));
        for (int i=0;i<count;++i) {
            const double x=first+i*pitch;
            if (!filled) {
                p.fillRect(QRectF(x-pitch*.14,-5.6,pitch*.28,1.55),spring);
                p.fillRect(QRectF(x-pitch*.21,-4.05,pitch*.42,1.85),spring);
            }
            p.fillRect(QRectF(x-pitch*.49,-2.8,pitch*.98,2.1),ivory);
            p.fillRect(QRectF(x-pitch*.22,-2.8,pitch*.44,1.85),QColor("#635d50"));
            p.fillRect(QRectF(x-pitch*.13,-2.8,pitch*.26,1.85),spring);
        }
    };
    if (pins==30) {
        bank(-36.83,30);
    } else if (pins==72) {
        bank(-47.625,36);
        bank(3.175,36);
    } else {
        bank(-58.42,10);
        bank(-40.64,30);
        bank(3.81,44);
    }
}

inline void module(QPainter &p,double scale,int pins,double width,int chips)
{
    const double top=-depth(pins,chips);
    const QRectF pcb(-width/2,top,width,-top-2.8);
    p.fillRect(pcb,QColor("#8d985d"));
    p.fillRect(pcb.adjusted(.1,.45,-.1,0),QColor("#275d3d"));
    p.fillRect(QRectF(pcb.x(),top,width,.32),QColor("#c5cca2"));
    const int count=pins==30 ? (chips==3 ? 3 : 9) : 8;
    const double pitch=(width-12)/count;
    const double height=pcb.height()-1.8;
    for (int i=0;i<count;++i) {
        const double gap=count==3 ? 6.8 : .25;
        const QRectF r(pcb.x()+6+i*pitch+gap/2,top+.55,pitch-gap,height);
        p.fillRect(r.translated(.22,.62),QColor(12,21,17,150));
        chip(p,scale,r,count==3 ? 20 : pins==30 ? 18 : pins==72 ? 24 : 54);
    }
}

// One end in local coordinates, increasing x towards the centre of the
// module. The spring folds over the board, with a locating peg in its hole.
inline void latch(QPainter &p,double inset,double h,bool dimm,bool filled)
{
    const QColor body(dimm ? "#60615a" : "#d9d2bc");
    const QColor rim(dimm ? "#a4a69e" : "#fff8e2");
    const double y=-h+.6;
    p.fillRect(QRectF(0,y,inset, -y-.5),body);
    p.fillRect(QRectF(.25,y,.65,-y-1),rim);
    p.fillRect(QRectF(inset-1.6,y+.8,1.45,-y-2),QColor("#625f55"));
    const double x=inset+3.38;
    if (!dimm) {
        const double peg=-std::min(h-1.7,10.7);
        p.setBrush(QColor("#414033"));
        p.drawEllipse(QPointF(x,peg),1.59,1.35);
        p.setBrush(body);
        p.drawEllipse(QPointF(x,peg+.16),1.08,.87);
        p.setBrush(rim);
        p.drawEllipse(QPointF(x,peg-.15),.88,.59);
    }
    const double toe=filled ? inset+1.15 : inset-.2;
    QPolygonF hook;
    hook << QPointF(.45,y+1.35) << QPointF(toe-.9,y)
         << QPointF(toe,y+.45) << QPointF(toe,y+2.35)
         << QPointF(inset-1.35,y+3.1) << QPointF(inset-1.35,-1.45)
         << QPointF(.45,-1.45);
    QLinearGradient fold(0,y,0,-1);
    fold.setColorAt(0,QColor("#969388"));
    fold.setColorAt(.17,QColor("#f9f8ed"));
    fold.setColorAt(.32,QColor("#85867c"));
    fold.setColorAt(.77,QColor("#c5c6bc"));
    fold.setColorAt(1,QColor("#68675f"));
    p.setBrush(fold);
    p.drawPolygon(hook);
}

} // namespace AngledMemory

inline QRectF angledMemoryBounds(const QRectF &box,int pins,bool filled,int chips=0)
{
    if (!filled) return box;
    if (pins==24) return AngledMemory::daughterboard(box.center());
    if (pins!=30 && pins!=72 && pins!=168) return box;
    auto r=box;
    const auto depth=AngledMemory::depth(pins,chips);
    if (box.height()>box.width())
        r.setLeft(std::min(box.left(),box.right()-depth));
    else
        r.setTop(std::min(box.top(),box.bottom()-depth));
    return r;
}

inline void drawAngledMemory(QPainter &p,const QRectF &box,double scale,int pins,bool filled,int chips=0)
{
    if (scale<=0 || box.isEmpty()) return;
    p.save();
    p.setPen(Qt::NoPen);
    p.translate(box.center());
    if (box.height()>box.width()) p.rotate(-90);
    p.scale(scale,scale);
    if (pins==24 || pins==26) {
        AngledMemory::awe64(p,scale,pins,filled);
    } else if (pins==30 || pins==72 || pins==168) {
        const double length=std::max(box.width(),box.height())/scale;
        const double h=std::min(box.width(),box.height())/scale;
        const double width=pins==30 ? 88.9 : pins==72 ? 107.95 : 133.35;
        const double inset=(length-width)/2;
        p.translate(0,h/2);
        // Open back between the stiffening ribs. The green card beneath
        // stays visible in the gap between a pair of empty sockets.
        const QColor frame(pins==168 ? "#515350" : "#d2cbb7");
        p.fillRect(QRectF(-width/2,-h,width,.78),frame);
        p.fillRect(QRectF(-width/2,-h,6,h-5),frame);
        p.fillRect(QRectF(width/2-6,-h,6,h-5),frame);
        for (int i=-2;i<=2;++i)
            p.fillRect(QRectF(i*width*.17-.57,-h,1.14,h-5),frame);
        AngledMemory::rail(p,pins,length,filled);
        if (filled) AngledMemory::module(p,scale,pins,width,chips);
        for (int side : {-1,1}) {
            p.save();
            p.translate(side*length/2,0);
            p.scale(-side,1);
            AngledMemory::latch(p,inset,h,pins==168,filled);
            p.restore();
        }
    }
    p.restore();
}

} // namespace CardArt
} // namespace Expansion
