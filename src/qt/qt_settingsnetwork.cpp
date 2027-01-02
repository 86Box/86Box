/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Network devices configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */

#include <cstdint>
#include <cstdio>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
}

#include "qt_models_common.hpp"

#include <vector>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QStyle>
#include <QSignalBlocker>
#include "qt_deviceconfig.hpp"
#include "qt_slirpforwardingdialog.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settings.hpp"
#include "qt_settingsports.hpp"

#include "qt_settingsnetwork.hpp"
#include "ui_qt_settingsnetwork.h"

void
SettingsNetwork::enableElements(Ui::SettingsNetwork *ui)
{
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        auto *nic_cbox      = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));
        auto *net_type_cbox = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));

        auto *intf_label   = findChild<QLabel *>(QString("labelIntf%1").arg(i + 1));
        auto *intf_cbox    = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
        auto *intf_warning = findChild<QWidget *>(QString("intfWarning%1").arg(i + 1));

        auto *conf_btn = findChild<QPushButton *>(QString("pushButtonConf%1").arg(i + 1));
        // auto *net_type_conf_btn      = findChild<QPushButton *>(QString("pushButtonNetTypeConf%1").arg(i + 1));

        auto *vde_socket_label = findChild<QLabel *>(QString("labelSocketVDENIC%1").arg(i + 1));
        auto *socket_line      = findChild<QLineEdit *>(QString("socketVDENIC%1").arg(i + 1));

        auto *bridge_label = findChild<QLabel *>(QString("labelBridgeTAPNIC%1").arg(i + 1));
        auto *bridge_line  = findChild<QLineEdit *>(QString("bridgeTAPNIC%1").arg(i + 1));

        auto *option_list_label = findChild<QLabel *>(QString("labelOptionList%1").arg(i + 1));
        auto *option_list_line  = findChild<QWidget *>(QString("lineOptionList%1").arg(i + 1));
        auto *slirp_subnet_label = findChild<QLabel *>(QString("labelSlirpSubnet%1").arg(i + 1));
        auto *slirp_subnet_line  = findChild<QLineEdit *>(QString("lineSlirpSubnet%1").arg(i + 1));
        auto *slirp_subnet_status = findChild<QLabel *>(QString("labelSlirpSubnetStatus%1").arg(i + 1));
        auto *slirp_8023_rx     = findChild<QCheckBox *>(QString("boxSlirp8023Rx%1").arg(i + 1));
        auto *slirp_fwd_btn     = findChild<QPushButton *>(QString("pushButtonSlirpFwd%1").arg(i + 1));
        auto *tftp_label        = findChild<QLabel *>(QString("labelSlirpTftp%1").arg(i + 1));
        auto *tftp_line         = findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1));
        auto *boot_label        = findChild<QLabel *>(QString("labelSlirpBoot%1").arg(i + 1));
        auto *boot_line         = findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1));
        auto *tftp_btn          = findChild<QPushButton *>(QString("pushButtonSlirpTftp%1").arg(i + 1));
        auto *boot_btn          = findChild<QPushButton *>(QString("pushButtonSlirpBoot%1").arg(i + 1));

        // Shared secret
        auto *secret_label = findChild<QLabel *>(QString("labelSecret%1").arg(i + 1));
        auto *secret_value = findChild<QLineEdit *>(QString("secretSwitch%1").arg(i + 1));

        // Promiscuous option
        auto *promisc_label = findChild<QLabel *>(QString("labelPromisc%1").arg(i + 1));
        auto *promisc_value = findChild<QCheckBox *>(QString("boxPromisc%1").arg(i + 1));

        // Remote switch hostname
        auto *hostname_label = findChild<QLabel *>(QString("labelHostname%1").arg(i + 1));
        auto *hostname_value = findChild<QLineEdit *>(QString("hostnameSwitch%1").arg(i + 1));

        bridge_line->setEnabled(net_type_cbox->currentData().toInt() == NET_TYPE_TAP);
        intf_cbox->setEnabled(net_type_cbox->currentData().toInt() == NET_TYPE_PCAP);
        auto nic = nic_cbox->currentData().toInt();
        if (nic == NET_INTERNAL)
            conf_btn->setEnabled(device_has_config(machine_get_net_device(machineId)));
        else
            conf_btn->setEnabled(network_card_has_config(nic_cbox->currentData().toInt()));
        // net_type_conf_btn->setEnabled(network_type_has_config(netType));

        // NEW STUFF
        // Make all options invisible by default

        secret_label->setVisible(false);
        secret_value->setVisible(false);

        // Promiscuous options
        promisc_label->setVisible(false);
        promisc_value->setVisible(false);

        // Hostname
        hostname_label->setVisible(false);
        hostname_value->setVisible(false);

        // Option list label and line
        option_list_label->setVisible(false);
        option_list_line->setVisible(false);
        slirp_8023_rx->setVisible(false);
        slirp_subnet_label->setVisible(false);
        slirp_subnet_line->setVisible(false);
        if (slirp_subnet_status)
            slirp_subnet_status->setVisible(false);
        slirp_fwd_btn->setVisible(false);
        tftp_label->setVisible(false);
        tftp_line->setVisible(false);
        boot_label->setVisible(false);
        boot_line->setVisible(false);
        tftp_btn->setVisible(false);
        boot_btn->setVisible(false);

        // VDE
        vde_socket_label->setVisible(false);
        socket_line->setVisible(false);

        // TAP
        bridge_label->setVisible(false);
        bridge_line->setVisible(false);

        // PCAP
        intf_cbox->setVisible(false);
        intf_label->setVisible(false);
        intf_warning->setVisible(false);

        // Don't enable anything unless there's a nic selected
        if (nic_cbox->currentData().toInt() != 0) {
            // Then only enable as needed based on network type
            switch (net_type_cbox->currentData().toInt()) {
#ifdef HAS_VDE
                case NET_TYPE_VDE:
                    // option_list_label->setText("VDE Options");
                    option_list_label->setVisible(true);
                    option_list_line->setVisible(true);

                    vde_socket_label->setVisible(true);
                    socket_line->setVisible(true);
                    break;
#endif

                case NET_TYPE_PCAP:
                    // option_list_label->setText("PCAP Options");
                    option_list_label->setVisible(true);
                    option_list_line->setVisible(true);

                    intf_cbox->setVisible(true);
                    intf_label->setVisible(true);
                    intf_warning->setVisible(intf_cbox->currentData().toInt() <= 0);
                    break;

#if defined(__unix__) || defined(__APPLE__)
                case NET_TYPE_TAP:
                    // option_list_label->setText("TAP Options");
                    option_list_label->setVisible(true);
                    option_list_line->setVisible(true);

                    bridge_label->setVisible(true);
                    bridge_line->setVisible(true);
                    break;
#endif

                case NET_TYPE_NLSWITCH:
                    // option_list_label->setText("Local Switch Options");
                    option_list_label->setVisible(true);
                    option_list_line->setVisible(true);

                    // Shared secret
                    secret_label->setVisible(true);
                    secret_value->setVisible(true);

                    // Promiscuous options
                    promisc_label->setVisible(true);
                    promisc_value->setVisible(true);
                    break;

                case NET_TYPE_NRSWITCH:
                    // option_list_label->setText("Remote Switch Options");
                    option_list_label->setVisible(true);
                    option_list_line->setVisible(true);

                    // Shared secret
                    secret_label->setVisible(true);
                    secret_value->setVisible(true);

                    // Hostname
                    hostname_label->setVisible(true);
                    hostname_value->setVisible(true);
                    break;

                case NET_TYPE_SLIRP: {
                    const char *nic_name = network_card_get_internal_name(nic);
                    const bool ethernet = nic_name && strcmp(nic_name, "plip");
                    option_list_label->setVisible(ethernet);
                    option_list_line->setVisible(ethernet);
                    slirp_8023_rx->setVisible(ethernet);
                    slirp_subnet_label->setVisible(true);
                    slirp_subnet_line->setVisible(true);
                    if (slirp_subnet_status)
                        slirp_subnet_status->setVisible(true);
                    slirp_fwd_btn->setVisible(true);
                    tftp_label->setVisible(ethernet);
                    tftp_line->setVisible(ethernet);
                    boot_label->setVisible(ethernet);
                    boot_line->setVisible(ethernet);
                    tftp_btn->setVisible(ethernet);
                    boot_btn->setVisible(ethernet);
                    break;
                }
                default:
                    break;
            }
        }
    }
}

