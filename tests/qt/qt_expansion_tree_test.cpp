/*
 * 86Box    Device tree view checks.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_tree.hpp"
#include "qt_expansion_controls.hpp"
#include <86box/vid_capture.h>
#include <QSet>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QImage>
#include <QPixmap>
#include <QScrollBar>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

using namespace Expansion;

namespace {

QIcon
swatch(Qt::GlobalColor color)
{
    QPixmap pixmap(16, 16);
    pixmap.fill(color);
    return QIcon(pixmap);
}

/* A board with what the binding gives: a bus with its host bridge, a card,
   an empty slot and a bridge card with a bus of its own, a SCSI card there
   with a drive, an onboard controller with a drive, and a port. */
QVector<TreeEntry>
sample()
{
    QVector<TreeEntry> list;
    auto               add = [&list](int board, int row, int parent, const QString &name, const QString &value,
                                     TreeCategory category = TreeCategory::Uncategorized, bool empty = false) {
        TreeEntry entry;
        entry.board    = board;
        entry.row      = row;
        entry.parent   = parent;
        entry.icon     = swatch(empty ? Qt::green : Qt::red);
        entry.name     = name;
        entry.value    = value;
        entry.categoryId = category;
        entry.empty    = empty;
        entry.bus      = name == "PCI bus";
        list.append(entry);
        return int(list.size()) - 1;
    };
    const int root = add(0, -1, -1, "Test board", { }, TreeCategory::Motherboard);
    const int pci  = add(0, -1000, root, "PCI bus", "32-bit PCI", TreeCategory::Bridges);
    add(0, -1001, pci, "Host bridge", "Intel 430VX", TreeCategory::Bridges);
    add(0, 2, pci, "Slot 1", "S3 ViRGE", TreeCategory::Display);
    add(0, 3, pci, "Slot 2", "Empty", TreeCategory::Uncategorized, true);
    const int bridge = add(0, 4, pci, "Slot 3", "DEC 21150", TreeCategory::Bridges);
    const int child  = add(1, -1100, bridge, "PCI bus", "32-bit PCI", TreeCategory::Bridges);
    const int scsi   = add(1, 2, child, "Slot 2", "AMD 53c974", TreeCategory::Storage);
    add(0, -100001, scsi, "SCSI 0:03", "CD-ROM", TreeCategory::Cdrom);
    const int fdc = add(0, -100002, pci, "Onboard controller (FDC 0)", { }, TreeCategory::Storage);
    add(0, -100003, fdc, "FDC 0:1", "5.25\" 360k", TreeCategory::Floppy);
    add(0, -100004, pci, "COM1", "None");
    return list;
}

struct Fixture {
    DeviceTree   tree;
    QTreeWidget *widget;
    QComboBox   *views;
    QCheckBox   *hideEmpty;

    Fixture()
    {
        widget    = tree.findChild<QTreeWidget *>("expansionTree");
        views     = tree.findChild<QComboBox *>("expansionTreeView");
        hideEmpty = tree.findChild<QCheckBox *>("expansionTreeHideEmpty");
        tree.setEntries(sample());
    }
    bool valid() const { return widget && views && hideEmpty; }

    QTreeWidgetItem *item(int board, int row) const
    {
        for (QTreeWidgetItemIterator it(widget); *it; ++it) {
            if ((*it)->data(0, Qt::UserRole).toInt() == board && (*it)->data(0, Qt::UserRole + 1).toInt() == row)
                return *it;
        }
        return nullptr;
    }
    QTreeWidgetItem *named(const QString &text) const
    {
        for (QTreeWidgetItemIterator it(widget); *it; ++it) {
            if ((*it)->text(0) == text)
                return *it;
        }
        return nullptr;
    }
    int count() const
    {
        int n = 0;
        for (QTreeWidgetItemIterator it(widget); *it; ++it)
            n++;
        return n;
    }
};

bool
fail(const char *what)
{
    qWarning() << "Device tree:" << what;
    return false;
}

