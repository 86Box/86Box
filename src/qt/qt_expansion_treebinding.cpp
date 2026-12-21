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

struct Category {
    const char *prefix; // Control name, or its start for numbered controls.
    const char *name;
    const char *icon;
};

/* Device types as the Windows Device Manager names them. Device controls
   are the ones SettingsExpansion assigns to slots. */
const Category categories[] = {
    { "comboBoxVideo",       QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBoxVoodoo",      QT_TRANSLATE_NOOP("ExpansionTreeBinding", "Display adapters"),                  "display"             },
    { "checkBoxPOSTCard",    QT_TRANSLATE_NOOP("ExpansionTreeBinding", "System devices"),                    "diagnostics"         },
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
    tabs         = page->tabs;
    group        = page->boardGroup;
    tree         = new Expansion::DeviceTree(group);
    group->layout()->addWidget(tree);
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
    if (board < 0 || board >= tabs->count())
        return;
    if (board != page->active)
        tabs->setCurrentIndex(board); // Rebuilds the page for that board.
    page->selectRow(row < 0 ? -1 : row);
}

void
ExpansionTreeBinding::selected(int row)
{
    /* A secondary board in a slot is shown as that slot's card. */
    if (row < 0 && page->active > 0) {
        const auto &host       = page->hosts.value(page->active - 1);
        const int   parent     = page->layout.riser ? 1 : 0;
        const auto &connectors = parent ? page->children.first().connectors : page->layout.connectors;
        for (int i = 0; !host.isEmpty() && i < connectors.size(); i++) {
            if (connectors[i].id == host) {
                tree->select(parent, FirstSlot + i);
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
            categorize(entry, page->assignments.value(slot.id).control);
        const int index = entries.size();
        entries.append(entry);

        /* A factory riser can itself carry a bridge or expansion unit. */
        if (board == (page->layout.riser ? 1 : 0) && !slot.id.isEmpty()) {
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
    tabs->hide();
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
    memory.category = memory.name;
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
        board.name      = tabs->tabText(i + 1);
        const int index = entries.size();
        entries.append(board);
        addBoard(entries, i + 1, index);
    }

    tree->setEntries(entries);
    selected(page->currentRow());
}
