/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Program settings UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Marcos Alves
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2026 Marcos Alves
 */
#include <cstdint>
#include <cstdio>

#include <QApplication>

#include "qt_defs.hpp"
#include "qt_settings.hpp"
#include "qt_expansion_controls.hpp"
#include <QTreeView>
#include "qt_mainwindow.hpp"
#include "ui_qt_mainwindow.h"

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/keyboard.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/ui.h>
#include <86box/device.h>
#include <86box/video.h>
#include <86box/timer.h>
#include <86box/fdd.h>
#include <86box/hdd.h>
#include <86box/hdc.h>
#include <86box/sound.h>
#include <86box/scsi.h>
#include <86box/pcmcia.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/scsi_tape.h>
#include <86box/hdc_ide.h>
#include <86box/fdc_ext.h>
#include <86box/lpt.h>
#include <86box/serial.h>
#include <86box/midi.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/machine.h>
}

#include <QFileInfo>
#include <QHeaderView>
#include <QMenu>
#include <QTabBar>
#include <QTreeWidget>
#include <QStackedWidget>
#include <QStandardItemModel>

#include "qt_settings_completer.hpp"

#include "qt_harddiskdialog.hpp"

#include "qt_settingsmachine.hpp"
#include "qt_settingsdisplay.hpp"
#include "qt_settingsinputrouting.hpp"

extern "C" {
#include <86box/input_routing.h>
}
#include "qt_settingsinput.hpp"
#include "qt_settingssound.hpp"
#include "qt_settingsnetwork.hpp"
#include "qt_settingsphonebook.hpp"
#include "qt_settingsports.hpp"
#include "qt_settingsstoragecontrollers.hpp"
#include "qt_settingsharddisks.hpp"
#include "qt_settingsfloppycdrom.hpp"
#include "qt_settingsotherremovable.hpp"
#include "qt_settingsotherperipherals.hpp"
#include "qt_settingspcmcia.hpp"
#include "qt_settingsexpansion.hpp"

#include "qt_preferences.hpp"
#include <QListView>
#include <QPushButton>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QTimer>

#include "qt_harddrive_common.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_drive_list.hpp"
#include "qt_models_common.hpp"
#include "qt_settings_bus_tracking.hpp"

#include <QDebug>
#include <QComboBox>
#include <QMessageBox>
#include <QCheckBox>
#include <QGroupBox>
#include <QSplitter>
#include <QStyle>
#include <QTabWidget>
#include <QLabel>
#include <QVBoxLayout>

#include <dirent.h>
#include <unistd.h>
#include <algorithm>
#include <iterator>
#include <utility>

extern MainWindow *main_window;

static const QVector<PagedDialog::Page> settingsPages = {
    { "Machine",                 "machine"                 },
    { "Display",                 "display"                 },
    { "Routing",                 "routing"                 },
    { "Input devices",           "input_devices"           },
    { "Sound",                   "sound"                   },
    { "Network",                 "network"                 },
    { "Ports (COM & LPT)",       "ports"                   },
    { "Storage controllers",     "storage_controllers"     },
    { "Hard disks",              "hard_disk"               },
    { "Floppy & CD-ROM drives",  "floppy_and_cdrom_drives" },
    { "Other removable devices", "other_removable_devices" },
    { "Other peripherals",       "other_peripherals"       },
    { "PCMCIA",                  "pcmcia"                  },
    { "Expansion",               "isa_memory"              },
};

Settings *Settings::settings = nullptr;

// A running VM may have missed a layout change made in another instance.
// Read only the UI choice and keep it stable while lazy pages are built.
static int
settingsLayout()
{
    if (!settings_only) {
        if (ini_t prefs = ini_read(global_cfg_path)) {
            const int mode = ini_get_int(prefs, "General", "expansion_mode", 0);
            ini_close(prefs);
            return mode == 1 || mode == 2 ? mode : 0;
        }
    }
    return expansion_mode;
}

Settings::Settings(QWidget *parent)
    : Settings(parent, settingsLayout())
{
}

Settings::Settings(QWidget *parent, int layout)
    : PagedDialog(tr("Settings"), layout != 0 ? QSize(1000, 764) : QSize(720, 472),
                  layout != 0 ? settingsPages : settingsPages.mid(0, PAGE_EXPANSION), parent)
    , expansionMode(layout != 0)
    , treeMode(layout == 2)
    , editorSize(540, 472)
{
    Settings::settings = this;
    setFitCurrentPage(true);

    Harddrives::busTrackClass = new SettingsBusTracking;

    /* Only the Machine page is built now. The others are built when first
       shown, or all at once on OK, so opening the dialog does not build
       every device list of every page. */
    machine            = new SettingsMachine(this);
    display            = nullptr;
    routingTabs        = nullptr;
    videoRouting       = nullptr;
    videoOutputRouting = nullptr;
    audioRouting       = nullptr;
    audioOutputRouting = nullptr;
    midiRouting        = nullptr;
    midiOutputRouting  = nullptr;
    networkRouting     = nullptr;
    phoneBook          = nullptr;
    input              = nullptr;
    sound              = nullptr;
    network            = nullptr;
    ports              = nullptr;
    storageControllers = nullptr;
    harddisks          = nullptr;
    floppyCdrom        = nullptr;
    otherRemovable     = nullptr;
    otherPeripherals   = nullptr;
    pcmcia             = nullptr;
    expansion          = nullptr;

    pageStack()->addWidget(machine);
    for (int i = PAGE_DISPLAY; i < (expansionMode ? PAGE_COUNT : PAGE_EXPANSION); i++)
        pageStack()->addWidget(new QWidget(this));

    if (expansionMode) {
        findChild<QListView *>("listView")->hide();
        auto *back = new QPushButton(tr("Back to motherboard"), this);
        back->setObjectName("expansionBack");
        back->setAutoDefault(false);
        findChild<QHBoxLayout *>("horizontalLayout_2")->addWidget(back);
        connect(back, &QPushButton::clicked, this, [this] {
            showPage(directPage >= 0 ? directPage : PAGE_EXPANSION);
        });
        // The device tree lists what these pages hold: ports, drives, input devices, PC Cards, onboard sound and network.
        if (treeMode) {
            ensurePage(PAGE_HARDDISKS);
            ensurePage(PAGE_INPUT);
            ensurePage(PAGE_STORAGE);
            ensurePage(PAGE_OTHER);
            ensurePage(PAGE_PCMCIA);
            ensurePage(PAGE_SOUND);
            ensurePage(PAGE_NETWORK);
        }
        showPage(PAGE_EXPANSION);
    } else {
        showFirstPage();
    }
}