static const char *const kSlirpSubnetHelp =
    QT_TRANSLATE_NOOP("SettingsNetwork",
                      "Custom /24 subnet for this SLiRP adapter, "
                      "only the first three octets are specified here. "
                      "Leave empty for the default.");

SettingsNetwork::SettingsNetwork(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsNetwork)
{
    ui->setupUi(this);

    const QIcon warning_icon(QStringLiteral(":/misc/qt/icons/warning.ico"));

    for (int i = 0; i < NET_CARD_MAX; i++) {
        auto *layout = findChild<QGridLayout *>(QString("gridLayoutOptions%1").arg(i + 1));
        if (layout == nullptr)
            continue;

        auto *warning = new QWidget(this);
        warning->setObjectName(QString("intfWarning%1").arg(i + 1));
        auto *warning_layout = new QHBoxLayout(warning);
        warning_layout->setContentsMargins(0, 0, 0, 0);

        auto *icon = new QLabel(warning);
        icon->setPixmap(warning_icon.pixmap(warning_icon.actualSize(QSize(16, 16))));
        auto *text = new QLabel(tr("When \"None\" is selected, the network card will not be used."), warning);
        text->setWordWrap(true);

        warning_layout->addWidget(icon, 0, Qt::AlignTop);
        warning_layout->addWidget(text, 1);
        layout->addWidget(warning, 1, 0, 1, 2);
        warning->setVisible(false);
    }

    for (int i = 0; i < NET_CARD_MAX; i++) {
        sc[i]                           = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1)), nullptr);
        scDevice[i]                     = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1)), nullptr);
    }

    initializeHostOptions();
    onCurrentMachineChanged(machine);

    static const QRegularExpression subnet_re(
        R"(^(?:(?:25[0-5]|2[0-4]\d|[01]?\d\d?)\.){2}(?:25[0-5]|2[0-4]\d|[01]?\d\d?)$)");
    auto *subnet_validator = new QRegularExpressionValidator(subnet_re, this);

    for (int i = 0; i < NET_CARD_MAX; i++) {
        auto *subnet_line = findChild<QLineEdit *>(QString("lineSlirpSubnet%1").arg(i + 1));
        if (subnet_line) {
            subnet_line->setValidator(subnet_validator);
            subnet_line->setToolTip(tr(kSlirpSubnetHelp));
            connect(subnet_line, &QLineEdit::textChanged, this, &SettingsNetwork::on_slirpSubnetChanged);
        }
    }

    for (int i = 0; i < NET_CARD_MAX; i++) {
        auto *nic_cbox      = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));
        auto *net_type_cbox = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
        auto *intf_cbox     = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
        connect(nic_cbox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsNetwork::on_comboIndexChanged);
        connect(net_type_cbox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsNetwork::on_comboIndexChanged);
        connect(intf_cbox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SettingsNetwork::on_comboIndexChanged);

        auto *tftp_line = findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1));
        auto *boot_line = findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1));
        auto *tftp_btn  = findChild<QPushButton *>(QString("pushButtonSlirpTftp%1").arg(i + 1));
        auto *boot_btn  = findChild<QPushButton *>(QString("pushButtonSlirpBoot%1").arg(i + 1));
        connect(tftp_btn, &QPushButton::clicked, this, [this, tftp_line] {
            const QString dir = QFileDialog::getExistingDirectory(this, tr("Select TFTP folder"), tftp_line->text());
            if (!dir.isEmpty())
                tftp_line->setText(QDir::toNativeSeparators(dir));
        });
        connect(boot_btn, &QPushButton::clicked, this, [this, tftp_line, boot_line] {
            const QString root = tftp_line->text();
            const QString file = QFileDialog::getOpenFileName(this, tr("Select boot file"), root);
            if (file.isEmpty())
                return;
            // The boot file name is served relative to the TFTP folder.
            if (!root.isEmpty()) {
                const QDir    dir(root);
                const QString rel = dir.relativeFilePath(file);
                boot_line->setText(rel.startsWith("..") ? QFileInfo(file).fileName() : rel);
            } else
                boot_line->setText(QFileInfo(file).fileName());
        });
    }
}

