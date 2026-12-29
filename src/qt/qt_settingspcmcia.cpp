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
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QVBoxLayout>

#include "qt_settings_completer.hpp"
#include "qt_settingspcmcia.hpp"
#include "qt_netlinkoptions.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_util.hpp"
#include "qt_defs.hpp"

SettingsPcmcia::SettingsPcmcia(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    tabs         = new QTabWidget;
    layout->addWidget(tabs);
    layout->setContentsMargins(0, 0, 0, 0);

    /* The PC Card bridge: none, the machine's own, or one of pcmcia.c's
       controllers whose bus the machine has. */
    auto *ctlTab    = new QWidget;
    auto *ctlLayout = new QVBoxLayout(ctlTab);
    auto *ctlRow    = new QHBoxLayout;
    auto *ctlLabel  = new QLabel(tr("PC Card bridge:"));
    controller          = new QComboBox;
    controllerConfigure = new QPushButton(tr("Configure"));
    controller->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    controller->setToolTip(tr("Intel 82365SL-compatible PC Card controllers, "
                              "as found in laptops and on PC Card adapter cards."));
    scController = new SettingsCompleter(controller, nullptr);
    updateInternalItem(::machine);
    controller->setCurrentIndex(qMax(0, controller->findData(pcmcia_controller_type)));
    ctlRow->addWidget(ctlLabel);
    ctlRow->addWidget(controller);
    ctlRow->addWidget(controllerConfigure);
    ctlLayout->addLayout(ctlRow);
    ctlLayout->addStretch();
    tabs->addTab(ctlTab, QIcon(":/settings/qt/icons/pcmcia_controller.ico"), tr("Controller"));

    connect(controller, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        controllerCfgChanged = 0;
        updateState();
    });
    connect(controllerConfigure, &QPushButton::clicked, this, [this]() {
        if (controllerOn())
            controllerCfgChanged |= DeviceConfig::ConfigureDevice(controllerDevice());
    });

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        Socket &k = sock[s];

        k.tab       = new QWidget(tabs);
        auto *tab   = new QVBoxLayout(k.tab);
        auto *row   = new QHBoxLayout;
        k.card      = new QComboBox;
        k.configure = new QPushButton(tr("Configure"));
        k.card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        scSockets[s] = new SettingsCompleter(k.card, nullptr);
        row->addWidget(new QLabel(tr("Card:")));
        row->addWidget(k.card);
        row->addWidget(k.configure);
        tab->addLayout(row);

        for (const auto &card : Models::Devices(pcmcia_card_get_device, pcmcia_card_get_internal_name, nullptr, 0)) {
            /* A CompactFlash card is inserted with its image from the status bar. */
            if (pcmcia_card_is_cf(card.id) && (card.id != pcmcia_card_type[s]))
                continue;
            k.card->addItem(card.name, card.id);
            scSockets[s]->addDevice(card.dev, card.name);
        }
        k.card->setCurrentIndex(k.card->findData(pcmcia_card_type[s]));
        k.wanted = pcmcia_card_type[s]; /* listed by updateCards() */

        /* A network card links as an adapter of the Network settings does:
           the NET_CARD_MAX + socket entry of net_cards_conf. */
        k.net = new NetLinkOptions(NET_CARD_MAX + s, k.tab);
        tab->addWidget(k.net);
        tab->addStretch();
        k.tab->hide(); /* shown by updateState() if the socket exists */

        connect(k.card, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, s](int) {
            sock[s].cfgChanged = 0;
            sock[s].wanted     = sock[s].card->currentData().toInt();
            updateSocket(s);
        });
        connect(k.configure, &QPushButton::clicked, this, [this, s]() {
            sock[s].cfgChanged |= DeviceConfig::ConfigureDevice(pcmcia_card_get_device(sock[s].card->currentData().toInt()), s + 1);
        });
    }

    onCurrentMachineChanged(::machine);
}