// A single-drive shortcut borrows the regular page, including its pending
// edits. Hide the tab strip and prevent Ctrl+Tab from exposing other editors.
static void
focusDriveTab(QWidget *page, QWidget *window, const QString &tab)
{
    auto *tabs = page->findChild<QTabWidget *>();
    if (!tabs)
        return;

    const int selected = tab.isEmpty() ? -1 : tabs->indexOf(tabs->findChild<QWidget *>(tab));
    for (int i = 0; i < tabs->count(); ++i)
        tabs->tabBar()->setTabEnabled(i, selected < 0 || i == selected);
    tabs->tabBar()->setVisible(selected < 0);
    if (selected >= 0) {
        tabs->setCurrentIndex(selected);
        window->setWindowTitle(tabs->tabText(selected));
        window->setWindowIcon(tabs->tabIcon(selected));
    }
}

// Keep manager requests independent of the order of the pages and tabs.
void
Settings::showManagerProperty(const QString &target, int row)
{
    struct Destination {
        int page;
        const char *tab = nullptr;
        const char *control = nullptr;
    };
    static const QHash<QString, Destination> routes = {
        { "Machine", { PAGE_MACHINE, "tabMachine", "comboBoxMachine" } },
        { "CPU", { PAGE_MACHINE, "tabProcessor", "comboBoxCPU" } },
        { "Memory", { PAGE_MACHINE, "tabMachine", "spinBoxRAM" } },
        { "Video", { PAGE_DISPLAY, "tabGeneral", "comboBoxVideo" } },
        { "Voodoo", { PAGE_DISPLAY, "tabGeneral" } },
        { "Audio", { PAGE_SOUND, "tabGeneral", "comboBoxSoundCard1" } },
        { "MidiOut", { PAGE_SOUND, "tabMIDI", "comboBoxMidiOut" } },
        { "Keyboard", { PAGE_INPUT, nullptr, "comboBoxKeyboard" } },
        { "Mouse", { PAGE_INPUT, nullptr, "comboBoxMouse" } },
        { "Tablet", { PAGE_INPUT, nullptr, "comboBoxTablet" } },
        { "Joystick", { PAGE_INPUT, nullptr, "comboBoxJoystick0" } },
        { "NIC", { PAGE_NETWORK } },
        { "Disks", { PAGE_HARDDISKS, nullptr, "treeView" } },
        { "Floppy", { PAGE_FLOPPYCDROM, "tabFloppy", "treeViewFloppy" } },
        { "CD", { PAGE_FLOPPYCDROM, "tabCDROM", "treeViewCDROM" } },
        { "SCSIController", { PAGE_STORAGE, "tabSCSIControllers" } },
        { "StorageController", { PAGE_STORAGE, "tabGeneral" } },
        { "RDisk", { PAGE_REMOVABLE, "tabRDisk", "treeViewRDisk" } },
        { "MO", { PAGE_REMOVABLE, "tabMO", "treeViewMO" } },
        { "Tape", { PAGE_REMOVABLE, "tabTape", "treeViewTape" } },
        { "MD", { PAGE_REMOVABLE, "tabMD", "treeViewMD" } },
        { "Serial", { PAGE_PORTS, "tabSerial" } },
        { "Parallel", { PAGE_PORTS, "tabParallel" } },
        { "Pcmcia", { PAGE_PCMCIA, nullptr } },
        { "IsaRtc", { PAGE_OTHER, "tabGeneral" } },
        { "IsaMem", { PAGE_OTHER, "tabMemExp" } },
        { "IsaRom", { PAGE_OTHER, "tabIsaRom" } }
    };
    const auto it = routes.constFind(target);
    if (it == routes.cend())
        return;
    QByteArray controlName = it->control ? it->control : "";
    const char *tabName = it->tab;
    if (expansionMode) {
        if (const auto *binding = Expansion::managerBinding(target, row)) {
            controlName = binding->name;
            if (binding->kind == Expansion::CardKind::Midi)
                tabName = "tabMIDI";
        } else if (target == "Serial")
            controlName = "comPorts";
        else if (target == "Parallel")
            controlName = "lptPorts";

        if (expansion->selectManagerDevice(target, controlName)) {
            showPage(PAGE_EXPANSION);
            return;
        }
        // A Manager link is handled before exec(). Reuse the normal validation,
        // save and cancel paths, with only the requested editor on screen.
        if (!isVisible()) {
            directPage = it->page;
            const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
            const QSize initial(em * 50, fontMetrics().height() * (directPage == PAGE_PORTS ? 19 : 23));
            setPageOnly(initial);
            if (directPage == PAGE_PORTS) {
                QTimer::singleShot(0, this, [this, initial] {
                    resize(minimumSizeHint().expandedTo(initial));
                });
            }
        } else if (directPage < 0) {
            openPageDialog(it->page, tabName ? QString::fromLatin1(tabName) : QString(),
                           (target == "NIC" || target == "Pcmcia") ? row : -1);
        }
    }

    QWidget *page = pageWidget(it->page);
    if (!expansionMode || directPage >= 0) {
        showPage(it->page);
        page = pageStack()->currentWidget();
        if (expansionMode && (it->page == PAGE_FLOPPYCDROM || it->page == PAGE_REMOVABLE)) {
            focusDriveTab(page, this, QString::fromLatin1(tabName));
        } else if (auto *tabs = page->findChild<QTabWidget *>()) {
            if (tabName) {
                if (auto *tab = tabs->findChild<QWidget *>(tabName))
                    tabs->setCurrentWidget(tab);
            } else if (target == "NIC" && row >= 0 && row < tabs->count())
                tabs->setCurrentIndex(row);
        }
    }
    if (!page || controlName.isEmpty())
        return;
    if (auto *control = page->findChild<QWidget *>(QString::fromLatin1(controlName))) {
        if (auto *drives = qobject_cast<DriveTreeView *>(control)) {
            // Manager passes a drive slot, not a row under a controller.
            const auto idx = drives->driveInSlot(row);
            if (idx.isValid()) {
                drives->setCurrentDrive(idx);
                drives->scrollTo(idx);
            }
        } else if (auto *tree = qobject_cast<QTreeView *>(control); tree && tree->model()) {
            const auto idx = tree->model()->index(row, 0);
            if (idx.isValid() && !tree->isRowHidden(row, {}))
                tree->setCurrentIndex(idx);
        }
        control->setFocus(Qt::OtherFocusReason);
    }
}

