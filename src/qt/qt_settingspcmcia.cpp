/*
 * 86Box       A hypervisor and IBM PC system emulator.
 *
 *             The PCMCIA settings page: the PC Card controller (which one,
 *             and its settings), and the card
 *             in each of its sockets with that card's settings -- the card's
 *             own (Configure), and for a network card its link, as on the
 *             Network page.
 *
 * Authors:    Marcos Alves
 *
 *             Copyright 2026 Marcos Alves.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/thread.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/pcmcia.h>
}

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "qt_settingspcmcia.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_util.hpp"
#include "qt_defs.hpp"

/* The controller's bus: ISA (or a sidecar) for the CL-PD6722, PCI for the
   CL-PD6729; the internal one only on a machine that has its own. */
static bool
controllerAvailable(int machineId, int c)
{
    if (pcmcia_controller_is_internal(c))
        return machine_get_pcmcia_device(machineId) != nullptr;
    if (pcmcia_controller_is_pci(c))
        return machine_has_bus(machineId, MACHINE_BUS_PCI) > 0;
    return machine_has_bus(machineId, MACHINE_BUS_ISA | MACHINE_BUS_SIDECAR) > 0;
}

SettingsPcmcia::SettingsPcmcia(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);

    /* The PC Card bridge: none, one of pcmcia.c's controllers, each
       offered on a machine with its bus, or the machine's own. */
    auto *ctlRow = new QHBoxLayout;
    auto *ctlLabel = new QLabel(tr("PC Card bridge:"));
    controller          = new QComboBox;
    controllerConfigure = new QPushButton(tr("Configure"));
    controller->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    controller->setToolTip(tr("An Intel 82365SL-compatible PC Card (PCMCIA) controller with two sockets, "
                              "as found in laptops and on PC Card adapter cards.\n"
                              "DOS card and socket services, Windows 95/98 and Linux find it."));
    controller->addItem(tr("None"), -1);
    for (int c = 0; c < pcmcia_controller_count(); c++) {
        if (pcmcia_controller_is_internal(c))
            continue; /* listed by updateInternalItem(), only on a machine that has one */
        controller->addItem(DeviceConfig::DeviceName(pcmcia_controller_get_device(c),
                                                     pcmcia_controller_get_internal_name(c), 1),
                            c);
    }
    updateInternalItem(::machine);
    controller->setCurrentIndex(controller->findData(pcmcia_enabled ? pcmcia_controller_type : -1));
    ctlRow->addWidget(ctlLabel);
    ctlRow->addWidget(controller);
    ctlRow->addWidget(controllerConfigure);
    layout->addLayout(ctlRow);

    connect(controller, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        controllerCfgChanged = 0;
        updateState();
    });
    connect(controllerConfigure, &QPushButton::clicked, this, [this]() {
        if (controllerOn())
            controllerCfgChanged |= DeviceConfig::ConfigureDevice(controllerDevice());
    });

    /* One label width for both sockets, so their boxes line up whichever
       rows each shows. */
    const QStringList labels = { tr("Card:"), tr("Network:"), tr("Interface:") };
    int               labelWidth = 0;
    for (const auto &l : labels)
        labelWidth = qMax(labelWidth, QLabel(l).sizeHint().width());
    auto label = [labelWidth](const QString &text) {
        auto *l = new QLabel(text);
        l->setFixedWidth(labelWidth);
        return l;
    };

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        Socket &k = sock[s];

        k.group     = new QGroupBox(tr("Socket %1").arg(QChar('A' + s)));
        auto *form  = new QFormLayout(k.group);
        util::setupFormLayout(form);
        auto *row   = new QHBoxLayout;
        k.card      = new QComboBox;
        k.configure = new QPushButton(tr("Configure"));
        k.card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        row->addWidget(k.card);
        row->addWidget(k.configure);
        form->addRow(label(labels[0]), row);

        for (const auto &card : Models::Devices(pcmcia_card_get_device, pcmcia_card_get_internal_name, nullptr, 0)) {
            /* A CompactFlash card is inserted with its image from the status bar. */
            if (pcmcia_card_is_cf(card.id) && (card.id != pcmcia_card_type[s]))
                continue;
            /* A CardBus card goes only in a socket a CardBus controller owns. */
            if (!pcmcia_card_fits_socket(card.id, s) && (card.id != pcmcia_card_type[s]))
                continue;
            k.card->addItem(card.name, card.id);
        }
        k.card->setCurrentIndex(k.card->findData(pcmcia_card_type[s]));

        k.netLabel = label(labels[1]);
        k.netType  = new QComboBox;
        k.netType->addItem(tr("Null Driver"), NET_TYPE_NONE);
        k.netType->addItem("SLiRP", NET_TYPE_SLIRP);
        if (network_ndev > 1)
            k.netType->addItem("PCap", NET_TYPE_PCAP);
        int ti = k.netType->findData(pcmcia_net_type[s]);
        k.netType->setCurrentIndex((ti >= 0) ? ti : k.netType->findData(NET_TYPE_SLIRP));
        form->addRow(k.netLabel, k.netType);

        k.hostLabel = label(labels[2]);
        k.host      = new QComboBox;
        for (int c = 0; c < network_ndev; c++) {
            k.host->addItem(tr(network_devs[c].description), c);
            if (!strcmp(network_devs[c].device, pcmcia_net_host[s]))
                k.host->setCurrentIndex(k.host->count() - 1);
        }
        form->addRow(k.hostLabel, k.host);
        k.slirpFwd = new QPushButton(tr("Port Forwarding…"));
        form->addRow(QString(), k.slirpFwd);

        layout->addWidget(k.group);
        /* Sockets C and D only on a machine with a second controller (a
           docking station's): shown after the hard reset that makes it.
           Hidden, a socket keeps its setting. */
        k.group->setVisible(s < pcmcia_socket_count());

        connect(k.card, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) {
            sock[s].cfgChanged = 0;
            updateSocket(s);
        });
        connect(k.netType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) { updateSocket(s); });
        connect(k.configure, &QPushButton::clicked, this, [this, s]() {
            sock[s].cfgChanged |= DeviceConfig::ConfigureDevice(pcmcia_card_get_device(sock[s].card->currentData().toInt()), s + 1);
        });
        connect(k.slirpFwd, &QPushButton::clicked, this, [this, s]() {
            /* The PC Card sockets follow the four adapters of the
               Network settings in the forwarding rule numbering. */
            SlirpForwardingDialog dlg(NET_CARD_MAX + s, this);
            if (dlg.exec() == QDialog::Accepted) {
                fwdNew[s]     = dlg.rules();
                fwdChanged[s] = dlg.changed();
            }
        });
    }
    layout->addStretch();

    onCurrentMachineChanged(::machine);
}

