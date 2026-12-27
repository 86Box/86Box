/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The link settings of one network adapter: see the header.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 *
 *          Released under the GNU General Public License version 2 or
 *          later.  See COPYING for more information.
 */
#include <cstdio>
#include <cstring>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QStyle>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
}

#include "qt_netlinkoptions.hpp"

static const char *const kSubnetHelp =
    QT_TRANSLATE_NOOP("NetLinkOptions",
                      "Custom /24 subnet for this SLiRP adapter, "
                      "only the first three octets are specified here. "
                      "Leave empty for the default.");

NetLinkOptions::NetLinkOptions(int slot, QWidget *parent)
    : QWidget(parent)
    , slot(slot)
{
    const netcard_conf_t &conf = net_cards_conf[slot];
    auto                 *grid = new QGridLayout(this);
    int                   row  = 0;

    grid->setContentsMargins(0, 0, 0, 0);

    mode = new QComboBox;
    mode->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    mode->addItem(tr("Null Driver"), NET_TYPE_NONE);
    mode->addItem(tr("SLiRP"), NET_TYPE_SLIRP);
    if (network_ndev > 1)
        mode->addItem(tr("PCap"), NET_TYPE_PCAP);
#ifdef HAS_VDE
    if (network_devmap.has_vde)
        mode->addItem(tr("VDE"), NET_TYPE_VDE);
#endif
#ifdef HAS_TAP
    if (network_devmap.has_tap)
        mode->addItem(tr("TAP"), NET_TYPE_TAP);
#endif
    mode->addItem(tr("Local Switch"), NET_TYPE_NLSWITCH);
#ifdef ENABLE_NET_NRSWITCH
    mode->addItem(tr("Remote Switch"), NET_TYPE_NRSWITCH);
#endif
    mode->setCurrentIndex(qMax(0, mode->findData(conf.net_type)));
    grid->addWidget(new QLabel(tr("Mode:")), row, 0);
    grid->addWidget(mode, row++, 1);

    optionsLabel = new QLabel(tr("Options"));
    auto *line   = new QFrame;
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    optionsLine = line;
    grid->addWidget(optionsLabel, row, 0);
    grid->addWidget(optionsLine, row++, 1);

    /* Interface (PCap) */
    intfLabel = new QLabel(tr("Interface:"));
    intf      = new QComboBox;
    intf->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    for (int c = 0; c < network_ndev; c++) {
        intf->addItem(tr(network_devs[c].description), c);
        if (!strcmp(network_devs[c].device, conf.host_dev_name))
            intf->setCurrentIndex(c);
    }
    grid->addWidget(intfLabel, row, 0);
    grid->addWidget(intf, row++, 1);

    intfWarning = new QWidget;
    auto *warnLayout = new QHBoxLayout(intfWarning);
    warnLayout->setContentsMargins(0, 0, 0, 0);
    auto *warnIcon = new QLabel;
    const QIcon warning(QStringLiteral(":/misc/qt/icons/warning.ico"));
    warnIcon->setPixmap(warning.pixmap(warning.actualSize(QSize(16, 16))));
    auto *warnText = new QLabel(tr("When \"None\" is selected, the network card will not be used."));
    warnText->setWordWrap(true);
    warnLayout->addWidget(warnIcon, 0, Qt::AlignTop);
    warnLayout->addWidget(warnText, 1);
    grid->addWidget(intfWarning, row++, 0, 1, 2);

    /* VDE socket */
    vdeLabel  = new QLabel(tr("VDE Socket:"));
    vdeSocket = new QLineEdit;
    vdeSocket->setMaxLength(127);
    if (conf.net_type == NET_TYPE_VDE)
        vdeSocket->setText(conf.host_dev_name);
    grid->addWidget(vdeLabel, row, 0);
    grid->addWidget(vdeSocket, row++, 1);

    /* TAP bridge */
    tapLabel  = new QLabel(tr("TAP Bridge Device:"));
    tapBridge = new QLineEdit;
    tapBridge->setMaxLength(127);
    if (conf.net_type == NET_TYPE_TAP)
        tapBridge->setText(conf.host_dev_name);
    grid->addWidget(tapLabel, row, 0);
    grid->addWidget(tapBridge, row++, 1);

    /* Switches */
    secretLabel = new QLabel(tr("Shared secret:"));
    secret      = new QLineEdit(conf.secret);
    secret->setMaxLength(255);
    grid->addWidget(secretLabel, row, 0);
    grid->addWidget(secret, row++, 1);

    promiscLabel = new QLabel(tr("Hub Mode"));
    promisc      = new QCheckBox;
    promisc->setChecked(conf.promisc_mode == 1);
    grid->addWidget(promiscLabel, row, 0);
    grid->addWidget(promisc, row++, 1);

    hostnameLabel = new QLabel(tr("Hostname:"));
    hostname      = new QLineEdit(conf.nrs_hostname);
    hostname->setMaxLength(127);
    grid->addWidget(hostnameLabel, row, 0);
    grid->addWidget(hostname, row++, 1);

    /* SLiRP */
    slirp8023 = new QCheckBox(tr("Receive IPv4 and ARP as 802.3 LLC/SNAP"));
    slirp8023->setChecked(conf.slirp_8023_rx);
    grid->addWidget(slirp8023, row++, 0, 1, 2);

    subnetLabel = new QLabel(tr("Subnet:"));
    subnetBox   = new QWidget;
    auto *subnetLayout = new QHBoxLayout(subnetBox);
    subnetLayout->setContentsMargins(0, 0, 0, 0);
    subnet = new QLineEdit;
    subnet->setMaxLength(15);
    subnet->setPlaceholderText(tr("10.0.2"));
    static const QRegularExpression subnetRe(
        R"(^(?:(?:25[0-5]|2[0-4]\d|[01]?\d\d?)\.){2}(?:25[0-5]|2[0-4]\d|[01]?\d\d?)$)");
    subnet->setValidator(new QRegularExpressionValidator(subnetRe, this));
    subnet->setToolTip(tr(kSubnetHelp));
    QString current = QString::fromUtf8(conf.slirp_net);
    if (current.endsWith(".0"))
        current.chop(2);
    subnet->setText(current);
    subnetStatus = new QLabel;
    subnetStatus->setFixedSize(16, 16);
    subnetLayout->addWidget(subnet);
    subnetLayout->addWidget(subnetStatus);
    grid->addWidget(subnetLabel, row, 0);
    grid->addWidget(subnetBox, row++, 1);
    connect(subnet, &QLineEdit::textChanged, this, &NetLinkOptions::validateSubnet);
    validateSubnet(subnet->text());

    slirpFwd = new QPushButton(tr("Port Forwarding…"));
    grid->addWidget(slirpFwd, row++, 0, 1, 2);
    connect(slirpFwd, &QPushButton::clicked, this, [this]() {
        SlirpForwardingDialog dlg(this->slot, this);
        if (dlg.exec() == QDialog::Accepted) {
            fwdNew     = dlg.rules();
            fwdChanged = dlg.changed();
        }
    });

    auto folderRow = [&](QLabel *&label, QWidget *&box, QLineEdit *&edit, const QString &text, int max,
                         const QString &value) {
        label = new QLabel(text);
        box   = new QWidget;
        auto *layout = new QHBoxLayout(box);
        layout->setContentsMargins(0, 0, 0, 0);
        edit = new QLineEdit(value);
        edit->setMaxLength(max);
        auto *browse = new QPushButton(tr("Browse…"));
        layout->addWidget(edit);
        layout->addWidget(browse);
        grid->addWidget(label, row, 0);
        grid->addWidget(box, row++, 1);
        return browse;
    };
    auto *tftpBrowse = folderRow(tftpLabel, tftpBox, tftp, tr("TFTP folder:"), 259, conf.slirp_tftp_path);
    auto *bootBrowse = folderRow(bootLabel, bootBox, boot, tr("Boot file:"), 127, conf.slirp_bootfile);
    connect(tftpBrowse, &QPushButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("Select TFTP folder"), tftp->text());
        if (!dir.isEmpty())
            tftp->setText(QDir::toNativeSeparators(dir));
    });
    connect(bootBrowse, &QPushButton::clicked, this, [this] {
        const QString root = tftp->text();
        const QString file = QFileDialog::getOpenFileName(this, tr("Select boot file"), root);
        if (file.isEmpty())
            return;
        /* The boot file name is served relative to the TFTP folder. */
        if (!root.isEmpty()) {
            const QString rel = QDir(root).relativeFilePath(file);
            boot->setText(rel.startsWith("..") ? QFileInfo(file).fileName() : rel);
        } else
            boot->setText(QFileInfo(file).fileName());
    });

    connect(mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { update(); });
    connect(intf, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { update(); });
    update();
}

