/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Binds the device tree to the Expansion settings page.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_treebinding.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <QGroupBox>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

extern "C" {
#include <86box/86box.h>
#include <86box/machine.h>
#include <86box/device.h>
#include <86box/hdd.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/pcmcia.h>
#include <86box/mem.h>
#include <86box/usb.h>
/* Defined in machine_table.c, declared by the Expansion page. */
const char *machine_chipset_description(int m);
}

#include "qt_drivetreeview.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_settings.hpp"
#include "qt_settingsexpansion.hpp"
#include "qt_settingsmachine.hpp"

using Expansion::TreeEntry;

namespace {

/* Rows of SettingsExpansion, see qt_expansion_treebinding.hpp. */
constexpr int CpuRow    = 0;
constexpr int MemoryRow = 1;
constexpr int FirstSlot = 2;

/* Rows of the buses and bridges, which the page has no row for: they
   select nothing. Each board counts down from its own hundred. */
constexpr int HeadingRow = -1000;

/* Rows of the ports and drives, which other pages edit: OtherRow - n is
   entry n of ExpansionTreeBinding::others. */
constexpr int OtherRow = -100000;

QIcon
icon(const char *name)
{
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(QLatin1String(name)));
}

struct Category {
    const char *prefix; // Control name, or its start for numbered controls.
    const char *name;
    const char *icon;
};

/* Device categories, named after the settings pages that edit them.
   Device controls are the ones SettingsExpansion assigns to slots. */