/* Each entry under the one it is connected to, the empty slot greyed. */
bool
checkCardBindings()
{
    QSet<QByteArray> ids;
    int              captures = 0;
    for (const auto &binding : cardBindings()) {
        if (binding.name.isEmpty() || ids.contains(binding.name) || cardBinding(binding.name) != &binding)
            return fail("ambiguous saved expansion ID");
        ids.insert(binding.name);
        if (binding.target && managerBinding(binding.target, binding.row) != &binding)
            return fail("manager property link selects the wrong card");
        if (binding.kind == CardKind::Capture) {
            if (binding.captureSlot() != captures++ || cardStyle(binding.kind).routingTab != 0)
                return fail("capture card index or routing mismatch");
        } else if (binding.captureSlot() != -1) {
            return fail("non-capture card exposed as capture device");
        }
    }
    if (captures != CAPTURE_CARD_MAX || cardBinding("captureCard01") || cardBinding("comboBoxVideoInvalid"))
        return fail("invalid or missing capture and display IDs");
    const auto *video = managerBinding("Video", 2);
    const auto *scsi  = managerBinding("SCSIController", 1);
    const auto *midi  = managerBinding("Audio", 4);
    if (!video || video->name != "comboBoxVideoThird" || video->instance != 3 ||
        !scsi || scsi->name != "comboBoxSCSI2" || scsi->instance != 2 || scsi->button != "pushButtonSCSI2" ||
        !midi || midi->name != "checkBoxMPU401" || cardStyle(midi->kind).routingTab != 2)
        return fail("saved assignments and property links disagree");
    return true;
}

bool
checkConnections()
{
    Fixture f;
    if (!f.valid())
        return fail("missing view list, tree or filter");
    if (f.widget->topLevelItemCount() != 1 || f.count() != sample().size())
        return fail("connection view does not hold every entry once");
    auto *cd = f.item(0, -100001);
    if (!cd || !cd->parent() || cd->parent()->text(1) != "AMD 53c974" || cd->parent()->parent()->text(0) != "PCI bus"
        || cd->parent()->parent()->parent()->text(1) != "DEC 21150")
        return fail("drive not under its card, its bus and the bridge");
    const auto *empty = f.item(0, 3);
    const auto *card  = f.item(0, 2);
    auto        color = [](const QTreeWidgetItem *item) { return item->icon(0).pixmap(16, 16).toImage().pixelColor(8, 8); };
    if (!empty || !card || color(empty) == QColor(Qt::green) || color(card) != QColor(Qt::red))
        return fail("empty slot icon not greyed, or a card's greyed");
    if (empty->foreground(1).style() == Qt::NoBrush || card->foreground(1).style() != Qt::NoBrush)
        return fail("empty slot text not greyed, or a card's greyed");
    return true;
}

/* Hiding empty slots takes those alone, and brings them back. */
bool
checkHideEmpty()
{
    Fixture   f;
    const int all = f.count();
    f.hideEmpty->setChecked(true);
    if (f.item(0, 3) || f.count() != all - 1 || !f.item(0, -100004))
        return fail("hiding empty slots hides other rows");
    f.hideEmpty->setChecked(false);
    if (!f.item(0, 3) || f.count() != all)
        return fail("empty slots do not come back");
    return true;
}

