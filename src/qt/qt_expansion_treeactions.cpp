/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Adds, plugs in and removes what the device tree shows.
 *
 * Authors: lotarkiss, <144259980+lotarkiss@users.noreply.github.com>
 *
 *          Copyright 2026 lotarkiss.
 */
#include "qt_expansion_treecommon.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/hdd.h>
#include <86box/gameport.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/sound.h>
#include <86box/mem.h>
#include <86box/usb.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_drive_list.hpp"
#include "qt_drivetreeview.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_settingsexpansion.hpp"
#include "qt_settingsharddisks.hpp"
#include "qt_util.hpp"

using Expansion::TreeCategory;
using namespace Expansion::Tree;

/* Something that can go in a free place or port. */
struct ExpansionTreeBinding::Choice {
    QIcon                 icon;
    QString               name;
    TreeCategory          category = TreeCategory::Uncategorized; // Of a device; a drive has none.
    std::function<void()> add      = { };
    bool                  here     = false; // The keyboard there is now.
    bool                  apart    = false; // A line above it in the menu.
};

/* Asks for one of the choices in a list; -1 when cancelled. */
int
ExpansionTreeBinding::pick(const QString &title, const QVector<Choice> &choices)
{
    QDialog dialog(page->window());
    dialog.setObjectName("expansionTreePicker");
    dialog.setWindowTitle(title);
    dialog.setWindowIcon(choices.value(0).icon);
    auto *layout = new QVBoxLayout(&dialog);
    auto *list   = new QListWidget;
    for (const auto &choice : choices) {
        auto *item = new QListWidgetItem(choice.icon, choice.name, list);
        if (choice.here || list->count() == 1)
            list->setCurrentItem(item);
    }
    layout->addWidget(list);
    /* Wide enough for the longest name, and tall enough for a dozen. */
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setTextElideMode(Qt::ElideRight);
    const int row    = qMax(list->sizeHintForRow(0), list->fontMetrics().height() + 4);
    const int margin = 2 * list->frameWidth() + list->style()->pixelMetric(QStyle::PM_ScrollBarExtent) + 24;
    list->setMinimumSize(qBound(360, list->sizeHintForColumn(0) + margin, 720),
                         row * qBound(6, int(choices.size()), 14) + 2 * list->frameWidth() + 4);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    return dialog.exec() == QDialog::Accepted ? list->currentRow() : -1;
}

namespace {
/* On narrow screens Qt can slide a wide submenu back over the Add button. */
class DeviceSubmenu final : public QMenu {
public:
    DeviceSubmenu(const QString &title, QMenu *parent, QPushButton *button)
        : QMenu(title, parent), button(button)
    {
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QMenu::showEvent(event);
        const QRect anchor(button->mapToGlobal(QPoint()), button->size());
        if (!geometry().intersects(anchor))
            return;

        const QRect area = util::screenOfWidget(button)->availableGeometry();
        if (anchor.top() - height() >= area.top())
            move(x(), anchor.top() - height());
        else if (anchor.bottom() + height() <= area.bottom())
            move(x(), anchor.bottom() + 1);
    }

private:
    QPushButton *button;
};
}

/* The same choices in a menu for the Add button, or nullptr where Add opens a
   dialog. Devices of several kinds go by category, with the whole list a click
   away. */
QMenu *
ExpansionTreeBinding::choiceMenu(const Other &other)
{
    const auto choices = choicesFor(other);
    if (choices.isEmpty() || other.plug == PlugKeyboard || (other.plug == PlugNone && choices.size() == 1))
        return nullptr;
    auto                       *menu = new QMenu(add);
    QMap<TreeCategory, QMenu *> kinds;
    const bool                  several = std::any_of(choices.cbegin(), choices.cend(),
                                                      [&](const Choice &choice) { return choice.category != choices.first().category; });
    for (int i = 0; i < choices.size(); i++) {
        const auto &choice = choices[i];
        QMenu      *under  = menu;
        if (several && choice.category != TreeCategory::Uncategorized) {
            auto *&kind = kinds[choice.category];
            if (!kind) {
                if (kinds.size() == 1)
                    menu->addSeparator();
                const auto *category = categoryOf(choice.category);
                kind = new DeviceSubmenu(Expansion::categoryTitle(choice.category), menu, add);
                if (category)
                    kind->setIcon(icon(category->icon));
                menu->addMenu(kind);
            }
            under = kind;
        }
        if (choice.apart)
            under->addSeparator();
        under->addAction(choice.icon, QString(choice.name).replace('&', "&&"))->setData(i);
    }
    if (!kinds.isEmpty()) {
        menu->addSeparator();
        menu->addAction(tr("More…"))->setData(-1);
    }
    /* Once the menu is gone, as this may open a dialog. */
    connect(menu, &QMenu::triggered, this, [=](const QAction *action) {
        const int chosen = action->data().toInt();
        if (chosen < 0)
            offer(other);
        else
            take(other, choices[chosen]);
    }, Qt::QueuedConnection);
    return menu;
}