SettingsNetwork::~SettingsNetwork()
{
    for (int i = 0; i < NET_CARD_MAX; i++) {
        delete sc[i];
        delete scDevice[i];
    }

    delete ui;
}

int
SettingsNetwork::netCard(int i) const
{
    const QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));

    return cbox ? cbox->currentData().toInt() : 0;
}

QString
SettingsNetwork::netCardName(int i) const
{
    const QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));

    return cbox ? cbox->currentText() : QString();
}

NetworkLink
SettingsNetwork::link(int i) const
{
    const auto *type = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
    const auto *intf = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
    const auto *tftp = findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1));
    const auto *boot = findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1));
    NetworkLink link;

    link.type    = type->currentData().toInt();
    link.intf    = (link.type == NET_TYPE_PCAP) ? intf->currentData().toInt() : 0;
    link.netboot = (link.type == NET_TYPE_SLIRP) && !(tftp->text().isEmpty() && boot->text().isEmpty());
    return link;
}

void
SettingsNetwork::setLink(int i, int type, int intf)
{
    auto     *typeBox = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
    auto     *intfBox = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
    const int row     = typeBox->findData(type);

    if (row < 0)
        return;
    if (type == NET_TYPE_PCAP)
        intfBox->setCurrentIndex(intfBox->findData(intf));
    typeBox->setCurrentIndex(row);
}

