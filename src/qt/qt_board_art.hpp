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
        if (part.kind=="ic_chip") {
            // New layouts carry the detected form. Older imports may only
            // provide a KiCad package name such as DIP-28_W15.24mm.
            const auto code=part.model.section('_',0,0).toLower();
            if (form.isEmpty()) form=code.section('-',0,0);
            if (form=="ic") form="unknown";
            if (part.package.value("detected_form").toString()=="unknown")
                form="unknown";
            if (!pins && !part.package.contains("detected_form"))
                pins=code.section('-',1,1).toInt();
            if (pins<6 || pins>400 || pins%2) pins=0;
        }
        if (part.kind == "onboard_scsi") {
            auto key = id.match(part.model.toUpper()).captured();
            key.remove('-').remove(' ').remove('_');
            const auto profile = controllers.value(key).toArray();
            if (form.isEmpty())
                form = profile.at(0).toString();
            if (!pins && profile.at(0).toString() == form)
                pins = profile.at(1).toInt();
        }
        return {form.isEmpty() ? part.model.toLower() : form,pins};
    }

    void drawLogic(QPainter &,const Component &,const QRectF &) const;
};

// Keep dimensions in board-view pixels. The mould radius, notch and lead
// width depend on lead pitch instead of growing with the length of the IC.
inline void drawHeatSlug(QPainter &p,const QRectF &body)
{
    // V1000-E top view: the flush insert spans ~96 of 124 body pixels.
    const double r=.388*std::min(body.width(),body.height());
    const auto c=body.center();
    QLinearGradient metal(c-QPointF(.7*r,r),c+QPointF(.7*r,r));
    metal.setColorAt(0,QColor("#b2a7a4"));
    metal.setColorAt(.32,QColor("#d7cecb"));
    metal.setColorAt(.55,QColor("#eee9e6"));
    metal.setColorAt(.83,QColor("#cec4c1"));
    metal.setColorAt(1,QColor("#b5aaa7"));
    p.setBrush(metal);
    p.drawEllipse(c,r,r);
}

inline void drawPackage(QPainter &p,const QRectF &bounds,const QString &form,int pins,int rotation,int longSide,
                        QSizeF mould = {}, qreal leadPitch = 0, bool matte = false, bool slug = false)
{
    if (bounds.isEmpty()) return;
    p.save();
    p.setClipRect(bounds,Qt::IntersectClip);
    p.setPen(Qt::NoPen);
    p.translate(bounds.center());
    const bool dip=form=="dip" || form=="pdip" || form=="cerdip";
    const bool dual=dip || form=="soj" || form=="soic" || form=="sop" || form.endsWith("ssop") || form=="tsop";
    const bool ceramic=form=="clcc" || form=="cerdip";
    const bool carrier=form=="plcc" || form=="clcc";
    const bool quad=carrier || form.contains("qfp");
    const bool tall=dual && bounds.height()>bounds.width();
    if (tall) p.rotate(90);
    if (rotation>=0 && rotation%90==0) {
        if (dual) {
            if (rotation%360>=180) p.rotate(180);
        } else if (rotation%180==0 || qAbs(bounds.width()-bounds.height())<.05*bounds.width())
            p.rotate(rotation);
    }
    const double w=tall ? bounds.height() : bounds.width();
    const double h=tall ? bounds.width() : bounds.height();
    const double unit=std::min(w,h);
    const double lead=!mould.isEmpty() ? (h-mould.height())*.5 : unit*(dip ? .135 : form=="soj" ? .105 : dual ? .19 : carrier ? .055 : quad ? (slug ? .056 : .095) : 0.);
    const double end=!mould.isEmpty() ? (w-mould.width())*.5 : quad ? lead : unit*.035;
    const QRectF body(-w/2+end,-h/2+lead,w-2*end,h-2*lead);
    const double bevel=unit*.038;
    const bool explicitCount=pins>=6 && pins<=400 && pins%2==0;
    const int pairCount=explicitCount ? pins/2 : 0;
    const int longer=longSide>0 && longSide<pairCount ? longSide :
                     qRound(pairCount*std::max(w,h)/(w+h));
    const int nx=dual ? pairCount : (w>=h ? longer : pairCount-longer);
    const int ny=pairCount-nx;
    auto row=[&](double length,double distance,int count) {
        const double inset=quad ? lead+bevel : bevel*1.6;
        const double span=length-inset*2;
        if (span<=0 || lead<=0) return;
        const double top=-distance*.5;
        QLinearGradient metal(0,top,0,top+lead);
        metal.setColorAt(0,QColor("#746f65"));
        metal.setColorAt(.27,QColor("#dedbcf"));
        metal.setColorAt(.65,QColor("#939590"));
        metal.setColorAt(1,QColor("#505355"));
        const double pitch=leadPitch>0 ? leadPitch : span/std::max(1,count);
        const double start=-(count-1)*pitch*.5;
        // Unresolved leads read as a subdued edge, never a made-up pinout.
        if (count<=0 || pitch<1.28) {
            p.fillRect(QRectF(-span/2,top+lead*.32,span,lead*.68),QColor("#787976"));
            return;
        }
        p.setBrush(metal);
        const double width=std::min(pitch*.60,lead*(dip ? .72 : .95));
        for (int i=0;i<count;++i) {
            const double x=start+i*pitch;
            if (dip && matte && pitch>=2.5) {
                const double pad=std::min(.28*pitch,.47*lead);
                p.setBrush(QColor("#ad985d"));
                p.drawEllipse(QPointF(x,top+pad),pad,pad);
                p.setBrush(metal);
                p.drawEllipse(QPointF(x,top+pad),pad*.72,pad*.72);
                p.drawRect(QRectF(x-width*.26,top+pad,width*.52,lead+bevel-pad));
                p.drawRect(QRectF(x-width/2,top+lead*.65,width,lead*.35+bevel));
            } else {
                p.drawRect(QRectF(x-width/2,top,width,lead+bevel));
            }
        }
    };
    if (dual || quad) {
        for (int i=0;i<2;++i) {
            row(w,h,nx);
            if (quad) { p.rotate(90); row(h,w,ny); p.rotate(-90); }
            p.rotate(180);
        }
    }
    p.setBrush(QColor("#15171a"));
    p.drawRoundedRect(body,bevel,bevel);
    QLinearGradient resin(body.topLeft(),body.bottomLeft());
    resin.setColorAt(0,matte ? QColor("#43433f") : QColor("#55575b"));
    resin.setColorAt(.16,matte ? QColor("#30302f") : ceramic ? QColor("#514953") : QColor("#36383b"));
    resin.setColorAt(1,matte ? QColor("#292928") : ceramic ? QColor("#362f3a") : QColor("#22242a"));
    p.setBrush(resin);
    p.drawRoundedRect(body.adjusted(bevel*.55,bevel*.55,-bevel*.55,-bevel),bevel,bevel);
    if (ceramic) {
        const QRectF lid=body.adjusted(unit*.16,unit*.16,-unit*.16,-unit*.16);
        p.fillRect(lid,QColor("#aa8f58"));
        p.fillRect(lid.adjusted(bevel,bevel,-bevel,-bevel),QColor("#d2b77f"));
    }
    if (slug) drawHeatSlug(p,body);
    if (slug && quad && unit>=7) {
        const double r=unit*.042;
        for (double side : {-1.,1.}) {
            const QPointF d(side*body.width()*.36,side*body.height()*.36);
            p.setBrush(QColor("#19191b"));
            p.drawEllipse(d,r,r);
            p.setBrush(QColor("#353537"));
            p.drawEllipse(d+QPointF(0,r*.12),r*.94,r*.94);
        }
    } else if (unit>=7 && (dual || quad)) {
        const double r=unit*(dip ? .095 : matte ? .031 : .039);
        const QPointF key=dip ? QPointF(body.left(),0) : body.topLeft()+QPointF(3*bevel,3*bevel);
        p.setClipRect(body,Qt::IntersectClip);
        p.setBrush(QColor("#777776"));
        p.drawEllipse(key+QPointF(0,r*.24),r,r);
        p.setBrush(QColor("#131519"));
        p.drawEllipse(key,r,r);
    }
    p.restore();
}