/* The drives that can go in a free place, as the board view offers them for a
   drive header. */
QVector<ExpansionTreeBinding::Choice>
ExpansionTreeBinding::driveChoices(int bus, int unit) const
{
    auto           *window = page->window();
    QVector<Choice> choices;
    if (auto *disks = window->findChild<SettingsHarddisks *>()) {
        auto     *view = window->findChild<DriveTreeView *>("treeView");
        QComboBox buses;
        Harddrives::populateBuses(buses.model());
        if (view && view->freeSlot(HDD_NUM) >= 0 && buses.findData(bus) >= 0) {
            for (const bool existing : { false, true }) {
                choices.append({ icon("hard_disk"),
                                 existing ? QCoreApplication::translate("Settings", "Existing hard disk…")
                                          : QCoreApplication::translate("Settings", "New hard disk…"),
                                 TreeCategory::Uncategorized,
                                 [=] { disks->addDisk(window, existing, unit, bus); } });
            }
        }
    }
    const int hardDisks = int(choices.size());
    for (const auto &kind : categories) {
        if (!kind.view)
            continue;
        auto *view = window->findChild<DriveTreeView *>(kind.view);
        auto *list = view ? view->findChild<Harddrives::DriveList *>() : nullptr;
        if (list && list->canAdd(bus, unit))
            choices.append({ list->addIcon(), list->addTitle(), TreeCategory::Uncategorized, [=] { list->add(window, bus, unit); } });
    }
    if (hardDisks && hardDisks < choices.size())
        choices[hardDisks].apart = true;
    return choices;
}

/* What fits a free port, from the lists of the pages that hold it, and is
   not in the machine yet: it takes one mouse, one tablet and one kind of
   joystick. Nothing for a port in use, which has to be freed first. There is
   always a keyboard, so its type is changed in place. */