int
SettingsNetwork::changed()
{
    int has_changed = 0;

    for (int i = 0; i < NET_CARD_MAX; ++i) {
        auto *cbox = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));
#ifdef HAS_VDE
        auto *socket_line = findChild<QLineEdit *>(QString("socketVDENIC%1").arg(i + 1));
#endif
#if defined(__unix__) || defined(__APPLE__)
        auto *bridge_line = findChild<QLineEdit *>(QString("bridgeTAPNIC%1").arg(i + 1));
#endif
        has_changed                 |= (net_cards_conf[i].device_num != cbox->currentData().toInt());
        has_changed                 |= net_card_cfg_changed[i];
        has_changed                 |= slirp_fwd_changed[i];
        cbox                         = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
        has_changed                 |= (net_cards_conf[i].net_type != cbox->currentData().toInt());
        if (cbox->currentData().toInt() == NET_TYPE_SLIRP) {
            auto *slirp_8023_rx = findChild<QCheckBox *>(QString("boxSlirp8023Rx%1").arg(i + 1));
            has_changed |= (net_cards_conf[i].slirp_8023_rx != slirp_8023_rx->isChecked());
            auto *subnet_line = findChild<QLineEdit *>(QString("lineSlirpSubnet%1").arg(i + 1));
            QString stored = QString::fromUtf8(net_cards_conf[i].slirp_net);
            if (stored.endsWith(".0"))
                stored.chop(2);
            QString current = subnet_line ? subnet_line->text().trimmed() : QString();
            has_changed |= (stored != current);
            auto *tftp_line = findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1));
            auto *boot_line = findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1));
            has_changed |= (QString(net_cards_conf[i].slirp_tftp_path) != tftp_line->text());
            has_changed |= (QString(net_cards_conf[i].slirp_bootfile) != boot_line->text());
        }
        cbox                         = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
        auto *hostname_value         = findChild<QLineEdit *>(QString("hostnameSwitch%1").arg(i + 1));
        auto *promisc_value          = findChild<QCheckBox *>(QString("boxPromisc%1").arg(i + 1));
        auto *secret_value           = findChild<QLineEdit *>(QString("secretSwitch%1").arg(i + 1));
        char  temp_host_dev_name[128];
        char  temp_secret[256];
        char  temp_nrs_hostname[128];
        memset(temp_host_dev_name, '\0', sizeof(temp_host_dev_name));
        memcpy(temp_secret, net_cards_conf[i].secret, 256);
        memcpy(temp_nrs_hostname, net_cards_conf[i].nrs_hostname, 128);
        if (net_cards_conf[i].net_type == NET_TYPE_PCAP)
            strncpy(temp_host_dev_name, network_devs[cbox->currentData().toInt()].device, sizeof(temp_host_dev_name) - 1);
#ifdef HAS_VDE
        else if (net_cards_conf[i].net_type == NET_TYPE_VDE)
            strncpy(temp_host_dev_name, socket_line->text().toUtf8().constData(), sizeof(temp_host_dev_name) - 1);
#endif
#if defined(__unix__) || defined(__APPLE__)
        else if (net_cards_conf[i].net_type == NET_TYPE_TAP)
            strncpy(temp_host_dev_name, bridge_line->text().toUtf8().constData(), sizeof(temp_host_dev_name) - 1);
#endif
        else if (net_cards_conf[i].net_type == NET_TYPE_NRSWITCH) {
            memset(temp_nrs_hostname, '\0', sizeof(temp_nrs_hostname));
            strncpy(temp_nrs_hostname, hostname_value->text().toUtf8().constData(), sizeof(temp_nrs_hostname) - 1);
            memset(temp_secret, '\0', sizeof(temp_secret));
            strncpy(temp_secret, secret_value->text().toUtf8().constData(), sizeof(temp_secret) - 1);
        } else if (net_cards_conf[i].net_type == NET_TYPE_NLSWITCH) {
            has_changed |= (net_cards_conf[i].promisc_mode != promisc_value->isChecked());
            memset(temp_secret, '\0', sizeof(temp_secret));
            strncpy(temp_secret, secret_value->text().toUtf8().constData(), sizeof(temp_secret) - 1);
        }
        if (temp_host_dev_name[0] == 0x00)
            strncpy(temp_host_dev_name, "none", 5);
        temp_host_dev_name[sizeof(temp_host_dev_name) - 1] = 0x00;
        has_changed |= strcmp(temp_host_dev_name, net_cards_conf[i].host_dev_name[0] ? net_cards_conf[i].host_dev_name : "none");
        has_changed |= strcmp(temp_secret,        net_cards_conf[i].secret);
        has_changed |= strcmp(temp_nrs_hostname,  net_cards_conf[i].nrs_hostname);
    }

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : 0;
}