QWidget *
Settings::pageWidget(int index) const
{
    switch (index) {
        case PAGE_MACHINE:      return machine;
        case PAGE_DISPLAY:      return display;
        case PAGE_ROUTING:      return routingTabs;
        case PAGE_INPUT:        return input;
        case PAGE_SOUND:        return sound;
        case PAGE_NETWORK:      return network;
        case PAGE_PORTS:        return ports;
        case PAGE_STORAGE:      return storageControllers;
        case PAGE_HARDDISKS:    return harddisks;
        case PAGE_FLOPPYCDROM:  return floppyCdrom;
        case PAGE_REMOVABLE:    return otherRemovable;
        case PAGE_OTHER:        return otherPeripherals;
        case PAGE_PCMCIA:       return pcmcia;
        case PAGE_EXPANSION:    return expansion;
        default:                return nullptr;
    }
}

// Read the same pending rows as Properties, including removable drives on
// the same cable. A controller card can own a disabled onboard channel.
Settings::HeaderDrives
Settings::headerDrives(int page, int channel)
{
    const bool floppy = page == PAGE_FLOPPYCDROM;
    if (floppy) {
        if (channel < 0 || channel >= FDD_NUM / 4 ||
            (currentFdc() != FDC_INTERNAL && !IS_ARCH(currentMachine(), MACHINE_PC98)))
            return { tr("Disabled") };
    } else {
        ide_owner_t owners[IDE_BUS_MAX];
        if (channel < 0 || channel >= Harddrives::idePlan(owners) || !owners[channel].onboard)
            return { tr("Disabled") };
    }

    // The three drive pages share channel tracking and are created together.
    ensurePage(page);
    HeaderDrives result;
    const int width = floppy ? 4 : 2;
    for (int source : { PAGE_HARDDISKS, PAGE_FLOPPYCDROM, PAGE_REMOVABLE }) {
        for (auto *tree : pageWidget(source)->findChildren<DriveTreeView *>()) {
            result.views.append(tree);
            for (const auto &row : tree->drives()) {
                const int bus  = row.data(DriveTreeView::DataBus).toInt();
                const int unit = row.data(DriveTreeView::DataChannel).toInt();
                if (unit == CHANNEL_NONE || unit < 0)
                    continue;
                if (unit / width != channel ||
                    (floppy ? bus != TAPE_BUS_FDC : bus != HDD_BUS_IDE && bus != HDD_BUS_ATAPI))
                    continue;

                QString name = row.siblingAtColumn(1).data().toString();
                if (tree->device() == DEV_HDD) {
                    name = QFileInfo(name).fileName();
                } else if (tree->device() == DEV_CDROM) {
                    char model[512] = {};
                    cdrom_get_name(row.data(Qt::UserRole + 2).toInt(), model);
                    name = QString::fromUtf8(model);
                }
                result.units.insert(unit, { tree, row.data(DriveTreeView::DataSlot).toInt(),
                                            Harddrives::channelName(bus, unit), name });
            }
        }
    }

    QStringList lines;
    for (const auto &drive : result.units)
        lines.append(drive.channel + QStringLiteral(" · ") + drive.name);
    result.text = lines.isEmpty() ? tr("Empty") : lines.join(QLatin1Char('\n'));

    // Include empty positions in the editor, but not in the board's summary.
    for (int unit = channel * width; unit < (channel + 1) * width; ++unit) {
        if (!result.units.contains(unit))
            result.units.insert(unit, { nullptr, -1, Harddrives::channelName(floppy ? int(TAPE_BUS_FDC) : int(HDD_BUS_IDE), unit), tr("Empty") });
    }
    return result;
}

