/*
 * 86Box    Motherboard and expansion board construction.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef QT_EXPANSION_BOARD_HPP
#define QT_EXPANSION_BOARD_HPP

#include "qt_expansion_layout.hpp"

namespace Expansion {
enum class BatteryStyle;

inline const QByteArray pciBridge = "dec21150";
inline const QByteArray isaRiser  = "isa_riser";
inline const QByteArray ibm5161   = "ibm_5161";

struct ChipsetIcs {
    QString northbridge;
    QString southbridge;
    QString family;
    double  northbridgeWidth = 0;
};

ChipsetIcs   chipsetParts(int machineId);
BatteryStyle defaultBatteryStyleForMachine(int machineId);
Component    component(Part type, QString kind, QString label, QRectF rect);
Layout       backplane(const QByteArray &adapter, const Physical &host);
int          onboardPciDevice(int id, bool secondary, int type);
Layout       fixedPciBoard(int machine, const Layout &base);
QJsonObject  boardHints(int id);
Layout       schematicLayout(int machine);
bool         readBoardLayout(const QString &path, int id, Layout &parsed, QString &error);

} // namespace Expansion

#endif