/* Only the options of the chosen mode. */
void
NetLinkOptions::update()
{
    const int  type = mode->currentData().toInt();
    const bool pcap = (type == NET_TYPE_PCAP);
    const bool vde  = false
#ifdef HAS_VDE
                     || (type == NET_TYPE_VDE)
#endif
        ;
    const bool tap = false
#if defined(__unix__) || defined(__APPLE__)
                     || (type == NET_TYPE_TAP)
#endif
        ;
    const bool nl    = (type == NET_TYPE_NLSWITCH);
    const bool nr    = (type == NET_TYPE_NRSWITCH);
    const bool slirp = (type == NET_TYPE_SLIRP);

    for (QWidget *w : { (QWidget *) optionsLabel, optionsLine })
        w->setVisible(type != NET_TYPE_NONE);
    for (QWidget *w : { (QWidget *) intfLabel, (QWidget *) intf })
        w->setVisible(pcap);
    intfWarning->setVisible(pcap && (intf->currentData().toInt() <= 0));
    for (QWidget *w : { (QWidget *) vdeLabel, (QWidget *) vdeSocket })
        w->setVisible(vde);
    for (QWidget *w : { (QWidget *) tapLabel, (QWidget *) tapBridge })
        w->setVisible(tap);
    for (QWidget *w : { (QWidget *) secretLabel, (QWidget *) secret })
        w->setVisible(nl || nr);
    for (QWidget *w : { (QWidget *) promiscLabel, (QWidget *) promisc })
        w->setVisible(nl);
    for (QWidget *w : { (QWidget *) hostnameLabel, (QWidget *) hostname })
        w->setVisible(nr);
    for (QWidget *w : { (QWidget *) slirp8023, (QWidget *) subnetLabel, subnetBox, (QWidget *) slirpFwd,
                        (QWidget *) tftpLabel, tftpBox, (QWidget *) bootLabel, bootBox })
        w->setVisible(slirp);
}

