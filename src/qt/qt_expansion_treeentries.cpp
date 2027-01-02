/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Lists what the machine holds for the device tree.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_treecommon.hpp"
#include "qt_expansion_controls.hpp"
#include "qt_expansion_board.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QGroupBox>
#include <QSet>
#include <QSpinBox>
#include <QTabBar>
#include <QStandardItemModel>

#include <algorithm>
#include <iterator>
#include <tuple>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/cartridge.h>
#include <86box/char.h>
#include <86box/fdc_ext.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/gameport.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/pcmcia.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/video.h>
#include <86box/mem.h>
#include <86box/usb.h>
/* Defined in machine_table.c, declared by the Expansion page. */
const char *machine_chipset_description(int m);
}

#include "qt_deviceconfig.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_settings.hpp"
#include "qt_settingsexpansion.hpp"
#include "qt_settingsfloppycdrom.hpp"
#include "qt_settingsharddisks.hpp"
#include "qt_settingsports.hpp"
#include "qt_settingsmachine.hpp"

/* Last: they define the segment registers as macros. */
extern "C" {
#include "cpu.h"
}
#include "qt_memory_banks.hpp"

using Expansion::TreeCategory;
using Expansion::TreeEntry;
using namespace Expansion::Tree;

namespace {

void
categorize(TreeEntry &entry, const QByteArray &control)
{
    if (const auto *binding = Expansion::cardBinding(control)) {
        const auto style = Expansion::cardStyle(binding->kind);
        entry.categoryId = style.treeCategory;
        entry.icon       = icon(style.icon);
    } else if (control == Expansion::pciBridge || control == Expansion::isaRiser || control == Expansion::ibm5161) {
        entry.categoryId = TreeCategory::Bridges;
        entry.icon     = icon("isa_memory");
    } else {
        entry.categoryId = TreeCategory::Other;
        entry.icon     = icon("other_peripherals");
    }
}

QString
comboText(QWidget *page, const char *name)
{
    auto *combo = page->findChild<QComboBox *>(name);
    return combo ? combo->currentText() : QString();
}

}

QIcon
Expansion::Tree::icon(const char *name)
{
    if (name[0] == ':')
        return QIcon(QLatin1String(name));
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(QLatin1String(name)));
}

const Category *
Expansion::Tree::categoryOf(TreeCategory id)
{
    const auto *found = std::find_if(std::begin(categories), std::end(categories),
                                     [id](const Category &c) { return c.id == id; });
    return found == std::end(categories) ? nullptr : found;
}

const Category *
Expansion::Tree::portCategory(int device)
{
    return categoryOf(SettingsPorts::deviceFamily(char_get_device(device)).treeCategory);
}

QVector<Pointer>
Expansion::Tree::pointers(QWidget *window)
{
    QVector<Pointer> list;
    for (const bool tablet : { false, true }) {
        auto *combo = window->findChild<QComboBox *>(tablet ? "comboBoxTablet" : "comboBoxMouse");
        if (!combo || combo->currentData().toInt() <= 0)
            continue;
        const int       type   = combo->currentData().toInt();
        const device_t *device = tablet ? tablet_get_device(type) : mouse_get_device(type);
        if (!device)
            continue;
        list.append({ combo->currentText(), tablet, device->flags, (device->flags & DEVICE_COM) ? DeviceConfig::ConfiguredPort(device) : -1 });
    }
    return list;
}

QString
Expansion::Tree::placeName(int bus, int unit)
{
    if ((bus != HDD_BUS_IDE && bus != HDD_BUS_ATAPI) || unit == CHANNEL_NONE)
        return Harddrives::channelName(bus, unit);
    static const char *const roles[] = {
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Primary Master"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Primary Slave"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Secondary Master"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Secondary Slave"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Tertiary Master"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Tertiary Slave"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Quaternary Master"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Quaternary Slave"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Master"),
        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Slave"),
    };
    return ExpansionTreeBinding::tr("%1 · %2").arg(Harddrives::channelName(HDD_BUS_IDE, unit), ExpansionTreeBinding::tr(roles[unit < 8 ? unit : 8 + unit % 2]));
}

/* The slots of a board under the buses they are on, with any secondary
   board under the card that provides it. On a PCI machine the other buses
   hang off the PCI bus, as on the hardware: AGP behind the host bridge,
   ISA and EISA behind a bridge of their own. A VESA local bus and a Micro
   Channel stand beside it. A secondary board has no bridges of its own. */