void
SettingsNetwork::restore()
{
}

void
SettingsNetwork::save(int soft)
{
    if (soft)
        return;

    /* Write the port forwarding rules the dialog accepted, before the
       rest of the (hard reset) settings apply. */
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        if (slirp_fwd_changed[i])
            SlirpForwardingDialog::writeRules(i, slirp_fwd_new[i]);
        slirp_fwd_changed[i] = false;
    }

    for (int i = 0; i < NET_CARD_MAX; ++i) {
        auto *cbox = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));
#ifdef HAS_VDE
        auto *socket_line = findChild<QLineEdit *>(QString("socketVDENIC%1").arg(i + 1));
#endif
#if defined(__unix__) || defined(__APPLE__)
        auto *bridge_line = findChild<QLineEdit *>(QString("bridgeTAPNIC%1").arg(i + 1));
#endif
        net_cards_conf[i].device_num = cbox->currentData().toInt();
        cbox                         = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
        net_cards_conf[i].net_type   = cbox->currentData().toInt();
        auto *slirp_8023_rx          = findChild<QCheckBox *>(QString("boxSlirp8023Rx%1").arg(i + 1));
        net_cards_conf[i].slirp_8023_rx = (net_cards_conf[i].net_type == NET_TYPE_SLIRP) && slirp_8023_rx->isChecked();
        memset(net_cards_conf[i].slirp_tftp_path, '\0', sizeof(net_cards_conf[i].slirp_tftp_path));
        memset(net_cards_conf[i].slirp_bootfile, '\0', sizeof(net_cards_conf[i].slirp_bootfile));

        auto *subnet_line = findChild<QLineEdit *>(QString("lineSlirpSubnet%1").arg(i + 1));
        memset(net_cards_conf[i].slirp_net, '\0', sizeof(net_cards_conf[i].slirp_net));
        if (net_cards_conf[i].net_type == NET_TYPE_SLIRP && subnet_line) {
            QString text = subnet_line->text().trimmed();
            if (!text.isEmpty()) {
                int first = text.section('.', 0, 0).toInt();
                int second = text.section('.', 1, 1).toInt();
                int third = text.section('.', 2, 2).toInt();
                /* Hard-reject only loopback and multicast (224.0.0.0/4). */
                if (first == 127 ||
                    (first >= 224 && first <= 239) ||
                    (first == 0 && second == 0 && third == 0))
                    text.clear();
                if (!text.isEmpty())
                    snprintf(net_cards_conf[i].slirp_net, sizeof(net_cards_conf[i].slirp_net), "%s.0", text.toUtf8().constData());
            }
        }
        if (net_cards_conf[i].net_type == NET_TYPE_SLIRP) {
            auto *tftp_line = findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1));
            auto *boot_line = findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1));
            snprintf(net_cards_conf[i].slirp_tftp_path, sizeof(net_cards_conf[i].slirp_tftp_path), "%s", tftp_line->text().toUtf8().constData());
            snprintf(net_cards_conf[i].slirp_bootfile, sizeof(net_cards_conf[i].slirp_bootfile), "%s", boot_line->text().toUtf8().constData());
        }
        cbox                         = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
        auto *hostname_value         = findChild<QLineEdit *>(QString("hostnameSwitch%1").arg(i + 1));
        auto *promisc_value          = findChild<QCheckBox *>(QString("boxPromisc%1").arg(i + 1));
        auto *secret_value           = findChild<QLineEdit *>(QString("secretSwitch%1").arg(i + 1));
        memset(net_cards_conf[i].host_dev_name, '\0', sizeof(net_cards_conf[i].host_dev_name));
        if (net_cards_conf[i].net_type == NET_TYPE_PCAP)
            strncpy(net_cards_conf[i].host_dev_name, network_devs[cbox->currentData().toInt()].device, sizeof(net_cards_conf[i].host_dev_name) - 1);
#ifdef HAS_VDE
        else if (net_cards_conf[i].net_type == NET_TYPE_VDE)
            strncpy(net_cards_conf[i].host_dev_name, socket_line->text().toUtf8().constData(), sizeof(net_cards_conf[i].host_dev_name) - 1);
#endif
#if defined(__unix__) || defined(__APPLE__)
        else if (net_cards_conf[i].net_type == NET_TYPE_TAP)
            strncpy(net_cards_conf[i].host_dev_name, bridge_line->text().toUtf8().constData(), sizeof(net_cards_conf[i].host_dev_name) - 1);