void
Settings::openDriveHeader(int page, int channel)
{
    const bool floppy = page == PAGE_FLOPPYCDROM;
    const int bus = floppy ? int(TAPE_BUS_FDC) : int(HDD_BUS_IDE);
    auto drives = headerDrives(page, channel);
    if (drives.units.isEmpty())
        return;

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("driveHeaderDialog"));
    dialog.setWindowTitle(QStringLiteral("%1 %2").arg(floppy ? "FDC" : "IDE / ATAPI").arg(channel));
    dialog.setWindowIcon(QIcon(floppy ? ":/settings/qt/icons/floppy_35.ico" : ":/settings/qt/icons/hard_disk.ico"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QTreeWidget(&dialog);
    list->setHeaderLabels({ tr("Channel"), tr("Drive") });
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAlternatingRowColors(true);
    list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    layout->addWidget(list);

    auto *actions = new QHBoxLayout;
    auto *add = new QPushButton(QCoreApplication::translate("DriveList", "&Add…"));
    auto *menu = new QMenu(add);
    add->setMenu(menu);
    auto *remove = new QPushButton(QCoreApplication::translate("DriveList", "&Remove"));
    auto *edit = new QPushButton(QCoreApplication::translate("DriveList", "&Properties"));
    actions->addWidget(add);
    actions->addWidget(remove);
    actions->addStretch();
    actions->addWidget(edit);
    layout->addLayout(actions);
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(close);

    // Keep only slot numbers across edits: regrouping invalidates row indexes.
    auto selected = [&] {
        const int row = list->indexOfTopLevelItem(list->currentItem());
        return row < 0 ? drives.units.cend() : std::next(drives.units.cbegin(), row);
    };
    auto addTarget = [&] {
        const auto it = selected();
        if (it != drives.units.cend() && !it->view)
            return it;
        return std::find_if(drives.units.cbegin(), drives.units.cend(), [](const auto &drive) { return !drive.view; });
    };
    auto update = [&] {
        const auto it = selected();
        auto *view = it == drives.units.cend() ? nullptr : it->view;
        auto *buttons = view ? view->findChild<Harddrives::DriveList *>() : nullptr;
        edit->setEnabled(view != nullptr);
        remove->setEnabled(view && (!buttons || buttons->canRemove()));
        add->setEnabled(addTarget() != drives.units.cend());
    };
    auto reload = [&](int unit) {
        const QSignalBlocker blocker(list);
        list->clear();
        for (auto it = drives.units.cbegin(); it != drives.units.cend(); ++it) {
            auto *item = new QTreeWidgetItem(list, { it->channel, it->name });
            if (it->view) {
                const auto row = it->view->driveInSlot(it->slot);
                item->setIcon(1, row.data(Qt::DecorationRole).value<QIcon>());
            } else
                item->setForeground(1, list->palette().brush(QPalette::Disabled, QPalette::Text));
            if (it.key() == unit)
                list->setCurrentItem(item);
        }
        update();
    };
    auto refresh = [&](int unit) {
        drives = headerDrives(page, channel);
        reload(unit);
    };

    connect(list, &QTreeWidget::currentItemChanged, &dialog, update);
    connect(menu, &QMenu::aboutToShow, &dialog, [&] {
        menu->clear();
        const auto target = addTarget();
        if (target == drives.units.cend())
            return;
        const int unit = target.key();
        for (auto *view : drives.views) {
            if (view->device() == DEV_HDD && !floppy && view->freeSlot(HDD_NUM) >= 0) {
                for (bool existing : { false, true }) {
                    const auto text = existing ? tr("Existing hard disk…") : tr("New hard disk…");
                    menu->addAction(dialog.windowIcon(), text, &dialog, [&, existing, unit] {
                        harddisks->addDisk(&dialog, existing, unit);
                        refresh(unit);
                    });
                }
            } else if (auto *buttons = view->findChild<Harddrives::DriveList *>(); buttons && buttons->canAdd(bus, unit)) {
                menu->addAction(buttons->addIcon(), buttons->addTitle(), &dialog, [&, buttons, unit] {
                    buttons->add(&dialog, bus, unit);
                    refresh(unit);
                });
            }
        }
    });
    auto change = [&](bool erase) {
        const auto it = selected();
        if (it == drives.units.cend() || !it->view)
            return;
        auto *view = it->view;
        const int unit = it.key();
        const auto row = view->driveInSlot(it->slot);
        if (!row.isValid())
            return;
        view->setCurrentDrive(row);
        view->refreshCurrent();
        if (!erase)
            emit view->propertiesRequested(&dialog);
        else if (view->device() == DEV_HDD)
            harddisks->removeDisk();
        else if (auto *buttons = view->findChild<Harddrives::DriveList *>())
            buttons->remove();
        refresh(unit);
    };
    connect(edit, &QPushButton::clicked, &dialog, [&] { change(false); });
    connect(remove, &QPushButton::clicked, &dialog, [&] { change(true); });
    connect(list, &QTreeWidget::itemActivated, &dialog, [&] {
        if (edit->isEnabled())
            edit->click();
        else
            add->showMenu();
    });
    reload(drives.units.firstKey());
    dialog.resize(fontMetrics().horizontalAdvance(QLatin1Char('M')) * 42, fontMetrics().height() * 14);
    dialog.exec();
    expansion->refresh();
}

// One shared editor holds pending changes for both the board and sub-pages.
// Only the outer Settings dialog commits them.
void
Settings::openPageDialog(int index, const QString &tab, int tabIndex)
{
    if (index < 0 || index >= settingsPages.size())
        return;

    if (!expansionMode || directPage >= 0 || index == PAGE_EXPANSION) {
        showPage(index);
        QWidget *page = pageWidget(index);
        if (index == PAGE_ROUTING && routingTabs && tabIndex >= 0 && tabIndex < routingTabs->count()) {
            routingTabs->setCurrentIndex(tabIndex);
        } else if (page) {
            if (auto *tabs = page->findChild<QTabWidget *>()) {
                if (!tab.isEmpty()) {
                    if (auto *t = tabs->findChild<QWidget *>(tab))
                        tabs->setCurrentWidget(t);
                } else if (tabIndex >= 0 && tabIndex < tabs->count()) {
                    tabs->setCurrentIndex(tabIndex);
                }
            }
        }
        return;
    }

    ensurePage(index);
    QWidget *w = pageWidget(index);
    if (!w)
        return;

    QDialog *dlg = pageDialogs.value(index, nullptr);
    if (!dlg) {
        const int stackIdx = pageStack()->indexOf(w);
        if (stackIdx >= 0) {
            pageStack()->removeWidget(w);
            pageStack()->insertWidget(stackIdx, new QWidget(this));
        }

        dlg = new QDialog(this);
        dlg->setObjectName(index == PAGE_PORTS
                               ? QStringLiteral("expansionPortsDialog")
                               : QStringLiteral("expansionPageDialog_%1").arg(index));
        auto *layout = new QVBoxLayout(dlg);
        w->setParent(dlg);
        layout->addWidget(w);
        w->show();

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        layout->addWidget(buttons);

        const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
        if (index == PAGE_ROUTING) {
            dlg->resize(QSize(960, 680).expandedTo(dlg->minimumSizeHint()));
        } else if (index == PAGE_PORTS) {
            dlg->resize(em * 50, dlg->minimumSizeHint().height());
            // Let the tab layouts discard hidden Classic controls before measuring.
            QTimer::singleShot(0, dlg, [dlg] {
                dlg->resize(dlg->width(), dlg->minimumSizeHint().height());
            });
        } else {
            const QSize preferred(em * 50, fontMetrics().height() * 25);
            dlg->resize(preferred.expandedTo(dlg->minimumSizeHint()));
            QTimer::singleShot(0, dlg, [dlg, preferred] {
                dlg->resize(dlg->width(), preferred.height() > dlg->minimumSizeHint().height()
                                              ? dlg->height()
                                              : dlg->minimumSizeHint().height());
            });
        }

        connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::close);
        connect(dlg, &QDialog::finished, this, [this, index, w, dlg] {
            if (index == PAGE_FLOPPYCDROM || index == PAGE_REMOVABLE)
                focusDriveTab(w, dlg, {});
            if (expansion && pageStack()->currentWidget() == expansion)
                expansion->refresh();
            if (networkRouting) {
                networkRouting->refreshNetwork();
                phoneBook->refresh();
            }
        });
        pageDialogs.insert(index, dlg);
    }

    dlg->setWindowTitle(tr(settingsPages.at(index).name));
    dlg->setWindowIcon(QIcon(QStringLiteral(":/settings/qt/icons/%1.ico")
                                 .arg(QLatin1String(settingsPages.at(index).icon))));
    if (index == PAGE_FLOPPYCDROM || index == PAGE_REMOVABLE) {
        focusDriveTab(w, dlg, tab);
    } else if (index == PAGE_ROUTING && routingTabs && tabIndex >= 0 && tabIndex < routingTabs->count()) {
        routingTabs->setCurrentIndex(tabIndex);
    } else if (!tab.isEmpty() || tabIndex >= 0) {
        if (auto *tabs = w->findChild<QTabWidget *>()) {
            if (!tab.isEmpty()) {
                if (auto *t = tabs->findChild<QWidget *>(tab))
                    tabs->setCurrentWidget(t);
            } else if (tabIndex >= 0 && tabIndex < tabs->count()) {
                tabs->setCurrentIndex(tabIndex);
            }
        }
    }

    dlg->open();
    dlg->raise();
    dlg->activateWindow();
}