// Normalized top views. Keep leads, substrate and moulding inside the measured
// footprint so changing the package never changes the selection rectangle.
inline void BoardArt::drawLogic(QPainter &p, const Component &part, const QRectF &box) const
{
    const auto profile=package(part);
    const bool slug=part.package.value("finish").toString()=="round_slug";
    const auto span = part.package.value("span_mm").toArray();
    const auto body = part.package.value("body_mm").toArray();
    if (span.size() == 2 && body.size() == 2) {
        const QSizeF size(span.at(0).toDouble(), span.at(1).toDouble());
        const QSizeF mould(body.at(0).toDouble(), body.at(1).toDouble());
        if (size.isEmpty() || mould.isEmpty())
            return;
        const int angle = part.rotation < 0 ? (box.height() > box.width() ? 90 : 0) : part.rotation;
        const auto projected=angle%180==90 ? size.transposed() : size;
        const auto scale=std::min(box.width()/projected.width(),box.height()/projected.height());
        p.save();
        p.translate(box.center());
        p.rotate(angle);
        const QRectF bounds(-size.width()*scale/2, -size.height()*scale/2,
                            size.width()*scale, size.height()*scale);
        drawPackage(p, bounds, profile.form, profile.pins, 0,
                    part.package.value("leads_per_side").toArray().at(0).toInt(),
                    mould*scale, part.package.value("pitch_mm").toDouble()*scale,false,slug);
        p.restore();
        return;
    }
    if (part.kind=="ic_chip") {
        drawPackage(p,box,profile.form,profile.pins,part.rotation,
                    part.package.value("long_side").toInt(),{},0,part.package.value("matte").toBool(),slug);
        return;
    }
    const bool plcc=profile.form=="plcc";
    const bool quad=plcc || profile.form.contains("qfp");
    const bool flat=part.kind=="onboard_scsi" && !quad;
    const auto side=std::min(box.width(),box.height());
    p.translate(box.center()-QPointF(side/2,side/2));
    p.scale(side/100.,side/100.);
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
    if (slug) drawHeatSlug(p,{lip,lip,100-2*lip,100-2*lip});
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
