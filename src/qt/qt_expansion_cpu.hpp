/*
 * 86Box    Qt expansion settings and physical board preview.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once
#include <QPainter>
#include <QLinearGradient>
#include <QFontMetricsF>

// Local drawing coordinates are millimetres. Envelope dimensions are
// nominal. The installed package is separate from the connector body.
namespace ProcessorArt {
enum Style { Dip, Plcc, Flat, Pga, Zif, Cartridge };
struct Model {
    const char *key;
    Style style;
    double w,h,body;
    int pins;
};
// See CPU-PACKAGES.md for the mechanical references and approximations.
inline constexpr Model models[] = {
    {"dip40",Dip,17.78,50.8,14,40}, {"plcc44",Plcc,21,21,16.6,44},
    {"plcc68",Plcc,29,29,24.2,68}, {"pga68",Pga,27,27,24,68},
    {"pga132",Pga,39,39,36.8,132}, {"pga168",Pga,45,45,44.45,168},
    {"socket1",Zif,46,55,44.45,169}, {"socket3",Zif,52.5,61.5,44.45,237},
    {"socket4",Zif,56,65,54.86,273}, {"socket5",Zif,53,59.69,49.53,320},
    {"socket7",Zif,53,59.69,49.53,321}, {"super_socket7",Zif,53,59.69,49.53,321},
    {"socket8",Zif,64,76,62.5,387}, {"gxm",Zif,53,59.69,49.53,320},
    {"socket370",Zif,53,59.69,49.53,370}, {"slot1",Cartridge,10,132.87,8,242},
    {"slot2",Cartridge,10,178,8,330}, {"soldered",Flat,25,25,20,100},
    {"qfp132",Flat,29,29,24,132}, {"qfp144",Flat,32,32,28,144},
    {"bga",Flat,32,32,30,0}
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

inline const Model &resolve(QString kind,unsigned pkg,const QString &id)
{
    if (kind.startsWith("cpu_")) kind.remove(0,4);
    kind.remove(' ');
    kind=kind.toLower();
    for (const auto &m:models) if (kind==m.key) return m;
    const auto key=familyKey(pkg,id);
    for (const auto &m:models) if (key==m.key) return m;
    return models[17];
}

}