void
Settings::openPorts(const QString &tab)
{
    openPageDialog(PAGE_PORTS, tab);
}

void
Settings::openRouting(int tab)
{
    openPageDialog(PAGE_ROUTING, {}, tab);
}

QSize
Settings::aboutToShowPage(int index, int previous)
{
    // Keep the board/routing canvases and compact editors independently resizable.
    QSize preferred;
    const bool wideNew = (index == PAGE_EXPANSION) || (index == PAGE_ROUTING);
    const bool wideOld = (previous == PAGE_EXPANSION) || (previous == PAGE_ROUTING);
    if (expansionMode && directPage < 0 && previous >= 0 && isVisible() && (wideOld != wideNew)) {
        if (!isMaximized() && !isFullScreen())
            (wideNew ? editorSize : boardSize) = size();
        preferred = wideNew ? boardSize : editorSize;
    }

    const bool refreshBoard = expansion != nullptr;
    ensurePage(index);
    if (expansionMode) {
        auto *back = findChild<QPushButton *>("expansionBack");
        if (directPage >= 0)
            back->setText(directPage == PAGE_PORTS ? tr("Back to ports") : tr("Back"));
        back->setVisible(index != (directPage >= 0 ? directPage : PAGE_EXPANSION));
        if (refreshBoard && index == PAGE_EXPANSION)
            expansion->refresh();
    }
    return preferred;
}

/* A page takes the place of its placeholder in the stack. */
void
Settings::placePage(int index, QWidget *page)
{
    QWidget *placeholder = pageStack()->widget(index);

    pageStack()->insertWidget(index, page);
    pageStack()->removeWidget(placeholder);
    delete placeholder;
    growToFitPages();
}

/* Build the page at a list index if it is not built yet, with the pages it
   depends on: Display before Input (Input asks it about the light pen), and
   Ports before the three drive pages, which are built together: they share
   the bus channel tracking, where Ports marks the parallel ports in use. A
   page built after the machine was changed is brought up to that machine. */
