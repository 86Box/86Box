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

#include <QComboBox>
#include <QGroupBox>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

extern "C" {
#include <86box/86box.h>
#include <86box/machine.h>
/* Defined in machine_table.c, declared by the Expansion page. */
const char *machine_chipset_description(int m);
}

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

/* Device types as the Windows Device Manager names them. Device controls
   are the ones SettingsExpansion assigns to slots. */
const Category categories[] = {
    { "comboBoxVideo",       QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBoxPowerVR",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBox8514",        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBoxXga",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBoxDa2",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "comboBoxSoundCard",   QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound, video and game controllers"), "sound"               },
    { "checkBoxMPU401",      QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound, video and game controllers"), "midi"                },
    { "captureCard",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Sound, video and game controllers"), "record"              },
    { "comboBoxNIC",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Network adapters"),                  "network"             },
    { "comboBoxHD",          QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Hard disk controllers"),             "storage_controllers" },
    { "comboBoxCDInterface", QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Hard disk controllers"),             "cdrom"               },
    { "comboBoxSCSI",        QT_TRANSLATE_NOOP("ExpansionTreeBinding", "SCSI controllers"),                  "scsi_controllers"    },
    { "comboBoxFD",          QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Floppy disk controllers"),           "floppy_35"           },
    { "comboBoxUsbCard",     QT_TRANSLATE_NOOP("ExpansionTreeBinding", "USB controllers"),                   "usb_port"            },
    { "comboBoxMemExpCard",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Memory"),                            "memory_module"       },
    { "comboBoxRTC",         QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "clock_card"          },
    { "comboBoxIsaRomCard",  QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "isa_rom"             },
    { "dec21150",            QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "isa_memory"          },
    { "isa_riser",           QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "isa_memory"          },
    { "ibm_5161",            QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "isa_memory"          },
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
    entry.category = ExpansionTreeBinding::tr("Other devices");
    entry.icon     = icon("other_peripherals");
}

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
    tabs         = page->findChild<QTabBar *>("expansionBoards");
    group        = canvas ? qobject_cast<QGroupBox *>(canvas->parentWidget()) : nullptr;
    tree         = new Expansion::DeviceTree(group);
    if (group) {
        if (auto *layout = qobject_cast<QVBoxLayout *>(group->layout()))
            layout->addWidget(tree, 1);
    }
    if (canvas)
        canvas->hide();

    tree->navigate = [this](int board, int row) { show(board, row); };
    tree->activate = [this](int board, int row) {
        show(board, row);
        this->page->editRow(row);
    };
    tree->contextMenu = [this](int board, int row, const QPoint &pos) {
        show(board, row);
        this->page->showSlotContextMenu(row, pos);
    };
}

void
ExpansionTreeBinding::show(int board, int row)
{
    if (tabs && board != page->active)
        tabs->setCurrentIndex(board); // Rebuilds the page for that board.
    page->selectRow(row < 0 ? -1 : row);
}

void
ExpansionTreeBinding::selected(int row)
{
    /* A secondary board in a slot is shown as that slot's card. */
    if (row < 0 && page->active > 0) {
        const auto &host       = page->hosts.value(page->active - 1);
        const auto &connectors = page->layout.connectors;
        for (int i = 0; !host.isEmpty() && i < connectors.size(); i++) {
            if (connectors[i].id == host) {
                tree->select(0, FirstSlot + i);
                return;
            }
        }
    }
    tree->select(page->active, row);
}

/* The slots of a board under the buses they are on, with any secondary
   board under the card that provides it. On a PCI machine the other buses
   hang off the PCI bus, as Windows shows them: AGP behind the host bridge,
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

    /* Where each group goes, created in the order Windows lists them. */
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
            entry.board  = board;
            entry.row    = FirstSlot + i;
            entry.parent = node[group];
            entry.name   = entries[node[group]].value.isEmpty()
                ? tr("Slot %1 · %2").arg(layout.slotNumber(i)).arg(Expansion::slotName(slot))
                : tr("Slot %1").arg(layout.slotNumber(i));
            entry.value  = slot.fixedCard.isEmpty() ? page->assignedName(slot.id) : slot.fixedCard;
            if (entry.value.isEmpty()) {
                entry.value = tr("Empty");
                entry.empty = true;
                entry.icon  = icon("isa_memory");
            } else
                categorize(entry, page->assignments.value(slot.id).control);
            const int index = entries.size();
            entries.append(entry);

            /* Only the motherboard has cards that carry another board. */
            if (board == 0) {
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
                   tr("System devices"));
        addSlots(GroupPci);
        if (!members[GroupAgp].isEmpty()) {
            busNode(GroupAgp, node[GroupPci]);
            addSlots(GroupAgp);
        }
        if (!members[GroupIsa].isEmpty() || machine_has_bus(id, MACHINE_BUS_ISA)) {
            busNode(GroupIsa, addHeading(node[GroupPci], "isa_memory", tr("PCI-ISA bridge"), { }, tr("System devices")));
            addSlots(GroupIsa);
        }
        if (!members[GroupEisa].isEmpty()) {
            busNode(GroupEisa, addHeading(node[GroupPci], "isa_memory", tr("PCI-EISA bridge"), { }, tr("System devices")));
            addSlots(GroupEisa);
        }
    }
    for (int group = 0; group < GroupCount; group++) {
        if (node[group] < 0 && !members[group].isEmpty()) {
            busNode(group, parent);
            addSlots(group);
        }
    }
}

void
ExpansionTreeBinding::refresh()
{
    /* showBoard() shows the tabs and titles the group by the board. */
    if (tabs)
        tabs->hide();
    if (group)
        group->setTitle(tr("Devices"));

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
    cpu.category     = tr("Processors");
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

    addBoard(entries, 0, 0);

    /* A secondary board the machine supplies has no host slot. */
    for (int i = 0; i < page->hosts.size(); i++) {
        if (!page->hosts[i].isEmpty())
            continue;
        TreeEntry board;
        board.board     = i + 1;
        board.parent    = 0;
        board.icon      = icon("isa_memory");
        board.name      = tabs ? tabs->tabText(i + 1) : tr("Secondary board");
        const int index = entries.size();
        entries.append(board);
        addBoard(entries, i + 1, index);
    }

    tree->setEntries(entries);
    tree->select(page->active, page->currentRow());
}
