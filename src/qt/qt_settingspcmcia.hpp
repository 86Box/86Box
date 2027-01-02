/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The PCMCIA settings page: the PC Card controller, and the card
 *             in each of its sockets with that card's settings.
 *
 * Authors:    Marcos Alves
 *
 *             Copyright 2026 Marcos Alves.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#ifndef QT_SETTINGSPCMCIA_HPP
#define QT_SETTINGSPCMCIA_HPP

#include <QWidget>

extern "C" {
#include <86box/pcmcia.h>
}

#include "qt_networklink.hpp"

class NetLinkOptions;
class QComboBox;
class QTabWidget;
class SettingsCompleter;
class QPushButton;

class SettingsPcmcia : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPcmcia(QWidget *parent = nullptr);
    ~SettingsPcmcia() override;

    int  changed();
    void save(int soft);
    int  socketCard(int s) const;   /* the card chosen now; 0 with the controller off */

    /* The network card chosen for a socket, empty if there is none, and its connection. */
    QString     netCardName(int s) const;
    NetworkLink link(int s) const;
    void        setLink(int s, int type, int intf);

public slots:
    void onCurrentMachineChanged(int machineId);

private:
    struct Socket {
        QWidget        *tab;
        QComboBox      *card;
        QPushButton    *configure;
        NetLinkOptions *net;
        int             cfgChanged = 0;
    };

    void updateSocket(int s);
    void updateState();
    bool cardSettingsChanged(int s) const;

    bool controllerOn() const;   /* a bridge chosen, and the machine has its bus */
    const struct _device_ *controllerDevice() const; /* the internal one: the machine's */
    void updateInternalItem(int m); /* list "Internal device" only where machine m has one */

    int          machineId { -1 }; /* -1 until the first onCurrentMachineChanged() */
    QTabWidget  *tabs;
    QComboBox   *controller;
    QPushButton *controllerConfigure;
    int          controllerCfgChanged = 0;
    Socket       sock[PCMCIA_SOCKETS];

    SettingsCompleter *scController;
    SettingsCompleter *scSockets[PCMCIA_SOCKETS];
};

#endif // QT_SETTINGSPCMCIA_HPP
