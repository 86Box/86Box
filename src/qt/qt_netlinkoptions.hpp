/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The link settings of one network adapter (its mode and the
 *          options of that mode), as the Network settings show them, for
 *          an adapter that has no page of its own: a PC Card network card.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 *
 *          Released under the GNU General Public License version 2 or
 *          later.  See COPYING for more information.
 */
#ifndef QT_NETLINKOPTIONS_HPP
#define QT_NETLINKOPTIONS_HPP

#include <QWidget>

#include <vector>

#include "qt_networklink.hpp"
#include "qt_slirpforwardingdialog.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
}

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

class NetLinkOptions : public QWidget {
    Q_OBJECT

public:
    /* The settings of net_cards_conf[slot]. */
    explicit NetLinkOptions(int slot, QWidget *parent = nullptr);

    bool changed() const;
    void save();
    /* The connection chosen now. Changing it here is the same as on the page. */
    NetworkLink link() const;
    void setLink(int type, int device);

private:
    void update();
    void validateSubnet(const QString &text);
    void collect(netcard_conf_t &conf) const;

    int slot;

    QComboBox   *mode;
    QLabel      *optionsLabel;
    QWidget     *optionsLine;
    QLabel      *intfLabel;
    QComboBox   *intf;
    QWidget     *intfWarning;
    QLabel      *vdeLabel;
    QLineEdit   *vdeSocket;
    QLabel      *tapLabel;
    QLineEdit   *tapBridge;
    QLabel      *secretLabel;
    QLineEdit   *secret;
    QLabel      *promiscLabel;
    QCheckBox   *promisc;
    QLabel      *hostnameLabel;
    QLineEdit   *hostname;
    QCheckBox   *slirp8023;
    QLabel      *subnetLabel;
    QWidget     *subnetBox;
    QLineEdit   *subnet;
    QLabel      *subnetStatus;
    QPushButton *slirpFwd;
    QLabel      *tftpLabel;
    QWidget     *tftpBox;
    QLineEdit   *tftp;
    QLabel      *bootLabel;
    QWidget     *bootBox;
    QLineEdit   *boot;

    /* SLiRP port forwarding rules accepted from the dialog, written to
       the configuration only when the settings are saved. */
    bool                                     fwdChanged = false;
    std::vector<SlirpForwardingDialog::Rule> fwdNew;
};

#endif // QT_NETLINKOPTIONS_HPP