const Category categories[] = {
    { "comboBoxVideo",       QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "checkBoxVoodoo",      QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "checkBoxPOSTCard",    QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Other peripherals"),   "diagnostics"         },
    { "checkBoxPowerVR",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "checkBox8514",        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "checkBoxXga",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "checkBoxDa2",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display"),             "display"             },
    { "comboBoxSoundCard",   QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound"),               "sound"               },
    { "checkBoxMPU401",      QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound"),               "midi"                },
    { "captureCard",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Video capture"),       "record"              },
    { "comboBoxNIC",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Network"),             "network"             },
    { "comboBoxHD",          QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "storage_controllers" },
    { "comboBoxCDInterface", QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "cdrom"               },
    { "comboBoxSCSI",        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "scsi_controllers"    },
    { "comboBoxFD",          QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Storage controllers"), "floppy_35"           },
    { "comboBoxUsbCard",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "USB"),                 "usb_port"            },
    { "comboBoxMemExpCard",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Memory"),              "memory_module"       },
    { "comboBoxRTC",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"),   "clock_card"          },
    { "comboBoxIsaRomCard",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"),   "isa_rom"             },
    { "dec21150",            QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"),   "isa_memory"          },
    { "isa_riser",           QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"),   "isa_memory"          },
    { "ibm_5161",            QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Buses and bridges"),   "isa_memory"          },
};

void
categorize(TreeEntry &entry, const QByteArray &control)
{
    for (const auto &c : categories) {
        if (control.startsWith(c.prefix)) {
            entry.category     = ExpansionTreeBinding::tr(c.name);
            entry.icon         = icon(c.icon);
            entry.categoryIcon = entry.icon;
            return;
        }
    }
    entry.category = ExpansionTreeBinding::tr("Other peripherals");
    entry.icon     = icon("other_peripherals");
}

/* The drive lists, as the drive pages name them, and the category of
   their drives. */
struct DrivePage {
    const char *view;
    const char *target; // Of Settings::showManagerProperty().
    const char *category;
    const char *icon;
};
const DrivePage drivePages[] = {
    { "treeView",       "Disks",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Hard disks"),      "hard_disk"               },
    { "treeViewFloppy", "Floppy", QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Floppy drives"),   "floppy_35"               },
    { "treeViewCDROM",  "CD",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "CD-ROM drives"),   "cdrom"                   },
    { "treeViewRDisk",  "RDisk",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Removable disks"), "other_removable_devices" },
    { "treeViewMO",     "MO",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "MO drives"),       "mo"                      },
    { "treeViewTape",   "Tape",   QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Tape drives"),     "tape"                    },
};

/* The pages that add to a category of the category view. The categories
   of cards add a card to the first empty slot instead. */
struct CategoryPage {
    const char *category;
    const char *target;        // Of Settings::showManagerProperty(),
    const char *tab = nullptr; // and the tab to open.
};
const CategoryPage categoryPages[] = {
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Hard disks"), "Disks" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Floppy drives"), "Floppy" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "CD-ROM drives"), "CD" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Removable disks"), "RDisk" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "MO drives"), "MO" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Tape drives"), "Tape" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "USB"), "Serial", "tabUsb" },
    { QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Ports (COM & LPT)"), "Serial" },
};

QString
comboText(QWidget *page, const char *name)
{
    auto *combo = page->findChild<QComboBox *>(name);
    return combo ? combo->currentText() : QString();
}

}

ExpansionTreeBinding::ExpansionTreeBinding(SettingsExpansion *page)
    : QObject(page)
    , page(page)
{
    /* The board view keeps working hidden: it still computes the details
       shown beside the tree. The tree takes the place of its canvas, and
       the board tabs become tree nodes. */
    auto *canvas = page->findChild<QScrollArea *>("expansionCanvas");
    tabs         = page->tabs;
    group        = page->boardGroup;
    tree         = new Expansion::DeviceTree(group);
    if (group) {
        if (auto *layout = qobject_cast<QVBoxLayout *>(group->layout())) {
            layout->addWidget(tree, 1);
            add = new QPushButton(tr("&Add…"), group);
            add->setObjectName("expansionTreeAdd");
            tree->footer()->insertWidget(0, add);
            connect(add, &QPushButton::clicked, this, &ExpansionTreeBinding::addDevice);
        }
    }
    if (canvas)
        canvas->hide();

    tree->navigate = [this](int board, int row) {
        show(board, row);
        updateAdd();
    };
    tree->activate = [this](int board, int row) {
        const bool machine = board == 0 && row == -1;
        const auto other   = row <= OtherRow ? others.value(OtherRow - row) : Other { };
        if (row < 0 && !machine && !other.target)
            return false; // A bus or a heading.
        QTimer::singleShot(0, this, [this, board, row, machine, other] {
            /* Not if another node was selected since. */
            int nowBoard = -1, nowRow = -1;
            if (!tree->current(nowBoard, nowRow) || nowBoard != board || nowRow != row)
                return;
            show(board, row);
            if (row >= 0)
                this->page->editRow(row);
            else if (machine) {
                if (auto *button = this->page->findChild<QPushButton *>("expansionMachine"))
                    button->click();
            } else
                open(other);
        });
        return true;
    };
    tree->contextMenu = [this](int board, int row, const QPoint &pos) {
        show(board, row);
        this->page->showSlotContextMenu(row, pos);
    };
}

/* Opens the page of an entry that another page edits. */
void
ExpansionTreeBinding::open(const Other &other)
{
    if (!other.target || !Settings::settings)
        return;
    Settings::settings->showManagerProperty(other.target, other.index);
    /* A page with tabs opens on the one asked for. */
    if (other.tab) {
        if (auto *tab = page->window()->findChild<QWidget *>(other.tab)) {
            for (auto *up = tab->parentWidget(); up; up = up->parentWidget()) {
                if (auto *tabs = qobject_cast<QTabWidget *>(up)) {
                    tabs->setCurrentWidget(tab);
                    break;
                }
            }
        }
    }
    /* The drive pages list the drives under their controllers. */
    if (other.view) {
        if (auto *view = page->window()->findChild<DriveTreeView *>(other.view))
            view->setCurrentDrive(view->driveInSlot(other.drive));
    }
}

/* Add works on a bus with a free slot, an empty slot, and, later, a
   storage controller; on anything else it is greyed out. */
void
ExpansionTreeBinding::updateAdd()
{
    if (!add)
        return;
    int        board = 0, row = -1;
    const bool any  = tree->current(board, row);
    const auto node = qMakePair(board, row);
    add->setEnabled(any && (!freeSlots.value(node).isEmpty() || toDo.contains(node) || addOpens.contains(node) || categoryPage() >= 0 || !categoryToDo().isEmpty() || cardCategory()));
}

/* The page that adds to the selected category heading, if it has one. */
int
ExpansionTreeBinding::categoryPage() const
{
    const auto category = tree->currentCategory();
    for (int i = 0; i < int(std::size(categoryPages)); i++) {
        if (!category.isEmpty() && category == tr(categoryPages[i].category))
            return i;
    }
    return -1;
}

/* A category whose devices go on more than one kind of port: which one is
   for the user to say, still to do. */
QString
ExpansionTreeBinding::categoryToDo() const
{
    if (tree->currentCategory() == tr("Input devices"))
        return tr("Adding input devices here: to do");
    return { };
}

/* Whether the selected heading is a category of cards, with a slot free. */
bool
ExpansionTreeBinding::cardCategory() const
{
    const auto category = tree->currentCategory();
    if (category.isEmpty() || emptySlots.isEmpty())
        return false;
    for (const auto &c : categories) {
        if (category == tr(c.name))
            return true;
    }
    return false;
}

void
ExpansionTreeBinding::addDevice()
{
    int board = 0, row = -1;
    if (!tree->current(board, row))
        return;
    const auto node = qMakePair(board, row);
    if (const auto free = freeSlots.value(node); !free.isEmpty()) {
        /* The card picker of the first free slot. */
        const int slot = free.first();
        show(board, slot);
        page->editRow(slot);
        return;
    }
    if (const int c = categoryPage(); c >= 0) {
        open({ categoryPages[c].target, 0, categoryPages[c].tab });
        return;
    }
    if (const auto opens = addOpens.constFind(node); opens != addOpens.cend()) {
        open(*opens);
        return;
    }
    if (cardCategory()) {
        /* A slot of the motherboard before one behind a bridge. */
        auto slot = emptySlots.first();
        for (const auto &empty : emptySlots) {
            if (empty.first == hostBoard()) {
                slot = empty;
                break;
            }
        }
        show(slot.first, slot.second);
        page->editRow(slot.second);
        return;
    }
    if (const auto todo = toDo.value(node, categoryToDo()); !todo.isEmpty()) {
        QMenu menu;
        menu.addAction(todo)->setEnabled(false);
        menu.exec(add->mapToGlobal(QPoint(0, add->height())));
    }
}

/* The board whose slots take the cards: the motherboard, or the riser that
   the machine comes with. */
int
ExpansionTreeBinding::hostBoard() const
{
    return page->layout.riser ? 1 : 0;
}

void
ExpansionTreeBinding::show(int board, int row)
{
    if (board < 0 || board >= tabs->count())
        return;
    /* Showing another board rebuilds the page and the tree, and a row the
       page has none for shows the board: keep the row asked for selected. */
    echo = false;
    if (board != page->active)
        tabs->setCurrentIndex(board);
    page->selectRow(row < 0 ? -1 : row);
    echo = true;
    tree->select(board, row);
    updateAdd();
}

void
ExpansionTreeBinding::selected(int row)
{
    if (!echo)
        return;
    /* A secondary board in a slot is shown as that slot's card. */
    if (row < 0 && page->active > 0) {
        const auto &host       = page->hosts.value(page->active - 1);
        const int   parent     = hostBoard();
        const auto &connectors = parent ? page->children.first().connectors : page->layout.connectors;
        for (int i = 0; !host.isEmpty() && i < connectors.size(); i++) {
            if (connectors[i].id == host) {
                tree->select(0, FirstSlot + i);
                updateAdd();
                return;
            }
        }
    }
    tree->select(page->active, row);
    updateAdd();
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
                          const QString &category = { }) {
        TreeEntry entry;
        entry.board  = board;
        entry.row    = heading--;
        entry.parent = under;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = value;
        if (!category.isEmpty()) {
            entry.category     = category;
            entry.categoryIcon = entry.icon;
        }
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
        node[group] = addHeading(under, "isa_memory", busNames[group], common);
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
            if (entry.value.isEmpty()) {
                entry.value = tr("Empty");
                entry.empty = true;
                entry.icon  = icon("isa_memory");
            } else
                categorize(entry, page->assignments.value(slot.id).control);
            const int index = entries.size();
            entries.append(entry);
            if (device && !cardNodes.contains(device))
                cardNodes.insert(device, index);
            if (entry.empty && slot.fixedCard.isEmpty()) {
                freeSlots[{ board, entries[node[group]].row }].append(entry.row);
                freeSlots[{ board, entry.row }].append(entry.row);
                emptySlots.append({ board, entry.row });
            }
            if (entry.category == tr("Storage controllers"))
                toDo.insert({ board, entry.row }, tr("Adding drives here: to do"));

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
        addHeading(node[GroupPci], "machine", tr("Host bridge"), chipset ? QString::fromUtf8(chipset) : QString(),
                   tr("Buses and bridges"));
        addSlots(GroupPci);
        if (!members[GroupAgp].isEmpty()) {
            busNode(GroupAgp, node[GroupPci]);
            addSlots(GroupAgp);
        }
        if (!members[GroupIsa].isEmpty() || machine_has_bus(id, MACHINE_BUS_ISA)) {
            busNode(GroupIsa, addHeading(node[GroupPci], "isa_memory", tr("PCI-ISA bridge"), { }, tr("Buses and bridges")));
            addSlots(GroupIsa);
        }
        if (!members[GroupEisa].isEmpty()) {
            busNode(GroupEisa, addHeading(node[GroupPci], "isa_memory", tr("PCI-EISA bridge"), { }, tr("Buses and bridges")));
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
    toDo.insert({ 0, MemoryRow }, tr("Adding memory here: to do"));
    const auto &layout = page->layout;
    const auto  sizes  = page->memoryCapacities();

    QString bank;
    for (int i = 0; i < layout.components.size(); i++) {
        const auto &part = layout.components[i];
        if (part.type != Expansion::Part::Memory)
            continue;
        /* The chips of a DIP bank, labelled "bank · chip", are one row. */
        QString label = part.label;
        if (part.kind == "ram_dip_socket" && label.contains(QStringLiteral(" · "))) {
            label = label.section(QStringLiteral(" · "), 0, 0);
            if (label == bank)
                continue;
            bank = label;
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

        const int size = sizes.value(i);
        TreeEntry entry;
        entry.row    = FirstSlot + int(layout.connectors.size()) + i;
        entry.parent = parent;
        entry.icon   = icon("memory_module");
        entry.name   = label.isEmpty() ? type : label;
        if (size) {
            const QString capacity = size % 1024 ? tr("%1 KB").arg(size) : tr("%1 MB").arg(size / 1024);
            entry.value            = label == type ? capacity : tr("%1 · %2").arg(capacity, type);
            entry.typeName         = tr("%1 · %2").arg(type, capacity);
            entry.category         = tr("Memory");
            entry.categoryIcon     = entry.icon;
        } else {
            entry.value = label == type ? tr("Empty") : tr("Empty · %1").arg(type);
            entry.empty = true;
        }
        toDo.insert({ 0, entry.row }, tr("Adding memory here: to do"));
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

/* A pointing device chosen on the Input page, and the serial port it
   takes, if any. */
struct Pointer {
    QString     name;
    const char *target; // Of Settings::showManagerProperty().
    uint32_t    flags;
    int         port = -1;
};

static QVector<Pointer>
pointers(QWidget *window)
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
        Pointer pointer { combo->currentText(), tablet ? "Tablet" : "Mouse", device->flags };
        if (device->flags & DEVICE_COM) {
            device_context(device);
            pointer.port = device_get_config_int("port");
            device_context_restore();
        }
        list.append(pointer);
    }
    return list;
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
    auto       port    = [&](const QString &name, const char *iconName, const QString &device, const char *target,
                             int index, const QString &category = { }) {
        TreeEntry entry;
        entry.parent = isaNode;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = device.isEmpty() ? tr("None") : device;
        if (!device.isEmpty() && !category.isEmpty()) {
            entry.category     = category;
            entry.categoryIcon = entry.icon;
            entry.typeName     = device;
        }
        return addOther(entries, entry, target, index);
    };
    if (id < 0)
        return;

    /* The keyboard port, and the mouse beside it. */
    QString keyboardPort = tr("Keyboard");
    if (machine_has_bus(id, MACHINE_BUS_PS2_PORTS))
        keyboardPort = tr("PS/2 keyboard port");
    else if (machine_has_bus(id, MACHINE_BUS_AT_KBD))
        keyboardPort = tr("AT keyboard port");
    else if (machine_has_bus(id, MACHINE_BUS_XT_KBD))
        keyboardPort = tr("XT keyboard port");
    else if (machine_has_bus(id, MACHINE_BUS_HIL))
        keyboardPort = tr("HIL port");
    if (auto *keyboard = window->findChild<QComboBox *>("comboBoxKeyboard")) {
        /* A USB keyboard is on the USB, leaving the port free. */
        const auto *device = keyboard_get_device(keyboard->currentData().toInt());
        const bool  usb    = device && (device->flags & DEVICE_USB);
        port(keyboardPort, "input_devices", usb ? QString() : keyboard->currentText(), "Keyboard", 0,
             tr("Input devices"));
    }

    /* The cassette port of the IBM PC and PCjr. */
    if (machine_has_bus(id, MACHINE_BUS_CASSETTE)) {
        auto *cassette = window->findChild<QCheckBox *>("checkBoxCassette");
        port(tr("Cassette port"), "cassette", cassette && cassette->isChecked() ? tr("Cassette recorder") : QString(),
             "StorageController", 0, tr("Tape drives"));
    }

    const QString mice = tr("Input devices");
    if (machine_has_bus(id, MACHINE_BUS_PS2_PORTS)) {
        QString mouse;
        for (const auto &d : devices) {
            if (d.flags & DEVICE_PS2_KBC)
                mouse = d.name;
        }
        port(tr("PS/2 mouse port"), "input_devices", mouse, "Mouse", 0, mice);
    }
    /* A mouse on a bus card, the HIL or a port of the machine's own. */
    for (const auto &d : devices) {
        if (d.flags & (DEVICE_COM | DEVICE_PS2_KBC | DEVICE_USB))
            continue;
        const QString name = (d.flags & DEVICE_HIL) ? tr("HIL port") : (d.flags & DEVICE_ISA) ? tr("Bus mouse")
                                                                                              : tr("Mouse port");
        port(name, "input_devices", d.name, d.target, 0, mice);
    }

    for (const bool serial : { true, false }) {
        for (int i = 0; i < 4; i++) {
            auto *on     = window->findChild<QCheckBox *>(QString(serial ? "checkBoxSerial%1" : "checkBoxParallel%1").arg(i + 1));
            auto *device = window->findChild<QComboBox *>(QString(serial ? "comboBoxCom%1" : "comboBoxLpt%1").arg(i + 1));
            if (!on || !device || !on->isEnabled() || !on->isChecked())
                continue;
            QString attached;
            if (device->currentData().toInt() > 0)
                attached = device->currentText();
            for (const auto &d : devices) {
                if (serial && (d.flags & DEVICE_COM) && d.port == i)
                    attached = d.name;
            }
            /* What holds it otherwise, such as a network link. */
            if (attached.isEmpty() && !device->isEnabled() && device->count() > 1)
                attached = tr("In use");
            const QString name          = (serial ? tr("COM%1") : tr("LPT%1")).arg(i + 1);
            const int     index         = port(name, serial ? "serial_ports" : "parallel_ports", attached,
                                               serial ? "Serial" : "Parallel", i);
            entries[index].category     = tr("Ports (COM & LPT)");
            entries[index].categoryIcon = entries[index].icon;
            entries[index].typeName     = (serial ? tr("Serial port (%1)") : tr("Parallel port (%1)")).arg(name);
            if (!serial)
                lptNodes.insert(i, index);
        }
    }

    /* The game port of the machine's own, or the one a joystick is on. */
    auto      *joystick = window->findChild<QComboBox *>("comboBoxJoystick0");
    const bool chosen   = joystick && joystick->currentData().toInt() > 0;
    if (chosen || machine_has_flags(id, MACHINE_GAMEPORT))
        port(tr("Game port"), "usb_gamepad", chosen ? joystick->currentText() : QString(), "Joystick", 0,
             tr("Input devices"));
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
                        const char *target) {
        TreeEntry entry;
        entry.parent = parent;
        entry.icon   = icon(iconName);
        entry.name   = name;
        entry.value  = value;
        if (!value.isEmpty()) {
            entry.category     = tr("USB");
            entry.categoryIcon = icon("usb_port");
            entry.typeName     = value;
        }
        const int index = addOther(entries, entry, target, 0);
        if (QByteArray(target) == "Serial")
            others.last().tab = "tabUsb";
        return index;
    };

    /* The controller: the machine's own, else a card's. */
    int controller = -1;
    if (machine_has_bus(id, MACHINE_BUS_USB) || machine_has_flags(id, MACHINE_USB)) {
        controller                   = usbEntry(systemNode, "usb_port", tr("USB host controller"), tr("Onboard"), "Serial");
        entries[controller].typeName = tr("Onboard USB host controller");
    }
    auto *card = window->findChild<QComboBox *>("comboBoxUsbCard");
    if (controller < 0 && card && card->currentData().toInt() > 0) {
        controller = cardNodes.value(usb_card_get_device(card->currentData().toInt()), -1);
        if (controller < 0)
            controller = usbEntry(systemNode, "usb_port", tr("USB host controller"), card->currentText(), "Serial");
    }
    if (controller < 0)
        return;

    const int hub = usbEntry(controller, "usb_hub_4port", tr("Root hub"), { }, "Serial");
    /* Add on either opens the USB tab, where USB devices are added. */
    for (const int node : { controller, hub })
        addOpens.insert({ entries[node].board, entries[node].row }, { "Serial", 0, "tabUsb" });
    if (auto *combo = window->findChild<QComboBox *>("comboBoxUsbHub"); combo && combo->currentData().toInt() > 0)
        usbEntry(hub, "usb_hub_4port", tr("Hub"), combo->currentText(), "Serial");
    if (auto *combo = window->findChild<QComboBox *>("comboBoxUsbMsd"); combo && combo->currentData().toInt() > 0) {
        const int msd = usbEntry(hub, "usb_msd", tr("Mass storage"), combo->currentText(), "Serial");
        /* Its drives hang under it. */
        cardNodes.insert(usb_msd_get_device(combo->currentData().toInt()), msd);
    }
    if (auto *keyboard = window->findChild<QComboBox *>("comboBoxKeyboard")) {
        const auto *device = keyboard_get_device(keyboard->currentData().toInt());
        if (device && (device->flags & DEVICE_USB))
            usbEntry(hub, "usb_keyboard", tr("Keyboard"), keyboard->currentText(), "Keyboard");
    }
    for (const auto &d : pointers(window)) {
        if (!(d.flags & DEVICE_USB))
            continue;
        const bool tablet = QByteArray(d.target) == "Tablet";
        usbEntry(hub, tablet ? "usb_tablet" : "usb_mouse", tablet ? tr("Tablet") : tr("Mouse"), d.name, d.target);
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
    if (type < 0)
        return;
    const QString category = tr("PCMCIA");

    TreeEntry controller;
    controller.parent       = pcmcia_controller_is_internal(type) || pcmcia_controller_is_pci(type) ? systemNode : isaNode;
    controller.icon         = icon("pcmcia");
    controller.name         = tr("PC Card bridge");
    controller.value        = bridge->currentText();
    controller.category     = category;
    controller.categoryIcon = controller.icon;
    const int parent        = addOther(entries, controller, "IsaRtc", 0);
    others.last().tab       = "tabPcmcia";

    for (int s = 0; s < PCMCIA_SOCKETS; s++) {
        const int card = Settings::settings->currentPcmciaCard(s);
        TreeEntry socket;
        socket.parent = parent;
        socket.icon   = icon("pcmcia");
        socket.name   = tr("Socket %1").arg(QChar('A' + s));
        if (card > 0) {
            socket.value        = QString::fromUtf8(pcmcia_card_get_name(card));
            socket.category     = category;
            socket.categoryIcon = socket.icon;
        } else
            socket.value = tr("None");
        addOther(entries, socket, "IsaRtc", 0);
        others.last().tab = "tabPcmcia";
    }
}

/* Each drive under its controller: the card in a slot, the parallel port,
   or else a controller of the machine's own on its first bus. */
void
ExpansionTreeBinding::addDrives(QVector<TreeEntry> &entries)
{
    Harddrives::ControllerGroups groups;
    QHash<int, int>              controllers; // Group -> entry index.
    auto                        *window = page->window();

    for (const auto &kind : drivePages) {
        auto *view = window->findChild<DriveTreeView *>(kind.view);
        if (!view)
            continue;
        for (const auto &drive : view->drives()) {
            const int bus     = drive.data(DriveTreeView::DataBus).toInt();
            const int channel = drive.data(DriveTreeView::DataChannel).toInt();
            const int slot    = drive.data(DriveTreeView::DataSlot).toInt();
            const int group   = groups.groupOf(bus, channel, view->device(), slot);

            int parent = controllers.value(group, -1);
            if (parent < 0) {
                if (const auto card = cardNodes.constFind(groups.owner(group)); card != cardNodes.cend())
                    parent = *card;
                else {
                    TreeEntry   controller;
                    const char *target = "StorageController";
                    int         index  = 1; // The first hard disk controller.
                    controller.parent  = systemNode;
                    if (bus == HDD_BUS_LPT && groups.owner(group) == nullptr) {
                        controller.parent = lptNodes.value(channel & 3, systemNode);
                        target            = "Parallel";
                        index             = channel & 3;
                    }
                    controller.icon = icon("storage_controllers");
                    controller.name = groups.title(group);
                    if (controller.parent == systemNode) {
                        controller.category     = tr("Storage controllers");
                        controller.categoryIcon = controller.icon;
                    }
                    parent = addOther(entries, controller, target, index);
                    toDo.insert({ 0, entries[parent].row }, tr("Adding drives here: to do"));
                }
                controllers.insert(group, parent);
            }

            TreeEntry entry;
            entry.parent       = parent;
            entry.icon         = drive.data(Qt::DecorationRole).value<QIcon>();
            entry.name         = drive.data().toString();
            entry.value        = drive.siblingAtColumn(1).data().toString();
            entry.category     = tr(kind.category);
            entry.categoryIcon = icon(kind.icon);
            if (entry.icon.isNull())
                entry.icon = entry.categoryIcon;
            addOther(entries, entry, kind.target, 0);
            others.last().view  = kind.view;
            others.last().drive = slot;
        }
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
    toDo.clear();
    addOpens.clear();
    emptySlots.clear();
    cardNodes.clear();
    lptNodes.clear();
    systemNode = isaNode = 0;
    QVector<TreeEntry> entries;
    auto              *machine = page->window()->findChild<SettingsMachine *>();
    if (!machine)
        return;

    TreeEntry root;
    root.icon = icon("machine");
    root.name = comboText(machine, "comboBoxMachine");
    entries.append(root);

    TreeEntry cpu;
    cpu.row          = CpuRow;
    cpu.parent       = 0;
    cpu.icon         = icon("processor");
    cpu.name         = tr("Processor");
    cpu.value        = comboText(machine, "comboBoxCPU");
    cpu.category     = tr("Processor");
    cpu.categoryIcon = cpu.icon;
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
    entries.append(memory);
    const int memoryNode = int(entries.size() - 1);
    addMemory(entries, memoryNode);
    /* Without a fitted socket the memory itself goes in the categories. */
    if (std::none_of(entries.cbegin() + memoryNode, entries.cend(),
                     [](const TreeEntry &entry) { return !entry.category.isEmpty(); })) {
        entries[memoryNode].category     = tr("Memory");
        entries[memoryNode].categoryIcon = entries[memoryNode].icon;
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

    addPorts(entries);
    addUsb(entries);
    addPcmcia(entries);
    addDrives(entries);

    tree->setEntries(entries);
    tree->select(page->active, page->currentRow());
    updateAdd();
}