void
ExpansionTreeBinding::addBoard(QVector<TreeEntry> &entries, int board, int parent)
{
    using Expansion::Bus;
    const auto &layout  = board ? page->children.at(board - 1) : page->layout;
    const int   id      = Settings::settings ? Settings::settings->currentMachine() : -1;
    const bool  pci     = board == 0 && id >= 0 && machine_has_bus(id, MACHINE_BUS_PCI);
    int         heading = HeadingRow - 100 * board;

    auto addHeading = [&](int under, const char *iconName, const QString &name, const QString &value = { },
                          TreeCategory category = TreeCategory::Uncategorized) {
        TreeEntry entry;
        entry.board  = board;
        entry.row    = heading--;
        entry.parent = under;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = value;
        entry.categoryId = category;
        entries.append(entry);
        return int(entries.size() - 1);
    };

    /* The bus a slot is on, as one of a few groups. */
    enum Group { GroupPci,
                 GroupAgp,
                 GroupIsa,
                 GroupEisa,
                 GroupVlb,
                 GroupMca,
                 GroupCount };
    auto groupOf = [](const Expansion::Slot &slot) {
        switch (slot.physical.bus) {
            case Bus::Agp:
                return GroupAgp;
            case Bus::Isa:
                return GroupIsa;
            case Bus::Eisa:
                return GroupEisa;
            case Bus::Vlb:
                return GroupVlb;
            case Bus::Mca:
                return GroupMca;
            default: /* PCI, PCI-X, PCIe and the AMR, CNR and ACR risers. */
                return GroupPci;
        }
    };
    const QString busNames[GroupCount] = { tr("PCI bus"), tr("AGP bus"), tr("ISA bus"),
                                           tr("EISA bus"), tr("VESA local bus"), tr("Micro Channel bus") };

    QVector<int> members[GroupCount];
    for (int i = 0; i < layout.connectors.size(); i++)
        members[groupOf(layout.connectors[i])].append(i);

    /* Where each group goes: the PCI bus first, then what hangs off it. */
    int node[GroupCount];
    std::fill(std::begin(node), std::end(node), -1);
    auto busNode = [&](int group, int under) {
        /* The slot type goes with the bus when all its slots share it. */
        QString common;
        for (int i : members[group]) {
            const auto type = Expansion::slotName(layout.connectors[i]);
            if (common.isNull())
                common = type;
            else if (common != type) {
                common.clear();
                break;
            }
        }
        node[group]              = addHeading(under, "isa_memory", busNames[group], common, TreeCategory::Bridges);
        entries[node[group]].bus = true;
        busRows.insert({ board, entries[node[group]].row });
    };

    /* The slots of a group under its bus, in the order of the board. */
    auto addSlots = [&](int group) {
        for (int i : members[group]) {
            const auto &slot = layout.connectors[i];
            TreeEntry   entry;
            entry.board            = board;
            entry.row              = FirstSlot + i;
            entry.parent           = node[group];
            entry.name             = entries[node[group]].value.isEmpty()
                ? tr("Slot %1 · %2").arg(layout.slotNumber(i)).arg(Expansion::slotName(slot))
                : tr("Slot %1").arg(layout.slotNumber(i));
            const _device_ *device = nullptr;
            entry.value            = slot.fixedCard.isEmpty() ? page->assignedName(slot.id, nullptr, &device) : slot.fixedCard;
            /* A slot that shares its opening with a card in the next one. */
            const int blocked = page->occupiedBay(slot);
            if (entry.value.isEmpty()) {
                entry.value = blocked ? tr("Empty · blocked by slot %1").arg(blocked) : tr("Empty");
                entry.empty = true;
                entry.icon  = icon("isa_memory");
            } else
                categorize(entry, page->assignments.value(slot.id).control);
            const int index = entries.size();
            entries.append(entry);
            const auto  control = page->assignments.value(slot.id).control;
            const auto *binding = Expansion::cardBinding(control);
            /* Numbered selectors carry the same one-based instance as the bus planners. */
            if (device)
                cardNodes.insert({ device, binding ? binding->instance : 0 }, index);
            if (!control.isEmpty() && slot.fixedCard.isEmpty())
                cardRows.insert({ board, entry.row });
            if (entry.empty && !blocked && slot.fixedCard.isEmpty()) {
                freeSlots[{ board, entries[node[group]].row }].append(entry.row);
                freeSlots[{ board, entry.row }].append(entry.row);
                emptySlots.append({ board, entry.row });
            }
            /* Until addDrives() finds a free place on it, such as on a CD-ROM
               interface, Add opens the page of its drives. */
            if (binding && entry.categoryId == TreeCategory::Storage)
                addOpens.insert({ board, entry.row }, { binding->kind == Expansion::CardKind::CdInterface ? "CD" : binding->kind == Expansion::CardKind::Floppy ? "Floppy" : "Disks" });

            /* Only the motherboard, or the riser it comes with, has cards
               that carry another board. */
            if (board == hostBoard() && !slot.id.isEmpty()) {
                const int child = page->hosts.indexOf(slot.id);
                if (child >= 0)
                    addBoard(entries, child + 1, index);
            }
        }
    };

    /* An entry's parent must come before it, so each bus is listed whole:
       the PCI bus with its host bridge and slots, then what hangs off it. */
    if (pci) {
        busNode(GroupPci, parent);
        const char *chipset = machine_chipset_description(id);
        const int   host    = addHeading(node[GroupPci], "machine", tr("Host bridge"),
                                         chipset ? QString::fromUtf8(chipset) : QString(), TreeCategory::Bridges);
        if (!members[GroupAgp].isEmpty()) {
            busNode(GroupAgp, host);
            addSlots(GroupAgp);
        }
        addSlots(GroupPci);
        if (!members[GroupIsa].isEmpty() || machine_has_bus(id, MACHINE_BUS_ISA)) {
            busNode(GroupIsa, addHeading(node[GroupPci], "isa_memory", tr("PCI-ISA bridge"), Expansion::chipsetParts(id).southbridge, TreeCategory::Bridges));
            addSlots(GroupIsa);
        }
        if (!members[GroupEisa].isEmpty()) {
            busNode(GroupEisa, addHeading(node[GroupPci], "isa_memory", tr("PCI-EISA bridge"), { }, TreeCategory::Bridges));
            addSlots(GroupEisa);
        }
    }
    for (int group = 0; group < GroupCount; group++) {
        if (node[group] < 0 && !members[group].isEmpty()) {
            busNode(group, parent);
            addSlots(group);
        }
    }

    if (board == 0) {
        for (int group = 0; group < GroupCount && systemNode == 0; group++) {
            if (node[group] >= 0)
                systemNode = node[group];
        }
        isaNode = node[GroupIsa] >= 0 ? node[GroupIsa] : systemNode;
    }
}

/* The memory sockets of the motherboard, filled the way the board view
   fills them. Each is a row of the page, after the slots. */