#endif
        else if (net_cards_conf[i].net_type == NET_TYPE_NRSWITCH) {
            memset(net_cards_conf[i].nrs_hostname, '\0', sizeof(net_cards_conf[i].nrs_hostname));
            strncpy(net_cards_conf[i].nrs_hostname, hostname_value->text().toUtf8().constData(), sizeof(net_cards_conf[i].nrs_hostname) - 1);
            memset(net_cards_conf[i].secret, '\0', sizeof(net_cards_conf[i].secret));
            strncpy(net_cards_conf[i].secret, secret_value->text().toUtf8().constData(), sizeof(net_cards_conf[i].secret) - 1);
        } else if (net_cards_conf[i].net_type == NET_TYPE_NLSWITCH) {
            net_cards_conf[i].promisc_mode = promisc_value->isChecked();
            memset(net_cards_conf[i].secret, '\0', sizeof(net_cards_conf[i].secret));
            strncpy(net_cards_conf[i].secret, secret_value->text().toUtf8().constData(), sizeof(net_cards_conf[i].secret) - 1);
        }

        if (net_cards_conf[i].host_dev_name[0] == 0x00)
            strncpy(net_cards_conf[i].host_dev_name, "none", 5);

        net_cards_conf[i].host_dev_name[sizeof(net_cards_conf[i].host_dev_name) - 1] = 0x00;
    }
}

void
SettingsNetwork::onCurrentMachineChanged(int machineId)
{
    this->machineId = machineId;

    int c           = 0;
    // Network Card
    QComboBox          *cbox_[NET_CARD_MAX]        = { 0 };
    QAbstractItemModel *models[NET_CARD_MAX]       = { 0 };
    int                 removeRows_[NET_CARD_MAX]  = { 0 };
    int                 selectedRows[NET_CARD_MAX] = { 0 };
    int                 preferredCards[NET_CARD_MAX];
    int                 m_has_net                  = (!!machine_has_flags_64(machineId, MACHINE_NIC_PRI)) | ((!!machine_has_flags_64(machineId, MACHINE_NIC_SEC)) << 1);

    for (uint8_t i = 0; i < NET_CARD_MAX; ++i) {
        sc[i]->removeRows();
        cbox_[i]       = findChild<QComboBox *>(QString("comboBoxNIC%1").arg(i + 1));
        const QVariant current = cbox_[i]->currentData();
        preferredCards[i] = current.isValid() ? current.toInt() : net_cards_conf[i].device_num;
        models[i]      = cbox_[i]->model();
        removeRows_[i] = models[i]->rowCount();
    }

    std::vector<Models::Batch> rows(models, models + NET_CARD_MAX);
    for (const auto &card : Models::Devices(network_card_getdevice, network_card_get_internal_name, network_card_available, 1)) {
        c = card.id;
        if (card.available && device_is_valid(card.dev, machineId)) {
            QString name = card.name;

            for (uint8_t i = 0; i < NET_CARD_MAX; ++i) {
                if ((c != 1) || (m_has_net & (1 << i))) {
                    if (i == 0 && c == 1 && m_has_net && machine_get_net_device(machineId)) {
                        name += QString(" (%1)").arg(DeviceConfig::DeviceName(machine_get_net_device(machineId), machine_get_net_device(machineId)->internal_name, 0));
                    }
                    int row = rows[i].add(name, c);
                    sc[i]->addDevice(card.dev, name);

                    if (c == preferredCards[i])
                        selectedRows[i] = row - removeRows_[i];
                }
            }
        }
    }

    for (uint8_t i = 0; i < NET_CARD_MAX; ++i) {
        const QSignalBlocker blocker(cbox_[i]);
        rows[i].commit();
        models[i]->removeRows(0, removeRows_[i]);
        cbox_[i]->setEnabled(models[i]->rowCount() > 1);
        cbox_[i]->setCurrentIndex(selectedRows[i]);
    }

    enableElements(ui);
}