/* The category view: devices only, sorted, each with where it sits. */
bool
checkCategories()
{
    Fixture f;
    f.views->setCurrentIndex(1);
    const QStringList headings { "Buses and bridges", "CD-ROM drives", "Display", "Floppy drives", "Motherboard", "Storage controllers" };
    if (f.widget->topLevelItemCount() != headings.size())
        return fail("wrong number of categories");
    for (int i = 0; i < headings.size(); i++) {
        if (f.widget->topLevelItem(i)->text(0) != headings[i])
            return fail("categories not sorted by name");
    }
    if (f.item(0, 3) || f.item(0, -100004))
        return fail("empty slot or port without a category listed as a device");
    if (!f.item(0, -1000) || f.item(0, -1000)->text(1) != "32-bit PCI · Onboard" || !f.item(1, -1100)
        || f.item(1, -1100)->text(1) != "32-bit PCI on DEC 21150")
        return fail("bus missing, or without its type and its card");
    const auto *storage = f.named("Storage controllers");
    if (storage->childCount() != 2 || storage->child(0)->text(0) != "AMD 53c974")
        return fail("devices not sorted in their category");
    const struct {
        const char *device;
        const char *location;
    } where[] = {
        { "Intel 430VX",                "Host bridge · PCI bus"                 },
        { "S3 ViRGE",                   "Slot 1 · PCI bus"                      },
        { "AMD 53c974",                 "Slot 2 · PCI bus on DEC 21150"         },
        { "CD-ROM",                     "SCSI 0:03 on AMD 53c974"               },
        { "Onboard controller (FDC 0)", "PCI bus"                               },
        { "5.25\" 360k",                "FDC 0:1 on Onboard controller (FDC 0)" },
    };
    for (const auto &w : where) {
        const auto *item = f.named(w.device);
        if (!item || item->text(1) != w.location) {
            qWarning() << w.device << (item ? item->text(1) : QString()) << "expected" << w.location;
            return fail("wrong location");
        }
    }
    f.widget->setCurrentItem(f.named("Display"));
    if (f.tree.currentCategory() != "Display" || f.tree.currentCategoryId() != TreeCategory::Display)
        return fail("selected heading gives no category");
    f.tree.setEntries(sample());
    if (f.tree.currentCategoryId() != TreeCategory::Display)
        return fail("rebuilding loses the selected heading");
    f.widget->setCurrentItem(f.named("S3 ViRGE"));
    if (!f.tree.currentCategory().isEmpty() || f.tree.currentCategoryId() != TreeCategory::Uncategorized)
        return fail("a device gives a category");
    return true;
}

/* select() and rebuilding keep quiet; the user's choice is passed on. */
bool
checkSelection()
{
    Fixture    f;
    QList<int> rows;
    f.tree.navigate = [&rows](int, int row) { rows.append(row); };
    int board = -1, row = -1;
    f.tree.select(0, 2);
    QCoreApplication::processEvents();
    if (!f.tree.current(board, row) || board != 0 || row != 2 || !rows.isEmpty())
        return fail("select() does not select quietly");

    f.item(0, -1000)->setExpanded(false);
    f.tree.setEntries(sample());
    QCoreApplication::processEvents();
    if (!f.tree.current(board, row) || row != 2 || f.item(0, -1000)->isExpanded() || !rows.isEmpty())
        return fail("rebuilding loses the selection or a closed node");

    f.views->setCurrentIndex(1);
    if (!f.tree.current(board, row) || row != 2)
        return fail("changing the view loses the selection");
    f.views->setCurrentIndex(0);

    f.widget->setCurrentItem(f.item(0, 4));
    QCoreApplication::processEvents();
    if (rows != QList<int> { 4 })
        return fail("the user's selection is not passed on");

    rows.clear();
    f.tree.select(0, 3);
    f.hideEmpty->setChecked(true);
    if (!f.tree.current(board, row) || row != -1 || rows != QList<int> { -1 })
        return fail("a selection that is hidden does not go to the machine");
    return true;
}

/* Double-click: what the receiver opens, or else the node opens or closes. */
bool
checkActivate()
{
    Fixture f;
    auto   *bus     = f.item(0, -1000);
    bool    opens   = false;
    int     asked   = 0;
    f.tree.activate = [&](int, int row) {
        asked = row;
        return opens;
    };
    const bool expanded = bus->isExpanded();
    emit       f.widget->itemActivated(bus, 0);
    if (asked != -1000 || bus->isExpanded() == expanded)
        return fail("a node that opens nothing does not open or close");
    opens = true;
    emit f.widget->itemActivated(bus, 0);
    if (bus->isExpanded() == expanded)
        return fail("a node that opens something also opens or closes");
    return true;
}