void
NetLinkOptions::validateSubnet(const QString &text)
{
    if (text.isEmpty()) {
        subnet->setStyleSheet("");
        subnet->setToolTip(tr(kSubnetHelp));
        subnetStatus->clear();
        subnetStatus->setToolTip("");
        return;
    }

    const QStringList parts = text.split('.');
    if (parts.size() != 3)
        return;

    const int a = parts[0].toInt();
    const int b = parts[1].toInt();
    const int c = parts[2].toInt();

    const bool hardError = (a == 127) || (a >= 224) || (a == 0 && b == 0 && c == 0);
    const bool privateOk = (a == 10) ||
                           (a == 172 && b >= 16 && b <= 31) ||
                           (a == 192 && b == 168) ||
                           (a == 192 && b == 0 && c == 2) ||
                           (a == 198 && b == 51 && c == 100) ||
                           (a == 203 && b == 0 && c == 113);

    QIcon   icon;
    QString tip = tr(kSubnetHelp);
    QString style;

    if (hardError) {
        style = "QLineEdit { background-color: #ffcccc; color: black; }";
        tip   = tr("Loopback (127.0.0.0/8), class D/E (224.0.0.0/3), and "
                   "this network (0.0.0.0/24) prefixes are not permitted.");
        icon  = this->style()->standardIcon(QStyle::SP_MessageBoxCritical);
    } else if (!privateOk) {
        style = "QLineEdit { background-color: #fff3cd; color: black; }";
        tip   = tr("This prefix is outside the private ranges (10.0.0.0/8, "
                   "172.16.0.0/12, 192.168.0.0/16).  Internet access may be impaired.");
        icon  = this->style()->standardIcon(QStyle::SP_MessageBoxWarning);
    }

    subnet->setStyleSheet(style);
    subnet->setToolTip(tip);
    subnetStatus->setPixmap(icon.isNull() ? QPixmap() : icon.pixmap(16, 16));
    subnetStatus->setToolTip(tip);
}