void
SettingsNetwork::initializeHostOptions()
{
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        auto cbox       = findChild<QComboBox *>(QString("comboBoxNet%1").arg(i + 1));
        auto model      = cbox->model();
        Models::Batch typeRows(model);
        typeRows.add(tr("Null Driver"), NET_TYPE_NONE);
        typeRows.add(tr("SLiRP"), NET_TYPE_SLIRP);

        if (network_ndev > 1)
            typeRows.add(tr("PCap"), NET_TYPE_PCAP);

#ifdef HAS_VDE
        if (network_devmap.has_vde)
            typeRows.add(tr("VDE"), NET_TYPE_VDE);
#endif

#ifdef HAS_TAP
        if (network_devmap.has_tap)
            typeRows.add(tr("TAP"), NET_TYPE_TAP);
#endif

        typeRows.add(tr("Local Switch"), NET_TYPE_NLSWITCH);
#ifdef ENABLE_NET_NRSWITCH
        typeRows.add(tr("Remote Switch"), NET_TYPE_NRSWITCH);
#endif /* ENABLE_NET_NRSWITCH */
        typeRows.commit();

        cbox->setCurrentIndex(cbox->findData(net_cards_conf[i].net_type));

        int selectedRow = 0;

        if (network_ndev > 0) {
            QString currentPcapDevice = net_cards_conf[i].host_dev_name;
            cbox                      = findChild<QComboBox *>(QString("comboBoxIntf%1").arg(i + 1));
            model                     = cbox->model();
            Models::Batch intfRows(model);
            for (int c = 0; c < network_ndev; c++) {
                intfRows.add(tr(network_devs[c].description), c);
                scDevice[i]->addDevice(nullptr, tr(network_devs[c].description));
                if (QString(network_devs[c].device) == currentPcapDevice) {
                    selectedRow = c;
                }
            }
            intfRows.commit();
            cbox->setCurrentIndex(selectedRow);
        }

        auto *slirp_8023_rx = findChild<QCheckBox *>(QString("boxSlirp8023Rx%1").arg(i + 1));
        slirp_8023_rx->setChecked(net_cards_conf[i].slirp_8023_rx);
        findChild<QLineEdit *>(QString("lineSlirpTftp%1").arg(i + 1))->setText(net_cards_conf[i].slirp_tftp_path);
        auto *subnet_line = findChild<QLineEdit *>(QString("lineSlirpSubnet%1").arg(i + 1));
        if (subnet_line) {
            QString current = QString::fromUtf8(net_cards_conf[i].slirp_net);
            if (current.endsWith(".0"))
                current.chop(2);
            subnet_line->setText(current);
        }
        findChild<QLineEdit *>(QString("lineSlirpBoot%1").arg(i + 1))->setText(net_cards_conf[i].slirp_bootfile);

        if (net_cards_conf[i].net_type == NET_TYPE_VDE) {
#ifdef HAS_VDE
            QString currentVdeSocket = net_cards_conf[i].host_dev_name;
            auto    editline         = findChild<QLineEdit *>(QString("socketVDENIC%1").arg(i + 1));
            editline->setText(currentVdeSocket);
#else
            ;
#endif
#if defined(__unix__) || defined(__APPLE__)
        } else if (net_cards_conf[i].net_type == NET_TYPE_TAP) {
            QString currentTapDevice = net_cards_conf[i].host_dev_name;
            auto    editline         = findChild<QLineEdit *>(QString("bridgeTAPNIC%1").arg(i + 1));
            editline->setText(currentTapDevice);
#endif
        } else if (net_cards_conf[i].net_type == NET_TYPE_NLSWITCH) {
            auto *promisc_value = findChild<QCheckBox *>(QString("boxPromisc%1").arg(i + 1));
            promisc_value->setCheckState(net_cards_conf[i].promisc_mode == 1 ? Qt::CheckState::Checked : Qt::CheckState::Unchecked);
            auto *secret_value = findChild<QLineEdit *>(QString("secretSwitch%1").arg(i + 1));
            secret_value->setText(net_cards_conf[i].secret);
        } else if (net_cards_conf[i].net_type == NET_TYPE_NRSWITCH) {
            auto *hostname_value = findChild<QLineEdit *>(QString("hostnameSwitch%1").arg(i + 1));
            hostname_value->setText(net_cards_conf[i].nrs_hostname);
            auto *secret_value = findChild<QLineEdit *>(QString("secretSwitch%1").arg(i + 1));
            secret_value->setText(net_cards_conf[i].secret);
        }
    }
}

void
SettingsNetwork::on_comboIndexChanged(int index)
{
    if (index < 0)
        return;

    enableElements(ui);
    if (Settings::settings && Settings::settings->ports)
        Settings::settings->ports->updateDevicePortControls();
}