void
Settings::ensurePage(int index)
{
    const int machineId = machine->currentMachineId();

    switch (index) {
        case PAGE_DISPLAY:
        case PAGE_INPUT:
            if (display == nullptr) {
                display = new SettingsDisplay(this);
                placePage(PAGE_DISPLAY, display);
                connect(machine, &SettingsMachine::currentMachineChanged, display,
                        &SettingsDisplay::onCurrentMachineChanged);
            }
            if (input == nullptr) {
                input = new SettingsInput(this);
                placePage(PAGE_INPUT, input);
                connect(machine, &SettingsMachine::currentMachineChanged, input,
                        &SettingsInput::onCurrentMachineChanged);
                if (machineId != ::machine)
                    display->onCurrentMachineChanged(machineId); /* and Input with it */
            }
            break;

        case PAGE_ROUTING:
            ensurePage(PAGE_DISPLAY);
            ensurePage(PAGE_SOUND);
            ensurePage(PAGE_NETWORK);
            ensurePage(PAGE_PORTS);
            ensurePage(PAGE_PCMCIA);
            if (!routingTabs) {
                routingTabs = new QTabWidget(this);
                routingTabs->setObjectName("routingTypes");
                videoRouting = new SettingsInputRouting(INPUT_ROUTE_VIDEO, routingTabs);
                videoOutputRouting = new SettingsInputRouting(InputGraph::VideoPlayback, routingTabs);
                audioRouting = new SettingsInputRouting(INPUT_ROUTE_AUDIO, routingTabs);
                audioOutputRouting = new SettingsInputRouting(InputGraph::AudioPlayback, routingTabs);
                midiRouting = new SettingsInputRouting(INPUT_ROUTE_MIDI, routingTabs);
                midiOutputRouting = new SettingsInputRouting(InputGraph::MidiPlayback, routingTabs);
                for (auto *page : { audioRouting, audioOutputRouting, midiRouting, midiOutputRouting })
                    page->setSoundSettings(sound);
                videoOutputRouting->setAudioFilePage(audioOutputRouting);
                audioRouting->setVideoPreviewSource(videoRouting);
                for (auto *page : { videoRouting, videoOutputRouting })
                    connect(page, &SettingsInputRouting::displaySettingsRequested, this, [this] { openPageDialog(PAGE_DISPLAY); });
                connect(videoOutputRouting, &SettingsInputRouting::nonPrimaryMonitorsChanged, this, [](bool visible) {
                    if (main_window && !settings_only)
                        main_window->setNonPrimaryMonitorsVisible(visible);
                    else
                        show_second_monitors = visible;
                });
                connect(videoOutputRouting, &SettingsInputRouting::videoOutputRoutesChanged, this, [] {
                    if (main_window && !settings_only)
                        main_window->applyVideoOutputRoutes();
                });
                using Pane = std::pair<QString, QWidget *>;
                const auto addRoutingType = [this](const QString &type, const char *icon, const Pane &top, const Pane &bottom) {
                    auto *split = new QSplitter(Qt::Vertical, routingTabs);
                    for (const auto &pane : { top, bottom }) {
                        auto *group = new QGroupBox(pane.first);
                        auto *layout = new QVBoxLayout(group);
                        layout->setContentsMargins(8, 6, 8, 8);
                        layout->addWidget(pane.second);
                        split->addWidget(group);
                    }
                    split->setChildrenCollapsible(false);
                    split->setStretchFactor(0, 1);
                    split->setStretchFactor(1, 1);
                    routingTabs->addTab(split, QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(QLatin1String(icon))), type);
                    return split;
                };
                addRoutingType(tr("Video"), "display", { tr("Input"), videoRouting }, { tr("Output"), videoOutputRouting });
                addRoutingType(tr("Audio"), "sound", { tr("Input"), audioRouting }, { tr("Output"), audioOutputRouting });
                addRoutingType(tr("MIDI"), "midi", { tr("Input"), midiRouting }, { tr("Output"), midiOutputRouting });
                networkRouting = new SettingsInputRouting(InputGraph::Network, routingTabs);
                networkRouting->setObjectName("networkRouting");
                phoneBook = new SettingsPhoneBook(routingTabs);
                /* The connections need more room than the phone book. */
                addRoutingType(tr("Network"), "network", { tr("Connections"), networkRouting }, { tr("Phone book"), phoneBook })
                    ->setSizes({ 1500, 1000 });
                connect(networkRouting, &SettingsInputRouting::networkCardSettingsRequested, this,
                        [this](int card) { openPageDialog(PAGE_NETWORK, {}, card); });
                connect(networkRouting, &SettingsInputRouting::pcCardSettingsRequested, this,
                        [this](int socket) { openPageDialog(PAGE_PCMCIA, {}, socket + 1); });
                for (auto *page : { audioRouting, midiRouting }) {
                    connect(page, &SettingsInputRouting::soundCardsChanged, this, [this, page] {
                        if (page == audioRouting)
                            midiRouting->setEndpoints(sound->inputEndpoints(false));
                        else
                            audioRouting->setEndpoints(sound->inputEndpoints(true));
                        audioOutputRouting->refreshSoundOutput();
                    });
                    connect(page, &SettingsInputRouting::sourceSettingsRequested,
                            this, [this] { openPageDialog(PAGE_SOUND); });
                }
                /* Migrate endpoints before rebinding slots to any edits made before opening Routing. */
                if (*input_route_graph(INPUT_ROUTE_VIDEO))
                    videoRouting->setVideoEndpoints(display->videoInputEndpoints(true),
                                                    machine_has_bus(::machine, MACHINE_BUS_PCI) != 0);
                if (*input_route_graph(INPUT_ROUTE_AUDIO))
                    audioRouting->setEndpoints(sound->inputEndpoints(true, true));
                if (*input_route_graph(INPUT_ROUTE_MIDI))
                    midiRouting->setEndpoints(sound->inputEndpoints(false, true));
                placePage(PAGE_ROUTING, routingTabs);
            }
            videoRouting->setVideoEndpoints(display->videoInputEndpoints(),
                                            machine_has_bus(machineId, MACHINE_BUS_PCI) != 0);
            audioRouting->setEndpoints(sound->inputEndpoints(true));
            midiRouting->setEndpoints(sound->inputEndpoints(false));
            audioOutputRouting->setCdromDrives(configuredCdroms());
            audioOutputRouting->refreshSoundOutput();
            midiOutputRouting->refreshSoundOutput();
            networkRouting->setNetworkPages(network, pcmcia, ports);
            phoneBook->setPorts(ports);
            videoOutputRouting->setDisplayOutputCards(display->displayCardName(0), display->displayCardName(1));
            break;

        case PAGE_SOUND:
            if (sound == nullptr) {
                sound = new SettingsSound(this);
                placePage(PAGE_SOUND, sound);
                connect(machine, &SettingsMachine::currentMachineChanged, sound,
                        &SettingsSound::onCurrentMachineChanged);
                if (machineId != ::machine)
                    sound->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_NETWORK:
            if (network == nullptr) {
                network = new SettingsNetwork(this);
                placePage(PAGE_NETWORK, network);
                connect(machine, &SettingsMachine::currentMachineChanged, network,
                        &SettingsNetwork::onCurrentMachineChanged);
                if (machineId != ::machine)
                    network->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_PORTS:
            if (ports == nullptr) {
                ports = new SettingsPorts(this, expansionMode);
                placePage(PAGE_PORTS, ports);
                connect(machine, &SettingsMachine::currentMachineChanged, ports,
                        &SettingsPorts::onCurrentMachineChanged);
                /* A USB card gives the machine a USB bus, so a change of card
                   refreshes the pages that list USB devices. */
                connect(ports, &SettingsPorts::usbBusChanged, this, [this](int id) {
                    if (input != nullptr)
                        input->onCurrentMachineChanged(id);
                    if (sound != nullptr)
                        sound->onCurrentMachineChanged(id);
                    if (storageControllers != nullptr)
                        storageControllers->onCurrentMachineChanged(id);
                });
                connect(ports, &SettingsPorts::drivePageRequested, this, [this](SettingsPorts::DrivePage page) {
                    if (QDialog *pd = pageDialogs.value(PAGE_PORTS, nullptr))
                        pd->close();
                    switch (page) {
                        case SettingsPorts::DrivePage::HardDisks:
                            openPageDialog(PAGE_HARDDISKS);
                            break;
                        case SettingsPorts::DrivePage::Cdrom:
                            /* Open the CD-ROM tab, since floppy drives cannot be on USB. */
                            openPageDialog(PAGE_FLOPPYCDROM, QStringLiteral("tabCDROM"));
                            break;
                        case SettingsPorts::DrivePage::Removable:
                            openPageDialog(PAGE_REMOVABLE);
                            break;
                    }
                });
                if (machineId != ::machine)
                    ports->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_STORAGE:
            if (storageControllers == nullptr) {
                storageControllers = new SettingsStorageControllers(this);
                placePage(PAGE_STORAGE, storageControllers);
                connect(machine, &SettingsMachine::currentMachineChanged, storageControllers,
                        &SettingsStorageControllers::onCurrentMachineChanged);
                if (machineId != ::machine)
                    storageControllers->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_HARDDISKS:
        case PAGE_FLOPPYCDROM:
        case PAGE_REMOVABLE:
            ensurePage(PAGE_PORTS);
            if (harddisks == nullptr) {
                harddisks      = new SettingsHarddisks(this);
                floppyCdrom    = new SettingsFloppyCDROM(this);
                otherRemovable = new SettingsOtherRemovable(this);
                placePage(PAGE_HARDDISKS, harddisks);
                placePage(PAGE_FLOPPYCDROM, floppyCdrom);
                placePage(PAGE_REMOVABLE, otherRemovable);

                connect(machine, &SettingsMachine::currentMachineChanged, floppyCdrom,
                        &SettingsFloppyCDROM::onCurrentMachineChanged);
                connect(floppyCdrom, &SettingsFloppyCDROM::floppyChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, harddisks,
                        &SettingsHarddisks::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, floppyCdrom,
                        &SettingsFloppyCDROM::reloadBusChannels);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MO);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_RDisk);
                connect(otherRemovable, &SettingsOtherRemovable::mdChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_Tape);
                connect(otherRemovable, &SettingsOtherRemovable::moChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(otherRemovable, &SettingsOtherRemovable::rdiskChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(otherRemovable, &SettingsOtherRemovable::tapeChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(harddisks, &SettingsHarddisks::driveChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);
                connect(floppyCdrom, &SettingsFloppyCDROM::cdromChannelChanged, otherRemovable,
                        &SettingsOtherRemovable::reloadBusChannels_MD);

                if (machineId != ::machine)
                    floppyCdrom->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_OTHER:
            if (otherPeripherals == nullptr) {
                otherPeripherals = new SettingsOtherPeripherals(this);
                placePage(PAGE_OTHER, otherPeripherals);
                connect(machine, &SettingsMachine::currentMachineChanged, otherPeripherals,
                        &SettingsOtherPeripherals::onCurrentMachineChanged);
                if (machineId != ::machine)
                    otherPeripherals->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_PCMCIA:
            if (pcmcia == nullptr) {
                pcmcia = new SettingsPcmcia(this);
                placePage(PAGE_PCMCIA, pcmcia);
                connect(machine, &SettingsMachine::currentMachineChanged, pcmcia,
                        &SettingsPcmcia::onCurrentMachineChanged);
                if (machineId != ::machine)
                    pcmcia->onCurrentMachineChanged(machineId);
            }
            break;

        case PAGE_EXPANSION:
            if (expansion == nullptr) {
                expansion = new SettingsExpansion(this);
                placePage(PAGE_EXPANSION, expansion);
                connect(machine, &SettingsMachine::currentMachineChanged, expansion,
                        &SettingsExpansion::onCurrentMachineChanged);
                expansion->onCurrentMachineChanged(machineId);
            }
            break;

        default:
            break;
    }
}

/* OK builds every page not built yet before anything is checked or saved,
   as when all were built on opening: each page sees the selected machine
   and drops from its selection what that machine cannot take, and whatever
   else it corrects in the saved configuration. */
void
Settings::ensureAllPages()
{
    for (int i = PAGE_DISPLAY; i < (expansionMode ? PAGE_COUNT : PAGE_EXPANSION); i++)
        ensurePage(i);
}

Settings::~Settings()
{
    /* The device lists are read again the next time: ROMs may come or go
       in between. */
    Models::ClearDevices();
    delete Harddrives::busTrackClass;
    Harddrives::busTrackClass = nullptr;
    Settings::settings        = nullptr;
}

int
Settings::currentMachine() const
{
    return machine->findChild<QComboBox *>("comboBoxMachine")->currentData().toInt();
}

int
Settings::currentHdc(int i) const
{
    return (storageControllers != nullptr) ? storageControllers->hdcCard(i) : hdc_current[i];
}

int
Settings::currentFdc() const
{
    return (storageControllers != nullptr) ? storageControllers->fdcCard() : fdc_current[0];
}

int
Settings::currentSoundCard(int i) const
{
    return (sound != nullptr) ? sound->soundCard(i) : sound_card_current[i];
}

int
Settings::currentScsiCard(int i) const
{
    return (storageControllers != nullptr) ? storageControllers->scsiCard(i) : scsi_card_current[i];
}

/* The network card in slot i (the PCnet-SCSI takes a SCSI bus). */
int
Settings::currentNetCard(int i) const
{
    return (network != nullptr) ? network->netCard(i) : net_cards_conf[i].device_num;
}

int
Settings::currentUsbMsd() const
{
    return (ports != nullptr) ? ports->usbMsd() : usb_msd_type;
}

bool
Settings::currentLptEnabled(int port) const
{
    return (ports != nullptr) ? ports->lptEnabled(port) : (lpt_ports[port].enabled > 0);
}

int
Settings::currentCaptureCard(int slot) const
{
    if (slot < 0 || slot >= CAPTURE_CARD_MAX)
        return CAPTURE_CARD_NONE;
    return videoRouting ? videoRouting->captureCard(slot) : capture_cards[slot];
}

void
Settings::setCaptureCard(int slot, int type)
{
    ensurePage(PAGE_ROUTING);
    if (videoRouting)
        videoRouting->setCaptureCard(slot, type);
}

QVector<QPair<int, QString>>
Settings::configuredCdroms() const
{
    QVector<QPair<int, QString>> result;
    if (floppyCdrom) {
        if (auto *tree = floppyCdrom->findChild<DriveTreeView *>("treeViewCDROM")) {
            for (const auto &idx : tree->drives()) {
                const int slot = idx.data(DriveTreeView::DataSlot).toInt();
                const int bus  = idx.data(DriveTreeView::DataBus).toInt();
                const int type = idx.data(Qt::UserRole + 2).toInt();
                QString name;
                if (bus == CDROM_BUS_MITSUMI) {
                    name = QStringLiteral("Mitsumi");
                } else {
                    char buf[512] = {};
                    cdrom_get_name(type, buf);
                    name = QString::fromUtf8(buf);
                }
                result.append({ slot, name });
            }
            std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            return result;
        }
    }
    for (int i = 0; i < CDROM_NUM; ++i) {
        if (cdrom[i].bus_type == CDROM_BUS_DISABLED)
            continue;
        QString name;
        if (cdrom[i].bus_type == CDROM_BUS_MITSUMI) {
            name = QStringLiteral("Mitsumi");
        } else {
            char buf[512] = {};
            cdrom_get_name(cdrom[i].type, buf);
            name = QString::fromUtf8(buf);
        }
        result.append({ i, name });
    }
    return result;
}

/* The PC Card in socket s, 0 with no PCMCIA controller. */
int
Settings::currentPcmciaCard(int s) const
{
    if (pcmcia != nullptr)
        return pcmcia->socketCard(s);
    return (s < pcmcia_controller_sockets(pcmcia_controller_type)) ? pcmcia_card_type[s] : 0;
}

void
Settings::save(int soft)
{
    ensureAllPages();
    sound->listMidiDevices();

    machine->save(soft);
    display->save(soft);
    input->save(soft);
    const bool reopenInput = soft && (sound->inputChanged() || audioRouting->audioRoutesChanged());
    sound->save(soft);
    videoRouting->save(soft);
    audioRouting->save(soft);
    audioOutputRouting->save(soft);
    if (reopenInput)
        sound_reopen_input();
    midiRouting->save(soft);
    midiOutputRouting->save(soft);
    videoOutputRouting->save(soft);
    network->save(soft);
    ports->save(soft);
    phoneBook->save();
    storageControllers->save(soft);
    harddisks->save(soft);
    floppyCdrom->save(soft);
    otherRemovable->save(soft);
    otherPeripherals->save(soft);
    pcmcia->save(soft);
    if (expansion)
        expansion->save();
}

void
Settings::accept()
{
    int changed = 0;

    ensureAllPages();
    if (expansion && !expansion->validateSlots())
        return;
    sound->listMidiDevices();
    /* A controller that cannot have the IDE channels it needs (two cards
       that can only use the legacy ports, say) will not work: ask. */
    ide_owner_t    owners[IDE_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflictCount = 0;
    const int      owned         = Harddrives::idePlan(owners, conflicts, &conflictCount);

    if (conflictCount > 0) {
        QStringList lines;
        for (int i = 0; i < conflictCount; i++)
            lines.append(Harddrives::conflictText(i, owners, owned, conflicts, conflictCount));

        QMessageBox box(QMessageBox::Icon::Warning, tr("IDE Conflict"),
                        tr("These IDE controllers need channels that another device already has, and will not work:") +
                            QString("\n\n%1\n\n").arg(lines.join("\n")) +
                            tr("Do you want to save the configuration anyway?"),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setDefaultButton(QMessageBox::No);
        if (box.exec() != QMessageBox::Yes)
            return;
    }

    changed |= machine->changed();
    changed |= display->changed();
    changed |= input->changed();
    changed |= sound->changed();
    changed |= videoRouting->changed();
    changed |= audioRouting->changed();
    changed |= audioOutputRouting->changed();
    changed |= midiRouting->changed();
    changed |= midiOutputRouting->changed();
    changed |= videoOutputRouting->changed();
    changed |= network->changed();
    changed |= phoneBook->changed();
    changed |= ports->changed();
    changed |= storageControllers->changed();
    changed |= harddisks->changed();
    changed |= floppyCdrom->changed();
    changed |= otherRemovable->changed();
    changed |= otherPeripherals->changed();
    changed |= pcmcia->changed();
    if (expansion)
        changed |= expansion->changed();

    // While powered off, save the whole configuration for the next boot.
    // Do not reconfigure the old devices or prompt for a running reset.
    const bool live = !settings_only && !(runctl_pause_reasons() & RUN_PAUSE_POWER);
    if ((changed & SETTINGS_REQUIRE_HARD_RESET) && confirm_save && live) {
        QMessageBox questionbox(QMessageBox::Icon::Question, "86Box",
                                tr("Do you want to save the settings?"),
                                QMessageBox::Save | QMessageBox::Cancel, this);
        QCheckBox  *chkbox = new QCheckBox(tr("Don't show this message again"));
        questionbox.setCheckBox(chkbox);
        questionbox.setInformativeText(tr("This will hard reset the emulated machine."));
        chkbox->setChecked(!confirm_save);
        QObject::connect(chkbox, &QCheckBox::CHECK_STATE_CHANGED, [](int state) { confirm_save = (state == Qt::CheckState::Unchecked); });
        questionbox.exec();
        if (questionbox.result() != QMessageBox::Save) {
            confirm_save = true;
            return;
        }
        if (!confirm_save)
            config_save_global_setting("Emulator", "confirm_save");
    } else if (changed && !(changed & SETTINGS_REQUIRE_HARD_RESET) && live) {
        if (!phoneBook->write())
            return;
        save(1);
        config_changed = 2;
        main_window->emitVmmSignal();
        const bool routingOnly = changed == SETTINGS_ROUTING_CHANGED;
        if (!routingOnly) {
            lpt_devices_reset();
            serial_devices_reset();
            midi_config_changed();
            video_copy = (video_grayscale || invert_display) ? video_transform_copy : memcpy;
        }
        config_save();
        if (!routingOnly) {
            reset_screen_size();
            device_force_redraw();
            video_monitor_for_each([](monitor_t *monitor, void *) { video_force_resize_set_monitor(1, monitor); }, nullptr);
        }

        /* Reject so the main window does nothing. */
        QDialog::reject();
        return;
    } else if (!changed && !settings_only) {
        QDialog::reject();
        return;
    }

    // All validation and save prompts have succeeded. On a filesystem error
    // leave the dialog open before any settings are applied.
    if (!phoneBook->write())
        return;
    if (expansion && !expansion->commitBatteryReset())
        return;
    QDialog::accept();
}

static int
plat_path_is_empty(char *path)
{
    int n            = 0;
    DIR *dir         = opendir(path);
    struct dirent *d;

    if (dir == NULL)
        /* Not a directory or doesn't exist. */
        return 1;

    while ((d = readdir(dir)) != NULL) {
        if (++n > 2)
            break;
    }

    closedir(dir);

    return (n <= 2);
}

void
Settings::reject()
{
    machine->restore();
    if (plat_path_is_empty(usr_path))
        rmdir(usr_path);

    QDialog::reject();
}