QVector<ExpansionTreeBinding::Choice>
ExpansionTreeBinding::portChoices(const Other &port) const
{
    auto       *window   = page->window();
    const bool  keyboard = port.plug == PlugKeyboard;
    const bool  usb      = port.plug == PlugUsb;
    const bool  parallel = port.plug == PlugLpt;
    const auto *attached = parallel || port.plug == PlugCom
        ? window->findChild<QComboBox *>(QString(parallel ? "comboBoxLpt%1" : "comboBoxCom%1").arg(port.port + 1))
        : nullptr;
    if (!keyboard && (deviceList(port) || (attached && !attached->isEnabled()) || (parallel && driveOnPort(port.port))))
        return { };

    QVector<Choice> choices;
    /* The devices of a list that fit, by their flags. */
    const auto offer = [&](const QString &name, const char *iconName, TreeCategory category, const std::function<bool(int)> &fits) {
        auto *combo = window->findChild<QComboBox *>(name);
        if (!combo || !combo->isEnabled())
            return;
        const bool keyboards = name == "comboBoxKeyboard";
        if (!keyboards && combo->currentData().toInt() > 0)
            return;
        for (int i = 0; i < combo->count(); i++) {
            const int  data = combo->itemData(i).toInt();
            const bool here = i == combo->currentIndex();
            if (!fits(data) || (here && !keyboard))
                continue;
            choices.append({ icon(iconName), combo->itemText(i), category,
                             [=] { combo->setCurrentIndex(combo->findData(data)); }, here });
        }
    };
    const auto flagsOf = [](const _device_ *device) { return device ? device->flags : 0u; };

    if (parallel)
        choices = driveChoices(HDD_BUS_LPT, -1);
    if (keyboard || usb)
        offer("comboBoxKeyboard", "usb_keyboard", TreeCategory::Input,
              [&](int data) { return bool(flagsOf(keyboard_get_device(data)) & DEVICE_USB) == usb; });
    if (port.plug == PlugMouse || port.plug == PlugCom || usb) {
        const uint32_t bus   = usb ? DEVICE_USB : port.plug == PlugCom ? DEVICE_COM : DEVICE_PS2_KBC;
        const int      first = int(choices.size());
        offer("comboBoxMouse", "usb_mouse", TreeCategory::Input,
              [&](int data) { return data > 0 && (flagsOf(mouse_get_device(data)) & bus); });
        const int tablets = int(choices.size());
        offer("comboBoxTablet", "usb_tablet", TreeCategory::Input,
              [&](int data) { return data > 0 && (flagsOf(tablet_get_device(data)) & bus); });
        /* The serial port of one is only set in its Configure dialog. */
        for (int i = first; port.plug == PlugCom && i < choices.size(); i++) {
            auto *configure = window->findChild<QPushButton *>(i < tablets ? "pushButtonConfigureMouse" : "pushButtonConfigureTablet");
            choices[i].add  = [choose = choices[i].add, configure] {
                choose();
                if (configure)
                    configure->click();
            };
        }
    }
    if (port.plug == PlugGame || usb)
        offer("comboBoxJoystick0", "usb_gamepad", TreeCategory::Input,
              [&](int data) { return data > 0 && (joystick_get_usb_device(data) != nullptr) == usb; });
    if (attached) {
        for (int i = 0; i < attached->count(); i++) {
            const int data = attached->itemData(i).toInt();
            if (const auto *kind = data > 0 ? portCategory(data) : nullptr)
                offer(attached->objectName(), kind->icon, kind->id, [data](int other) { return other == data; });
        }
        /* A network card in the first place free for one. The port is a
           setting of the card, so only those set to this one fit. */
        for (int nic = 1; nic <= NET_CARD_MAX; nic++) {
            const auto  name = QStringLiteral("comboBoxNIC%1").arg(nic);
            const auto *list = window->findChild<QComboBox *>(name);
            if (!list || !list->isEnabled() || list->currentData().toInt() != 0)
                continue;
            offer(name, "network", TreeCategory::Network, [&](int data) {
                const auto *card = network_card_getdevice(data);
                return data > 0 && (flagsOf(card) & (parallel ? DEVICE_LPT : DEVICE_COM))
                    && DeviceConfig::ConfiguredPort(card, nic) == port.port;
            });
            break;
        }
    }
    if (usb) {
        /* Identical hubs are offered once, in the first vacant position. */
        for (int i = 1; i <= USB_HUB_MAX; ++i) {
            const auto name = QStringLiteral("comboBoxUsbHub%1").arg(i);
            const auto *combo = window->findChild<QComboBox *>(name);
            if (combo && combo->isEnabled() && combo->currentData().toInt() == 0) {
                offer(name, "usb_hub_4port", TreeCategory::Usb, [](int data) { return data > 0; });
                break;
            }
        }
        offer("comboBoxUsbMsd", "usb_msd", TreeCategory::Usb, [](int data) { return data > 0; });
        /* A USB speaker is a sound card that takes a free place among them. */
        const auto speaker = [&](int data) { return bool(flagsOf(sound_card_getdevice(data)) & DEVICE_USB); };
        QString    free;
        bool       fitted = false;
        for (int i = 1; i <= SOUND_CARD_MAX; i++) {
            const auto name  = QStringLiteral("comboBoxSoundCard%1").arg(i);
            auto      *combo = window->findChild<QComboBox *>(name);
            if (!combo)
                continue;
            fitted |= speaker(combo->currentData().toInt());
            if (free.isEmpty() && combo->isEnabled() && combo->currentData().toInt() == 0)
                free = name;
        }
        if (!fitted && !free.isEmpty())
            offer(free, "sound", TreeCategory::Sound, speaker);
    }
    return choices;
}

/* What can go in a free place or port. */
QVector<ExpansionTreeBinding::Choice>
ExpansionTreeBinding::choicesFor(const Other &other) const
{
    if (other.plug == PlugNone)
        return !other.target && other.bus >= 0 ? driveChoices(other.bus, other.unit) : QVector<Choice> { };
    return portChoices(other);
}

/* Adds one of them, and selects the place it went to. */
void
ExpansionTreeBinding::take(const Other &other, const Choice &choice)
{
    if (choice.here)
        return;
    choice.add();
    page->refresh();
    if (other.plug == PlugNone)
        selectPlace(other.bus, other.unit, true);
    else if (other.plug == PlugUsb)
        updateButtons();
    else
        selectPort(other.plug, other.port);
}

/* Offers what can go in a free place or port in a dialog, and adds it. A port
   in use opens its page. */
void
ExpansionTreeBinding::offer(const Other &from)
{
    const auto other = from; // The refresh drops the entries.
    if (other.plug == PlugInput) {
        QVector<Choice> ports;
        for (const auto &port : inputPorts) {
            if (!portChoices(port.first).isEmpty())
                ports.append({ icon(port.second), port.first.name, TreeCategory::Uncategorized, [this, to = port.first] { offer(to); } });
        }
        const int chosen = ports.isEmpty() ? -1 : pick(tr("Which port?"), ports);
        if (chosen >= 0)
            ports[chosen].add();
        else if (ports.isEmpty())
            openPage(other);
        return;
    }

    const auto choices = choicesFor(other);
    if (choices.isEmpty()) {
        openPage(other);
        return;
    }
    const bool drive  = other.plug == PlugNone;
    const auto title  = drive ? tr("Add to %1").arg(placeName(other.bus, other.unit)) : other.plug == PlugUsb ? tr("Add to the USB") : other.name;
    const int  chosen = drive && choices.size() == 1 ? 0 : pick(title, choices);
    if (chosen >= 0)
        take(other, choices[chosen]);
}

