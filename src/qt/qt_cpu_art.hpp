/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include "qt_expansion_cpu.hpp"
#include "qt_cardedge.hpp"
#include "qt_casecooling.hpp"
#include "qt_cpu_sockets.hpp"
#include "qt_cpu_socket8.hpp"

namespace ProcessorArt {
// Capture the blade sweep in widget coordinates while the processor's
// scale and rotation are applied. The housing and hub remain stationary.
struct PackageRotor {
    double angle=0;
    QRect area;

    void rotate(QPainter &p,double radius)
    {
        area=p.worldTransform().mapRect(QRectF(-radius,-radius,2*radius,2*radius)).toAlignedRect();
        p.rotate(-angle);
    }
};

// The cam shelf belongs to the socket, outside the installed package.
inline QPointF packageCenter(const Model &m)
{
    if (m.pins==387) return Socket8::center;
    return {m.w/2,m.style==Zif ? m.h-m.w/2 : m.h/2};
}
}

#include "qt_cpu_early.hpp"
#include "qt_cpu_late.hpp"

namespace ProcessorArt {
// Later generic ZIF fields use a nominal perimeter pattern.
inline QVector<QPointF> contactField(const Model &m)
{
    if (m.pins==387) return Socket8::contacts();
    if (m.style==Pga || m.pins==169 || m.wide486()) return Early::pgaContacts(m.pins);
    const bool dense=m.pins>=320;
    const int nx=dense?37:m.pins==273?21:m.wide486()?19:17;
    const int ny=nx;
    const double pitch=dense?1.27:2.54;
    QVector<QPointF> points;
    for (int j=0;j<ny;++j) for (int i=0;i<nx;++i) {
        if (dense && (i+j)%2) continue;
        points.append({(i-(nx-1)*.5)*pitch,(j-(ny-1)*.5)*pitch});
    }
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
    if (m.pins==387) return Socket8::empty(p,board,m.artwork);
    if (m.style==Dip) return Early::dip(p,m);
    if (m.style==Plcc) return Early::plcc(p,m);
    if (m.style==Pga) return Early::pga(p,m);
    if (m.wide486()) return Early::zif486(p,m);
    if (m.style==Clcc) return Early::clcc(p,m,false,{});
    auto box=[&](QRectF r,QColor color,QColor stroke,double radius=.4) {
        p.setPen(QPen(stroke,.38));p.setBrush(color);p.drawRoundedRect(r,radius,radius);
    };
    const QRectF ext(.28,.28,w-.56,h-.56);
    box(ext,zif?ivory:carbon,zif?edge:dark,1);
    if (m.style==Cartridge) {
        const auto &e=m.edge;
        // Match the A1 end of the cartridge in the horizontal view.
        p.save();
        p.translate(0,h);
        p.rotate(-90);
        int pin=0;
        e.visit(h,[&](double x,int count) {
            const QRectF bank(x-e.pitch*.5,.38,e.pitch*count,w-.76);
            Expansion::drawContactBank(p,bank,count,carbon,.19,true,pin);
            pin+=count;
        },[&](double x) {
            box(QRectF(x-e.notch/2,1.05,e.notch,w-2.1),carbon,dark,.15);
        });
        p.restore();
        const double stop=(h-e.substrate)/2+.36;
        for (auto y:{.48,h-stop-.48}) {
            box(QRectF(.48,y,w-.96,stop),carbon,dark);
            p.fillRect(QRectF(2,y+.68,w-4,stop-1.36),dark);
        }
        return;
    }
    const auto points=contactField(m);
    const double top=zif?h-w:0.;
    const QPointF center(w/2,(h+top)/2);
    if (zif) {
        const auto cap=QRectF(.65,.65,w-1.3,top-.9);
        box(cap,QColor("#ded8ca"),edge);
        for (auto x:{3.,w-9.}) p.fillRect(QRectF(x,1.65,6.,.95),edge);
        bool plastic=m.pins<320 || m.key=="super_socket7" || m.key=="socket5";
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

inline QPointF draw(QPainter &p,QRectF target,const Model &m,const QString &id,
                 const QString &vendor,bool empty,QColor board,const QString &speed={},const QString &finish={},int rotation=-1,
                 PackageRotor *rotor=nullptr)
{
    if (target.isEmpty()) return {};
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(target,Qt::IntersectClip);
    QTransform placement;
    placement.translate(target.center().x(),target.center().y());
    if (rotation>=0 && rotation%90==0 && (m.style==Pga || m.wide486() || m.pins==321)) {
        placement.rotate(rotation);
        if (rotation%180) target=target.transposed();
    } else if (target.width()>target.height()*1.08 && m.h>m.w) {placement.rotate(90);target=target.transposed();}
    const double scale=std::min(target.width()/m.w,target.height()/m.h);
    placement.scale(scale,scale);
    placement.translate(-m.w/2,-m.h/2);
    p.setTransform(placement,true);
    if (empty && m.style!=Flat) bare(p,m,board.isValid()?board:QColor("#476b5d"));
    else if (m.style==Clcc) Early::clcc(p,m,true,finish);
    else if (m.style==Cartridge || (m.style==Zif && m.pins!=169 && !m.wide486()))
        paintLate(p,m,id,vendor,speed,finish,rotor);
    else paintEarly(p,m,id,vendor,finish,rotor);
    p.restore();
    return placement.map(packageCenter(m));
}
}