void
SettingsPcmcia::onCurrentMachineChanged(int machineId)
{
    /* Another machine with its own controller: that one, as internal video
       is chosen for a machine that has it. The first call (the dialog
       opening) keeps the setting as it is. */
    const bool changedMachine = (this->machineId >= 0) && (this->machineId != machineId);

    this->machineId = machineId;
    if (changedMachine && (machine_get_pcmcia_device(machineId) != nullptr)) {
        /* The "Internal device" item is only listed for a machine that has
           one, so it has to be there before it can be chosen. */
        updateInternalItem(machineId);
        for (int i = 0; i < controller->count(); i++) {
            const int c = controller->itemData(i).toInt();
            if ((c >= 0) && pcmcia_controller_is_internal(c)) {
                controller->setCurrentIndex(i);
                break;
            }
        }
    }
    updateState();
}

/* "Internal device (the controller's own name)" right after None, as for
   internal video, and only on a machine with its own controller. */
void
SettingsPcmcia::updateInternalItem(int m)
{
    int internal = -1;
    for (int c = 0; c < pcmcia_controller_count(); c++)
        if (pcmcia_controller_is_internal(c))
            internal = c;

    const QSignalBlocker block(controller);
    const int            row = controller->findData(internal);
    const auto          *dev = (m >= 0) ? machine_get_pcmcia_device(m) : nullptr;

    if (dev == nullptr) {
        if (row >= 0) {
            const bool wasCurrent = (controller->currentIndex() == row);
            controller->removeItem(row);
            if (wasCurrent)
                controller->setCurrentIndex(controller->findData(-1));
        }
        return;
    }

    const QString name = tr("Internal device") +
                         QStringLiteral(" (%1)").arg(DeviceConfig::DeviceName(dev, dev->internal_name, 0));
    if (row >= 0)
        controller->setItemText(row, name);
    else
        controller->insertItem(1, name, internal);
}

/* The device the chosen controller is: for the internal one, the machine's. */
const struct _device_ *
SettingsPcmcia::controllerDevice() const
{
    const int c = controller->currentData().toInt();

    if (c < 0)
        return nullptr;
    if (pcmcia_controller_is_internal(c))
        return machine_get_pcmcia_device(machineId);
    return pcmcia_controller_get_device(c);
}

bool
SettingsPcmcia::controllerOn() const
{
    const int c = controller->currentData().toInt();

    return (c >= 0) && controllerAvailable(machineId, c);
}

void
SettingsPcmcia::updateState()
{
    /* Offer only the bridges whose bus the machine has; none if the
       chosen one is not. */
    updateInternalItem(machineId);
    auto *model = qobject_cast<QStandardItemModel *>(controller->model());
    for (int i = 0; i < controller->count(); i++) {
        const int  c  = controller->itemData(i).toInt();
        const bool ok = (c < 0) || controllerAvailable(machineId, c);
        if (auto *item = model ? model->item(i) : nullptr)
            item->setEnabled(ok);
    }
    if ((controller->currentData().toInt() >= 0) && !controllerOn())
        controller->setCurrentIndex(controller->findData(-1));

    controllerConfigure->setEnabled(controllerOn() && (controllerDevice() != nullptr) && device_has_config(controllerDevice()));

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        sock[s].group->setEnabled(controllerOn());
        updateSocket(s);
    }
}

