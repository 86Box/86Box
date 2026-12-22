/*
 * 86Box    Card-edge connectors in the expansion preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_SLOT_ART_HPP
#define QT_SLOT_ART_HPP

#include "qt_expansion_layout.hpp"
#include "qt_cardedge.hpp"
#include "qt_card_art.hpp"

#include <algorithm>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>

namespace Expansion {
class SlotArt {
    QJsonObject profiles;

    static QString profileName(const Physical &type)
    {
        switch (type.bus) {
            case Bus::Isa:  return type.width == 16 ? "isa_16" : "isa_8";
            case Bus::Eisa: return "eisa";
            case Bus::Vlb:  return "vlb";
            case Bus::Mca:  return type.width == 32 ? "mca_32" : "mca_16";
            case Bus::Pci:  return "pci";
            case Bus::Agp:  return "agp";
            case Bus::Pcie: return "pcie";
            case Bus::Amr:  return "amr";
            case Bus::Cnr:  return "cnr";
            case Bus::Acr:  return "acr";
            default:        return {};
        }
    }

    // Banks are contact counts on ONE side, ordered from the chassis bracket.
    // Gaps occupy pitch units. See EDAC 745 (98-pin AT), PCI 2.1 figs. 5-24
    // through 5-27, and IBM Micro Channel Connector Definition, fig. 86.
    static QJsonArray banksFor(const QJsonObject &profile, const Physical &type)
    {
        auto banks = profile.value("banks").toArray();
        if (type.bus == Bus::Pci || type.bus == Bus::Agp) {
            // Only single-voltage slots have a polarizer.
            if (type.voltages == V33)
                banks = profile.value("3.3V").toArray();
            else if (type.bus == Bus::Pci && type.voltages == V50)
                banks = profile.value("5V").toArray();
            else if (type.bus == Bus::Agp && type.voltages == V15)
                banks = profile.value("1.5V").toArray();

            if (type.bus == Bus::Pci && type.width == 64)
                banks.append(profile.value("extension64"));
            if (type.bus == Bus::Agp && type.pro) {
                const auto extra = profile.value("pro").toArray();
                if (extra.size() == 2) {
                    banks.prepend(extra.at(0));
                    banks.append(extra.at(1));
                }
            }
        } else if (type.bus == Bus::Pcie) {
            banks = profile.value("x" + QString::number(type.width)).toArray();
        }
        return banks;
    }

    static void drawLowerTier(QPainter &ink, const QRectF &bank, int count, const QJsonObject &lower)
    {
        if (lower.isEmpty() || count<=0 || count>256)
            return;
        // EISA's second tier is staggered, with gaps for the ISA stops.
        const auto keys=lower.value("keys").toArray();
        const int n=std::min(count+1, lower.value("positions").toInt());
        const qreal pitch=bank.width()/count, h=bank.height();
        for (int i=1;i<=n;++i) {
            if (keys.contains(i))
                continue;
            const auto x=bank.left()+std::clamp(i-1.,.18,count-.18)*pitch;
            for (auto y : {bank.top()+h*.31,bank.bottom()-h*.37})
                ink.fillRect(QRectF(x-pitch*.13,y,pitch*.26,h*.06),QColor("#958464"));
        }
    }

    static double endWall(const QRectF &shape, const QJsonObject &profile)
    {
        return std::min(shape.height()*profile.value("endWall").toDouble(.30), shape.width()*.105);
    }

public:
    SlotArt()
    {
        QFile file(QStringLiteral(":/expansion/slots.json"));
        if (file.open(QIODevice::ReadOnly))
            profiles = QJsonDocument::fromJson(file.readAll()).object();
    }

    // The slot and the card share the same contact pitch and rear datum.
    // The far end of a shorter card stops in the insulating divider.
    QRectF cardSpan(QRectF socket, const Physical &slot, const Physical &card) const
    {
        if (socket.isEmpty() || card.bus == Bus::Unknown) return socket;
        const auto profile = profiles.value(profileName(slot)).toObject();
        if (slot.bus == Bus::Vlb && card.bus == Bus::Isa) {
            socket.setWidth(socket.width()*profile.value("isaFraction").toDouble(.615));
            return cardSpan(socket, {Bus::Isa, 16}, card);
        }
        const auto banks = banksFor(profile, slot);
        if (banks.size() < 2) return socket;
        const double gap = profile.value("gap").toDouble();
        double span = gap * (banks.size()-1);
        for (const auto &bank : banks) span += bank.toInt();
        if (span <= 0) return socket;
        double start = 0, end = span;
        if ((slot.bus == Bus::Isa || slot.bus == Bus::Eisa) &&
            card.bus == Bus::Isa && card.width == 8) {
            end = banks.first().toInt() + gap/2;
        } else if (slot.bus == Bus::Pci && slot.width == 64 && card.bus == Bus::Pci && card.width != 64) {
            end -= banks.last().toInt() + gap/2;
        } else if (slot.bus == Bus::Agp && slot.pro && card.bus == Bus::Agp && !card.pro) {
            start = banks.first().toInt() + gap/2;
            end -= banks.last().toInt() + gap/2;
        } else if ((slot.bus == Bus::Mca || slot.bus == Bus::Pcie) && card.bus == slot.bus &&
                   card.width > 0 && card.width < slot.width) {
            const auto used = banksFor(profiles.value(profileName(card)).toObject(), card);
            if (used.isEmpty()) return socket;
            end = gap * (used.size()-1);
            for (const auto &bank : used) end += bank.toInt();
        } else {
            return socket;
        }
        const double wall = endWall(socket, profile);
        const double pitch = (socket.width()-2*wall)/span;
        return socket.adjusted(start ? wall+start*pitch : 0, 0,
                               end < span ? -wall-(span-end)*pitch : 0, 0);
    }

private:
    // The local x axis starts at the backplate. Positive y faces the
    // components. ISA and PCI put them on opposite sides of the PCB.
    static void backplate(QPainter &p, double w, double h)
    {
        QLinearGradient steel(0,0,w,0);
        steel.setColorAt(0,QColor("#878d8d"));
        steel.setColorAt(.09,QColor("#d1d4ce"));
        steel.setColorAt(.63,QColor("#efeee5"));
        steel.setColorAt(.85,QColor("#9a9f9e"));
        steel.setColorAt(.94,QColor("#f8f6e8"));
        steel.setColorAt(1,QColor("#5e676a"));
        const double r=std::min(w*.13,h*.08);
        QPainterPath flange;
        flange.addRoundedRect(QRectF(0,-h/2,w,h),r,r);
        QPainterPath notch;
        notch.addRoundedRect(QRectF(-r,-.14*h,w*.58,.28*h),r,r);
        flange=flange.subtracted(notch);
        p.fillPath(flange.translated(r*.55,r),QColor(0,0,0,100));
        p.fillPath(flange,steel);
        p.fillRect(QRectF(w*.90,-h*.5,w*.10,h),QColor("#747c7d"));
        if (w<7) return;
        p.save();
        p.translate(w*.44,0);
        const double s=std::min(w*.32,h*.19);
        p.setBrush(QColor("#596060"));
        p.drawEllipse(QPointF(),s,s);
        QLinearGradient screw(0,-s,0,s);
        screw.setColorAt(0,QColor("#fcfbf2"));
        screw.setColorAt(1,QColor("#9da3a0"));
        p.setBrush(screw);
        p.drawEllipse(QPointF(),s*.84,s*.84);
        p.rotate(32);
        for (int i=0;i<2;++i) {
            p.fillRect(QRectF(-s*.57,-s*.13,s*1.14,s*.26),QColor("#454a4a"));
            p.rotate(90);
        }
        p.restore();
    }

    static void profileParts(QPainter &p, const CardArt::Model *model, double length,
                             double mm, double clearance)
    {
        // Work from the card fingers towards its top edge so taller parts
        // behind shorter ones remain visible. Use the same footprints as
        // the component-side inspector, including unpopulated sockets.
        auto part=[&](double x,double width,double height,QColor colour) {
            const double d=std::min(height*mm,clearance);
            if (width<=0 || d<=0) return;
            p.fillRect(QRectF(x+.4,0,width,d+.7),QColor(0,0,0,85));
            p.fillRect(QRectF(x,0,width,d),colour);
            p.fillRect(QRectF(x,d*.73,width,d*.19),colour.lighter(158));
            p.fillRect(QRectF(x,0,width,std::min(d*.26,1.)),colour.darker(165));
        };
        if (!model || !model->valid()) {
            const double pitch=std::min(length*.23,18*mm);
            for (int i=0;i<3;i++)
                part(length*.16+i*pitch,pitch*.78,3.2,QColor("#282a2b"));
            return;
        }
        const auto pcb=model->body();
        const double sx=length/pcb.width();
        const bool right=model->board.rear=="right";
        // Lead ends on the solder side, at the same pitch as the package.
        const auto tails=[&](double x,double step,int count) {
            if (step<1.6 || count<1 || count>128) return;
            const double width=std::min(mm*.56,step*.42);
            for (int j=0;j<count;++j) {
                const double cx=x+j*step;
                p.fillRect(QRectF(cx-width,-2.36*mm,2*width,.75*mm),QColor("#7e8178"));
                p.fillRect(QRectF(cx-width*.5,-2.81*mm,width,mm),QColor("#deddd0"));
            }
        };
        const auto &parts=model->board.components;
        for (int i : model->profileOrder) {
            const auto &item=parts.at(i);
            const auto r=item.footprint.boundingRect();
            const auto x=(right ? pcb.right()-r.right() : r.left())*sx;
            const auto w=r.width()*sx;
            const auto &kind=item.kind;
            if (item.type==Part::Chip && !item.package.value("populated").toBool(true)) continue;
            const bool fitted=item.package.value("populated").toBool();
            const auto form=item.package.value("form").toString();
            const int pins=item.package.value("pins").toInt();
            if (item.type==Part::Port) {
                const bool dark=kind=="jack" || kind=="rj45" || kind=="knob";
                part(x,w,10,dark ? QColor("#293034") : QColor("#989f9d"));
                p.fillRect(QRectF(x,clearance*.12,w*.15,clearance*.78),QColor("#c6c7bd"));
                p.fillRect(QRectF(x+w*.86,0,w*.1,clearance*.83),QColor("#53595c"));
            } else if (item.type==Part::Chip) {
                const bool socket=model->sockets.contains(item.model);
                const double depth=socket ? 6.5 : form=="dip" ? 4.3 : form=="plcc" ? 4.7 : 2.7;
                if (socket) part(x,w,4,QColor("#292628"));
                part(x+.04*w,.92*w,depth,QColor("#24272b"));
                if (form=="dip" && pins>=4) {
                    const int count=r.width()>r.height() ? pins/2 : 2;
                    const double pitch=w/(count+.4);
                    tails(x+pitch*.7,pitch,count);
                }
            } else if (kind=="sink") {
                part(x,w,12,QColor("#202325"));
                const int n=std::clamp(int(w/(1.45*mm)),3,24);
                for (int j=0;j<n;++j)
                    p.fillRect(QRectF(x+w*j/n,mm,w*.4/n,clearance-mm),QColor("#525858"));
            } else if (kind=="cap" || kind=="crystal") {
                part(x,w,kind=="cap" ? 8 : 3.8,QColor("#909796"));
            } else if (kind=="simm" && pins>=30) {
                const double d=clearance;
                part(x,w,8,QColor("#a69d86"));
                if (r.width()>r.height()) {
                    const double pitch=sx*(pins==30 ? 2.54 : 1.27);
                    const int count=pins==168 ? 84 : pins;
                    const double start=x+(w-pitch*(count-1))*.5;
                    tails(start,pitch,count);
                    p.fillRect(QRectF(x+w*.05,d*.31,w*.9,d*.44),QColor("#494942"));
                    if (fitted) {
                        p.fillRect(QRectF(x+w*.05,d*.32,w*.9,d*.38),QColor("#28603f"));
                    } else if (pitch>1.5) {
                        for (int j=0;j<count;++j)
                            p.fillRect(QRectF(start+(j-.14)*pitch,d*.34,pitch*.28,d*.48),QColor("#d6d4c8"));
                    }
                    for (double end : {x,x+w*.96}) {
                        p.fillRect(QRectF(end,0,w*.04,d),QColor("#ddd9c6"));
                        p.fillRect(QRectF(end+w*.012,d*.13,w*.014,d*.79),QColor("#6b6d6c"));
                    }
                }
            } else if (kind=="simm" || kind.endsWith("_socket")) {
                part(x,w,3.2,QColor("#383638"));
                if (fitted) part(x+.04*w,.92*w,6,QColor("#202425"));
            } else if (kind=="power" || kind=="d2pak") {
                part(x,w,4.5,QColor("#23282a"));
                p.fillRect(QRectF(x,0,w*.23,std::min(4*mm,clearance)),QColor("#9c9b92"));
            } else if (kind=="sip") {
                part(x,w,5,QColor("#b78837"));
                if (pins>0 && r.width()>r.height()) tails(x+.5*w/pins,w/pins,pins);
            } else if (kind=="seven_segment") {
                part(x,w,7,QColor("#42383b"));
            } else if (kind=="switch_bank" || kind=="probe") {
                part(x,w,6,kind=="probe" ? QColor("#262828") : QColor("#962823"));
            } else if (kind=="transformer") {
                part(x,w,8,QColor("#2e3031"));
            } else {
                const auto grid=CardArt::Header::profile(kind,pins);
                if (!grid.rows) continue;
                part(x,w,grid.wall ? 8.5 : 2.5,QColor("#222527"));
                const int n=r.width()>r.height() ? grid.columns : grid.rows;
                tails(x+.5*w/n,w/n,n);
                if (!grid.wall && w/n>1.3 && clearance>2.5*mm)
                    for (int j=0;j<n;++j)
                        p.fillRect(QRectF(x+(j+.38)*w/n,2.5*mm,.24*w/n,clearance-2.5*mm),QColor("#dbc389"));
            }
        }
    }

public:
    // PCI CEM fig. 6-4. The tabs are separate pieces of folded steel
    // held by one chassis ledge. Each position is 0.8 inches wide.
    struct Mount {
        int row;
        double centre;
        bool fitted;
        QRectF flange;
    };

    static void drawRail(QPainter &ink, QVector<Mount> &bays, double mm,
                         const QRectF &panel, QVector<double> &widths)
    {
        if (bays.size()<2 || mm<=0) return;
        std::sort(bays.begin(),bays.end(),[](const Mount &a,const Mount &b){return a.centre<b.centre;});
        const double pitch=20.32*mm, depth=11.43*mm, width=18.42*mm;
        if (panel.width()<depth || panel.height()<pitch*bays.size()) return;
        const double start=std::clamp((bays.front().centre+bays.back().centre-pitch*(bays.size()-1))*.5,
                                      panel.top()+pitch/2,panel.bottom()-pitch*(bays.size()-.5));
        for (int i=0;i<bays.size();++i)
            if (std::abs(start+i*pitch-bays.at(i).centre)>width*.5-mm) return;

        ink.save();
        const QRectF rail(panel.left(),start-pitch*.5,depth,pitch*bays.size());
        ink.setPen(Qt::NoPen);
        ink.fillRect(rail.translated(mm*.55,mm*.4),QColor(0,0,0,65));
        QLinearGradient steel(rail.topLeft(),rail.topRight());
        steel.setColorAt(0,QColor("#5a6062"));
        steel.setColorAt(.09,QColor("#acaea7"));
        steel.setColorAt(.14,QColor("#777d7c"));
        steel.setColorAt(.93,QColor("#5c6363"));
        steel.setColorAt(1,QColor("#a8aba7"));
        ink.fillRect(rail,steel);
        for (int i=0;i<bays.size();++i) {
            auto &bay=bays[i];
            widths[bay.row]=depth;
            ink.save();
            ink.translate(rail.left(),start+i*pitch);
            if (bay.fitted) {
                bay.flange=QRectF(rail.left(),start+i*pitch-width/2,depth,width);
                backplate(ink,depth,width);
            }
            else {
                ink.setBrush(QColor("#464c4c"));
                ink.drawEllipse(QPointF(depth*.44,0),mm*1.9,mm*1.9);
                ink.setBrush(QColor("#252827"));
                ink.drawEllipse(QPointF(depth*.44,0),mm*1.55,mm*1.55);
            }
            ink.restore();
        }
        ink.restore();
    }

    // Rear and front space are measured from the socket to the nearest
    // obstruction. Never cover the unused portion of a longer connector.
    QRectF drawCard(QPainter &ink, const QRectF &socket, const Physical &slot,
                    Physical card, const QColor &colour, bool reverse = false,
                    const CardArt::Model *model = nullptr, double rear = 0, double front = 0,
                    double rail = 0, double pixelsPerMm = 0) const
    {
        if (socket.isEmpty()) return {};
        ink.save();
        if (reverse) {
            ink.translate(2*socket.center().x(), 2*socket.center().y());
            ink.scale(-1, -1);
        }
        draw(ink, socket, slot, {});
        if (!colour.isValid()) {
            ink.restore();
            return {};
        }
        // Some 16-bit adapters support 8-bit bus cycles (e.g. 3C509B).
        // Draw the actual tongue without changing device compatibility.
        if (card.bus==Bus::Isa && model && model->edgeId=="isa16" && slot.width>=16)
            card.width=16;
        const auto span=cardSpan(socket,slot,card);
        const double h=socket.height(), mm=pixelsPerMm>0 ? pixelsPerMm : h/10.5;
        const bool isa=slot.bus==Bus::Isa || slot.bus==Bus::Vlb || slot.bus==Bus::Eisa;
        const bool bracket=!model || model->bracket;
        const double space=bracket ? rear : std::min(std::max(0.,rear-rail),16.*mm);
        const double start=span.left()<=socket.left() ? span.left()-space : span.left();
        const double flange=!bracket ? 0. : rail>0 ? rail : std::min(h*.68,(span.right()-start)*.18);
        const double pcb=start+flange;
        // The finger span fixes the minimum length, not the PCB outline.
        // An XT card can extend over the AT and VL extensions of a longer slot.
        const bool known=model && model->valid();
        const double limit=known && bracket ? socket.right()+front : span.right();
        const double length=std::clamp(known ? model->body().width()*mm : span.width(),
                                       span.right()-pcb,limit-pcb);
        const QRectF bounds(start,span.top(),length+flange,h);
        ink.setClipRect(bounds,Qt::IntersectClip);
        // A VLB adapter with XT fingers leaves the AT extension visible.
        if (slot.bus==Bus::Vlb && model && model->skipped.contains(1)) {
            const double at=cardSpan(socket,slot,{Bus::Isa,8}).right();
            const double local=profiles.value("vlb").toObject().value("extensionStart").toDouble(.655);
            QPainterPath cut;
            cut.addRect(bounds);
            cut.addRect(QRectF(at,socket.top(),socket.left()+local*socket.width()-at,h));
            ink.setClipPath(cut,Qt::IntersectClip);
        }
        ink.translate(start,socket.center().y());
        if (isa) ink.scale(1,-1);
        ink.setPen(Qt::NoPen);
        const double t=1.6*mm;
        const QColor mask=known ? QColor(model->board.pcbColour) : QColor("#276345");
        ink.fillRect(QRectF(flange,-t*.85,length,h*.52),QColor(0,0,0,72));
        ink.save();
        ink.translate(flange,t*.5);
        profileParts(ink,model,length,mm,h*.5-t*.5);
        ink.restore();
        // Sawn fibreglass core between two thin solder-mask edges.
        QLinearGradient edge(0,-t*.65,0,t*.65);
        edge.setColorAt(0,mask.darker(185));
        edge.setColorAt(.17,mask.lighter(165));
        edge.setColorAt(.27,QColor("#c4bf93"));
        edge.setColorAt(.44,QColor("#96956b"));
        edge.setColorAt(.54,mask.lighter(134));
        edge.setColorAt(.8,mask);
        edge.setColorAt(1,mask.darker(168));
        ink.fillRect(QRectF(flange,-t*.65,length,t*1.3),edge);
        ink.fillRect(QRectF(flange+length-mm*.55,-t*.65,mm*.55,t*1.3),mask.darker(160));
        if (bracket && !rail) backplate(ink,flange,h*.95);
        ink.restore();
        QRectF result=bounds;
        if (reverse) result.moveLeft(2*socket.center().x()-result.right());
        return result;
    }

    // The preview has already oriented the connector with its rear at left.
    void draw(QPainter &ink, QRectF shape, const Physical &type, const QColor &assigned,
              const QString &profileId = {}) const
    {
        if (shape.isEmpty())
            return;
        const auto profile = profiles.value(profileId.isEmpty() ? profileName(type) : profileId).toObject();
        if (type.bus == Bus::Vlb && !profile.isEmpty()) {
            auto isa = shape;
            isa.setWidth(shape.width()*profile.value("isaFraction").toDouble());
            draw(ink, isa, {Bus::Isa, 16}, assigned);
            shape.setLeft(shape.left()+shape.width()*profile.value("extensionStart").toDouble());
        }
        const QColor shell = assigned.isValid() ? assigned : QColor(profile.value("colour").toString("#716e63"));
        const qreal h = shape.height();
        const qreal rim = std::min(h*.08, shape.width()*.05);
        // End walls consume real space even when a short slot is scaled.
        const qreal end = endWall(shape, profile);
        ink.save();
        ink.setPen(Qt::NoPen);
        ink.setBrush(shell.darker(215));
        ink.drawRoundedRect(shape, rim*1.4, rim*1.4);
        QLinearGradient mould(shape.topLeft(), shape.bottomLeft());
        mould.setColorAt(.08, shell.lighter(125));
        mould.setColorAt(.15, shell.lighter(104));
        mould.setColorAt(.42, shell);
        mould.setColorAt(.72, shell);
        mould.setColorAt(.89, shell.darker(108));
        mould.setColorAt(.94, shell.darker(145));
        ink.fillRect(shape.adjusted(rim, rim, -rim, -rim), mould);

        const auto banks = banksFor(profile, type);
        const auto lower = profile.value("lowerTier").toArray();
        const qreal gap = profile.value("gap").toDouble();
        qreal span = gap*(banks.size()-1);
        for (const auto &bank : banks)
            span += bank.toInt();
        const qreal channel=profile.value("channel").toDouble(.20);
        const auto opening = shape.adjusted(end, 0, -end, 0);
        if (span > 0) {
            const qreal pitch = opening.width()/span;
            qreal left = opening.left();
            for (int i = 0; i < banks.size(); ++i) {
                const int count = banks.at(i).toInt();
                const QRectF well(left, opening.top(), pitch*count, opening.height());
                drawContactBank(ink,well,count,shell,channel,profile.value("staggered").toBool());
                drawLowerTier(ink,well,count,lower.at(i).toObject());
                left = well.right()+pitch*gap;
            }
        } else {
            ink.fillRect(opening.adjusted(0,h*.4,0,-h*.4), shell.darker(200));
        }
        ink.restore();
    }
};
}

#endif