void
ExpansionTreeBinding::addMemory(QVector<TreeEntry> &entries, int parent)
{
    memoryRows.insert({ 0, MemoryRow });
    const auto &layout     = page->layout;
    const auto  population = page->memoryPopulation();
    QSet<int>   banks;
    for (int i = 0; i < layout.components.size(); i++) {
        const auto &part = layout.components[i];
        if (part.type != Expansion::Part::Memory)
            continue;
        QString label = part.label;
        if (part.kind == "ram_dip_socket") {
            const int bank = population.bank.value(i);
            if (bank && banks.contains(bank))
                continue;
            if (bank) {
                banks.insert(bank);
                label = tr("DRAM bank %1").arg(bank);
            }
        }
        QString type = part.kind.mid(4).toUpper().replace('_', ' ');
        if (part.kind == "ram_dimm" || part.kind == "ram_dimm168")
            type = tr("168-pin DIMM");
        else if (part.kind == "ram_simm72")
            type = tr("72-pin SIMM");
        else if (part.kind == "ram_simm30")
            type = tr("30-pin SIMM");
        else if (part.kind == "ram_dip_socket")
            type = tr("DIP");

        const int size = population.capacityKiB.value(i);
        TreeEntry entry;
        entry.row    = FirstSlot + int(layout.connectors.size()) + i;
        entry.parent = parent;
        entry.icon   = icon("memory_module");
        entry.name   = label.isEmpty() ? type : label;
        if (size) {
            const QString capacity = size % 1024 ? tr("%1 KB").arg(size) : tr("%1 MB").arg(size / 1024);
            entry.value            = label == type ? capacity : tr("%1 · %2").arg(capacity, type);
            entry.typeName         = tr("%1 · %2").arg(type, capacity);
            entry.categoryId = TreeCategory::Memory;
        } else {
            entry.value = label == type ? tr("Empty") : tr("Empty · %1").arg(type);
            entry.empty = true;
        }
        memoryRows.insert({ 0, entry.row });
        entries.append(entry);
    }
}

int
ExpansionTreeBinding::addOther(QVector<TreeEntry> &entries, TreeEntry entry, const char *target, int index)
{
    entry.row = OtherRow - others.size();
    others.append({ target, index });
    entries.append(entry);
    return int(entries.size() - 1);
}

int
ExpansionTreeBinding::addPort(QVector<TreeEntry> &entries, const TreeEntry &port, const TreeEntry &device, const Other &other)
{
    auto       entry = port;
    const auto add   = [&](const TreeEntry &row) {
        const int index    = addOther(entries, row, other.target, other.index);
        others.last()      = other;
        others.last().name = port.name;
        if (device.name.isEmpty())
            others.last().list.clear();
        return index;
    };
    if (device.name.isEmpty() && port.value.isEmpty()) {
        entry.value = tr("Empty");
        entry.empty = true;
    }
    const int index = add(entry);
    if (!device.name.isEmpty()) {
        entry        = device;
        entry.parent = index;
        add(entry);
        others.last().onPort = true;
    }
    return index;
}

/* Every port the machine has, with what is plugged into it or None: the
   keyboard and mouse ports, the serial and parallel ports turned on, and
   the game port. They hang off the ISA bus, as the chips behind them. */