SettingsPcmcia::~SettingsPcmcia()
{
    /* The choice no longer applies once the dialog closes; the saved settings
       decide again. */
    pcmcia_usb_card_pending = -1;

    delete scController;
    for (uint8_t i = 0; i < PCMCIA_SOCKETS; ++i)
        delete scSockets[i];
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
        updateInternalItem(machineId);
        controller->setCurrentIndex(qMax(0, controller->findData(PCMCIA_CONTROLLER_INTERNAL)));
    }
    updateState();
}

/* The list of controllers for machine m, as the other device lists are: none
   and "Internal device (the controller's own name)" first, the latter only on
   a machine with its own controller, then the ones whose bus m has. */
void
SettingsPcmcia::updateInternalItem(int m)
{
    const QSignalBlocker block(controller);
    const int            current = controller->count() ? controller->currentData().toInt() : -1;
    const auto          *internal = (m >= 0) ? machine_get_pcmcia_device(m) : nullptr;

    controller->clear();
    scController->removeRows();
    for (const auto &card : Models::Devices(pcmcia_controller_get_device, pcmcia_controller_get_internal_name,
                                            pcmcia_controller_available, 1)) {
        if (!card.available)
            continue;
        if (card.id == PCMCIA_CONTROLLER_INTERNAL) {
            if (internal == nullptr)
                continue;
            controller->addItem(tr("Internal device") +
                                    QStringLiteral(" (%1)").arg(DeviceConfig::DeviceName(internal, internal->internal_name, 0)),
                                card.id);
        } else if ((card.id == PCMCIA_CONTROLLER_NONE) || device_is_valid(card.dev, m)) {
            controller->addItem(card.name, card.id);
            scController->addDevice(card.dev, card.name);
        }
    }
    controller->setCurrentIndex(qMax(0, controller->findData(current)));
}

/* The device the chosen controller is: for the internal one, the machine's. */
const struct _device_ *
SettingsPcmcia::controllerDevice() const
{
    const int c = controller->currentData().toInt();

    if (c == PCMCIA_CONTROLLER_NONE)
        return nullptr;
    if (c == PCMCIA_CONTROLLER_INTERNAL)
        return machine_get_pcmcia_device(machineId);
    return pcmcia_controller_get_device(c);
}

bool
SettingsPcmcia::controllerOn() const
{
    return controller->currentData().toInt() != PCMCIA_CONTROLLER_NONE;
}

void
SettingsPcmcia::updateState()
{
    updateInternalItem(machineId);
    controllerConfigure->setEnabled(controllerOn() && (controllerDevice() != nullptr) && device_has_config(controllerDevice()));

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        Socket    &k     = sock[s];
        const int  index = tabs->indexOf(k.tab);
        /* A and B always show, greyed out with no controller; C and D only
           with a dock behind the chosen one. */
        const bool shown = (s < 2) || (s < socketCount());

        if (shown && (index < 0))
            tabs->addTab(k.tab, QIcon(":/settings/qt/icons/pcmcia_socket.ico"), tr("Socket %1").arg(QChar('A' + s)));
        else if (!shown && (index >= 0)) {
            tabs->removeTab(index);
            k.tab->hide();
        }
        k.tab->setEnabled(controllerOn());
        updateCards(s);
        updateSocket(s);
    }
}

int
SettingsPcmcia::socketCount() const
{
    return (machineId >= 0) ? pcmcia_config_sockets(machineId, controller->currentData().toInt()) : 0;
}

/* The cards socket s can take with the chosen controller.  One that does not
   fit shows as none, and comes back if a controller that takes it is chosen
   again.  With no controller the list is left as it is. */
