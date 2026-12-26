/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          PC-9801-118 device configuration dependencies.
 *
 *          Copyright 2026 The 86Box development team
 */
#ifndef QT_DEVICECONFIG_PC98_118_HPP
#define QT_DEVICECONFIG_PC98_118_HPP

#include <QString>

class QWidget;

namespace pc98_118_ui {
/* Bind the PC-9801-118 controls whose saved values are ignored in the
 * selected mode. Disabled codec choices keep their stored value and show the
 * supplied translated explanation instead. Sound BIOS is shown unchecked
 * and disabled under PnP; returning to non-PnP restores its previous state. */
void configure(QWidget *dialog, const QString &pnpAssigned, const QString &pnpOff, const QString &hostGroup);
} // namespace pc98_118_ui

#endif // QT_DEVICECONFIG_PC98_118_HPP