void
SettingsNetwork::on_pushButtonConf1_clicked()
{
    int   netCard = ui->comboBoxNIC1->currentData().toInt();
    auto *device  = network_card_getdevice(netCard);
    if (netCard == NET_INTERNAL) {
        device = machine_get_net_device(machineId);
        if (!machine_has_flags_64(machineId, MACHINE_NIC_SEC)) {
            net_card_cfg_changed[0] |= DeviceConfig::ConfigureDevice(device);
            return;
        }
    }
    net_card_cfg_changed[0] |= DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsNetwork::on_pushButtonConf2_clicked()
{
    int   netCard = ui->comboBoxNIC2->currentData().toInt();
    auto *device  = network_card_getdevice(netCard);
    if (netCard == NET_INTERNAL)
        device = machine_get_net_device(machineId);
    net_card_cfg_changed[1] |= DeviceConfig::ConfigureDevice(device, 2);
}

void
SettingsNetwork::on_pushButtonConf3_clicked()
{
    int   netCard = ui->comboBoxNIC3->currentData().toInt();
    auto *device  = network_card_getdevice(netCard);
    net_card_cfg_changed[2] |= DeviceConfig::ConfigureDevice(device, 3);
}

void
SettingsNetwork::on_pushButtonConf4_clicked()
{
    int   netCard = ui->comboBoxNIC4->currentData().toInt();
    auto *device  = network_card_getdevice(netCard);
    net_card_cfg_changed[3] |= DeviceConfig::ConfigureDevice(device, 4);
}

/* The dialog's accepted rules are kept here and written to the
   configuration only when the settings are saved; net_slirp.c reads them
   on initialization, so they apply after a hard reset. */
void
SettingsNetwork::on_pushButtonSlirpFwd1_clicked()
{
    SlirpForwardingDialog dlg(0, this);
    if (dlg.exec() == QDialog::Accepted) {
        slirp_fwd_new[0]     = dlg.rules();
        slirp_fwd_changed[0] = dlg.changed();
    }
}

void
SettingsNetwork::on_pushButtonSlirpFwd2_clicked()
{
    SlirpForwardingDialog dlg(1, this);
    if (dlg.exec() == QDialog::Accepted) {
        slirp_fwd_new[1]     = dlg.rules();
        slirp_fwd_changed[1] = dlg.changed();
    }
}

void
SettingsNetwork::on_pushButtonSlirpFwd3_clicked()
{
    SlirpForwardingDialog dlg(2, this);
    if (dlg.exec() == QDialog::Accepted) {
        slirp_fwd_new[2]     = dlg.rules();
        slirp_fwd_changed[2] = dlg.changed();
    }
}

void
SettingsNetwork::on_pushButtonSlirpFwd4_clicked()
{
    SlirpForwardingDialog dlg(3, this);
    if (dlg.exec() == QDialog::Accepted) {
        slirp_fwd_new[3]     = dlg.rules();
        slirp_fwd_changed[3] = dlg.changed();
    }
}

void
SettingsNetwork::on_slirpSubnetChanged(const QString &text)
{
    QLineEdit *line = qobject_cast<QLineEdit *>(sender());
    if (!line)
        return;

    // Find the companion status icon (labelSlirpSubnetStatusN)
    QString name = line->objectName();
    name.replace("lineSlirpSubnet", "labelSlirpSubnetStatus");
    QLabel *status = findChild<QLabel *>(name);

    if (text.isEmpty()) {
        line->setStyleSheet("");
        line->setToolTip(tr(kSlirpSubnetHelp));
        if (status) {
            status->clear();
            status->setToolTip("");
        }
        return;
    }

    QStringList parts = text.split('.');
    if (parts.size() != 3)
        return;

    int a = parts[0].toInt();
    int b = parts[1].toInt();
    int c = parts[2].toInt();

    bool hardError = (a == 127) ||
                     (a >= 224) ||
                     (a == 0 && b == 0 && c == 0);  // Technically should work
                                                    // but libslirp doesn't like it

    bool privateOk = (a == 10) ||                            // 10.0.0.0/8
                     (a == 172 && b >= 16 && b <= 31) ||     // 172.16.0.0/12
                     (a == 192 && b == 168) ||               // 192.168.0.0/16
                     // Documentation ranges in RFC 5737
                     (a == 192 && b == 0 && c == 2) ||       // 192.0.2.0/24
                     (a == 198 && b == 51 && c == 100) ||    // 198.51.100.0/24
                     (a == 203 && b == 0 && c == 113);       // 203.0.113.0/24

    QIcon icon;
    QString tip;
    QString styleSheet;

    if (hardError) {
        styleSheet = "QLineEdit { background-color: #ffcccc; color: black; }";
        tip = tr("Loopback (127.0.0.0/8), class D/E (224.0.0.0/3), and "
                 "this network (0.0.0.0/24) prefixes are not permitted.");
        icon = this->style()->standardIcon(QStyle::SP_MessageBoxCritical);
    } else if (!privateOk) {
        styleSheet = "QLineEdit { background-color: #fff3cd; color: black; }";
        tip = tr("This prefix is outside the private ranges (10.0.0.0/8, "
                 "172.16.0.0/12, 192.168.0.0/16).  Internet access may be impaired.");
        icon = this->style()->standardIcon(QStyle::SP_MessageBoxWarning);
    } else {
        styleSheet = "";
        tip = tr(kSlirpSubnetHelp);
        icon = QIcon();
    }

    line->setStyleSheet(styleSheet);
    line->setToolTip(tip);
    if (status) {
        status->setPixmap(icon.isNull() ? QPixmap() : icon.pixmap(16, 16));
        status->setToolTip(tip);
    }
}
