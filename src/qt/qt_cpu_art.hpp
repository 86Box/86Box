/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include "qt_expansion_cpu.hpp"
#include "qt_cpu_early.hpp"
#include "qt_cpu_late.hpp"

namespace ProcessorArt {
// Normal and staggered fields have different pitches. The contact count is
// nominal. The keying pattern is illustrative, not a wiring diagram.
inline QVector<QPointF> contactField(const Model &m)
{
    const bool pro=m.pins==387;
    const bool dense=m.pins>=320;
    const int nx=pro?47:dense?37:m.pins==273?21:m.pins==237?19:
                 m.pins==68?10:m.pins==132?14:17;
    const int ny=pro?51:nx;
    const double pitch=dense?1.27:2.54;
    QVector<QPointF> points;
    for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) {
        if (dense && (i+j)%2) continue;
        if (pro && j<ny/2 && j%2) continue;
        points.append({(i-(nx-1)*.5)*pitch,(j-(ny-1)*.5)*pitch});
    }
    // Sort from the perimeter inward. On the modified SPGA use half-pitch
    // diagonals in the processor half and a regular field in the cache half.
    auto weight=[&](QPointF v) {
        double x=std::abs(v.x())/((nx-1)*pitch*.5),y=std::abs(v.y())/((ny-1)*pitch*.5);
        return std::max(x,y)-.002*std::min(x,y);
    };
    std::stable_sort(points.begin(),points.end(),[&](QPointF a,QPointF b){return weight(a)>weight(b);});
    if (points.size()>m.pins) points.resize(m.pins);
    return points;
}

inline void bare(QPainter &p,const Model &m,QColor board)
{
    const double w=m.w,h=m.h;
    const QColor ivory("#eee8d8"),edge("#958b77"),brown("#493627"),carbon("#282931"),
                 dark("#131515"),metal("#c6c8c0"),gold("#dcba79");
    const bool zif=m.style==Zif;
    const bool pro=m.pins==387;
    auto box=[&](QRectF r,QColor color,QColor stroke,double radius=.4) {
        p.setPen(QPen(stroke,.38));p.setBrush(color);p.drawRoundedRect(r,radius,radius);
    };
    const QRectF ext(.28,.28,w-.56,h-.56);
    box(ext,zif?ivory:carbon,zif?edge:dark,1);
    if (m.style==Cartridge) {
        box(QRectF(1.4,1.5,w-2.8,h-3),dark,metal);
        const int n=m.pins/2;
        for (int j=0;j<n;++j) for (auto x:{1.75,w-3.6})
            p.fillRect(QRectF(x,(h-n)*.5+j,1.85,.45),gold);
        for (auto y:{.48,h-4.98}) {
            box(QRectF(.48,y,w-.96,4.5),carbon,dark);
            p.fillRect(QRectF(2,y+1,w-4,2.4),dark);
        }
        p.fillRect(QRectF(1,h*(m.pins==242?.36:.61),w-2,2),carbon);
        return;
    }
    if (m.style==Dip) {
        for (int j=0;j<20;++j) for (auto x:{1.27,w-1.27})
            box(QRectF(x-.7,1.27+j*2.54-.68,1.4,1.36),dark,metal,.15);
        for (int j=0;j<3;++j) box(QRectF(3,3+15.6*j,w-6,13),board,dark);
        p.setBrush(board);p.drawEllipse(QPointF(w/2,.2),1.6,1.6);
        return;
    }
    if (m.style==Plcc) {
        box(ext.adjusted(1.6,1.6,-1.6,-1.6),dark,edge);
        p.save();p.translate(w/2,h/2);
        for (int j=0;j<4;++j) {
            for (int i=0;i<m.pins/4;++i)
                p.fillRect(QRectF((i+.5-m.pins/8.)*1.27-.32,-w/2+1.25,.64,3.8),metal);
            p.rotate(90);
        }
        p.restore();
        box(ext.adjusted(5.2,5.2,-5.2,-5.2),carbon,dark);
        return;
    }
    const auto points=contactField(m);
    const double top=zif?h-(pro?68.:w):0.;
    const QPointF center(w/2,(h+top)/2);
    if (zif) {
        const auto cap=QRectF(.65,.65,w-1.3,top-.9);
        box(cap,QColor("#ded8ca"),edge);
        for (auto x:{3.,w-9.}) p.fillRect(QRectF(x,1.65,6.,.95),edge);
        bool plastic=m.pins<320 || QString(m.key)=="super_socket7" || QString(m.key)=="socket5";
        box(QRectF(.2,top-1.6,1.5,h-top-2.2),plastic?QColor("#e4dbc6"):metal,plastic?edge:QColor("#596060"));
        box(QRectF(.06,h-7.7,1.9,5.6),ivory,edge);
        for (double x:{w*.14,w*.45,w*.76})
            box(QRectF(x,h-1.5,w*.10,1.35),QColor("#d1c9ba"),edge,.1);
    }
    double radius=100.;
    for (auto pt:points) radius=std::min(radius,std::max(std::abs(pt.x()),std::abs(pt.y())));
    radius-=1.65;
    const QRectF cut(center.x()-radius,center.y()-radius,2*radius,2*radius);
    box(cut.adjusted(-.65,-.65,.65,.65),zif?edge:dark,zif?ivory:carbon);
    box(cut,board,zif?brown:dark);
    const double r=m.pins>=320?.51:.71;
    p.setPen(Qt::NoPen);
    for (auto pos:points) {
        if (zif) {
            p.setBrush(QColor("#fffdf8"));p.drawEllipse(center+pos+QPointF(.11,.18),r+.15,r+.15);
        }
        p.setBrush(zif?brown:gold);p.drawEllipse(center+pos,r,r);
        p.setBrush(dark);p.drawEllipse(center+pos,r*.6,r*.6);
    }
    p.setBrush(gold);p.drawPolygon(QPolygonF{{2,top+.4},{4.1,top+.4},{2,top+2.5}});
}

inline void draw(QPainter &p,QRectF target,const Model &m,const QString &id,
                 const QString &vendor,bool empty,QColor board,const QString &speed={},const QString &finish={})
{
    if (target.isEmpty()) return;
    p.save();
    p.setClipRect(target,Qt::IntersectClip);
    p.translate(target.center());
    if (target.width()>target.height()*1.08 && m.h>m.w) {p.rotate(90);target=target.transposed();}
    const double scale=std::min(target.width()/m.w,target.height()/m.h);
    p.scale(scale,scale);
    p.translate(-m.w/2,-m.h/2);
    if (empty && m.style!=Flat) bare(p,m,board.isValid()?board:QColor("#476b5d"));
    else if (m.style==Cartridge || (m.style==Zif && m.pins!=169 && m.pins!=237))
        paintLate(p,m,id,vendor,speed,finish);
    else paintEarly(p,m,id,vendor,finish);
    p.restore();
}
}
