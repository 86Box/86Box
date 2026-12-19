/*
 * 86Box    Early CPU sockets, component-side view in millimetres.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainterPath>
#include <QSet>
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

// Intel i387 fig. 3.1, Intel386 DX fig. 8.1 and Intel OverDrive
// Processors (290436-006), fig. 14-8. Component-side pinout drawing.
// A1 lies at bottom left and E5 projects into the central opening.
inline QVector<QPointF> gridContacts(int n,int depth,const QSet<int> &missing={})
{
    QVector<QPointF> points;
    const double center=(n-1)*.5;
    for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
        if (std::min({x,y,n-1-x,n-1-y})>=depth || missing.contains(y*n+x)) continue;
        points.append({(x-center)*2.54,(y-center)*2.54});
    }
    return points;
}

inline QVector<QPointF> pgaContacts(int pins)
{
    if (pins==68) return gridContacts(11,2,{0,10,110,120});
    if (pins==132) return gridContacts(14,3);
    if (pins!=168 && pins!=169 && pins!=237 && pins!=238) return {};
    const int n=pins>=237 ? 19 : 17;
    QSet<int> plugs;
    const int a1=n*(n-1);
    // Intel486 DX2 data book, section 12.2.3. Socket 2 plugs A1, A2 and B1.
    if (pins==238) plugs={a1,a1+1,a1-n};
    if (pins==237) plugs={a1+1,a1+2,a1-n,a1-2*n};
    auto points=gridContacts(n,(n-11)/2,plugs);
    if (pins!=168) points.append({-5*2.54,5*2.54});
    return points;
}

// Machined sockets have a thin black carrier, not a sliding ZIF lid.
// The single bevel is moulded into the inside of the frame.
inline void carrier(QPainter &p,double half,double gap,const QVector<QPointF> &points,int pinCorner)
{
    QPainterPath frame,opening;
    frame.addRoundedRect(QRectF(-half+.12,-half+.12,2*half-.24,2*half-.24),.68,.68);
    const double cut=pinCorner<0 ? 0 : std::min(3.2,gap*.38);
    opening.moveTo(-gap,-gap);
    opening.lineTo(gap,-gap);
    opening.lineTo(gap,gap);
    opening.lineTo(-gap+cut,gap);
    opening.lineTo(-gap,gap-cut);
    opening.lineTo(-gap,-gap);
    QTransform orientation;
    if (pinCorner>=0) orientation.rotate(pinCorner);
    opening=orientation.map(opening);
    const auto body=frame.subtracted(opening);
    QLinearGradient mould(-half,-half,half,half);
    mould.setColorAt(0,QColor("#4b4a4b"));
    mould.setColorAt(.4,QColor("#272528"));
    mould.setColorAt(1,QColor("#363437"));
    p.setBrush(mould);
    p.setPen(QPen(QColor("#100f12"),.22));
    p.drawPath(body);
    p.setClipPath(body,Qt::IntersectClip);
    p.setPen(QPen(QColor("#666366"),.16));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(-half+.43,-half+.43,2*half-.86,2*half-.86),.48,.48);
    p.setPen(QPen(QColor("#121114"),.55));
    p.drawPath(opening);
    for (const auto &pt : points)
        receptacle(p,pt,.88);
    if (pinCorner>=0) {
        p.rotate(pinCorner);
        p.setBrush(QColor("#ad985f"));
        p.setPen(Qt::NoPen);
        p.drawPolygon(QPolygonF{{-gap+.28,gap-.28},{-gap+.28,gap-cut*.57},{-gap+cut*.57,gap-.28}});
    }
}

inline void pga(QPainter &p,const Model &m)
{
    p.translate(m.w/2,m.h/2);
    const double gap=m.pins==68 ? 8.36 : m.pins==132 ? 9.56 : 13.45;
    carrier(p,m.w/2,gap,pgaContacts(m.pins),m.pins==132 ? 180 : 0);
}

// Honor a measured, otherwise unidentified field in photo coordinates.
// Bound all dimensions before allocating or walking a file-supplied grid.
inline bool measuredPga(QPainter &p,QRectF target,const QJsonObject &grid)
{
    const int n=grid.value("grid").toInt(),depth=grid.value("depth").toInt();
    const auto holes=grid.value("missing").toArray();
    if (n<5 || n>40 || depth<1 || depth*2>n-2 || holes.size()>n*n) return false;
    QSet<int> missing;
    for (const auto &hole : holes) {
        const auto xy=hole.toArray();
        if (xy.size()!=2) return false;
        int x=xy[0].toInt(-1),y=xy[1].toInt(-1);
        if (x<0 || x>=n || y<0 || y>=n) return false;
        missing.insert(y*n+x);
    }
    const auto points=gridContacts(n,depth,missing);
    if (points.isEmpty() || points.size()!=grid.value("contacts").toInt(int(points.size()))) return false;
    const double half=(n+.26)*1.27;
    const double k=std::min(target.width(),target.height())/(2*half);
    p.save();
    p.translate(target.center());
    p.scale(k,k);
    carrier(p,half,(n-2*depth)*1.27-.42,points,-1);
    p.restore();
    return true;
}

// The ZIF's lower plate is visible in the corners of the square window.
// E5 needs a ledge even when the rest of the window is open to the board.
inline void zif486(QPainter &p,const Model &m)
{
    const double w=m.w,h=m.h,hinge=h-w;
    const QColor ivory("#eee6d4"),wall("#b5a995"),edge("#756b5d");
    p.translate(w/2,h-w/2);
    QPainterPath base,window,face,cut;
    base.addRoundedRect({-w/2+.12,-w/2-hinge+.12,w-.24,h-.24},1.,1.);
    QPolygonF corner{{-13.35,-5.7},{-10.95,-5.7},{-10.95,-10.95},
                     {-5.7,-10.95},{-5.7,-13.35}};
    QTransform turn;
    turn.rotate(90);
    window.moveTo(corner.first());
    for (int i=0;i<4;++i) {
        for (const auto &point : corner) window.lineTo(point);
        corner=turn.map(corner);
    }
    window.closeSubpath();
    p.setPen(QPen(edge,.2));
    p.setBrush(wall);
    p.drawPath(base.subtracted(window));
    face.addRoundedRect({-w/2+.52,-w/2+.42,w-1.04,w-.84},.63,.63);
    cut.addRoundedRect({-13.82,-13.82,27.64,27.64},.39,.39);
    QLinearGradient plastic(-w/2,-w/2,w/2,w/2);
    plastic.setColorAt(0,QColor("#fffaeb"));
    plastic.setColorAt(.54,ivory);
    plastic.setColorAt(1,QColor("#cfc2ae"));
    p.setBrush(plastic);
    p.drawPath(face.subtracted(cut));
    p.setPen(QPen(edge,.14));
    p.setBrush(ivory);
    p.drawRoundedRect(QRectF(-w/2+.32,-w/2-hinge+.35,w-.64,hinge-.67),.53,.53);
    for (double sign : {-1.,1.}) {
        for (double x : {w/2-3.,w/2-10.6}) {
            const QRectF slot(sign*x-2.15,-w/2-hinge+2.55,4.3,hinge-4.1);
            p.fillRect(slot,edge);
            spring(p,slot.adjusted(.12,.15,-.12,-.15),QColor("#888888"));
        }
        for (double side : {-1.,1.}) {
            const double x=sign*12.2,y=side*(w/2-1.);
            p.fillRect(QRectF(x-4.2,y-.5,8.4,1.),edge);
            spring(p,{x-4.,y-.35,8.,.7},wall);
        }
    }
    plate(p,{-w/2+.12,-w/2+.16,1.52,w-3.1},QColor("#888784"));
    plate(p,{-w/2+.05,w/2-8.,1.98,7.76},ivory);
    p.setPen(Qt::NoPen);
    // The drawing's A1 corner sits at top right on this top-hinged lid.
    p.rotate(180);
    p.setBrush(wall);
    p.drawPolygon(QPolygonF{{-23.9,19.5},{-23.9,21.5},{-21.9,21.5}});
    for (const auto &point : pgaContacts(m.pins)) {
        QLinearGradient bevel(point-QPointF(.45,.58),point+QPointF(.45,.58));
        bevel.setColorAt(0,QColor("#9e8e78"));
        bevel.setColorAt(.64,QColor("#dad0bc"));
        bevel.setColorAt(1,QColor("#fffdf4"));
        p.setBrush(bevel);
        p.drawEllipse(point,.97,.97);
        p.setBrush(QColor("#6b5843"));
        p.drawEllipse(point,.54,.54);
        p.setBrush(QColor("#282323"));
        p.drawEllipse(point,.36,.36);
    }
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
    const auto finish=m.surface({},variant);
    const QColor polymer("#424348"),ceramic(finish.value("body").toString("#605069")),
        metal("#b3b7b9"),gold("#dbad5c");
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
        QLinearGradient clay(-b,-b,b,b);
        clay.setColorAt(0,ceramic.lighter(129));
        clay.setColorAt(.55,ceramic);
        clay.setColorAt(1,ceramic.darker(125));
        p.setBrush(clay);
        p.drawPath(chip);
        for (int j=0;j<4;++j) {
            for (int i=-8;i<=8;++i)
                p.fillRect(QRectF(i*1.27-.32,-b,.64,.44),gold);
            p.rotate(90);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(gold);
        if (finish.value("mark").toString()=="square")
            p.fillRect(QRectF(-9.45,8.75,1.1,1.1),gold);
        else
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