/* What the page holds, as the settings of the adapter. */
void
NetLinkOptions::collect(netcard_conf_t &conf) const
{
    conf          = net_cards_conf[slot];
    conf.net_type = mode->currentData().toInt();

    conf.slirp_8023_rx = (conf.net_type == NET_TYPE_SLIRP) && slirp8023->isChecked();
    memset(conf.slirp_tftp_path, '\0', sizeof(conf.slirp_tftp_path));
    memset(conf.slirp_bootfile, '\0', sizeof(conf.slirp_bootfile));
    memset(conf.slirp_net, '\0', sizeof(conf.slirp_net));
    if (conf.net_type == NET_TYPE_SLIRP) {
        QString text = subnet->text().trimmed();
        if (!text.isEmpty()) {
            const int first  = text.section('.', 0, 0).toInt();
            const int second = text.section('.', 1, 1).toInt();
            const int third  = text.section('.', 2, 2).toInt();
            /* Hard-reject only loopback and multicast (224.0.0.0/4). */
            if (first == 127 || (first >= 224 && first <= 239) || (first == 0 && second == 0 && third == 0))
                text.clear();
            if (!text.isEmpty())
                snprintf(conf.slirp_net, sizeof(conf.slirp_net), "%s.0", text.toUtf8().constData());
        }
        snprintf(conf.slirp_tftp_path, sizeof(conf.slirp_tftp_path), "%s", tftp->text().toUtf8().constData());
        snprintf(conf.slirp_bootfile, sizeof(conf.slirp_bootfile), "%s", boot->text().toUtf8().constData());
    }

    memset(conf.host_dev_name, '\0', sizeof(conf.host_dev_name));
    if (conf.net_type == NET_TYPE_PCAP) {
        if (intf->currentData().isValid())
            strncpy(conf.host_dev_name, network_devs[intf->currentData().toInt()].device, sizeof(conf.host_dev_name) - 1);
    }
#ifdef HAS_VDE
    else if (conf.net_type == NET_TYPE_VDE)
        strncpy(conf.host_dev_name, vdeSocket->text().toUtf8().constData(), sizeof(conf.host_dev_name) - 1);
#endif
#if defined(__unix__) || defined(__APPLE__)
    else if (conf.net_type == NET_TYPE_TAP)
        strncpy(conf.host_dev_name, tapBridge->text().toUtf8().constData(), sizeof(conf.host_dev_name) - 1);
#endif
    else if (conf.net_type == NET_TYPE_NRSWITCH) {
        memset(conf.nrs_hostname, '\0', sizeof(conf.nrs_hostname));
        strncpy(conf.nrs_hostname, hostname->text().toUtf8().constData(), sizeof(conf.nrs_hostname) - 1);
        memset(conf.secret, '\0', sizeof(conf.secret));
        strncpy(conf.secret, secret->text().toUtf8().constData(), sizeof(conf.secret) - 1);
    } else if (conf.net_type == NET_TYPE_NLSWITCH) {
        conf.promisc_mode = promisc->isChecked();
        memset(conf.secret, '\0', sizeof(conf.secret));
        strncpy(conf.secret, secret->text().toUtf8().constData(), sizeof(conf.secret) - 1);
    }

    if (conf.host_dev_name[0] == '\0')
        strncpy(conf.host_dev_name, "none", 5);
    conf.host_dev_name[sizeof(conf.host_dev_name) - 1] = '\0';
}

NetworkLink
NetLinkOptions::link() const
{
    NetworkLink link;

    link.type    = mode->currentData().toInt();
    link.intf    = (link.type == NET_TYPE_PCAP) ? intf->currentData().toInt() : 0;
    link.netboot = (link.type == NET_TYPE_SLIRP) && !(tftp->text().isEmpty() && boot->text().isEmpty());
    return link;
}

void
NetLinkOptions::setLink(int type, int device)
{
    const int row = mode->findData(type);

    if (row < 0)
        return;
    if (type == NET_TYPE_PCAP)
        intf->setCurrentIndex(intf->findData(device));
    mode->setCurrentIndex(row);
}

bool
NetLinkOptions::changed() const
{
    netcard_conf_t       now;
    const netcard_conf_t &was = net_cards_conf[slot];

    collect(now);
    return fwdChanged || (now.net_type != was.net_type) ||
           strcmp(now.host_dev_name, was.host_dev_name[0] ? was.host_dev_name : "none") ||
           (now.slirp_8023_rx != was.slirp_8023_rx) || strcmp(now.slirp_net, was.slirp_net) ||
           strcmp(now.slirp_tftp_path, was.slirp_tftp_path) || strcmp(now.slirp_bootfile, was.slirp_bootfile) ||
           strcmp(now.secret, was.secret) || strcmp(now.nrs_hostname, was.nrs_hostname) ||
           (now.promisc_mode != was.promisc_mode);
}

void
NetLinkOptions::save()
{
    /* The rules the dialog accepted, before the card is attached again:
       net_slirp.c reads them on initialization. */
    if (fwdChanged)
        SlirpForwardingDialog::writeRules(slot, fwdNew);
    fwdChanged = false;

    netcard_conf_t now;

    collect(now);
    net_cards_conf[slot] = now;
}