void
ExpansionTreeBinding::addPorts(QVector<TreeEntry> &entries)
{
    auto      *window  = page->window();
    const int  id      = Settings::settings ? Settings::settings->currentMachine() : -1;
    const auto devices = pointers(window);
    auto       port    = [&](const QString &name, const char *iconName, const Other &other, const QString &device,
                             const char *deviceIcon, TreeCategory category) {
        TreeEntry entry, fitted;
        entry.parent    = isaNode;
        entry.icon      = icon(iconName);
        entry.name      = name;
        fitted.icon     = icon(deviceIcon);
        fitted.name     = device;
        fitted.categoryId = category;
        const int index = addPort(entries, entry, fitted, other);
        if (other.plug != PlugNone && other.plug != PlugLpt)
            inputPorts.append({ others.last(), iconName });
        return index;
    };
    const auto plug = [](const char *target, int kind, int number = 0, const QString &list = { }) {
        return Other { target, number, nullptr, nullptr, -1, -1, -1, kind, number, { }, list };
    };
    if (id < 0)
        return;

    /* The keyboard port, and the mouse beside it. */
    /* The connector is the one on the board: a PS/2 mouse port does not
       make the keyboard's a PS/2 one. */
    bool ps2 = machine_has_bus(id, MACHINE_BUS_PS2_PORTS);
    for (const auto &part : page->layout.components) {
        if (part.kind == "port_din")
            ps2 = false;
        else if (part.kind.startsWith("port_ps2"))
            ps2 = true;
    }
    QString keyboardPort = tr("Keyboard");
    bool    at           = false;
    if (machine_has_bus(id, MACHINE_BUS_CBUS))
        keyboardPort = tr("PC-98 keyboard port");
    else if (machine_has_flags(id, MACHINE_KEYBOARD))
        ps2 = false; // The machine's own.
    else if (ps2)
        keyboardPort = tr("PS/2 keyboard port");
    else if ((at = machine_has_bus(id, MACHINE_BUS_AT_KBD)))
        keyboardPort = tr("AT keyboard port");
    else if (machine_has_bus(id, MACHINE_BUS_XT_KBD))
        keyboardPort = tr("XT keyboard port");
    else if (machine_has_bus(id, MACHINE_BUS_HIL))
        keyboardPort = tr("HIL port");
    if (auto *keyboard = window->findChild<QComboBox *>("comboBoxKeyboard")) {
        /* A USB keyboard is on the USB, leaving the port free. */
        const auto *device = keyboard_get_device(keyboard->currentData().toInt());
        const bool  usb    = device && (device->flags & DEVICE_USB);
        const int   index  = port(keyboardPort, "input_devices", plug("Keyboard", keyboard->isEnabled() ? PlugKeyboard : PlugNone),
                                  usb ? QString() : keyboard->currentText(), "usb_keyboard", TreeCategory::Input);
        /* The two plugs differ, though the signals are the same. */
        if (device && !usb && ((ps2 && !(device->flags & DEVICE_PS2_KBC)) || (at && (device->flags & DEVICE_PS2_KBC))))
            entries[index].value = tr("Adapter");
    }

    /* The cassette port of the IBM PC and PCjr. */
    if (machine_has_bus(id, MACHINE_BUS_CASSETTE)) {
        auto *cassette = window->findChild<QCheckBox *>("checkBoxCassette");
        port(tr("Cassette port"), "cassette", { "StorageController", 0 },
             cassette && cassette->isChecked() ? tr("Cassette recorder") : QString(), "cassette", TreeCategory::Tape);
    }

    /* The cartridge slots of the PCjr and JX. Cartridges are changed from the
       Media menu, so these only show what is in them. */
    for (int i = 0; machine_has_cartridge(id) && i < CART_NUM; i++) {
        port(tr("Cartridge slot %1").arg(i + 1), "cartridge", { nullptr, 0 },
             QFileInfo(QString::fromUtf8(cart_fns[i])).fileName(), "cartridge", TreeCategory::Other);
    }

    constexpr auto mice = TreeCategory::Input;
    if (machine_has_bus(id, MACHINE_BUS_PS2_PORTS)) {
        QString mouse, list;
        for (const auto &d : devices) {
            if (d.flags & DEVICE_PS2_KBC) {
                mouse = d.name;
                list  = d.list();
            }
        }
        port(tr("PS/2 mouse port"), "input_devices", plug("Mouse", PlugMouse, 0, list), mouse, "usb_mouse", mice);
    }
    /* A mouse on a bus card, the HIL or a port of the machine's own. */
    for (const auto &d : devices) {
        if (d.flags & (DEVICE_COM | DEVICE_PS2_KBC | DEVICE_USB))
            continue;
        const QString name = (d.flags & DEVICE_HIL) ? tr("HIL port") : (d.flags & DEVICE_ISA) ? tr("Bus mouse")
                                                                                              : tr("Mouse port");
        port(name, "input_devices", plug(d.target(), PlugNone, 0, d.list()), d.name, d.icon(), mice);
    }

    if (auto *ports = window->findChild<SettingsPorts *>())
        ports->updatePortControls();
    for (const bool serial : { true, false }) {
        for (int i = 0; i < 4; i++) {
            auto *on     = window->findChild<QCheckBox *>(QString(serial ? "checkBoxSerial%1" : "checkBoxParallel%1").arg(i + 1));
            auto *device = window->findChild<QComboBox *>(QString(serial ? "comboBoxCom%1" : "comboBoxLpt%1").arg(i + 1));
            if (!on || !device || !on->isEnabled() || !on->isChecked())
                continue;
            QString      attached, list = device->objectName();
            TreeCategory category = TreeCategory::Uncategorized;
            QByteArray  attachedIcon = "other_peripherals";
            if (const int type = device->currentData().toInt(); type > 0) {
                attached = device->currentText();
                if (const auto *kind = portCategory(type)) {
                    category     = kind->id;
                    attachedIcon = kind->icon;
                }
            }
            for (const auto &d : devices) {
                if (serial && (d.flags & DEVICE_COM) && d.port == i) {
                    attached     = d.name;
                    category     = TreeCategory::Input;
                    attachedIcon = d.icon();
                    list         = d.list();
                }
            }
            const QString name  = (serial ? tr("COM%1") : tr("LPT%1")).arg(i + 1);
            const int     index = port(name, serial ? "serial_ports" : "parallel_ports",
                                       serial ? plug("Serial", PlugCom, i, list) : plug("Parallel", PlugLpt, i, list), attached, attachedIcon.constData(), category);
            entries[index].categoryId = TreeCategory::Ports;
            entries[index].typeName = (serial ? tr("Serial port (%1)") : tr("Parallel port (%1)")).arg(name);
            /* A network card on the port, which the Network page holds. */
            bool held = false;
            for (int n = 0; n < NET_CARD_MAX; n++) {
                auto       *nic  = window->findChild<QComboBox *>(QStringLiteral("comboBoxNIC%1").arg(n + 1));
                const auto *card = nic ? network_card_getdevice(nic->currentData().toInt()) : nullptr;
                if (!card || !(card->flags & (serial ? DEVICE_COM : DEVICE_LPT)) || DeviceConfig::ConfiguredPort(card, n + 1) != i)
                    continue;
                TreeEntry fitted;
                fitted.parent        = index;
                fitted.icon          = icon("network");
                fitted.name          = nic->currentText();
                fitted.categoryId = TreeCategory::Network;
                entries[index].value = QString();
                entries[index].empty = false;
                addOther(entries, fitted, "NIC", n);
                others.last().plug = serial ? PlugCom : PlugLpt;
                others.last().port = i;
                others.last().name = name;
                others.last().list = nic->objectName();
                /* Removed from the port as well, if alone on it. */
                if (attached.isEmpty())
                    others[OtherRow - entries[index].row].list = nic->objectName();
                held = true;
            }
            /* What holds it otherwise. */
            if (!held && attached.isEmpty() && !device->isEnabled() && device->count() > 1) {
                entries[index].value = tr("In use");
                entries[index].empty = false;
            }
            if (!serial)
                lptNodes.insert(i, index);
        }
    }

    /* The game port of the machine's own, or the one a joystick is on. */
    auto      *joystick = window->findChild<QComboBox *>("comboBoxJoystick0");
    const int  stick    = joystick ? joystick->currentData().toInt() : 0;
    const bool chosen   = stick > 0 && !joystick_get_usb_device(stick);
    if (chosen || machine_has_flags(id, MACHINE_GAMEPORT)) {
        port(tr("Game port"), "usb_gamepad", plug("Joystick", PlugGame, 0, "comboBoxJoystick0"), chosen ? joystick->currentText() : QString(),
             "usb_gamepad", TreeCategory::Input);
    } else {
        /* A joystick brings the port with it. */
        auto game = plug("Joystick", PlugGame);
        game.name = tr("Game port");
        inputPorts.append({ game, "usb_gamepad" });
    }
}

/* The USB host controller, the machine's own or a card's, with its root
   hub and what is plugged into it: a hub, mass storage, and a keyboard,
   mouse or tablet that is USB. Which port each is on is only known when
   the machine runs. */