void
SettingsPcmcia::updateCards(int s)
{
    Socket &k = sock[s];

    if ((s >= socketCount()) && k.card->count())
        return;

    const QSignalBlocker block(k.card);
    const int            previous = k.card->count() ? k.card->currentData().toInt() : -1;

    k.card->clear();
    for (const auto &card : Models::Devices(pcmcia_card_get_device, pcmcia_card_get_internal_name, nullptr, 0)) {
        /* A CompactFlash card is inserted with its image from the status bar. */
        if (pcmcia_card_is_cf(card.id) && (card.id != pcmcia_card_type[s]))
            continue;
        if (!device_available(card.dev)) /* its ROMs are not there */
            continue;
        if ((s < socketCount()) &&
            !pcmcia_config_card_fits(card.id, s, machineId, controller->currentData().toInt()))
            continue;
        k.card->addItem(card.name, card.id);
    }
    k.card->setCurrentIndex(qMax(0, k.card->findData(k.wanted)));
    if (k.card->currentData().toInt() != previous)
        k.cfgChanged = 0;
}

/* What socket s is set to: a socket that is not there keeps what it had. */
int
SettingsPcmcia::cardToSave(int s) const
{
    return (s < socketCount()) ? sock[s].card->currentData().toInt() : sock[s].wanted;
}

/* A machine setting (a dock) may have changed what the machine has. */
void
SettingsPcmcia::refresh()
{
    updateState();
}

void
SettingsPcmcia::updateSocket(int s)
{
    Socket    &k = sock[s];
    const int  c = k.card->currentData().toInt();

    k.configure->setEnabled(pcmcia_card_has_config(c));
    k.net->setVisible(pcmcia_card_is_network(c));
    updateUsbBus();
}

/* A USB card in a socket the controller has, with the controller chosen:
   the pages that list USB devices offer them from now on. */
void
SettingsPcmcia::updateUsbBus()
{
    int usb = 0;

    for (int s = 0; s < socketCount(); s++)
        usb |= pcmcia_card_is_usb(sock[s].card->currentData().toInt());
    if (usb == pcmcia_usb_card_pending)
        return;

    pcmcia_usb_card_pending = usb;
    if (machineId >= 0)
        emit usbBusChanged(machineId);
}

/* The card in socket s is the same one but its settings (its own, or a
   network card's link) are not. */
bool
SettingsPcmcia::cardSettingsChanged(int s) const
{
    const int c       = sock[s].card->currentData().toInt();
    bool      changed = sock[s].cfgChanged;

    if (pcmcia_card_is_network(c))
        changed |= sock[s].net->changed();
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

    if ((on != (pcmcia_controller_type != PCMCIA_CONTROLLER_NONE)) ||
        (on && (controller->currentData().toInt() != pcmcia_controller_type)) ||
        (on && controllerCfgChanged))
        return SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET;
    if (!on)
        return 0;

    bool changed = false;
    for (int s = 0; s < socketCount(); s++)
        changed |= (cardToSave(s) != pcmcia_card_type[s]) || cardSettingsChanged(s);
    if (!changed)
        return 0;

    /* The sockets are not running (the controller was fitted only in the
       saved settings so far): the next hard reset makes the cards anyway. */
    return pcmcia_slots_active() ? SETTINGS_CHANGED : (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET);
}

int
SettingsPcmcia::socketCard(int s) const
{
    return (s < socketCount()) ? sock[s].card->currentData().toInt() : 0;
}

void
SettingsPcmcia::save(int soft)
{
    /* A soft change: what each socket gets, worked out before the settings
       below take the new values. */
    int  type[PCMCIA_SOCKETS];
    bool again[PCMCIA_SOCKETS];
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        type[s]  = cardToSave(s);
        again[s] = (s < socketCount()) && (type[s] == pcmcia_card_type[s]) && (type[s] > 0) && cardSettingsChanged(s);
    }

    pcmcia_controller_type = controller->currentData().toInt();
    controllerCfgChanged = 0;
    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        /* The incoming card reads these link settings when it goes in, and
           SLiRP the port forwarding rules written with them. */
        sock[s].net->save();
        if (!soft)
            pcmcia_card_type[s] = type[s];
        else if (type[s] != pcmcia_card_type[s])
            pcmcia_request_card(s, type[s]);
        else if (again[s])
            pcmcia_request_reinsert(s);
    }
}
