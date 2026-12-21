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

#include "qt_settingsexpansion.hpp"
#include "qt_settingsmachine.hpp"

using Expansion::TreeEntry;

namespace {

/* Rows of SettingsExpansion, see qt_expansion_treebinding.hpp. */
constexpr int CpuRow    = 0;
constexpr int MemoryRow = 1;
constexpr int FirstSlot = 2;

QIcon
icon(const char *name)
{
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(QLatin1String(name)));
}

/* Icons by the control SettingsExpansion assigns to a slot. A numbered
   control matches by its start. */
const struct {
    const char *control;
    const char *icon;
} icons[] = {
    { "comboBoxVideo",       "display"             },
    { "checkBoxPowerVR",     "display"             },
    { "checkBox8514",        "display"             },
    { "checkBoxXga",         "display"             },
    { "checkBoxDa2",         "display"             },
    { "comboBoxSoundCard",   "sound"               },
    { "checkBoxMPU401",      "midi"                },
    { "captureCard",         "record"              },
    { "comboBoxNIC",         "network"             },
    { "comboBoxHD",          "storage_controllers" },
    { "comboBoxCDInterface", "cdrom"               },
    { "comboBoxSCSI",        "scsi_controllers"    },
    { "comboBoxFD",          "floppy_35"           },
    { "comboBoxUsbCard",     "usb_port"            },
    { "comboBoxMemExpCard",  "memory_module"       },
    { "comboBoxRTC",         "clock_card"          },
    { "comboBoxIsaRomCard",  "isa_rom"             },
    { "checkBoxPOSTCard",    "diagnostics"         },
    { "dec21150",            "isa_memory"          },
    { "isa_riser",           "isa_memory"          },
    { "ibm_5161",            "isa_memory"          },
};

QIcon
controlIcon(const QByteArray &control)
{
    for (const auto &c : icons) {
        if (control.startsWith(c.control))
            return icon(c.icon);
    }
    return icon("other_peripherals");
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

/* The slots of a board, with any secondary board under the card that
   provides it. */
void
ExpansionTreeBinding::addBoard(QVector<TreeEntry> &entries, int board, int parent)
{
    const auto &layout = board ? page->children.at(board - 1) : page->layout;
    for (int i = 0; i < layout.connectors.size(); i++) {
        const auto &slot = layout.connectors[i];
        TreeEntry   entry;
        entry.board  = board;
        entry.row    = FirstSlot + i;
        entry.parent = parent;
        entry.name   = tr("Slot %1 · %2").arg(layout.slotNumber(i)).arg(Expansion::slotName(slot));
        entry.value  = slot.fixedCard.isEmpty() ? page->assignedName(slot.id) : slot.fixedCard;
        if (entry.value.isEmpty()) {
            entry.value = tr("Empty");
            entry.empty = true;
            entry.icon  = icon("isa_memory");
        } else
            entry.icon = controlIcon(page->assignments.value(slot.id).control);
        const int index = entries.size();
        entries.append(entry);

        /* Only the motherboard has cards that carry another board. */
        if (board == 0) {
            const int child = page->hosts.indexOf(slot.id);
            if (child >= 0)
                addBoard(entries, child + 1, index);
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
    cpu.row    = CpuRow;
    cpu.parent = 0;
    cpu.icon   = icon("processor");
    cpu.name   = tr("Processor");
    cpu.value  = comboText(machine, "comboBoxCPU");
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