void
ExpansionTreeBinding::addUsb(QVector<TreeEntry> &entries)
{
    auto     *window = page->window();
    const int id     = Settings::settings ? Settings::settings->currentMachine() : -1;
    if (id < 0)
        return;
    auto usbEntry = [&](int parent, const char *iconName, const QString &name, const QString &value,
                        const Other &other) {
        TreeEntry entry;
        entry.parent = parent;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = value;
        if (!value.isEmpty()) {
            entry.categoryId = TreeCategory::Usb;
            entry.typeName     = value;
        }
        const int index = addOther(entries, entry, other.target, 0);
        others.last()   = other;
        return index;
    };
    const Other usbPage { "Serial", 0, "tabUsb" };
    /* A device on it, and the list that holds it. */
    const auto onUsb = [](Other device, const QString &list) {
        device.list  = list;
        device.onUsb = true;
        return device;
    };
    Other       usbPlug = usbPage;
    usbPlug.plug        = PlugUsb;
    usbPlug.name        = tr("USB");

    /* The controller: the machine's own, else a card's. */
    int controller = -1;
    if (machine_has_bus(id, MACHINE_BUS_USB) || machine_has_flags(id, MACHINE_USB)) {
        controller                   = usbEntry(systemNode, "usb_port", tr("USB host controller"), tr("Onboard"), usbPage);
        entries[controller].typeName = tr("Onboard USB host controller");
    }
    auto *card = window->findChild<QComboBox *>("comboBoxUsbCard");
    if (controller < 0 && card && card->currentData().toInt() > 0) {
        controller = cardNodes.value({ usb_card_get_device(card->currentData().toInt()), 0 }, -1);
        if (controller < 0)
            controller = usbEntry(systemNode, "usb_port", tr("USB host controller"), card->currentText(), usbPage);
    }
    if (controller < 0)
        return;

    inputPorts.append({ usbPlug, "usb_port" });
    const int hub = usbEntry(controller, "usb_hub_4port", tr("Root hub"), { }, usbPage);
    /* Add on either offers the USB devices. */
    for (const int node : { controller, hub })
        addOpens.insert({ entries[node].board, entries[node].row }, usbPlug);
    for (int i = 1; i <= USB_HUB_MAX; ++i) {
        auto *combo = window->findChild<QComboBox *>(QStringLiteral("comboBoxUsbHub%1").arg(i));
        if (combo && combo->currentData().toInt() > 0)
            usbEntry(hub, "usb_hub_4port", tr("Hub %1").arg(i), combo->currentText(), onUsb(usbPage, combo->objectName()));
    }
    if (auto *combo = window->findChild<QComboBox *>("comboBoxUsbMsd"); combo && combo->currentData().toInt() > 0) {
        const int msd = usbEntry(hub, "usb_msd", tr("Mass storage"), combo->currentText(), onUsb(usbPage, combo->objectName()));
        /* Its drives hang under it. */
        cardNodes.insert({ usb_msd_get_device(combo->currentData().toInt()), 1 }, msd);
    }
    /* By what they are rather than how they connect, as the others. */
    auto input = [&](int index) {
        entries[index].categoryId = TreeCategory::Input;
    };
    if (auto *keyboard = window->findChild<QComboBox *>("comboBoxKeyboard")) {
        const auto *device = keyboard_get_device(keyboard->currentData().toInt());
        if (device && (device->flags & DEVICE_USB))
            input(usbEntry(hub, "usb_keyboard", tr("Keyboard"), keyboard->currentText(), { "Keyboard", 0 }));
    }
    if (auto *joystick = window->findChild<QComboBox *>("comboBoxJoystick0")) {
        const int type = joystick->currentData().toInt();
        if (type > 0 && joystick_get_usb_device(type))
            input(usbEntry(hub, "usb_gamepad", tr("Game controller"), joystick->currentText(), onUsb({ "Joystick", 0 }, joystick->objectName())));
    }
    for (int i = 1; i <= SOUND_CARD_MAX; i++) {
        auto       *sound  = window->findChild<QComboBox *>(QStringLiteral("comboBoxSoundCard%1").arg(i));
        const auto *device = sound ? sound_card_getdevice(sound->currentData().toInt()) : nullptr;
        if (device && (device->flags & DEVICE_USB)) {
            const int speaker             = usbEntry(hub, "sound", tr("Speaker"), sound->currentText(), onUsb({ "Audio", 0 }, sound->objectName()));
            entries[speaker].categoryId = TreeCategory::Sound;
        }
    }
    for (const auto &d : pointers(window)) {
        if (!(d.flags & DEVICE_USB))
            continue;
        input(usbEntry(hub, d.icon(), d.tablet ? tr("Tablet") : tr("Mouse"), d.name, onUsb({ d.target(), 0 }, d.list())));
    }
    /* How many ports are left is only known when the machine runs. */
    const int free      = usbEntry(hub, "usb_port", tr("USB port"), { }, usbPlug);
    entries[free].value = tr("Empty");
    entries[free].empty = true;
    addOpens.insert({ entries[free].board, entries[free].row }, usbPlug);
}

/* What the board has soldered on or a socket for, and no slot shows: the
   coprocessor, the built-in video, sound and network, and what is on the
   MIDI ports. */