void
SettingsPcmcia::updateSocket(int s)
{
    Socket    &k   = sock[s];
    const int  c   = k.card->currentData().toInt();
    const bool net = pcmcia_card_is_network(c);
    const bool cap = net && (k.netType->currentData().toInt() == NET_TYPE_PCAP);
    const bool slirp = net && (k.netType->currentData().toInt() == NET_TYPE_SLIRP);

    k.configure->setEnabled(pcmcia_card_has_config(c));
    k.netLabel->setVisible(net);
    k.netType->setVisible(net);
    k.hostLabel->setVisible(cap);
    k.host->setVisible(cap);
    k.slirpFwd->setVisible(slirp);
    updateUsbBus();
}

/* A USB card in a socket the controller has, with the controller chosen:
   the pages that list USB devices offer them from now on. */
void
SettingsPcmcia::updateUsbBus()
{
    int usb = 0;

    if (controllerOn()) {
        for (int s = 0; s < pcmcia_socket_count(); s++)
            usb |= pcmcia_card_is_usb(sock[s].card->currentData().toInt());
    }
    if (usb == pcmcia_usb_card_pending)
        return;

    pcmcia_usb_card_pending = usb;
    if (machineId >= 0)
        emit usbBusChanged(machineId);
}

/* The choice no longer applies once the dialog closes; the saved settings
   decide again. */
SettingsPcmcia::~SettingsPcmcia()
{
    pcmcia_usb_card_pending = -1;
}

int
SettingsPcmcia::hostIndex(int s) const
{
    return sock[s].host->currentData().isValid() ? sock[s].host->currentData().toInt() : -1;
}

/* The card in socket s is the same one but its settings (its own, or a
   network card's link) are not. */
bool
SettingsPcmcia::cardSettingsChanged(int s) const
{
    const int c       = sock[s].card->currentData().toInt();
    bool      changed = sock[s].cfgChanged;

    if (pcmcia_card_is_network(c)) {
        const int t = sock[s].netType->currentData().toInt();
        changed |= (t != pcmcia_net_type[s]);
        changed |= fwdChanged[s];
        if ((t == NET_TYPE_PCAP) && (hostIndex(s) >= 0))
            changed |= strcmp(network_devs[hostIndex(s)].device, pcmcia_net_host[s]) != 0;
    }
    return changed;
}

/* PC Cards are hot-pluggable, so with the same controller fitted
   before and after, a card put in, taken out, swapped or reconfigured is a
   soft change: save() hands it to the sockets as the PC Card icon does.
   Fitting, removing, changing or reconfiguring the controller (an ISA or a
   PCI card) takes a hard reset. */
int
SettingsPcmcia::changed()
{
    const bool on = controllerOn();

    if ((on != !!pcmcia_enabled) || (on && (controller->currentData().toInt() != pcmcia_controller_type)) ||
        (on && controllerCfgChanged))
        return SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET;
    if (!on)
        return 0;

    bool changed = false;
    for (int s = 0; s < PCMCIA_SOCKETS; s++)
        changed |= (sock[s].card->currentData().toInt() != pcmcia_card_type[s]) || cardSettingsChanged(s);
    if (!changed)
        return 0;

    /* The sockets are not running (the controller was fitted only in the
       saved settings so far): the next hard reset makes the cards anyway. */
    return pcmcia_slots_active() ? SETTINGS_CHANGED : (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET);
}

int
SettingsPcmcia::socketCard(int s) const
{
    return controllerOn() ? sock[s].card->currentData().toInt() : 0;
}

void
SettingsPcmcia::save(int soft)
{
    /* A soft change: what each socket gets, worked out before the settings
       below take the new values. */
    int  type[PCMCIA_SOCKETS];
    bool again[PCMCIA_SOCKETS];
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        type[s]  = sock[s].card->currentData().toInt();
        again[s] = (type[s] == pcmcia_card_type[s]) && (type[s] > 0) && cardSettingsChanged(s);
    }

    /* Write the port forwarding rules the dialog accepted, before the
       requests below (re-)attach a card whose SLiRP reads them. */
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        if (fwdChanged[s])
            SlirpForwardingDialog::writeRules(NET_CARD_MAX + s, fwdNew[s]);
        fwdChanged[s] = false;
    }

    pcmcia_enabled = controllerOn();
    if (pcmcia_enabled)
        pcmcia_controller_type = controller->currentData().toInt();
    controllerCfgChanged = 0;
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        pcmcia_net_type[s]  = sock[s].netType->currentData().toInt();
        if ((pcmcia_net_type[s] == NET_TYPE_PCAP) && (hostIndex(s) >= 0))
            snprintf(pcmcia_net_host[s], sizeof(pcmcia_net_host[s]), "%s", network_devs[hostIndex(s)].device);
        /* The incoming card reads these link settings when it goes in. */
        if (!soft)
            pcmcia_card_type[s] = type[s];
        else if (type[s] != pcmcia_card_type[s])
            pcmcia_request_card(s, type[s]);
        else if (again[s])
            pcmcia_request_reinsert(s);
    }
}