/* Selects the drive in a place, or the place itself when it is free. */
void
ExpansionTreeBinding::selectPlace(int bus, int unit, bool filled)
{
    /* IDE and ATAPI are two buses with the same places. */
    Harddrives::ControllerGroups groups;
    const auto                   same = [&](int other) {
        return other == bus || (other >= 0 && groups.groupOf(other, unit) == groups.groupOf(bus, unit));
    };
    for (int i = 0; i < others.size(); i++) {
        if ((others[i].target != nullptr) == filled && others[i].unit == unit && same(others[i].bus)) {
            tree->select(0, OtherRow - i);
            updateButtons();
            return;
        }
    }
    /* The free places of a parallel port are not listed: the port is. */
    if (bus == HDD_BUS_LPT)
        selectPort(PlugLpt, unit & 3);
    else
        updateButtons();
}

bool
ExpansionTreeBinding::driveOnPort(int port) const
{
    return std::any_of(others.cbegin(), others.cend(),
                       [port](const Other &other) { return other.view && other.bus == HDD_BUS_LPT && (other.unit & 3) == port; });
}

void
ExpansionTreeBinding::selectPort(int plug, int port)
{
    for (int i = 0; i < others.size(); i++) {
        if (others[i].plug == plug && others[i].port == port) {
            tree->select(0, OtherRow - i);
            break;
        }
    }
    updateButtons();
}

/* The Properties dialog of a drive, as its page opens it. */
void
ExpansionTreeBinding::editDrive(const Other &other)
{
    auto *view = page->window()->findChild<DriveTreeView *>(other.view);
    if (!view || !view->driveInSlot(other.drive).isValid())
        return;
    view->setCurrentDrive(view->driveInSlot(other.drive));
    view->refreshCurrent();
    emit view->propertiesRequested(page->window());
    page->refresh();
}

QComboBox *
ExpansionTreeBinding::deviceList(const Other &other) const
{
    auto *list = other.list.isEmpty() ? nullptr : page->window()->findChild<QComboBox *>(other.list);
    return list && list->currentData().toInt() > 0 && list->findData(0) >= 0 ? list : nullptr;
}

/* A card out of its slot, a drive off its bus or a device off its port: what
   the board view, the drive pages and Disconnect on the Ports page do. */
bool
ExpansionTreeBinding::canRemove(int board, int row) const
{
    if (row > OtherRow)
        return cardRows.contains({ board, row });
    const auto  other = others.value(OtherRow - row);
    if (deviceList(other))
        return true;
    const char *name = other.view;
    auto       *view = name ? page->window()->findChild<DriveTreeView *>(name) : nullptr;
    auto       *list = view ? view->findChild<Harddrives::DriveList *>() : nullptr;
    return view && (view->device() == DEV_HDD || (list && list->canRemove()));
}

void
ExpansionTreeBinding::removeDevice()
{
    int board = 0, row = -1;
    if (!tree->current(board, row) || !canRemove(board, row))
        return;
    if (row <= OtherRow) {
        const auto other = others.value(OtherRow - row); // The refresh drops the entries.
        auto      *list  = deviceList(other);
        if (!list) {
            removeDrive(other);
            return;
        }
        list->setCurrentIndex(list->findData(0));
        page->refresh();
        /* The port it was on, a free one on the USB, or else the machine. */
        tree->select(0, -1);
        if (other.onUsb)
            selectPort(PlugUsb, 0);
        else if (other.plug != PlugNone)
            selectPort(other.plug, other.port);
        else
            updateButtons();
        return;
    }
    show(board, row);
    page->removeSlot(row);
    updateButtons();
}

/* Takes a drive out of the machine, as Remove on its page does. */
void
ExpansionTreeBinding::removeDrive(const Other &other)
{
    auto *view = page->window()->findChild<DriveTreeView *>(other.view);
    if (!view || !view->driveInSlot(other.drive).isValid())
        return;
    const auto drive = view->driveInSlot(other.drive);
    const int bus = other.bus, unit = other.unit; // The refresh drops other.
    view->setCurrentDrive(drive);
    view->refreshCurrent();
    if (view->device() == DEV_HDD) {
        if (auto *disks = page->window()->findChild<SettingsHarddisks *>())
            disks->removeDisk();
    } else if (auto *list = view->findChild<Harddrives::DriveList *>())
        list->remove();
    page->refresh();
    selectPlace(bus, unit, false);
}