void
ExpansionTreeBinding::addOnboard(QVector<TreeEntry> &entries)
{
    auto     *window = page->window();
    const int id     = Settings::settings ? Settings::settings->currentMachine() : -1;
    if (id < 0)
        return;
    auto device = [&](int parent, const char *iconName, const QString &name, const QString &value, const char *target,
                      TreeCategory category, int index = 0) {
        TreeEntry entry;
        entry.parent = parent;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = value.isEmpty() ? tr("Empty") : value;
        entry.empty  = value.isEmpty();
        if (!entry.empty)
            entry.categoryId = category;
        return addOther(entries, entry, target, index);
    };

    /* The coprocessors, if the board has a socket for one. */
    int cpu = 0;
    while (cpu < entries.size() && entries[cpu].row != CpuRow)
        cpu++;
    if (auto *fpu = window->findChild<QComboBox *>("comboBoxFPU"); fpu && fpu->count() > 0 && cpu < entries.size()) {
        /* One built into the processor is no part of its own. */
        const int type = fpu->currentData().toInt();
        if (type != FPU_INTERNAL && (type != FPU_NONE || fpu->count() > 1)) {
            device(cpu, "processor", tr("Coprocessor"), type == FPU_NONE ? QString() : fpu->currentText(), "CPU", TreeCategory::Processor);
            others.last().plug = PlugProcessor;
        }
    }
    if (auto *weitek = window->findChild<QCheckBox *>("checkBoxWeitek"); weitek && weitek->isEnabled() && cpu < entries.size()) {
        device(cpu, "processor", tr("Weitek socket"), weitek->isChecked() ? tr("Weitek coprocessor") : QString(), "CPU", TreeCategory::Processor);
        others.last().plug = PlugProcessor;
    }

    /* Built-in devices. One that a card stands in for is still there. */
    const auto builtIn = [&](bool has, const char *control, int internal, const _device_ *chip, const char *iconName,
                             const QString &name, const QString &generic, const char *target, TreeCategory category,
                             int index = 0) {
        auto *combo = window->findChild<QComboBox *>(control);
        if (!has || !combo)
            return;
        const bool    on    = combo->currentData().toInt() == internal;
        const QString value = chip ? DeviceConfig::DeviceName(chip, chip->internal_name, 0) : generic;
        const int     node  = device(systemNode, iconName, name, on ? value : tr("%1 (not in use)").arg(value), target, category, index);
        if (!on) {
            entries[node].empty = true;
            entries[node].categoryId = TreeCategory::Uncategorized;
        }
    };
    builtIn(machine_has_flags(id, MACHINE_VIDEO), "comboBoxVideo", VID_INTERNAL, machine_get_vid_device(id), "display",
            tr("Onboard video"), tr("Built-in video"), "Video", TreeCategory::Display);
    builtIn(machine_has_flags(id, MACHINE_SOUND), "comboBoxSoundCard1", SOUND_INTERNAL, machine_get_snd_device(id),
            "sound", tr("Onboard sound"), tr("Built-in sound"), "Audio", TreeCategory::Sound);
    builtIn(machine_has_flags(id, MACHINE_NIC_PRI), "comboBoxNIC1", NET_INTERNAL, machine_get_net_device(id), "network",
            tr("Onboard network"), tr("Built-in network"), "NIC", TreeCategory::Network);
    builtIn(machine_has_flags_64(id, MACHINE_NIC_SEC), "comboBoxNIC2", NET_INTERNAL, machine_get_net_device(id), "network",
            tr("Onboard network 2"), tr("Built-in network"), "NIC", TreeCategory::Network, 1);

    /* The built-in disk controllers are listed with their drives, see
       addDrives(), so only one that is not selected is missing. Index -1
       opens the page: 0 would go to the card that is selected instead. */
    if (Settings::settings->currentScsiCard(0) != SCSI_CARD_INTERNAL) {
        builtIn(machine_has_flags(id, MACHINE_SCSI), "comboBoxSCSI1", SCSI_CARD_INTERNAL, machine_get_scsi_device(id),
                "scsi_controllers", tr("Onboard SCSI"), tr("Built-in SCSI"), "SCSIController", TreeCategory::Storage, -1);
    }
    /* Many machines start theirs whatever is selected, and no flag tells
       which. The PC-98 always uses its own. */
    if (Settings::settings->currentFdc() != FDC_INTERNAL && !IS_ARCH(id, MACHINE_PC98)) {
        const int node = device(isaNode, "floppy_35", tr("Onboard floppy controller"),
                                tr("Not selected (may still be active)"), "StorageController", TreeCategory::Storage, -1);
        entries[node].empty      = true;
        entries[node].categoryId = TreeCategory::Uncategorized;
    }

    /* Which card the MIDI devices are on is only known when the machine runs. */
    for (const bool out : { true, false }) {
        auto *combo = window->findChild<QComboBox *>(out ? "comboBoxMidiOut" : "comboBoxMidiIn");
        if (!combo || combo->currentData().toInt() <= 0)
            continue;
        TreeEntry port, fitted;
        port.parent     = 0;
        port.icon       = icon("midi");
        port.name       = out ? tr("MIDI out") : tr("MIDI in");
        fitted.icon     = port.icon;
        fitted.name     = combo->currentText();
        fitted.categoryId = TreeCategory::Sound;
        addPort(entries, port, fitted, { "MidiOut", 0 });
    }
}

/* The PC Card bridge and its sockets, with the card in each. A bridge of
   the machine's own or on PCI sits on the first bus, one on ISA on the
   ISA bus. */
void
ExpansionTreeBinding::addPcmcia(QVector<TreeEntry> &entries)
{
    auto *bridge = page->window()->findChild<QComboBox *>("comboBoxPcmciaController");
    if (!bridge || !Settings::settings)
        return;
    const int type = bridge->currentData().toInt();
    if (type == PCMCIA_CONTROLLER_NONE)
        return;
    constexpr auto category = TreeCategory::Pcmcia;

    TreeEntry controller;
    controller.parent       = (type == PCMCIA_CONTROLLER_INTERNAL || (pcmcia_controller_get_device(type)->flags & DEVICE_PCI)) ? systemNode : isaNode;
    controller.icon         = icon("pcmcia");
    controller.name         = tr("PC Card bridge");
    controller.value        = bridge->currentText();
    controller.categoryId = category;
    const int parent        = addOther(entries, controller, "Pcmcia", 0);
    others.last().tab       = "tabPcmcia";

    for (int s = 0; s < pcmcia_controller_sockets(type); s++) {
        const int card = Settings::settings->currentPcmciaCard(s);
        TreeEntry socket;
        socket.parent = parent;
        socket.icon   = icon("pcmcia");
        socket.name   = tr("Socket %1").arg(QChar('A' + s));
        if (card > 0) {
            socket.value        = tr(pcmcia_card_get_name(card));
            socket.categoryId = category;
            if (pcmcia_card_is_network(card)) {
                socket.categoryId = TreeCategory::Network;
                socket.icon     = icon("network");
            } else if (pcmcia_card_is_scsi(card)) {
                socket.categoryId = TreeCategory::Storage;
                socket.icon     = icon("scsi_controllers");
            }
        } else {
            socket.value = tr("Empty");
            socket.empty = true;
        }
        const int node = addOther(entries, socket, "Pcmcia", s + 1);
        if (card > 0 && pcmcia_card_is_scsi(card))
            cardNodes.insert({ pcmcia_card_get_device(card), s + 1 }, node);
    }
}

