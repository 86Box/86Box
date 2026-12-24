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

#include <vector>

#include "qt_slirpforwardingdialog.hpp"

extern "C" {
#include <86box/pcmcia.h>
}

class QComboBox;
class QGroupBox;
class QLabel;
class QPushButton;

class SettingsPcmcia : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPcmcia(QWidget *parent = nullptr);
    ~SettingsPcmcia() override;

    int  changed();
    void save(int soft);
    int  socketCard(int s) const;   /* the card chosen now; 0 with the controller off */

public slots:
    void onCurrentMachineChanged(int machineId);

signals:
    /* A USB card chosen for a socket, or no longer: the machine's USB bus
       comes or goes, as with a PCI USB card on the Ports page. */
    void usbBusChanged(int machineId);

private:
    struct Socket {
        QGroupBox   *group;
        QComboBox   *card;
        QPushButton *configure;
        QLabel      *netLabel;
        QComboBox   *netType;
        QLabel      *hostLabel;
        QComboBox   *host;
        QPushButton *slirpFwd;
        int          cfgChanged = 0;
    };

    /* SLiRP port forwarding rules accepted from the dialog, written to
       the configuration only when the settings are saved. */
    bool                              fwdChanged[PCMCIA_SOCKETS] = {};
    std::vector<SlirpForwardingDialog::Rule> fwdNew[PCMCIA_SOCKETS];

    void updateSocket(int s);
    void updateUsbBus();
    void updateState();
    int  hostIndex(int s) const;
    bool cardSettingsChanged(int s) const;

    bool controllerOn() const;   /* a bridge chosen, and the machine has its bus */
    const struct _device_ *controllerDevice() const; /* the internal one: the machine's */
    void updateInternalItem(int m); /* list "Internal device" only where machine m has one */

    int          machineId { -1 }; /* -1 until the first onCurrentMachineChanged() */
    QComboBox   *controller;
    QPushButton *controllerConfigure;
    int          controllerCfgChanged = 0;
    Socket       sock[PCMCIA_SOCKETS];
};

#endif // QT_SETTINGSPCMCIA_HPP
