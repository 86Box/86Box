/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QHash>
#include "qt_cpu_art.hpp"
#include "qt_cpu_cooling.hpp"

namespace ProcessorArt {
// The first option is the default. Stable keys are independent of translations.
// Keep the clock in the preference so a switch to an unrelated bin does not
// silently apply a lid or package that was never offered for that processor.
struct Finish {
    QString key, caption;
};

inline int bin(QString speed)
{
    return speed.section(' ',0,0).section('/',0,0).toInt();
}

inline QString finishKey(const QString &id,const QString &speed)
{
    const auto clock=speed.section(' ',0,0).section('/',0,0);
    return "package_"+id+"_"+QString::number(clock.toDouble(),'g',9).replace('.','_');
}

inline QVector<Finish> finishes(const QString &id,const QString &speed)
{
    const int mhz=bin(speed);
    auto tr=[](const char *s){return QCoreApplication::translate("SettingsExpansion",s);};
    const Finish ceramic{"ceramic",tr("Plain ceramic")};
    const Finish gold{"gold",tr("Ceramic with gold cap")};
    const Finish ppga{"ppga",tr("Black plastic with metal slug")};
    if (K5::matches(id)) {
        if (K5::defaultGold(id)) return {gold,ceramic};
        return {ceramic,gold};
    }
    if (id=="286")
        return {{"auto",tr("Board default")}, {"clcc68",tr("CLCC-68 with retaining clip")},
                {"clcc68_lid",tr("CLCC-68 with full lid")}, {"pga68",tr("PGA-68 with gold cap")},
                {"pga68_plain",tr("PGA-68, plain ceramic")}, {"plcc68",tr("PLCC-68, plastic")}};
    if (id=="pentium_p5" && (mhz==60 || mhz==66)) return {gold,ceramic};
    if (id=="pentium_p54c") {
        if (mhz==75 || mhz==90 || mhz==100) return {ceramic,gold};
        if (mhz==150 || mhz==166)
            return {ceramic,{"ppga",tr("Plastic with metal slug (sample)")}};
    }
    if (id=="pentium_p55c" && (mhz==166 || mhz==200)) return {ppga,ceramic};
    if (id=="pentiumpro" && mhz==200)
        return {gold,{"black",tr("Black heat spreader")}};
    if (id=="pentium2_klamath" || id=="pentium2_deschutes") {
        QVector<Finish> options{{"secc",tr("S.E.C.C. with fan heatsink")}, {"secc_passive",tr("S.E.C.C. with passive heatsink")}};
        if (id=="pentium2_deschutes" && (mhz==350 || mhz==400 || mhz==450)) {
            options.append({"secc2",tr("S.E.C.C.2 with fan heatsink")});
            options.append({"secc2_passive",tr("S.E.C.C.2 with passive heatsink")});
        }
        return options;
    }
    if (id=="celeron_covington")
        return {{"sepp",tr("S.E.P.P. with fan heatsink")}, {"sepp_passive",tr("S.E.P.P. with passive heatsink")}};
    if (id=="pentium2_xeon")
        return {{"xeon",tr("S.E.C.C. with passive heatsink")}};
    if (id.startsWith("i486dx2") && mhz==66)
        return {ceramic,{"fins",tr("Blue heatsink with parallel fins")},
                {"pins",tr("Blue pin bed with recessed centre")}};
    const Finish dip{"plastic",tr("Moulded plastic DIP")};
    const Finish cerdip{"ceramic",tr("Ceramic DIP with lid")};
    if (id=="8086" || id=="8086_vtech") return {cerdip,dip};
    if (id.startsWith("8088")) return {dip,cerdip};
    return {};
}

class PackagePreview final : public QWidget {
public:
    const Catalog &catalog;
    PackagePreview(const Catalog &art,QWidget *parent) : QWidget(parent),catalog(art) {}
    QString kind,id,vendor,speed,finish;
    unsigned package=0;
    void paintEvent(QPaintEvent *) override
    {
        if (id.isEmpty()) return;
        const auto &m=catalog.resolve(kind,package,id,finish);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF target=rect().adjusted(6,6,-6,-6);
        if (m.style==Cartridge) {
            Cooling::front(p,target,m,finish);
            return;
        }
        if (m.style!=Dip) {
            const double side=std::min(target.width(),target.height());
            target=QRectF((width()-side)/2,(height()-side)/2,side,side);
        }
        draw(p,target,m,id,vendor,false,palette().window().color(),speed,finish);
    }
};
}