/* Each drive under its controller: the card in a slot, the parallel port,
   or else a controller of the machine's own on its first bus. The free
   places of a controller are shown as well, and are where Add puts a drive. */
void
ExpansionTreeBinding::addDrives(QVector<TreeEntry> &entries)
{
    struct Place {
        int       group;
        int       bus;
        int       unit;
        TreeEntry entry;
        Other     other;
        bool      adapter = false; // On a parallel port by an adapter; tape drives need none.
    };
    Harddrives::ControllerGroups groups;
    QVector<Place>               places;
    auto                        *window = page->window();

    for (const auto &kind : categories) {
        if (!kind.view)
            continue;
        auto *view = window->findChild<DriveTreeView *>(kind.view);
        if (!view)
            continue;
        for (const auto &drive : view->drives()) {
            const int bus     = drive.data(DriveTreeView::DataBus).toInt();
            const int channel = drive.data(DriveTreeView::DataChannel).toInt();
            const int slot    = drive.data(DriveTreeView::DataSlot).toInt();
            TreeEntry entry;
            entry.icon         = drive.data(Qt::DecorationRole).value<QIcon>();
            entry.name         = drive.data().toString();
            entry.value        = drive.siblingAtColumn(1).data().toString();
            entry.categoryId = kind.id;
            /* These two lists show the image or the medium, not the model. */
            if (view->device() == DEV_CDROM)
                entry.value = SettingsFloppyCDROM::modelName(drive);
            else if (view->device() == DEV_HDD) {
                if (const auto model = SettingsHarddisks::modelName(drive); !model.isEmpty())
                    entry.value = entry.value.isEmpty() ? model : tr("%1 · %2").arg(model, entry.value);
            }
            if (entry.icon.isNull())
                entry.icon = icon(kind.icon);
            if (bus == HDD_BUS_IDE || bus == HDD_BUS_ATAPI)
                entry.name = placeName(bus, channel);
            else if (bus == HDD_BUS_LPT && !entry.value.isEmpty()) {
                entry.name = entry.value; // The port is just above it.
                entry.value.clear();
            }
            places.append({ groups.groupOf(bus, channel, view->device(), slot), bus, channel, entry,
                            { kind.target, 0, nullptr, kind.view, slot, bus, channel },
                            bus == HDD_BUS_LPT && view->device() != DEV_TAPE });
        }
    }
    /* The free places are those the drive pages offer for each bus. */
    QComboBox    diskBuses;
    QVector<int> buses { TAPE_BUS_FDC }; // Its floppy drives are fixed; tape drives go here.
    Harddrives::populateBuses(diskBuses.model());
    for (int i = 0; i < diskBuses.count(); i++) {
        /* A parallel port has its place among the ports, see addPorts(). */
        if (const int bus = diskBuses.itemData(i).toInt(); bus != HDD_BUS_LPT)
            buses.append(bus);
    }
    QSet<QPair<int, int>> seen; // IDE and ATAPI are two buses with the same places.
    for (const int bus : buses) {
        QStandardItemModel channels;
        channels.insertColumn(0);
        Harddrives::populateBusChannels(&channels, bus, Harddrives::busTrackClass);
        for (int i = 0; i < channels.rowCount(); i++) {
            const auto *channel = channels.item(i);
            if (!channel || !channel->isEnabled())
                continue;
            const int unit  = channel->data(Qt::UserRole).toInt();
            const int group = groups.groupOf(bus, unit);
            if (groups.unowned(group) || seen.contains({ group, unit }))
                continue;
            seen.insert({ group, unit });
            TreeEntry entry;
            entry.icon  = icon(bus == TAPE_BUS_FDC ? "floppy_35" : "hard_disk");
            entry.name  = placeName(bus, unit);
            entry.value = tr("Empty");
            entry.empty = true;
            places.append({ group, bus, unit, entry, { nullptr, 0, nullptr, nullptr, -1, bus, unit } });
        }
    }
    std::stable_sort(places.begin(), places.end(), [&](const Place &a, const Place &b) {
        const auto key = [&](const Place &p) {
            return std::make_tuple(groups.order(p.group), p.group, Harddrives::ControllerGroups::channelOrder(p.bus, p.unit));
        };
        return key(a) < key(b);
    });

    QHash<int, int> controllers; // Group -> entry index.
    for (const auto &place : places) {
        int parent = controllers.value(place.group, -1);
        if (parent < 0) {
            const auto *owner = groups.owner(place.group);
            const auto  card  = cardNodes.constFind({ owner, groups.ownerInstance(place.group) });
            const int   port  = place.bus == HDD_BUS_LPT && !place.adapter && !groups.unowned(place.group) ? lptNodes.value(place.unit & 3, -1) : -1;
            if (!groups.onboard(place.group) && card != cardNodes.cend())
                parent = *card;
            else if (port >= 0) {
                parent                = port;
                entries[parent].empty = false;
                entries[parent].value.clear();
            } else {
                TreeEntry   controller;
                const bool  lpt    = place.bus == HDD_BUS_LPT && owner == nullptr;
                const char *target = lpt ? "Parallel" : "StorageController";
                const int   index  = lpt ? place.unit & 3 : 1; // The port, or the first hard disk controller.
                controller.parent  = place.bus == TAPE_BUS_FDC ? isaNode : systemNode;
                if (lpt) {
                    controller.parent = lptNodes.value(index, systemNode);
                    if (controller.parent != systemNode) {
                        entries[controller.parent].empty = false;
                        entries[controller.parent].value.clear();
                    }
                }
                controller.icon = place.adapter && !groups.unowned(place.group) ? icon("storage_controllers")
                                                                                : Harddrives::controllerIcon(place.bus, groups.unowned(place.group));
                controller.name = groups.title(place.group);
                /* Drives left without their controller are on no bus. */
                if (groups.unowned(place.group))
                    controller.parent = 0;
                else if (!lpt || place.adapter)
                    controller.categoryId = TreeCategory::Storage;
                /* No setting turns off the IDE of the machine, but for a few
                   machines. That of a sound chip goes with the sound. */
                const int id = Settings::settings ? Settings::settings->currentMachine() : -1;
                if (id >= 0 && (place.bus == HDD_BUS_IDE || place.bus == HDD_BUS_ATAPI) && groups.onboard(place.group)
                    && (!owner || owner != machine_get_snd_device(id)) && !machine_has_flags_64(id, MACHINE_IDE_INTERNAL)) {
                    controller.value    = tr("Always on for this machine");
                    controller.typeName = controller.name;
                }
                parent = addOther(entries, controller, target, index);
            }
            controllers.insert(place.group, parent);
        }

        const auto node = qMakePair(entries[parent].board, entries[parent].row);
        if (place.entry.empty) {
            /* The first free place of a controller is the one Add takes on it. */
            if (!addOpens.contains(node) || addOpens.value(node).bus < 0)
                addOpens.insert(node, place.other);
        }
        auto entry   = place.entry;
        entry.parent = parent;
        const int at = addOther(entries, entry, place.other.target, 0);
        others.last() = place.other;
        if (entry.empty)
            addOpens.insert({ entries[at].board, entries[at].row }, place.other);
    }

    /* A card left without IDE channels says so, as it does in the lists of
       channels and when the settings are saved. */
    bus_owner_t    owners[IDE_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflictCount = 0;
    const int      owned         = Harddrives::idePlan(owners, conflicts, &conflictCount);
    for (int i = 0; i < conflictCount; i++) {
        const auto card = cardNodes.constFind({ conflicts[i].device, conflicts[i].instance });
        if (conflicts[i].onboard || card == cardNodes.cend())
            continue;
        auto &entry    = entries[*card];
        entry.typeName = entry.value;
        entry.value    = tr("%1 · %2").arg(entry.value, Harddrives::conflictText(i, owners, owned, conflicts, conflictCount));
    }
}

void
ExpansionTreeBinding::refresh()
{
    /* showBoard() shows the tabs and titles the group by the board. */
    tabs->hide();
    group->setTitle(tr("Devices"));

    others.clear();
    freeSlots.clear();
    busRows.clear();
    memoryRows.clear();
    cardRows.clear();
    addOpens.clear();
    emptySlots.clear();
    cardNodes.clear();
    lptNodes.clear();
    systemNode = isaNode = 0;
    inputPorts.clear();
    QVector<TreeEntry> entries;
    auto              *machine = page->window()->findChild<SettingsMachine *>();
    if (!machine)
        return;

    TreeEntry root;
    root.icon = icon("machine");
    root.name = comboText(machine, "comboBoxMachine");
    root.categoryId = TreeCategory::Motherboard;
    entries.append(root);

    TreeEntry cpu;
    cpu.row          = CpuRow;
    cpu.parent       = 0;
    cpu.icon         = icon("processor");
    cpu.name         = tr("Processor");
    cpu.value        = comboText(machine, "comboBoxCPU");
    cpu.categoryId = TreeCategory::Processor;
    if (const auto speed = comboText(machine, "comboBoxSpeed"); !speed.isEmpty())
        cpu.value += tr(" · %1 MHz").arg(speed);
    entries.append(cpu);

    TreeEntry memory;
    memory.row    = MemoryRow;
    memory.parent = 0;
    memory.icon   = icon("memory_module");
    memory.name   = tr("Memory");
    if (auto *ram = machine->findChild<QSpinBox *>("spinBoxRAM"))
        memory.value = ram->text();
    memoryTotal = memory.value;
    entries.append(memory);
    const int memoryNode = int(entries.size() - 1);
    addMemory(entries, memoryNode);
    /* Without a fitted socket the memory itself goes in the categories. */
    if (std::none_of(entries.cbegin() + memoryNode, entries.cend(),
                     [](const TreeEntry &entry) { return entry.hasCategory(); })) {
        entries[memoryNode].categoryId = TreeCategory::Memory;
    }

    addBoard(entries, 0, 0);

    /* A secondary board the machine supplies has no host slot. */
    for (int i = 0; i < page->hosts.size(); i++) {
        if (!page->hosts[i].isEmpty())
            continue;
        TreeEntry board;
        board.board     = i + 1;
        board.parent    = 0;
        board.icon      = icon("isa_memory");
        board.name      = tabs->tabText(i + 1);
        const int index = entries.size();
        entries.append(board);
        addBoard(entries, i + 1, index);
    }

    addOnboard(entries);
    addPorts(entries);
    addUsb(entries);
    addPcmcia(entries);
    addDrives(entries);
    /* Add plugs into a port that is still free. */
    for (const auto &entry : entries) {
        const auto other = entry.row <= OtherRow ? others.value(OtherRow - entry.row) : Other { };
        if (entry.empty && other.plug != PlugNone)
            addOpens.insert({ entry.board, entry.row }, other);
    }

    tree->setEntries(entries);
    if (!keepsSelection(page->currentRow()))
        tree->select(page->active, page->currentRow());
    updateButtons();
}
