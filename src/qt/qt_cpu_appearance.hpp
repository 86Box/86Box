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
    const Finish automatic{"auto",tr("Board default")};
    const Finish clcc{"clcc68",tr("CLCC-68 with retaining clip")};
    const Finish lid{"clcc68_lid",tr("CLCC-68 with full lid")};
    const Finish pga{"pga68_plain",tr("PGA-68, plain ceramic")};
    const Finish plcc{"plcc68",tr("PLCC-68, plastic")};
    const Finish amdClcc{"clcc68_amd",tr("AMD, CLCC-68")};
    const Finish amdPlcc{"plcc68_amd",tr("AMD, PLCC-68")};
    const Finish green{"green_pins",tr("Green pin-fin heatsink")};
    if (id=="80186")
        return {automatic,clcc,lid,pga,plcc,amdClcc,amdPlcc,{"plcc68_siemens",tr("Siemens SAB 80186-N, PLCC-68")}};
    if (id=="80188")
        return {automatic,clcc,lid,plcc,amdClcc,amdPlcc};
    if (id=="286")
        return {automatic,clcc,lid,{"pga68",tr("PGA-68 with gold cap")},pga,plcc,
                amdClcc,amdPlcc,{"pga68_amd",tr("AMD A80286, PGA-68")},
                {"clcc68_siemens",tr("Siemens SAB 80286-R, CLCC-68")},
                {"plcc68_harris",tr("Harris CS80C286, PLCC-68")},
                {"pga68_harris",tr("Harris CG80C286, PGA-68")}};
    if (id=="ibm486bl2" || id=="ibm486bl3")
        return {automatic,{"bl_bare",tr("Bare QFP-132")}};
    if (id=="am386dx")
        return {{"ceramic",tr("AMD, ceramic PGA-132")},
                {"am386_pcb",tr("AMD, QFP on green PGA carrier")},
                {"am386_amber",tr("AMD, QFP on amber PGA carrier")}};
    if (id.startsWith("cx486dlc"))
        return {ceramic,{"ti_dlc",tr("Texas Instruments TX486DLC")}};
    if (id=="cx486dx2")
        return {ceramic,green,{"ibm_dx",tr("IBM, ceramic")},{"st_dx",tr("ST, ceramic")},
                {"ti_dx",tr("Texas Instruments, ceramic")}};
    if (id=="cx5x86")
        return {ceramic,green,{"black_pins",tr("Black pin-fin heatsink")},
                {"ibm_5x86",tr("IBM 5x86C, ceramic")},{"ibm_sink",tr("IBM 5x86C, blue pin-fin heatsink")}};
    if (id=="cx6x86" || id=="cx6x86l" || id=="cx6x86mx" || id=="mii") {
        QVector<Finish> options{gold};
        if (id!="mii") options.append({"ibm_6x86",tr("IBM, gold cap")});
        if (id=="cx6x86mx" || id=="mii") options.append({"mx_black",tr("Dark heat spreader")});
        return options;
    }
    if (id=="pentium_p5" && (mhz==60 || mhz==66)) return {gold,ceramic};
    if (id=="pentium_p54c") {
        if (mhz==200) return {ppga,ceramic};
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
    if (id=="8086" || id=="8086_vtech")
        return {cerdip,dip,{"dip40_sab86",tr("Siemens SAB 8086-C, gold lid")}};
    if (id=="80c88")
        return {dip,{"dip40_oki",tr("OKI M80C88A, plastic")}};
    if (id=="necv20")
        return {dip,{"dip40_nec_v",tr("NEC D70108D, ceramic")}};
    if (id.startsWith("8088"))
        return {dip,cerdip,{"dip40_amd",tr("AMD P8088, plastic")},
                {"dip40_d8088",tr("AMD D8088, ceramic")},
                {"dip40_siemens",tr("Siemens SAB 8088-P, plastic")},
                {"dip40_fujitsu",tr("Fujitsu MBL8088, white ceramic")},
                {"dip40_nec",tr("NEC D8088D, ceramic")}};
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
