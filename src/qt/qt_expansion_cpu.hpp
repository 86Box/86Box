/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainter>
#include <QLinearGradient>
#include <QFontMetricsF>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainterPath>

// Local drawing coordinates are millimetres. Envelope dimensions are
// nominal. The installed package is separate from the connector body.
namespace ProcessorArt {
enum Style { Dip, Plcc, Flat, Pga, Zif, Cartridge, Clcc };
struct Edge {
    QVector<int> banks;
    double substrate=0, pitch=0, gap=0, notch=0, pad=0;

    // The slot and the card share one pin-1 datum. The gap is measured
    // between the centres of consecutive pads on either side of the key.
    template<class Bank, class Key>
    void visit(double length, Bank bank, Key key) const
    {
        double span=(banks.size()-1)*gap;
        for (int n : banks) span+=(n-1)*pitch;
        double x=(length-span)*.5;
        for (int i=0;i<banks.size();++i) {
            if (i) {
                key(x+gap*.5);
                x+=gap;
            }
            bank(x,banks[i]);
            x+=(banks[i]-1)*pitch;
        }
    }
};
struct Sink {
    double width=0,depth=0,height=0;
    bool fan=false;
};
struct Model {
    QString key;
    Style style;
    double w,h,body;
    int pins;
    Edge edge;
    Sink cooler;
    QPainterPath blade;
    QJsonObject artwork;
    bool wide486() const { return pins==237 || pins==238; }

    QJsonObject surface(const QString &id,const QString &variant) const
    {
        const auto finishes=artwork.value("surfaces").toObject();
        auto recipe=finishes.value(variant);
        if (!recipe.isObject()) recipe=finishes.value(id);
        return recipe.toObject();
    }
};

inline QString familyKey(unsigned pkg, const QString &id)
{
    if (pkg & (CPU_PKG_8088 | CPU_PKG_8088_EUROPC | CPU_PKG_8088_VTECH | CPU_PKG_80C88 |
               CPU_PKG_8086 | CPU_PKG_8086_MAZOVIA | CPU_PKG_8086_VTECH)) return "dip40";
    if (pkg & (CPU_PKG_186 | CPU_PKG_188 | CPU_PKG_286)) return "plcc68";
    if (pkg & (CPU_PKG_386DX | CPU_PKG_386DX_DESKPRO386 | CPU_PKG_486DLC | CPU_PKG_486BL)) return "pga132";
    if (pkg & (CPU_PKG_386SX | CPU_PKG_386SLC_IBM | CPU_PKG_486SLC | CPU_PKG_486SLC_IBM)) return "soldered";
    if (pkg & CPU_PKG_386EX) return "qfp132";
    if (pkg & CPU_PKG_M6117) return "qfp144";
    if (pkg & CPU_PKG_STPC) return "bga";
    if (pkg & CPU_PKG_SOCKET1) return "socket1";
    if (pkg & (CPU_PKG_SOCKET3 | CPU_PKG_SOCKET3_PC330)) return "socket3";
    if (pkg & CPU_PKG_SOCKET4) return "socket4";
    if (pkg & CPU_PKG_GXM || id=="mediagxm") return "gxm";
    if (pkg & CPU_PKG_SOCKET5_7) return id.startsWith("k6_") ? "super_socket7" : "socket7";
    if (pkg & CPU_PKG_SOCKET8) return "socket8";
    if (pkg & CPU_PKG_SLOT1) return "slot1";
    if (pkg & CPU_PKG_SLOT2) return "slot2";
    if (pkg & CPU_PKG_SOCKET370) return "socket370";
    return "soldered";
}

// Owned by the preview. Neither VM execution nor Classic settings load this.
class Catalog {
    QHash<QString,Model> models;
    const Model fallback{"soldered",Flat,22.86,22.86,19.05,100,{},{},{},{}};

public:
    Catalog()
    {
        QFile file(":/expansion/cpu.json");
        if (!file.open(QIODevice::ReadOnly) || file.size()>65536) return;
        const auto root=QJsonDocument::fromJson(file.readAll()).object();
        const auto packages=root.value("packages").toObject();
        const QStringList styles{"dip","plcc","flat","pga","zif","cartridge","clcc"};
        for (auto it=packages.begin();it!=packages.end();++it) {
            const auto v=it.value().toArray();
            if (v.size()!=5) continue;
            const int style=styles.indexOf(v[0].toString());
            if (style<0) continue;
            Model m{it.key(),Style(style),v[1].toDouble(),v[2].toDouble(),v[3].toDouble(),v[4].toInt(),{},{},{},{}};
            if (m.w<5 || m.w>250 || m.h<5 || m.h>250 || m.body<=0 || m.body>m.w || m.pins<0 || m.pins>1024)
                continue;
            m.artwork=root.value(it.key()).toObject();
            if (m.style!=Cartridge && m.pins!=387)
                m.artwork.insert("surfaces",root.value("surfaces"));
            if (m.style==Cartridge) {
                const auto c=root.value("cartridges").toObject().value(it.key()).toObject();
                auto &e=m.edge;
                e.substrate=c.value("substrate").toDouble();
                e.pitch=c.value("pitch").toDouble();
                e.notch=c.value("notch").toDouble();
                e.gap=c.value("gap").toDouble();
                e.pad=c.value("pad").toDouble();
                int total=0;
                for (auto bank : c.value("banks").toArray()) {
                    int n=bank.toInt();
                    if (n<1 || n>512) continue;
                    e.banks.append(n);
                    total+=n;
                }
                const auto s=c.value("sink").toArray();
                if (total*2!=m.pins || !total || e.pitch<=0 || e.pad<=0 || e.substrate<=0 ||
                    e.substrate>m.h || s.size()!=3 || s[0].toDouble()<10 || s[1].toDouble()<16 || s[2].toDouble()<10 ||
                    s[0].toDouble()>250 || s[1].toDouble()>250 || s[2].toDouble()>250)
                    continue;
                m.cooler={s[0].toDouble(),s[1].toDouble(),s[2].toDouble(),c.value("fan").toBool()};
                for (auto cmd : root.value("fanBlade").toArray()) {
                    const auto a=cmd.toArray();
                    auto pt=[&](int i) {return QPointF(a[i].toDouble(),a[i+1].toDouble());};
                    if (a.size()==2) m.blade.moveTo(pt(0));
                    if (a.size()==4) m.blade.quadTo(pt(0),pt(2));
                    if (a.size()==6) m.blade.cubicTo(pt(0),pt(2),pt(4));
                }
                m.blade.closeSubpath();
            }
            models.insert(m.key,m);
        }
    }

    const Model &resolve(QString kind,unsigned pkg,const QString &id,const QString &finish={}) const
    {
        if (id=="286" || id=="80186" || id=="80188") {
            const QString package=finish.section('_',0,0);
            if (package=="clcc68" || package=="pga68" || package=="plcc68")
                kind=package;
        }
        if (kind.startsWith("cpu_")) kind.remove(0,4);
        kind.remove(' ');
        kind=kind.toLower();
        if (kind=="lcc68") kind="clcc68";
        auto match=models.constFind(kind);
        if (match==models.cend()) match=models.constFind(familyKey(pkg,id));
        return match==models.cend() ? fallback : match.value();
    }
};
}
