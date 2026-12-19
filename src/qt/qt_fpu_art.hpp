/*
 * 86Box    External math coprocessor artwork, in millimetres.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include "qt_cpu_art.hpp"
#include <QHash>

namespace ProcessorArt::Fpu {
inline QString family(int type, unsigned package)
{
    switch (type) {
        case FPU_8087:  return "8087";
        case FPU_80187: return "187";
        case FPU_287:   return "287";
        case FPU_287XL: return "287xl";
        case FPU_487SX: return "487";
        case FPU_387:
            if (package & CPU_PKG_486DLC) return "387dlc";
            if (package & (CPU_PKG_486SLC | CPU_PKG_486SLC_IBM)) return "387slc";
            if (package & (CPU_PKG_386SX | CPU_PKG_386SLC_IBM | CPU_PKG_386EX)) return "387sx";
            return "387dx";
        default: return {};
    }
}

struct Package {
    QString id, name, kind;
    QColor colour;
    QString finish;

    QSizeF size() const
    {
        if (kind=="dip40") return {17.64,50.8};
        if (kind=="plcc44") return {23.28,23.28};
        if (kind=="plcc68") return {30.9,30.9};
        if (kind=="pga68") return {30.48,30.48};
        if (kind=="pga121") return {35.56,35.56};
        if (kind=="pga142") return {40.64,40.64};
        if (kind=="pga169") return {45,45};
        return {};
    }
    QString caption() const
    {
        const auto package=finish=="cerquad" ? QStringLiteral("CERQUAD-68") : kind.toUpper();
        return name + QStringLiteral(" · ") + package;
    }
};

struct Library {
    QHash<QString,QVector<Package>> types;
    Library()
    {
        QFile file(":/expansion/fpu.json");
        if (!file.open(QIODevice::ReadOnly) || file.size()>32768) return;
        const auto root=QJsonDocument::fromJson(file.readAll()).object();
        for (auto it=root.begin();it!=root.end();++it) {
            for (const auto &row:it.value().toArray()) {
                const auto a=row.toArray();
                if (a.size()!=5) continue;
                Package p{a[0].toString(),a[1].toString(),a[2].toString(),QColor(a[3].toString()),a[4].toString()};
                if (!p.id.isEmpty() && !p.name.isEmpty() && p.colour.isValid() && !p.size().isEmpty())
                    types[it.key()].append(p);
            }
        }
    }

    Package lookup(const QString &key,const QString &id={}) const
    {
        const auto it=types.constFind(key);
        if (it==types.cend()) return {};
        for (const auto &p:*it)
            if (p.id==id) return p;
        return it->first();
    }
};

inline QVector<QPointF> companionContacts(const QString &key)
{
    if (key=="pga169") return Early::pgaContacts(169);
    if (key=="pga121") {
        auto pins=Early::gridContacts(13,3);
        pins.append({-3*2.54,3*2.54});
        return pins;
    }
    if (key=="pga142") return Early::gridContacts(15,3,{210,211});
    return {};
}

inline void emptyPga(QPainter &p,const QRectF &target,const QString &key,int rotation)
{
    const double width=key=="pga121" ? 35.56 : key=="pga142" ? 40.64 : 45.;
    const double scale=std::min(target.width(),target.height())/width;
    if (scale<=0) return;
    p.save();
    p.translate(target.center());
    if (rotation>=0 && rotation%90==0) p.rotate(rotation);
    p.scale(scale,scale);
    Early::carrier(p,width/2,key=="pga121" ? 8.6 : key=="pga142" ? 11.25 : 13.8,
                   companionContacts(key),0);
    p.restore();
}

inline void draw(QPainter &p,QRectF target,const Package &part,const Catalog &catalog,int rotation=-1)
{
    auto size=part.size();
    if (size.isEmpty() || target.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipRect(target,Qt::IntersectClip);
    p.translate(target.center());
    const bool dip=part.kind=="dip40", plcc=part.kind.startsWith("plcc");
    if (rotation<0 || rotation%90) rotation=dip && target.width()>target.height() ? 90 : 0;
    p.rotate(rotation);
    if (rotation%180) target=target.transposed();
    const double w=size.width(),h=size.height();
    const auto scale=std::min(target.width()/w,target.height()/h);
    p.scale(scale,scale);
    p.translate(-w/2,-h/2);
    if (dip || plcc) {
        p.save();
        bare(p,catalog.resolve(part.kind,0,{}),QColor("#385d4e"));
        p.restore();
    }
    const QColor body=part.colour, black("#191820"), gold("#cc9944"), silver("#b1b5b4");
    const bool plastic=part.finish=="plastic";
    const auto metal=[&](QRectF r,QColor c) {
        QLinearGradient g(r.topLeft(),r.bottomRight());
        g.setColorAt(0,c.darker(155)); g.setColorAt(.18,c.lighter(130));
        g.setColorAt(.5,c); g.setColorAt(.85,c.lighter(118)); g.setColorAt(1,c.darker(154));
        p.fillRect(r,g);
    };
    const double side=dip ? 14.0 : plcc ? (part.kind=="plcc44" ? 16.6 : 24.2) : w-.9;
    const QRectF die((w-side)/2,dip?.4:(h-side)/2,side,dip?50.:side);
    if (dip) {
        for (int i=0;i<20;++i) {
            double y=1.27+i*2.54;
            for (double x:{.73,die.right()-.1})
                metal({x,y-.45,die.left()-.63,.90},plastic?silver:gold);
        }
    } else if (plcc) {
        p.save();
        p.translate(w/2,h/2);
        const int half=part.kind=="plcc44" ? 5 : 8;
        for (int face=0;face<4;++face) {
            for (int i=-half;i<=half;++i)
                metal({i*1.27-.24,-side/2-1,.48,1.3},silver);
            p.rotate(90);
        }
        p.restore();
    }
    // 83S87 manual, section 6. The ceramic J-lead part indexes at top right.
    const bool cerquad=part.finish=="cerquad";
    const double cut=cerquad ? 0. : dip ? .22 : plcc ? 1.65 : 1.35;
    QPainterPath outline;
    outline.moveTo(die.left()+cut,die.top());
    outline.lineTo(die.topRight()); outline.lineTo(die.bottomRight());
    outline.lineTo(die.bottomLeft()); outline.lineTo(die.left(),die.top()+cut); outline.closeSubpath();
    if (dip) {
        QPainterPath notch;
        notch.addEllipse(QPointF(w/2,die.top()),1.45,1.45);
        outline=outline.subtracted(notch);
    }
    QLinearGradient glaze(die.topLeft(),die.bottomRight());
    glaze.setColorAt(0,body.lighter(141)); glaze.setColorAt(.32,body.lighter(107));
    glaze.setColorAt(.9,body.darker(112)); glaze.setColorAt(1,body.darker(142));
    p.setPen(QPen(black,.32));p.setBrush(glaze);p.drawPath(outline);
    p.setClipPath(outline,Qt::IntersectClip);
    p.setPen(QPen(body.lighter(145),.17));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(die.adjusted(.5,.5,-.5,-.5),.55,.55);
    if (dip && !plastic) {
        const QRectF lid(w/2-6.1,h/2-7.85,12.2,15.7);
        metal(lid,part.finish=="gold"?gold:QColor("#70696b"));
        metal(lid.adjusted(.42,.42,-.42,-.42),part.finish=="gold"?gold.lighter(109):QColor("#454044"));
    } else if (part.finish=="frame") {
        p.setPen(QPen(body.darker(155),.28));
        p.drawRect(die.adjusted(6,6,-6,-6));
        p.setPen(QPen(body.lighter(124),.16));
        p.drawRect(die.adjusted(6.3,6.3,-6.3,-6.3));
    } else if (part.finish=="pads" || part.finish=="edge") {
        p.save();
        p.translate(w/2,h/2);
        for (int i=0;i<4;++i) {
            for (double x:{-side/2+1.6,side/2-3.1})
                metal({x,-side/2,1.5,.83},gold);
            if (part.finish=="pads")
                for (double x:{-2.25,.65}) metal({x,-side/2,1.6,1.06},gold);
            p.rotate(90);
        }
        p.restore();
    }
    const auto index=cerquad ? die.topRight()+QPointF(-2.15,2.15) : die.topLeft()+QPointF(2.15,2.15);
    p.setBrush(plastic?body.darker(165):gold);
    p.setPen(QPen(plastic?body.lighter(140):black,.15));
    p.drawEllipse(index,.61,.61);
    if (plastic) {
        p.setBrush(body.darker(120));
        p.drawEllipse(die.bottomRight()-QPointF(2.7,2.7),.97,.97);
    }
    p.restore();
}
} // namespace ProcessorArt::Fpu
