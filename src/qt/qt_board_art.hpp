/*
 * 86Box    Vector board artwork for the physical expansion view.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_BOARD_ART_HPP
#define QT_BOARD_ART_HPP

#include "qt_expansion_layout.hpp"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <algorithm>

namespace Expansion {
class BoardArt {
    QJsonObject controllers;
    // Match the exact suffix, including the different 53C875 package options.
    const QRegularExpression id{R"((?:AIC[-_ ]?|53C)[0-9]{3,4}[A-Z]*(?![A-Z0-9]))"};
public:
    struct Package {
        QString form;
        int pins;
    };
    BoardArt()
    {
        QFile file(":/expansion/scsi.json");
        if (file.open(QIODevice::ReadOnly))
            controllers=QJsonDocument::fromJson(file.readAll()).object();
    }

    Package package(const Component &part) const
    {
        QString form=part.package.value("form").toString().toLower();
        int pins=part.package.value("pins").toInt();
        if (part.kind=="onboard_scsi") {
            auto key=id.match((part.model+" "+part.label).toUpper()).captured();
            key.remove('-').remove(' ').remove('_');
            const auto profile=controllers.value(key).toArray();
            if (form.isEmpty()) form=profile.at(0).toString();
            if (!pins && profile.at(0).toString()==form)
                pins=profile.at(1).toInt();
        }
        return {form.isEmpty() ? part.model.toLower() : form,pins};
    }

    void drawLogic(QPainter &,const Component &,const QRectF &) const;
};

// Normalized top views. Keep leads, substrate and moulding inside the measured
// footprint so changing the package never changes the selection rectangle.
inline void BoardArt::drawLogic(QPainter &p, const Component &part, const QRectF &box) const
{
    const auto profile=package(part);
    const bool plcc=profile.form=="plcc";
    const bool quad=plcc || profile.form.contains("qfp");
    const bool flat=part.kind=="onboard_scsi" && !quad;
    p.translate(box.topLeft());
    p.scale(box.width()/100., box.height()/100.);
    p.setPen(Qt::NoPen);
    const QColor shadow("#11151a");
    if (quad) {
        const int count = std::clamp((profile.pins ? profile.pins : 128)/4, 4, 80);
        const qreal pitch = 78./count;
        QRectF leads[80];
        for (int i = 0; i < count; ++i)
            leads[i] = {11+(i+.19)*pitch, .4, .62*pitch, plcc ? 4.5 : 8.};
        QLinearGradient tin(0,0,0,8);
        tin.setColorAt(0, QColor("#9da3a0"));
        tin.setColorAt(.19, QColor("#faf7e9"));
        tin.setColorAt(.44, QColor("#757b80"));
        tin.setColorAt(.72, QColor("#e3e5e3"));
        tin.setColorAt(1, QColor("#62666d"));
        if (plcc) tin.setFinalStop(0,4);
        p.setBrush(tin);
        for (int side = 0; side < 4; ++side) {
            p.fillRect(QRectF(11,2,78,6), QColor("#1a2024"));
            p.drawRects(leads, count);
            p.translate(100,0);
            p.rotate(90);
        }
    } else if (flat) {
        // Moulded SCSI BGA. The contacts are entirely underneath the body.
        p.fillRect(QRectF(0,0,100,100),shadow);
        p.fillRect(QRectF(1,1,98,98),QColor("#2d3732"));
        p.setBrush(QColor("#cba869"));
        p.drawPolygon(QPolygonF{{1,1},{11,1},{1,11}});
    } else {
        // Ball-grid interconnects sit under the substrate, with no side pins.
        p.fillRect(QRectF(0,0,100,100), shadow);
        QLinearGradient laminate(0,0,100,100);
        laminate.setColorAt(0, QColor("#426358"));
        laminate.setColorAt(.45, QColor("#182e29"));
        laminate.setColorAt(1, QColor("#304941"));
        p.fillRect(QRectF(1.3,1.3,97.4,97.4), laminate);
        p.setBrush(QColor("#e7bd60"));
        p.drawPolygon(QPolygonF{{2,2},{16,2},{2,16}});
    }

    auto mould = [&](qreal inset, const QBrush &brush) {
        const qreal a = inset, b = 100-inset, cut = flat ? 1.5 : quad ? 2. : 10.;
        p.setBrush(brush);
        const qreal index = plcc ? 12. : cut;
        p.drawPolygon(QPolygonF{{a+index,a},{b-cut,a},{b,a+cut},{b,b-cut},
                                {b-cut,b},{a+cut,b},{a,b-cut},{a,a+index}});
    };
    const qreal lip=flat ? 2. : plcc ? 3.8 : profile.form=="tqfp" ? 5. : 6.7;
    mould(lip,shadow);
    QLinearGradient rim(12,10,87,90);
    rim.setColorAt(0,QColor("#848589"));
    rim.setColorAt(.48,QColor("#54565b"));
    rim.setColorAt(.52,QColor("#17191c"));
    rim.setColorAt(1,QColor("#0c0d10"));
    mould(lip+1,rim);
    QLinearGradient resin(20,8,66,92);
    resin.setColorAt(0,QColor("#424347"));
    resin.setColorAt(.55,QColor("#303136"));
    resin.setColorAt(1,QColor("#222328"));
    if (flat) {
        resin.setColorAt(0,QColor("#656460"));
        resin.setColorAt(.55,QColor("#504f4d"));
        resin.setColorAt(1,QColor("#414143"));
    }
    mould(lip+(flat ? 2. : 3.3),resin);
    auto recess = [&](qreal x, qreal y, qreal r) {
        p.setBrush(QColor("#606166"));
        p.drawEllipse(QPointF(x,y+.65),r,r);
        p.setBrush(shadow);
        p.drawEllipse(QPointF(x,y),r,r);
        p.setBrush(QColor("#292a2e"));
        p.drawEllipse(QPointF(x,y+.45),r*.79,r*.78);
    };
    const qreal a=flat ? 10. : 18., b=100-a;
    if (plcc) recess(50,13,3.4);
    else recess(a,a,flat ? 2.6 : 3.8);
    if ((quad && !plcc && profile.form!="tqfp") || flat) {
        for (auto point : {QPointF(b,a), QPointF(b,b), QPointF(a,b)})
            recess(point.x(),point.y(),flat ? 1.6 : 2.3);
    }
}

// Indices follow the physical preview (connectors first). A northbridge
// exposes the whole memory/processor bank, other parts show one upstream hop.
inline QVector<int> connections(const Layout &board, int index)
{
    const int first=board.connectors.size();
    if (index<0 || index>=first+board.components.size()) return {};
    int north=-1, south=-1, bridge=-1;
    for (int i=0;i<board.components.size();++i) {
        const auto &kind=board.components[i].kind;
        if (kind=="chipset_northbridge" || kind=="chipset_generic") north=first+i;
        else if (kind=="chipset_southbridge") south=first+i;
        else if (kind=="pci_bridge") bridge=first+i;
    }
    auto one=[](int row) { return row<0 ? QVector<int>{} : QVector<int>{row}; };
    if (index<first) {
        const auto &slot=board.connectors[index];
        switch (slot.physical.bus) {
            case Bus::Agp: return one(north);
            case Bus::Pci: return one(slot.id.startsWith("fixed.pci.") || north<0 ? bridge : north);
            case Bus::Isa: case Bus::Eisa: return one(south);
            default: return {};
        }
    }
    if (index==north) {
        QVector<int> bank;
        for (int i=0;i<board.components.size();++i) {
            const auto type=board.components[i].type;
            if (type==Part::Memory || type==Part::Cpu) bank.append(first+i);
        }
        return bank;
    }
    const auto &part=board.components[index-first];
    if (index==south || index==bridge || part.type==Part::Memory ||
        part.type==Part::Cpu || part.kind=="riser_socket") return one(north);
    if (part.kind=="onboard_scsi") return one(bridge>=0 ? bridge : north);
    return {};
}

// Clip to facing edges and chamfer the two bends equally in screen space.
// Transpose vertical runs so the same construction covers all directions.
inline QPolygonF trace(QRectF a,QRectF b)
{
    if (a.isEmpty() || b.isEmpty()) return {};
    const auto gapX=std::max(a.left()-b.right(),b.left()-a.right());
    const auto gapY=std::max(a.top()-b.bottom(),b.top()-a.bottom());
    if (std::max(gapX,gapY)<=0) return {};
    const bool across=gapX>gapY;
    if (!across) {
        a={a.y(),a.x(),a.height(),a.width()};
        b={b.y(),b.x(),b.height(),b.width()};
    }
    if (a.left()>b.left()) std::swap(a,b);
    auto point=[&](qreal x,qreal y) { return across ? QPointF(x,y) : QPointF(y,x); };
    const qreal lo=std::max(a.top(),b.top()), hi=std::min(a.bottom(),b.bottom());
    const qreal y1=hi-lo>=4 ? (hi+lo)/2 : a.center().y();
    const qreal y2=hi-lo>=4 ? y1 : b.center().y();
    const auto start=point(a.right(),y1), end=point(b.left(),y2);
    if (y1==y2) return {start,end};
    const qreal mid=(a.right()+b.left())*.5;
    const qreal cut=std::min({(b.left()-a.right())*.38,qAbs(y2-y1)*.5,12.});
    const qreal dy=y2>y1 ? cut : -cut;
    return {start,point(mid-cut,y1),point(mid,y1+dy),point(mid,y2-dy),point(mid+cut,y2),end};
}

} // namespace Expansion
#endif
