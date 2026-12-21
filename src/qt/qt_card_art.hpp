/*
 * 86Box    Component-side and installed profiles of expansion cards.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <memory>
#include "qt_board_art.hpp"
#include "qt_angled_memory_art.hpp"
#include "qt_card_switches.hpp"

namespace Expansion {
namespace CardArt {

constexpr int BiosNameRole = Qt::UserRole + 37;

inline int biosMemory(QString name)
{
    if (name.endsWith("mb",Qt::CaseInsensitive)) name.chop(2);
    return name.toInt();
}

inline QString settingKey(const Component &part)
{
    return part.package.value("selector").toObject().value("key").toString(Switches::key(part));
}

// All positions are in mm on the component side. The ISA bracket is at
// the right. Edge dimensions in the catalogue start at the bracket end.
struct Model {
    Layout board;
    QJsonObject edge;
    QString edgeId;
    QVector<int> profileOrder;
    QJsonArray details, sockets;
    QColor copper;
    double tab = 0;
    bool bracket = true;
    bool diagnostic = false;
    int postCode = -1;
    QJsonArray silk, missingFingers;
    QVector<QRectF> fingers, necks;
    QJsonArray skipped;
    QJsonObject memory;
    QString memoryKey() const { return memory.value("key").toString(); }

    void setMemory(int value)
    {
        for (auto &part : board.components)
            if (Switches::key(part)==memoryKey()) Switches::setValue(part,value);
        const auto chips=memory.value("chips").toArray();
        for (const auto &entry : memory.value("densities").toArray()) {
            const auto row=entry.toArray();
            if (row.at(0).toInt()!=value) continue;
            for (auto &part : board.components)
                if (chips.contains(part.model)) part.label=row.at(1).toString();
        }
        for (const auto &entry : memory.value("banks").toArray()) {
            const auto bank=entry.toArray();
            const auto selector=bank.at(0);
            // Some devices store a non-monotonic selector rather than a size.
            const bool filled=selector.isArray() ? selector.toArray().contains(value)
                                                 : value>=selector.toInt();
            for (auto &part : board.components)
                if (bank.contains(part.model)) part.package.insert("populated",filled);
        }
    }
    QStringList keys() const
    {
        QStringList result;
        if (!memoryKey().isEmpty()) result.append(memoryKey());
        for (const auto &part : board.components) {
            const auto key=settingKey(part);
            if (!key.isEmpty() && !result.contains(key)) result.append(key);
        }
        return result;
    }

    void setOption(const QString &key,int value)
    {
        if (key.isEmpty()) return;
        if (key==memoryKey()) return setMemory(value);
        for (auto &part : board.components) {
            if (settingKey(part)!=key) continue;
            if (Switches::mapped(part)) {
                if (!Switches::setValue(part,value)) part.package.remove("value");
                continue;
            }
            const auto markings=part.package.value("selector").toObject().value("markings").toArray();
            const auto text=markings.at(value).toString(markings.at(0).toString());
            part.package.insert("marking",text);
            part.label=text+" · "+part.label.section(" · ",-1);
        }
    }

    static QRectF visibleBox(const Component &part)
    {
        const auto r=part.footprint.boundingRect();
        if (part.kind=="simm")
            return angledMemoryBounds(r,part.package.value("pins").toInt(),part.package.value("populated").toBool(),
                                      part.package.value("moduleChips").toInt());
        return r;
    }
    QRectF visiblePart(int index) const { return visibleBox(board.components.at(index)); }

    // Reserve the seated module envelope even with empty slots, so changing
    // the memory selector never shifts the card under the pointer.
    QRectF memoryEnvelope;
    bool valid() const { return !board.components.isEmpty(); }
    QRectF body() const { return board.outline.boundingRect(); }
    QRectF bounds() const { return body().adjusted(-6,-5,6,edge.value("depth").toDouble()+4).united(memoryEnvelope); }
};

class Library {
    struct Data {
        QJsonObject edges, switches;
        QHash<QString,QJsonObject> models;
    };
    std::shared_ptr<const Data> data;

    // Variants share a PCB but can change the population at any designator.
    static QJsonObject definition(const QJsonObject &family, const QString &name, int depth=0)
    {
        if (depth>=8) return {};
        const auto row=family.value(name).toObject();
        const auto base=row.value("base").toString();
        if (base.isEmpty()) return row;
        auto def=definition(family,base,depth+1);
        if (def.isEmpty()) return {};
        def.remove("ids");
        for (auto it=row.constBegin();it!=row.constEnd();++it) {
            if (it.key()!="base" && it.key()!="extra" && it.key()!="replace")
                def.insert(it.key(),it.value());
        }
        auto changes=row.value("replace").toObject();
        QJsonArray parts;
        for (const auto &part : def.value("parts").toArray()) {
            const auto ref=part.toArray().at(0).toString();
            const auto replacement=changes.take(ref);
            if (!replacement.isNull())
                parts.append(replacement.isUndefined() ? part : replacement);
        }
        if (!changes.isEmpty()) return {};
        for (const auto &part : row.value("extra").toArray())
            parts.append(part);
        def.insert("parts",parts);
        return def;
    }

public:
    Library()
    {
        // GUI thread only. Release the catalogue with the last open view.
        static std::weak_ptr<const Data> mounted;
        data=mounted.lock();
        if (data) return;
        auto db=std::make_shared<Data>();
        for (const auto *name : {"card_models", "sound_cards", "video_cards", "io_cards"}) {
            QFile file(QStringLiteral(":/expansion/%1.json").arg(QLatin1String(name)));
            if (!file.open(QIODevice::ReadOnly)) continue;
            const auto root=QJsonDocument::fromJson(file.readAll()).object();
            if (root.contains("edges")) db->edges=root.value("edges").toObject();
            const auto family=root.value("models").toObject();
            for (auto it=family.constBegin();it!=family.constEnd();++it) {
                const auto ids=it.value().toObject().value("ids").toArray();
                if (ids.isEmpty()) continue;
                const auto def=definition(family,it.key());
                for (const auto &id : ids)
                    db->models.insert(id.toString(),def);
            }
        }
        db->switches=Switches::catalogue();
        data=db;
        if (!db->models.isEmpty()) mounted=data;
    }

    bool contains(const QString &id) const { return data->models.contains(id); }
    QList<QString> ids() const { return data->models.keys(); }

    Model resolve(const QString &id) const
    {
        const auto def=data->models.value(id);
        if (def.isEmpty()) return {};
        Model m;
        const auto size=def.value("size").toArray();
        const QRectF pcb(0,0,size.at(0).toDouble(),size.at(1).toDouble());
        const bool right=def.value("right").toBool();
        m.board.outline=QPolygonF(pcb);
        m.board.pcbColour=def.value("pcb").toString();
        m.board.rear=right ? "right" : "left";
        m.board.metric=true;
        m.tab=def.value("tab").toDouble();
        m.bracket=def.value("bracket").toBool(true);
        m.silk=def.value("silk").toArray();
        m.missingFingers=def.value("missingFingers").toArray();
        m.memory=def.value("memory").toObject();
        m.details=def.value("details").toArray();
        m.copper=QColor(def.value("copper").toString());
        m.sockets=def.value("sockets").toArray();
        m.edgeId=def.value("edge").toString();
        m.edge=data->edges.value(m.edgeId).toObject();
        const auto centres=m.edge.value("centres").toArray();
        const auto pad=m.edge.value("pad").toArray();
        const double depth=m.edge.value("depth").toDouble();
        const auto offset=def.value("offset").toDouble();
        const auto neck=m.edge.value("neck").toArray();
        const auto bevel=m.edge.value("bevel").toDouble();
        m.skipped=def.value("skipBanks").toArray();
        if (pcb.isEmpty() || depth<=0 || pad.size()!=3) return {};

        // The pad array records width, height and inset from the PCB. PCI
        // uses the actual front-copper centres, including the missing key.
        int bankIndex=0;
        for (const auto &bank : m.edge.value("banks").toArray()) {
            if (m.skipped.contains(bankIndex++)) continue;
            const auto b=bank.toArray();
            const auto x=offset+b.at(0).toDouble(), w=b.at(1).toDouble();
            const int count=b.at(2).toInt();
            if (x<0 || w<=0 || x+w>pcb.width() || count<=0 || count>128) return {};
            const QRectF tongue(right ? pcb.width()-x-w : x,pcb.height(),w,depth);
            Component part{Part::Header,"edge",m.edge.value("label").toString(),QPolygonF(tongue)};
            part.package.insert("pins",count*2);
            m.board.components.append(part);
            for (int i=0;i<count;++i) {
                const double centre=centres.isEmpty() ? x+b.at(4).toDouble()+i*b.at(3).toDouble()
                                                      : offset+centres.at(m.fingers.size()).toDouble();
                const double y=pcb.height()+pad.at(2).toDouble();
                const double cx=right ? pcb.width()-centre : centre;
                const auto width=b.at(5).toDouble(pad.at(0).toDouble());
                const auto height=pad.at(1).toDouble();
                if (neck.isEmpty()) {
                    m.fingers.append(QRectF(cx-width/2,y,width,height));
                    continue;
                }
                // AGP B21 and B26 straddle the key on opposite tiers.
                // Each narrow section continues through the other tier.
                const bool low=m.fingers.size()%2;
                const auto stem=neck.at(0).toDouble();
                const auto end=pcb.height()+depth-bevel;
                const auto split=low ? end-neck.at(1).toDouble() : y+height;
                m.fingers.append(QRectF(cx-width/2,low ? split : y,width,low ? end-split : height));
                m.necks.append(QRectF(cx-stem/2,low ? y : split,stem,low ? split-y : end-split));
            }
        }
        // Repeat a row of identical packages without distorting any of them.
        for (const auto &entry : def.value("parts").toArray()) {
            const auto a=entry.toArray();
            const auto form=a.at(2).toString();
            if (form=="seven_segment") m.diagnostic=true;
            const bool port=form=="vga" || form=="vga_in" || form=="game" || form=="jack" || form=="knob" ||
                            form=="rj45" || form=="bnc" || form=="aui" || form=="scsi" || form=="dvi" || form=="rca" || form=="minidin";
            const bool chip=form=="dip" || form=="pqfp" || form=="soj" || form=="soic" ||
                            form=="sop" || form=="tsop" || form=="plcc" || form=="bga" || form=="tqfp" || form=="qfp";
            const int count=a.at(8).toInt(1);
            if (count<1 || count>64) return {};
            for (int i=0;i<count;++i) {
                const QRectF box(a.at(4).toDouble()+i*a.at(9).toDouble(),
                                 a.at(5).toDouble()+i*a.at(10).toDouble(),a.at(6).toDouble(),a.at(7).toDouble());
                if (box.isEmpty() || !pcb.adjusted(-.001,-.001,.001,.001).contains(box)) return {};
                Component part{chip ? Part::Chip : port ? Part::Port : Part::Header,
                               chip ? QStringLiteral("ic_chip") : form,a.at(1).toString(),QPolygonF(box)};
                if (form=="simm") {
                    const int chips=def.value("moduleChips").toInt();
                    part.package.insert("moduleChips",chips);
                    m.memoryEnvelope |= angledMemoryBounds(box,a.at(3).toInt(),true,chips).adjusted(-2,-2,2,2);
                }
                part.package.insert("form",form);
                part.package.insert("matte",true);
                part.package.insert("pins",a.at(3));
                part.model=a.at(0).toString();
                if (count>1) part.model+=QString::number(i+1);
                const auto finish=def.value("finishes").toObject().value(part.model);
                if (finish.isString()) part.package.insert("finish",finish);
                if (def.value("flipped").toArray().contains(part.model)) part.rotation=180;
                const auto selector=def.value("selectors").toObject().value(part.model);
                if (selector.isObject()) {
                    part.package.insert("selector",selector);
                    part.package.insert("marking",selector.toObject().value("markings").toArray().at(0));
                }
                m.board.components.append(part);
            }
        }
        Switches::attach(m.board,id,data->switches);
        const auto &parts=m.board.components;
        for (int i=0;i<parts.size();++i)
            if (parts.at(i).kind!="edge") m.profileOrder.append(i);
        std::stable_sort(m.profileOrder.begin(),m.profileOrder.end(),[&](int a,int b) {
            return parts.at(a).footprint.boundingRect().bottom()>parts.at(b).footprint.boundingRect().bottom();
        });
        return m.fingers.isEmpty() || def.value("parts").toArray().isEmpty() ? Model{} : m;
    }
};

inline QRectF placement(const Model &m, const QRectF &area)
{
    const auto bounds=m.bounds();
    auto size=bounds.size();
    size.scale(area.size(),Qt::KeepAspectRatio);
    const auto scale=size.width()/bounds.width();
    return {area.center()-QPointF(size.width()/2,size.height()/2)-bounds.topLeft()*scale,m.body().size()*scale};
}

// Dimensions in mm. Never stretch the pin pitch to fill a housing.
struct Header {
    int rows, columns;
    double pitch, post, wall;

    static Header profile(const QString &kind,int pins)
    {
        if (kind=="mezzanine" || kind=="hd68")
            return {2,pins/2,1.27,.4,kind=="hd68" ? .85 : .55};
        const int rows=pins<=4 || pins%2 ? 1 : 2;
        if (kind=="header2") return {rows,pins/rows,2.,.5,0};
        if (kind=="header" || kind=="jumper" || kind=="idc")
            return {rows,pins/rows,2.54,.64,kind=="idc" ? 1.2 : 0};
        return {};
    }

    QPointF centre(int col,int row) const
    {
        return {(col-(columns-1)*.5)*pitch,(row-(rows-1)*.5)*pitch};
    }

    void draw(QPainter &p,const QRectF &box,double scale) const
    {
        p.save();
        p.translate(box.center());
        if (box.height()>box.width()) p.rotate(90);
        p.scale(scale,scale);
        const double l=std::max(box.width(),box.height())/scale;
        const double w=std::min(box.width(),box.height())/scale;
        const QRectF frame(-l/2,-w/2,l,w);
        p.setBrush(QColor("#1a1b1b"));
        p.drawRoundedRect(frame,.28,.28);
        if (wall>0) {
            p.fillRect(frame.adjusted(.12,.12,-.12,-.12),QColor("#494b49"));
            p.fillRect(frame.adjusted(wall,wall,-wall,-wall),QColor("#0c0e0e"));
            if (wall>1)
                p.fillRect(QRectF(-2.05,-w/2,4.1,wall+.1),QColor("#101311"));
        } else if (scale>=1.5) {
            for (int i=0;i<columns;++i) {
                const double x=centre(i,0).x();
                p.fillRect(QRectF(x-.44*pitch,-w/2,.88*pitch,.24),QColor("#535551"));
                p.fillRect(QRectF(x-.44*pitch,w/2-.24,.88*pitch,.24),QColor("#0d1010"));
            }
        }
        for (int i=0;i<columns;++i) {
            for (int j=0;j<rows;++j) {
                const auto c=centre(i,j);
                const QRectF tip(c.x()-post*.5,c.y()-post*.5,post,post);
                if (scale*post>=1.2) {
                    p.fillRect(tip.adjusted(-.14,-.14,.14,.14),QColor("#080b0c"));
                    p.fillRect(tip.translated(.1,.18),QColor("#9a7939"));
                }
                p.fillRect(tip,QColor("#ffdd8e"));
            }
        }
        p.restore();
    }
};

// A flat-mounted tabbed package. The lead shoulders narrow before the
// plated holes. Keep the whole assembly inside its assigned footprint.
inline void drawPower(QPainter &p,const QRectF &box,double scale,int pins,bool reverse,bool surface)
{
    p.save();
    p.translate(box.center());
    if (box.height()>box.width()) p.rotate(surface ? -90 : 90);
    if (reverse) p.rotate(180);
    p.scale(scale,scale);
    const double l=std::max(box.width(),box.height())/scale;
    const double w=std::min({10.16,box.width()/scale,box.height()/scale});
    const double tab=surface ? 1.65 : std::min(l*.30,5.6);
    const double shoulder=(surface ? 10.3 : std::min(l*.75,14.7))-l*.5;
    const double pitch=pins==5 ? 1.70 : 2.54;
    QLinearGradient metal(0,-w/2,0,w/2);
    metal.setColorAt(0,QColor("#767979"));
    metal.setColorAt(.32,QColor("#e2e0d1"));
    metal.setColorAt(1,QColor("#928f82"));
    p.fillRect(QRectF(-l/2,-w/2,tab+.4,w),metal);
    if (!surface) {
        const QPointF screw((tab-l)/2,0);
        const double radius=std::min(tab*.39,1.91);
        p.setBrush(QColor("#515049"));
        p.drawEllipse(screw,radius,radius);
        p.setBrush(metal);
        p.drawEllipse(screw,radius*.79,radius*.79);
        p.fillRect(QRectF(screw.x()-radius*.74,-.21,1.48*radius,.42),QColor("#4a4b46"));
    }
    const QRectF body(-l/2+tab,-w/2,shoulder+l/2-tab,w);
    p.setBrush(QColor("#232428"));
    p.drawRoundedRect(body,.35,.35);
    p.fillRect(body.adjusted(.22,.08,-.22,.39-w),QColor("#51504f"));
    const double end=l/2-.76;
    for (int i=0;i<pins;++i) {
        const double y=(i-(pins-1)*.5)*pitch;
        if (surface) {
            p.fillRect(QRectF(end-1.7,y-.6,2.44,1.2),metal);
        } else {
            p.setBrush(QColor("#9e8859"));
            p.drawEllipse(QPointF(end,y),.74,.74);
            p.setBrush(QColor("#dfdbcb"));
            p.drawEllipse(QPointF(end,y),.52,.52);
        }
        QLinearGradient lead(shoulder,y-.4,shoulder,y+.4);
        lead.setColorAt(0,QColor("#767776"));
        lead.setColorAt(.38,QColor("#f1f0e2"));
        lead.setColorAt(1,QColor("#797c7e"));
        p.fillRect(QRectF(shoulder,y-.32,end-shoulder,.64),lead);
        p.fillRect(QRectF(shoulder,y-.55,(end-shoulder)*.47,1.1),lead);
    }
    p.restore();
}

// Bit order a..g, with lower-case b and d to distinguish them from 8 and 0.
inline int segments(int digit)
{
    static constexpr int masks[]={0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,
                                  0x7f,0x6f,0x77,0x7c,0x39,0x5e,0x79,0x71};
    return digit>=0 && digit<16 ? masks[digit] : 0;
}

inline void postDisplay(QPainter &p,const QRectF &r,int code)
{
    p.save();
    p.setPen(Qt::NoPen);
    p.translate(r.topLeft());
    p.scale(r.width()/26,r.height()/20);
    p.setBrush(QColor("#19191b"));
    p.drawRoundedRect(QRectF(0,0,26,20),.55,.55);
    p.fillRect(QRectF(.38,.32,25.24,18.9),QColor("#42383b"));
    p.fillRect(QRectF(.4,.25,25.2,.25),QColor("#807a75"));
    for (int digit=0;digit<2;++digit) {
        const int mask=segments(code<0 ? -1 : (code>>(digit ? 0 : 4))&15);
        p.save();
        p.translate(4.3+12.4*digit,2.9);
        p.shear(-.095,0);
        auto bar=[&](int bit,double x,double y,bool vertical) {
            p.save();
            p.translate(x,y);
            if (vertical) p.rotate(90);
            const bool lit=mask&(1<<bit);
            QPolygonF shape;
            shape << QPointF(.12,0) << QPointF(.84,-.68) << QPointF(6.16,-.68)
                  << QPointF(6.88,0) << QPointF(6.16,.68) << QPointF(.84,.68);
            p.setBrush(lit ? QColor("#ff452d") : QColor("#664849"));
            if (lit) p.setPen(QPen(QColor(246,30,15,82),.43));
            p.drawPolygon(shape);
            if (lit) p.fillRect(QRectF(.97,-.38,5.06,.43),QColor("#ffb188"));
            p.restore();
        };
        bar(0,0,0,false); bar(1,7,0,true); bar(2,7,7,true);
        bar(3,0,14,false); bar(4,0,7,true); bar(5,0,0,true); bar(6,0,7,false);
        p.setBrush(QColor("#664849"));
        p.drawEllipse(QPointF(8.8,14),.66,.66);
        p.restore();
    }
    p.restore();
}

inline void drawPart(QPainter &p,const BoardArt &art,const Component &part,QRectF r,bool right,double scale,int code=-1)
{
    if (part.type==Part::Chip) {
        if (!part.package.value("populated").toBool(true)) {
            const bool quad=part.package.value("form").toString()=="tqfp";
            const int count=part.package.value("pins").toInt()/(quad ? 4 : 2);
            p.save();
            p.translate(r.center());
            for (int i=0;i<(quad ? 4 : 2);++i) {
                const auto w=i%2 ? r.height() : r.width(), h=i%2 ? r.width() : r.height();
                const auto pitch=(w-2.5*scale)/count;
                for (int j=0;j<count;++j)
                    p.fillRect(QRectF((j+.2-count*.5)*pitch,-h*.5,.6*pitch,1.35*scale),QColor("#bbb9a7"));
                p.rotate(quad ? 90 : 180);
            }
            p.restore();
            return;
        }
        art.drawLogic(p,part,r);
        const auto marking=part.package.value("marking").toString();
        if (!marking.isEmpty() && scale>=2) {
            p.save();
            p.translate(r.center());
            p.rotate(-90);
            auto font=p.font();
            font.setPixelSize(qRound(scale*2.7));
            p.setFont(font);
            p.setPen(QColor("#c1c1b6"));
            p.drawText(QRectF(-r.height()/2,-r.width()/2,r.height(),r.width()),Qt::AlignCenter,marking);
            p.restore();
        }
        return;
    }
    const auto &kind=part.kind;
    const auto h=r.height(), w=r.width();
    QLinearGradient metal(r.topLeft(),r.bottomLeft());
    metal.setColorAt(0,QColor("#858b88"));
    metal.setColorAt(.16,QColor("#e4e6d9"));
    metal.setColorAt(.65,QColor("#abb2ad"));
    metal.setColorAt(1,QColor("#656967"));
    p.setPen(Qt::NoPen);
    const int pinCount=part.package.value("pins").toInt();
    const auto header=Header::profile(kind,pinCount);
    if (Switches::mapped(part)) {
        Switches::draw(p,part,r);
    } else if (kind=="seven_segment") {
        postDisplay(p,r,code);
    } else if (kind=="lamp_green" || kind=="lamp_red" || kind=="supply" || kind=="disc") {
        const QColor lens=kind=="disc" ? QColor("#94462f") : kind=="lamp_green" ? QColor("#21783f") :
                          kind=="supply" && code>=0 ? QColor("#ff3720") : QColor("#901720");
        QRadialGradient glass(r.center()-QPointF(w*.17,h*.21),std::max(w,h)*.70);
        glass.setColorAt(0,lens.lighter(155));
        glass.setColorAt(.55,lens);
        glass.setColorAt(1,lens.darker(220));
        p.setBrush(glass);
        p.drawEllipse(r);
        if (kind!="disc") {
            p.setBrush(QColor(255,255,255,156));
            p.drawEllipse(r.topLeft()+QPointF(.33*w,.25*h),w*.09,h*.07);
        }
    } else if (kind=="switch_bank") {
        p.fillRect(r,QColor("#9a2820"));
        for (int i=0;i<4;i++) {
            const QRectF slot(r.x()+(.05+i*.24)*w,r.y()+h*.18,w*.17,h*.62);
            p.fillRect(slot,QColor("#62433c"));
            p.fillRect(slot.adjusted(0,h*.23,0,0),QColor("#e4dcca"));
        }
    } else if (kind=="sip" && pinCount>0) {
        p.save();
        p.translate(r.center());
        if (h>w) p.rotate(90);
        const double l=std::max(w,h),d=std::min(w,h);
        for (int i=0;i<pinCount;++i)
            p.fillRect(QRectF((i-(pinCount-1)*.5)*2.54*scale-.27*scale,d*.15,.54*scale,d*.35),QColor("#cec9b4"));
        p.setBrush(QColor("#bd8534"));
        p.drawRoundedRect(QRectF(-l/2,-d*.5,l,d*.8),scale*.48,scale*.48);
        p.fillRect(QRectF(-l*.47,-d*.38,l*.94,d*.17),QColor("#dfac54"));
        p.restore();
    } else if (kind=="probe") {
        p.setBrush(QColor("#191c1e"));
        p.drawRoundedRect(r,.09*h,.09*h);
        p.fillRect(r.adjusted(0,h*.1,0,-h*.78),QColor("#373736"));
    } else if (header.rows) {
        header.draw(p,r,scale);
    } else if (kind=="mount" || kind=="via") {
        p.setBrush(QColor(kind=="via" ? "#988c5d" : "#6e925f"));
        p.drawEllipse(r);
        p.setBrush(QColor(kind=="via" ? "#102e22" : "#c2c2b9"));
        p.drawEllipse(r.adjusted(w*.19,h*.19,-w*.19,-h*.19));
    } else if (kind=="tantalum" || kind=="smd" || kind=="resistor" || kind=="ceramic") {
        const double a=w>h ? w*.16 : 0, b=w>h ? 0 : h*.16;
        p.fillRect(r,metal);
        const auto pack=r.adjusted(a,b,-a,-b);
        const QColor shell=kind=="tantalum" ? QColor("#e6bc47") : kind=="resistor" ? QColor("#282723") : QColor("#908677");
        p.fillRect(pack,shell);
        p.fillRect(pack.adjusted(0,0,0,-.8*pack.height()),shell.lighter(124));
    } else if (kind=="cap") {
        p.setBrush(QColor("#141f28"));
        p.drawEllipse(r);
        p.setBrush(metal);
        p.drawEllipse(r.adjusted(w*.13,h*.13,-w*.13,-h*.13));
        p.fillRect(r.adjusted(w*.24,h*.47,-w*.24,-h*.47),QColor("#767c7a"));
    } else if (kind=="crystal") {
        p.setBrush(metal);
        p.drawRoundedRect(r,std::min(w,h)*.43,std::min(w,h)*.43);
        p.setBrush(QColor("#959992"));
        const double inset=std::min(w,h)*.12;
        p.drawRoundedRect(r.adjusted(inset,inset,-inset,-inset),inset*3,inset*3);
    } else if (kind=="simm") {
        drawAngledMemory(p,r,scale,pinCount,part.package.value("populated").toBool(),
                         part.package.value("moduleChips").toInt());
    } else if (kind=="ram_socket" || kind=="soj_socket" || kind=="rom_socket") {
        p.save();
        p.translate(r.center());
        if (h>w) p.rotate(90);
        const double l=std::max(w,h), d=std::min(w,h);
        const QRectF slot(-l/2,-d/2,l,d);
        const int pins=part.package.value("pins").toInt();
        const bool filled=part.package.value("populated").toBool();
        const auto n=std::max(1,pins/2);
        const double pitch=l*.93/n;
        p.setBrush(QColor("#191c1e"));
        p.drawRoundedRect(slot,d*.06,d*.06);
        p.fillRect(QRectF(-l*.405,-d*.24,l*.81,d*.48),QColor("#354b3c"));
        for (int i=0;i<n;++i) {
            for (int side : {-1,1}) {
                const QRectF contact(l*(-.465)+pitch*(i+.175),side*d*.37-d*.065,pitch*.65,d*.13);
                p.fillRect(contact,QColor("#afaaa0"));
                p.fillRect(contact.adjusted(.16*pitch,.035*d,-.16*pitch,-.035*d),QColor("#121515"));
            }
        }
        if (filled)
            drawPackage(p,slot.adjusted(.03*l,.055*d,-.03*l,-.055*d),
                        kind=="soj_socket" ? "soj" : "dip",pins,-1,0,{},0,true);
        p.restore();
    } else if (kind=="socket") {
        p.fillRect(r,QColor("#a69c88"));
        p.fillRect(r.adjusted(w*.06,h*.06,-w*.06,-h*.06),QColor("#292826"));
        p.fillRect(r.adjusted(w*.16,h*.16,-w*.16,-h*.16),QColor("#857c6c"));
        p.save();
        p.translate(r.center());
        const int n=part.package.value("pins").toInt()/4;
        for (int side=0;side<4;++side) {
            for (int i=0;i<n;++i)
                p.fillRect(QRectF(w*(.72*(i+.22)/n-.36),-h*.43,w*.40/n,h*.09),QColor("#d2c8a9"));
            p.rotate(90);
        }
        p.restore();
    } else if (kind=="power" || kind=="d2pak") {
        drawPower(p,r,scale,pinCount,part.rotation==180,kind=="d2pak");
    } else if (kind=="transformer" || kind=="led") {
        p.setBrush(QColor(kind=="led" ? "#8f2224" : "#1d2022"));
        p.drawRoundedRect(r,w*.06,h*.06);
        p.fillRect(r.adjusted(.05*w,.035*h,-.05*w,-.92*h),QColor("#64635c"));
    } else if (kind=="sink") {
        p.fillRect(r,QColor("#25292b"));
        for (int i=0;i<18;i++) {
            const auto fin=QRectF(r.x()+w*(i+.22)/18,r.y(),w*.023,h);
            p.fillRect(fin,QColor("#53585a"));
            p.fillRect(fin.adjusted(0,0,-fin.width()*.6,0),QColor("#90918b"));
        }
    } else if (part.type==Part::Port) {
        const bool audio=kind=="jack" || kind=="knob";
        const QColor shell=kind=="vga" ? QColor("#325e9d") : kind=="game" ? QColor("#b99751") : QColor("#282d32");
        p.save();
        p.translate(right ? r.right() : r.left(),r.top());
        if (right) p.scale(-1,1);
        p.fillRect(QRectF(0,0,w,h),shell.darker(130));
        p.fillRect(QRectF(0,h*.035,w*.97,h*.93),shell);
        metal.setStart(0,0);
        metal.setFinalStop(0,h);
        if (kind!="rj45")
            p.fillRect(QRectF(-w*.32,h*.185,w*.33,h*.63),metal);
        if (kind=="minidin") {
            p.fillRect(QRectF(.02*w,.02*h,.95*w,.96*h),metal);
            p.fillRect(QRectF(-.12*w,.08*h,.18*w,.84*h),QColor("#272a29"));
            for (double y : {.12,.68})
                p.fillRect(QRectF(.65*w,y*h,.16*w,.20*h),QColor("#555b57"));
            for (int i=0;i<pinCount;++i)
                p.fillRect(QRectF(.91*w,(.26+i*.14)*h,w*.09,h*.06),QColor("#cebe96"));
        } else if (kind=="rj45") {
            p.fillRect(QRectF(-w*.1,0,w*1.1,h),QColor("#191e22"));
            p.fillRect(QRectF(.04*w,.07*h,.83*w,.86*h),metal);
            p.fillRect(QRectF(.05*w,.12*h,.08*w,.76*h),QColor("#747b7c"));
            for (int i=0;i<8;++i)
                p.fillRect(QRectF(.87*w,(.22+i*.073)*h,w*.13,h*.027),QColor("#cdab67"));
            for (double y : {.07,.8})
                p.fillRect(QRectF(-w*.09,y*h,.085*w,.11*h),QColor("#899765"));
        } else if (kind=="bnc" || kind=="rca") {
            p.fillRect(QRectF(-.35*w,.17*h,.48*w,.66*h),metal);
            p.fillRect(QRectF(-.16*w,.05*h,.14*w,.9*h),metal);
            p.fillRect(QRectF(.18*w,.1*h,.67*w,.8*h),QColor("#e3daca"));
        } else if (kind=="knob") {
            p.fillRect(QRectF(-w*.19,.12*h,w*.4,h*.76),QColor("#1a1b1b"));
            for (int i=0;i<8;i++)
                p.fillRect(QRectF(-w*.19,(.17+i*.09)*h,w*.4,.035*h),QColor("#535554"));
            p.fillRect(QRectF(.21*w,.04*h,.31*w,.92*h),metal);
        } else if (audio) {
            p.fillRect(QRectF(-w*.3,h*.24,w*.33,h*.52),shell.darker(135));
        } else {
            p.fillRect(QRectF(.02*w,.22*h,.98*w,.56*h),shell.lighter(125));
            for (double y : {.095,.905}) {
                p.fillRect(QRectF(-w*.31,h*(y-.055),w*.46,h*.11),metal);
                const double rad=std::min(w*.15,h*.077);
                const QPointF centre(w*.76,h*y);
                p.setBrush(metal);
                p.drawEllipse(centre,rad,rad);
                p.setBrush(QColor("#46474a"));
                p.drawEllipse(centre,rad*.66,rad*.66);
                p.fillRect(QRectF(centre.x()-rad*.5,centre.y()-rad*.1,rad,rad*.2),QColor("#cdd0c6"));
            }
            // The rear solder tails of the right-angle connector.
            const int columns=kind=="vga" || kind=="vga_in" ? 5 : std::max(1,(pinCount+1)/2);
            const double step=std::min(2.77*scale,h*.64/columns);
            for (int i=0;i<columns;++i) {
                const double cy=h*.5+(i-(columns-1)*.5)*step;
                p.fillRect(QRectF(w*.88,cy-step*.17,w*.12,step*.34),QColor("#b9b9ae"));
            }
        }
        p.restore();
    }
}

inline void drawFace(QPainter &p,const BoardArt &art,const Model &m,const QRectF &area,int focus=-1)
{
    if (!m.valid() || area.isEmpty()) return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const auto body=placement(m,area);
    const double scale=body.width()/m.body().width();
    const bool right=m.board.rear=="right";
    const auto map=[&](const QRectF &r) { return QRectF(body.topLeft()+r.topLeft()*scale,r.size()*scale); };
    const QColor green(m.board.pcbColour);
    p.setPen(Qt::NoPen);
    p.fillRect(body.translated(.45*scale,.55*scale),QColor(0,0,0,40));
    if (m.copper.isValid()) {
        QLinearGradient mask(body.topLeft(),body.topRight());
        mask.setColorAt(0,m.copper.darker(120));
        mask.setColorAt(.55,m.copper);
        mask.setColorAt(1,green);
        p.fillRect(body,mask);
        p.fillRect(body.adjusted(0,body.height()*.966,0,0),green);
    } else p.fillRect(body,green);
    if (m.tab>0) p.fillRect(map({0,m.body().height(),m.tab,m.edge.value("depth").toDouble()}),green);
    p.setPen(QPen(green.lighter(122),.28*scale));
    p.drawRect(body.adjusted(scale,scale,-scale,-scale));
    p.setPen(Qt::NoPen);
    if (m.bracket) {
        const double x=right ? body.right() : body.left();
        p.fillRect(QRectF(x-scale,body.top()-3*scale,2*scale,body.height()+10*scale),QColor("#717979"));
        p.fillRect(QRectF(x-scale,body.top()-3*scale,scale,body.height()+10*scale),QColor("#d4d7ce"));
        p.fillRect(QRectF(x-(right ? 4 : 1)*scale,body.top()-3*scale,5*scale,scale),QColor("#aeb6b3"));
    }
    const QColor silk("#dadac1");
    for (const auto &detail : m.details) {
        const auto a=detail.toArray();
        Component item{Part::Header,a.at(0).toString(),{},{}};
        for (int i=0;i<std::min(128,a.at(5).toInt(1));++i) {
            auto r=map({a.at(1).toDouble()+i*a.at(6).toDouble(),a.at(2).toDouble()+i*a.at(7).toDouble(),
                        a.at(3).toDouble(),a.at(4).toDouble()});
            if (scale>2 && (item.kind=="resistor" || item.kind=="ceramic" || item.kind=="tantalum")) {
                p.setBrush(Qt::NoBrush);
                p.setPen(QPen(silk,scale*.16));
                p.drawRect(r.adjusted(-.33*scale,-.25*scale,.33*scale,.25*scale));
            }
            drawPart(p,art,item,r,right,scale);
        }
    }
    for (const auto &part : m.board.components) {
        const auto r=map(part.footprint.boundingRect());
        if (part.kind=="edge") {
            p.fillRect(r,green);
            const double bevel=m.edge.value("bevel").toDouble()*scale;
            if (bevel>0)
                p.fillRect(QRectF(r.left(),r.bottom()-bevel,r.width(),bevel),QColor("#a69b64"));
            continue;
        }
        if (m.sockets.contains(part.model)) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(silk,.2*scale));
            const auto border=r.adjusted(-1.25*scale,-3.3*scale,1.25*scale,3.3*scale);
            p.drawRect(border);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#0c1a14"));
            for (auto y : {border.top()+1.3*scale,border.bottom()-1.3*scale})
                p.drawEllipse(QPointF(border.right()-1.3*scale,y),.8*scale,.8*scale);
        }
        drawPart(p,art,part,r,right,scale,m.postCode);
    }

    // Only print reference designators where there is exposed solder mask.
    if (scale>=3) {
        auto font=p.font();
        font.setPixelSize(qRound(scale*1.65));
        p.setFont(font);
        p.setPen(silk);
        for (const auto &entry : m.silk) {
            const auto a=entry.toArray();
            const auto box=map({a.at(0).toDouble(),a.at(1).toDouble(),a.at(2).toDouble(),a.at(3).toDouble()});
            auto legend=font;
            legend.setPixelSize(qRound(box.height()*.58));
            while (legend.pixelSize()>1 && QFontMetricsF(legend).horizontalAdvance(a.at(4).toString())>box.width()-1)
                legend.setPixelSize(legend.pixelSize()-1);
            p.setFont(legend);
            p.drawText(box,Qt::AlignCenter,a.at(4).toString());
        }
        p.setFont(font);
        for (const auto &part : m.board.components) {
            if (part.type!=Part::Chip || !m.silk.isEmpty()) continue;
            const auto r=map(part.footprint.boundingRect());
            const auto w=p.fontMetrics().horizontalAdvance(part.model)+scale;
            const auto h=p.fontMetrics().height();
            const auto bottom=r.bottom()+(m.sockets.contains(part.model) ? 3.3*scale : 0);
            for (auto y : {bottom,r.top()-h}) {
                QRectF label(r.center().x()-w*.5,y,w,h);
                if (!body.contains(label)) continue;
                if (std::any_of(m.board.components.cbegin(),m.board.components.cend(),[&](const Component &other) {
                    return &other!=&part && label.intersects(map(Model::visibleBox(other)));
                })) continue;
                p.drawText(label,Qt::AlignCenter,part.model);
                break;
            }
        }
        p.setPen(Qt::NoPen);
    }
    const auto tip=m.edge.value("tip").toArray();
    for (int i=0;i<m.fingers.size();++i) {
        if (std::any_of(m.missingFingers.begin(),m.missingFingers.end(),[&](const QJsonValue &v) {
            const auto range=v.toArray();
            return i+1>=range.at(0).toInt() && i+1<=range.at(1).toInt();
        })) continue;
        const auto r=map(m.fingers.at(i));
        QLinearGradient gold(r.topLeft(),r.bottomLeft());
        gold.setColorAt(0,QColor("#bf8a37"));
        gold.setColorAt(.46,QColor("#f3d288"));
        gold.setColorAt(1,QColor("#ce9e4b"));
        if (m.necks.isEmpty()) {
            p.fillRect(r,gold);
        } else {
            const auto stem=map(m.necks.at(i));
            const auto span=r.united(stem);
            gold.setStart(span.topLeft());
            gold.setFinalStop(span.bottomLeft());
            QPainterPath contact;
            contact.setFillRule(Qt::WindingFill);
            contact.addRect(r);
            contact.addRect(stem);
            p.fillPath(contact,gold);
        }
        if (!tip.isEmpty()) {
            const double w=tip.at(0).toDouble()*scale;
            p.fillRect(QRectF(r.center().x()-w/2,r.bottom(),w,tip.at(1).toDouble()*scale),QColor("#d1a950"));
        }
    }
    if (focus>=0 && focus<m.board.components.size()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#ffdd86"),2));
        p.drawRect(map(m.visiblePart(focus)).adjusted(-1,-1,1,1));
    }
    p.restore();
}
} // namespace CardArt
} // namespace Expansion