/* Switching views and the filter many times, with a selection. */
bool
checkSwitching()
{
    Fixture f;
    f.tree.select(1, 2);
    for (int i = 0; i < 50; i++) {
        f.views->setCurrentIndex(i % 2);
        f.hideEmpty->setChecked(i % 3 == 0);
        f.tree.setEntries(sample());
    }
    int board = -1, row = -1;
    return f.tree.current(board, row) && board == 1 && row == 2 ? true : fail("selection lost while switching");
}

/* An empty port is greyed among the connections but still a device, and
   what is plugged into it goes by its own category. */
bool
checkPorts()
{
    Fixture f;
    auto    list         = sample();
    list.last().value    = "Empty";
    list.last().empty    = true;
    list.last().categoryId = TreeCategory::Ports;
    list.last().typeName = "Serial port (COM1)";
    f.tree.setEntries(list);
    if (f.item(0, -100004)->foreground(1).style() == Qt::NoBrush)
        return fail("empty port not greyed");
    f.views->setCurrentIndex(1);
    auto *port = f.named("Serial port (COM1)");
    if (!port || port->text(1) != "PCI bus" || port->foreground(1).style() != Qt::NoBrush)
        return fail("empty port missing from its category, or greyed there");

    list.last().value.clear();
    list.last().empty = false;
    TreeEntry modem;
    modem.row      = -100005;
    modem.parent   = int(list.size()) - 1;
    modem.name     = "Modem";
    modem.categoryId = TreeCategory::Network;
    list.append(modem);
    f.tree.heading = [](TreeCategory category) { return qMakePair(swatch(Qt::blue), categoryTitle(category) + " note"); };
    f.tree.setEntries(list);
    auto *item = f.named("Modem");
    if (!f.named("Serial port (COM1)") || !item || !item->parent() || item->parent()->text(0) != "Network"
        || item->text(1) != "COM1 · PCI bus")
        return fail("modem not in its category with its port");
    if (item->parent()->text(1) != "Network note" || item->parent()->icon(0).pixmap(16, 16).toImage().pixelColor(8, 8) != QColor(Qt::blue))
        return fail("heading without its icon or note");
    return true;
}

/* A node with only empty places starts closed, stays as the user leaves it,
   and opens when something is put in it. */
bool
checkEmptyNodes()
{
    Fixture   f; // It opens with a drive on the floppy controller.
    const int fdc  = -100002;
    auto      full = sample();
    full[0].name   = "Another board";
    auto list      = full;
    list[10].empty = true; // The floppy drive.
    f.tree.setEntries(list);
    if (f.item(0, fdc)->isExpanded() || !f.item(0, -1000)->isExpanded())
        return fail("another machine does not start with just its empty nodes closed");
    f.item(0, fdc)->setExpanded(true);
    f.tree.setEntries(list);
    if (!f.item(0, fdc)->isExpanded())
        return fail("a node the user opened closes again");
    f.item(0, fdc)->setExpanded(false);
    f.tree.setEntries(full);
    if (!f.item(0, fdc)->isExpanded())
        return fail("a node stays closed over its first device");
    return true;
}

/* A rebuild leaves the view scrolled where it was. */
bool
checkScroll()
{
    Fixture f;
    f.tree.resize(300, 160);
    f.tree.show();
    QCoreApplication::processEvents();
    auto *bar = f.widget->verticalScrollBar();
    bar->setValue(bar->maximum());
    const int value = bar->value();
    f.tree.setEntries(sample());
    if (!value || bar->value() != value)
        return fail("rebuilding scrolls the tree");
    return true;
}

}

int
main(int argc, char **argv)
{
    qputenv("QT_FORCE_STDERR_LOGGING", "1"); // Failures go to the test's output.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    const bool   ok = checkCardBindings() && checkPorts() && checkEmptyNodes() && checkScroll() && checkConnections() && checkHideEmpty() && checkCategories() && checkSelection()
        && checkActivate() && checkSwitching();
    return ok ? 0 : 1;
}
