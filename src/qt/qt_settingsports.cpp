/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Serial/Parallel ports configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *
 *          Copyright 2022      Cacodemon345
 *          Copyright 2022-2026 Jasmine Iwanek
 *          Copyright 2021      Joakim L. Gilje
 */
#include <cstdint>
#include <cstdio>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/lpt.h>
#include <86box/prt_devs.h>
#include <86box/mouse.h>
#include <86box/network.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/serial.h>
#include <86box/char.h>
#include <86box/mem.h>
#include <86box/usb.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_iconindicators.hpp"
#include "qt_models_common.hpp"
#include "qt_preferences.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_harddrive_common.hpp"

#include "qt_settings.hpp"
#include "qt_settingsnetwork.hpp"
#include "qt_settingsports.hpp"
#include "qt_settingsinput.hpp"
#include "ui_qt_settingsports.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QSignalBlocker>
#include <QStandardItem>
#include <QStyle>
#include <QTreeWidget>

bool
SettingsPorts::portUsedByNetworkOrMouse(bool parallel, int port) const
{
    const uint32_t bus_flag = parallel ? DEVICE_LPT : DEVICE_COM;

    /* As chosen in the dialog, saved or not, once those pages are there. */
    for (int i = 0; i < NET_CARD_MAX; i++) {
        const int card = (Settings::settings && Settings::settings->network)
                           ? Settings::settings->network->netCard(i)
                           : net_cards_conf[i].device_num;
        const device_t *device = (card == NET_INTERNAL)
                                   ? machine_get_net_device(Settings::settings ? Settings::settings->currentMachine() : machine)
                                   : network_card_getdevice(card);
        if (device && (device->flags & bus_flag)
            && DeviceConfig::ConfiguredPort(device, i + 1) == port)
            return true;
    }

    const int mouse = (Settings::settings && Settings::settings->input)
                        ? Settings::settings->input->currentMouseType() : mouse_type;
    const int tablet = (Settings::settings && Settings::settings->input)
                         ? Settings::settings->input->currentTabletType() : tablet_type;
    const int currentMachine = Settings::settings ? Settings::settings->currentMachine() : machine;
    const device_t *mouse_devices[] = {
        (mouse == MOUSE_TYPE_INTERNAL) ? machine_get_mouse_device(currentMachine) : mouse_get_device(mouse),
        (tablet == TABLET_TYPE_INTERNAL) ? machine_get_tablet_device(currentMachine) : tablet_get_device(tablet)
    };
    for (const device_t *device : mouse_devices) {
        if (device && (device->flags & bus_flag)
            && DeviceConfig::ConfiguredPort(device, 0) == port)
            return true;
    }

    return false;
}

static QIcon
portIcon(const QString &name)
{
    if (name.startsWith(":/"))
        return QIcon(name);
    return QIcon(QStringLiteral(":/settings/qt/icons/%1.ico").arg(name));
}

SettingsPorts::Family
SettingsPorts::deviceFamily(const device_t *dev)
{
    if (dev == &lpt_prt_text_device || dev == &lpt_prt_escp_device ||
        dev == &lpt_prt_ps_device || dev == &lpt_prt_pcl_device || dev == &lpt_prt_pr201_device)
        return { tr("Printers"), ":/menuicons/qt/icons/documentation.ico", Expansion::TreeCategory::Printers };
    if (dev == &lpt_bpfdd_device || dev == &lpt_bpmcd_device || dev == &lpt_ditto_device)
        return { tr("Storage"), "floppy_and_cdrom_drives", Expansion::TreeCategory::Storage };
    if (dev == &char_modem_device || dev == &char_fujinet_com_device)
        return { tr("Networking"), "network", Expansion::TreeCategory::Network };
    if (dev == &char_loopback_com_device || dev == &char_loopback_lpt_device)
        return { tr("Diagnostics"), "diagnostics", Expansion::TreeCategory::Other };
    if (dev == &char_serial_passthrough_com_device || dev == &char_stdio_com_device ||
        dev == &char_pipe_lpt_device || dev == &char_pipe_com_device ||
        dev == &char_file_lpt_device || dev == &char_file_com_device)
        return { tr("Host connections"), "ports", Expansion::TreeCategory::Other };
    if (dev == &char_midi_com_device || dev == &dss_device || dev == &lpt_dac_device ||
        dev == &lpt_dac_stereo_device || dev == &lpt_dac_ftl_device || dev == &lpt_dac_soundjr_device ||
        dev == &lpt_msound_device || dev == &lpt_adlipt_device || dev == &lpt_opl3_device ||
        dev == &lpt_cms_device || dev == &lpt_tnd_device)
        return { tr("Audio"), "sound", Expansion::TreeCategory::Sound };
    return { tr("Other devices"), "other_peripherals", Expansion::TreeCategory::Other };
}

/* The existing controls own the pending selections, including the USB card
   shared with the board. The list and picker only edit those controls. */
class SettingsPorts::PortList : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(SettingsPorts)
public:
    struct Port {
        QString          name;
        QComboBox       *devices;
        QCheckBox       *enabled;
        QPushButton     *configure;
        Models::DeviceFn lookup;
        QString          icon;
    };

    PortList(QVBoxLayout *layout, const QString &prefix, const QVector<Port> &ports, int *configChanged = nullptr)
        : QWidget(layout->parentWidget()), prefix(prefix), ports(ports), usb(!configChanged)
    {
        layout->insertWidget(0, this);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *page = new QVBoxLayout(this);
        page->setContentsMargins(0, 0, 0, 0);
        table = new QTreeWidget;
        table->setObjectName(prefix + "Ports");
        table->setRootIsDecorated(false);
        table->setAlternatingRowColors(true);
        table->setUniformRowHeights(true);
        table->setIconSize(QSize(16, 16));
        table->setHeaderLabels({ usb ? tr("Type") : tr("Port"), tr("Device"), tr("Status") });
        table->header()->setStretchLastSection(false);
        table->header()->setMinimumSectionSize(fontMetrics().horizontalAdvance(QLatin1Char('M')) * 10);
        table->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        table->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        const int height = qMax(16, fontMetrics().height()) + 8;
        for (const auto &port : ports) {
            port.devices->hide();
            if (port.enabled)
                port.enabled->hide();
            if (port.configure)
                port.configure->hide();
            auto *item = new QTreeWidgetItem(table, { port.name });
            item->setIcon(0, portIcon(port.icon));
            item->setSizeHint(1, QSize(0, height));
            if (usb)
                connect(port.devices, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { refresh(); });
        }
        table->setFixedHeight(table->header()->sizeHint().height() + height * ports.size() + 2 * table->frameWidth());
        page->addWidget(table);
        auto *actions = new QHBoxLayout;
        choose = new QPushButton;
        choose->setObjectName(prefix + "Choose");
        actions->addWidget(choose);
        if (!usb) {
            configure = new QPushButton(portIcon("settings"), tr("Configure…"));
            configure->setObjectName(prefix + "Configure");
            actions->addWidget(configure);
            connect(configure, &QPushButton::clicked, this, [this, configChanged] {
                const int i = current();
                if (i < 0)
                    return;
                // char_init assigns one-based instances for both COM and LPT.
                const auto *dev = char_get_device(this->ports[i].devices->currentData().toInt());
                configChanged[i] |= DeviceConfig::ConfigureDevice(dev, i + 1);
            });
        }
        actions->addStretch();
        remove = new QPushButton(tr("Disconnect"));
        remove->setObjectName(prefix + "Disconnect");
        actions->addWidget(remove);
        page->addLayout(actions);
        connect(choose, &QPushButton::clicked, this, &PortList::pick);
        connect(remove, &QPushButton::clicked, this, [this] {
            if (current() < 0)
                return;
            auto *box = this->ports[current()].devices;
            box->setCurrentIndex(box->findData(0));
        });
        connect(table, &QTreeWidget::itemActivated, this, [this] { choose->click(); });
        connect(table, &QTreeWidget::currentItemChanged, this, [this] { refresh(); });
        connect(table, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
            auto *check = this->ports[table->indexOfTopLevelItem(item)].enabled;
            if (check && column == 0 && check->isEnabled()) {
                check->setChecked(item->checkState(0) == Qt::Checked);
                table->setCurrentItem(item);
            }
        });
        int first = 0;
        while (first < ports.size() && !ports[first].devices->isEnabled())
            ++first;
        table->setCurrentItem(table->topLevelItem(first < ports.size() ? first : 0));
    }

    void refresh()
    {
        const QSignalBlocker block(table);
        for (int i = 0; i < ports.size(); ++i) {
            const auto &p = ports[i];
            auto *item = table->topLevelItem(i);
            const bool available = usb ? p.devices->isEnabled() : p.enabled->isEnabled();
            const bool enabled = usb || p.enabled->isChecked();
            const bool assigned = p.devices->currentData().toInt() > 0;
            const bool busy = !usb && enabled && !p.devices->isEnabled() && p.devices->count() > 1;
            item->setDisabled(!available);
            if (p.enabled)
                item->setCheckState(0, enabled ? Qt::Checked : Qt::Unchecked);
            item->setText(1, assigned ? p.devices->currentText() : tr("None"));
            item->setToolTip(1, item->text(1));
            item->setText(2, !available ? tr("Unavailable") : !enabled ? tr("Disabled") :
                             busy ? tr("In use") : assigned ? tr("Connected") : tr("Free"));
            if (i == current()) {
                choose->setText(assigned ? tr("Change device…") : tr("Add device…"));
                const auto icon = item->icon(0);
                choose->setIcon(getIconWithIndicator(icon, choose->iconSize(), QIcon::Normal, assigned ? Browse : New));
                remove->setIcon(getIconWithIndicator(icon, remove->iconSize(), QIcon::Normal, Eject));
                choose->setEnabled(p.devices->isEnabled());
                remove->setEnabled(assigned && p.devices->isEnabled());
                if (configure)
                    configure->setEnabled(p.devices->isEnabled() && p.configure->isEnabled());
            }
        }
    }

private:
    static Family family(const Port &p, const device_t *dev)
    {
        return p.enabled ? deviceFamily(dev) : Family { p.name, p.icon };
    }

    int current() const { return table->indexOfTopLevelItem(table->currentItem()); }
    void pick();

    QString       prefix;
    QVector<Port> ports;
    bool          usb;
    QTreeWidget  *table;
    QPushButton  *choose;
    QPushButton  *configure = nullptr;
    QPushButton  *remove;
};

void
SettingsPorts::PortList::pick()
{
    const int initial = current();
    if (initial < 0 || !ports[initial].devices->isEnabled())
        return;

    QDialog dialog(this);
    dialog.setObjectName(prefix + "Picker");
    auto *page = new QVBoxLayout(&dialog);
    auto *title = new QLabel;
    auto bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    page->addWidget(title);
    auto *body = new QHBoxLayout;
    auto *categories = new QListWidget;
    categories->setObjectName(prefix + "Categories");
    categories->setIconSize(QSize(16, 16));
    categories->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    body->addWidget(categories);
    auto *right = new QVBoxLayout;
    auto *search = new QLineEdit;
    search->setObjectName(prefix + "Search");
    search->setPlaceholderText(tr("Search compatible devices…"));
    search->setClearButtonEnabled(true);
    right->addWidget(search);
    auto *devices = new QTreeWidget;
    devices->setObjectName(prefix + "Devices");
    devices->setRootIsDecorated(false);
    devices->setAlternatingRowColors(true);
    devices->setUniformRowHeights(true);
    devices->setHeaderLabels({ tr("Device"), usb ? tr("Interface") : tr("Category") });
    devices->header()->setStretchLastSection(false);
    devices->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    devices->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    devices->setSortingEnabled(true);
    devices->sortItems(0, Qt::AscendingOrder);
    right->addWidget(devices, 1);
    auto *info = new QLabel;
    info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    info->setWordWrap(true);
    right->addWidget(info);
    body->addLayout(right, 1);
    page->addLayout(body, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *apply = buttons->addButton(tr("Add device"), QDialogButtonBox::AcceptRole);
    apply->setObjectName(prefix + "Apply");
    auto *detach = buttons->addButton(tr("Disconnect"), QDialogButtonBox::DestructiveRole);
    detach->setObjectName(prefix + "Remove");
    page->addWidget(buttons);

    // A USB family edits its own control. Serial and parallel families
    // filter a single port's compatible devices.
    int target = initial;
    auto addFamily = [&](const Family &group, int port) {
        auto *item = new QListWidgetItem(portIcon(group.icon), group.name, categories);
        item->setSizeHint(QSize(0, qMax(16, fontMetrics().height()) + 8));
        item->setData(Qt::UserRole, port);
        return item;
    };
    if (usb) {
        for (int i = 0; i < ports.size(); ++i) {
            if (ports[i].devices->isEnabled()) {
                auto *item = addFamily({ ports[i].name, ports[i].icon }, i);
                if (i == initial)
                    categories->setCurrentItem(item);
            }
        }
    } else {
        const auto &p = ports[initial];
        addFamily({ tr("All devices"), p.icon }, initial);
        QMap<QString, QString> groups;
        for (int i = 0; i < p.devices->count(); ++i) {
            const int id = p.devices->itemData(i).toInt();
            if (id > 0) {
                const auto group = family(p, p.lookup(id));
                groups.insert(group.name, group.icon);
            }
        }
        for (auto it = groups.cbegin(); it != groups.cend(); ++it)
            addFamily({ it.key(), it.value() }, initial);
        categories->setCurrentRow(0);
    }

    const int em = fontMetrics().horizontalAdvance(QLatin1Char('M'));
    int width = 0;
    for (int i = 0; i < categories->count(); ++i)
        width = qMax(width, fontMetrics().horizontalAdvance(categories->item(i)->text()));
    categories->setFixedWidth(width + 44);
    const int rows = qBound(4, ports[initial].devices->count() - 1, 10);
    dialog.resize(width + 44 + (usb ? 34 : 43) * em,
                  94 + qMax(rows, categories->count()) * (qMax(16, fontMetrics().height()) + 8));

    auto selectionChanged = [&] {
        auto *item = devices->currentItem();
        const bool same = item && item->data(0, Qt::UserRole) == ports[target].devices->currentData();
        apply->setEnabled(item && !same);
        apply->setDefault(true);
        info->setVisible(!item);
        if (!item)
            info->setText(tr("No matching devices in this category."));
    };
    auto refill = [&] {
        const QSignalBlocker block(devices);
        auto *category = categories->currentItem();
        target = category->data(Qt::UserRole).toInt();
        const auto &p = ports[target];
        const bool replacing = p.devices->currentData().toInt() > 0;
        apply->setText(replacing ? tr("Change device") : tr("Add device"));
        dialog.setWindowTitle(apply->text());
        dialog.setWindowIcon(usb ? category->icon() : categories->item(0)->icon());
        title->setText(replacing ? tr("%1 · %2").arg(p.name, p.devices->currentText()) : p.name);
        detach->setVisible(replacing);
        devices->clear();
        devices->setSortingEnabled(false);
        QTreeWidgetItem *selected = nullptr;
        for (int i = 0; i < p.devices->count(); ++i) {
            const int id = p.devices->itemData(i).toInt();
            if (id <= 0)
                continue;
            const auto *dev = p.lookup(id);
            const auto group = family(p, dev);
            if (!usb && categories->currentRow() > 0 && category->text() != group.name)
                continue;
            const auto name = p.devices->itemText(i);
            const auto detail = usb ? QString::fromUtf8(device_get_bus_name(dev)) : group.name;
            const auto keywords = name + " " + detail + " " + QString::fromUtf8(dev->internal_name);
            if (!keywords.contains(search->text().trimmed(), Qt::CaseInsensitive))
                continue;
            auto *item = new QTreeWidgetItem(devices, { name, detail });
            item->setData(0, Qt::UserRole, id);
            item->setToolTip(0, name);
            item->setSizeHint(0, QSize(0, fontMetrics().height() + 9));
            if (p.devices->currentData().toInt() == id) {
                item->setIcon(0, style()->standardIcon(QStyle::SP_DialogApplyButton));
                selected = item;
            }
        }
        devices->setSortingEnabled(true);
        devices->setCurrentItem(selected ? selected : devices->topLevelItem(0));
        selectionChanged();
    };
    connect(devices, &QTreeWidget::currentItemChanged, &dialog, selectionChanged);
    connect(devices, &QTreeWidget::itemActivated, apply, &QPushButton::click);
    connect(search, &QLineEdit::textChanged, &dialog, refill);
    connect(categories, &QListWidget::currentRowChanged, &dialog, refill);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    constexpr int Disconnect = 2;
    connect(detach, &QPushButton::clicked, &dialog, [&] { dialog.done(Disconnect); });
    refill();
    search->setFocus();
    const int result = dialog.exec();
    if (result == QDialog::Rejected || (result == QDialog::Accepted && !apply->isEnabled()))
        return;
    const int id = result == QDialog::Accepted ? devices->currentItem()->data(0, Qt::UserRole).toInt() : 0;
    auto *box = ports[target].devices;
    const int index = box->findData(id);
    if (index >= 0 && box->isEnabled()) {
        table->setCurrentItem(table->topLevelItem(target));
        box->setCurrentIndex(index);
    }
}

void
SettingsPorts::setupPortLists()
{
    auto characterPorts = [this](const QString &type, const QString &check, const QString &icon, int count) {
        QVector<PortList::Port> rows;
        for (int i = 1; i <= count; ++i) {
            const QString suffix = type + QString::number(i);
            rows.append({ suffix.toUpper(), findChild<QComboBox *>("comboBox" + suffix),
                          findChild<QCheckBox *>("checkBox" + check + QString::number(i)),
                          findChild<QPushButton *>("pushButtonConfigure" + suffix), char_get_device, icon });
        }
        return rows;
    };
    lptList = new PortList(ui->verticalLayoutParallel, "lpt", characterPorts("Lpt", "Parallel", "parallel_ports", PARALLEL_MAX), lpt_device_cfg_changed);
    comList = new PortList(ui->verticalLayoutSerial, "com", characterPorts("Com", "Serial", "serial_ports", SERIAL_MAX_UI), com_device_cfg_changed);
    ui->comboBoxLptECPDMA->setMinimumContentsLength(8);
    ui->comboBoxLptECPDMA->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    ui->horizontalLayoutLptECPDMA->addStretch(1);
    ui->labelUsbCard->hide();
    ui->labelUsbMsd->hide();
    QVector<PortList::Port> usbPorts {
        { tr("Controller card"), ui->comboBoxUsbCard, nullptr, nullptr, usb_card_get_device, "usb_port" }
    };
    for (int i = 1; i <= USB_HUB_MAX; ++i) {
        auto *label = findChild<QLabel *>(QStringLiteral("labelUsbHub%1").arg(i));
        auto *combo = findChild<QComboBox *>(QStringLiteral("comboBoxUsbHub%1").arg(i));
        label->hide();
        usbPorts.append({ tr("Hub %1").arg(i), combo, nullptr, nullptr, usb_hub_get_device, "usb_hub_4port" });
    }
    usbPorts.append({ tr("Mass storage"), ui->comboBoxUsbMsd, nullptr, nullptr, usb_msd_get_device, "usb_msd" });
    usbList = new PortList(ui->verticalLayoutUsb, "usb", usbPorts);
    auto *drives = new QGroupBox(tr("USB mass storage drives"));
    auto *layout = new QVBoxLayout(drives);
    ui->gridLayoutUsb->removeItem(ui->horizontalLayoutUsbMsdDrives);
    ui->labelUsbMsdDrives->setText(tr("Select a USB Mass Storage channel on the SCSI bus for each drive."));
    layout->addWidget(ui->labelUsbMsdDrives);
    layout->addLayout(ui->horizontalLayoutUsbMsdDrives);
    ui->pushButtonUsbMsdHardDisks->setIcon(portIcon("hard_disk"));
    ui->pushButtonUsbMsdCdrom->setIcon(portIcon("cdrom"));
    ui->pushButtonUsbMsdRemovable->setIcon(portIcon("other_removable_devices"));
    ui->verticalLayoutUsb->insertWidget(1, drives);
}

SettingsPorts::SettingsPorts(QWidget *parent, bool useExpansion)
    : QWidget(parent)
    , ui(new Ui::SettingsPorts)
    , expansionMode(useExpansion)
{
    ui->setupUi(this);
    ui->labelSerialBoard->setText(ui->labelSerialBoard->text() + Preferences::labelColon());

    for (int i = 0; i < PARALLEL_MAX; i++) {
        scLpt[i]                  = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1)), nullptr);
        lpt_device_cfg_changed[i] = 0;
        if (auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1)))
            checkBox->setChecked(lpt_ports[i].enabled > 0);
    }

    /* Follow the selected machine's defaults in the new VM dialog until
       the user picks a board (including None) or toggles a port. */
    if (config_get_string("Machine", "machine", nullptr) ||
        config_get_string("Ports (COM & LPT)", "serial_board", nullptr))
        preferredSerialBoard = serial_board_type;
    else
        comPortsUsingDefaults = (1 << SERIAL_MAX_UI) - 1;
    connect(ui->comboBoxSerialBoard, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        preferredSerialBoard = ui->comboBoxSerialBoard->currentData().toInt();
    });

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        scCom[i]                  = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1)), nullptr);
        com_device_cfg_changed[i] = 0;
        if (com_ports[i].enabled)
            requestedComPorts |= 1 << i;
        if (auto *checkBox = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1)))
            connect(checkBox, &QCheckBox::toggled, this, [this, i](bool checked) {
                comPortsUsingDefaults &= ~(1 << i);
                if (checked)
                    requestedComPorts |= 1 << i;
                else
                    requestedComPorts &= ~(1 << i);
                updateComPortControls(i);
            });
    }

    onCurrentMachineChanged(machine);
    if (expansionMode)
        setupPortLists();
}

SettingsPorts::~SettingsPorts()
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        delete scLpt[i];
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        delete scCom[i];

    /* The card picked in the dialog no longer applies once it closes; the
       saved usb_card_type decides which machines have a USB bus again. */
    usb_card_pending = -1;

    delete ui;
}

void
SettingsPorts::updateLptPortTracking(int i)
{
    auto *comboBox = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
    if (comboBox == NULL)
        return;

    const int device = comboBox->currentData().toInt();
    auto *checkBox   = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
    const bool occupied = checkBox && checkBox->isChecked() && (device > 0) &&
                    (char_get_device(device) != &lpt_ditto_device);

    Harddrives::busTrackClass->device_track(occupied ? 1 : 0, DEV_LPT, TAPE_BUS_LPT, i);
}

void
SettingsPorts::updateLptPortControls(int i)
{
    auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
    auto *comboBox = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
    auto *buttonCfg = findChild<QPushButton *>(QString("pushButtonConfigureLpt%1").arg(i + 1));
    if (!checkBox || !comboBox)
        return;

    const bool enabled = checkBox->isChecked();
    const bool available = !machine_has_bus(machineId, MACHINE_PC98) || i == 0;
    if (expansionMode)
        checkBox->setEnabled(available);
    comboBox->setEnabled(available && enabled && comboBox->model()->rowCount() > 1
                         && !portUsedByNetworkOrMouse(true, i));
    if (buttonCfg) {
        const int device = comboBox->currentData().toInt();
        buttonCfg->setEnabled(enabled && device_has_config(char_get_device(device)));
    }
    if (lptList)
        lptList->refresh();
}

void
SettingsPorts::updatePortControls()
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        updateLptPortControls(i);
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        updateComPortControls(i);
}

void
SettingsPorts::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updatePortControls();
}

void
SettingsPorts::updateSerialBoardControls()
{
    const QVariant data  = ui->comboBoxSerialBoard->currentData();
    const int      board = data.isValid() ? data.toInt() : 0;
    const bool     valid = (board > 0) && (board < serial_board_get_ndev()) &&
                       device_has_config(serial_board_get_device(board));

    ui->pushButtonConfigureSerialBoard->setEnabled(valid);
}

void
SettingsPorts::updateComPortControls(int i)
{
    auto *checkBox = findChild<QCheckBox *>(QString("checkBoxSerial%1").arg(i + 1));
    auto *comboBox = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
    auto *buttonCfg = findChild<QPushButton *>(QString("pushButtonConfigureCom%1").arg(i + 1));
    if (!checkBox || !comboBox)
        return;

    const int  board     = ui->comboBoxSerialBoard->currentData().toInt();
    const bool available = serial_board_get_ports(machineId, board) & (1 << i);
    const bool enabled   = requestedComPorts & (1 << i);

    /* Keep the user's choice when switching to a board without this port. */
    const QSignalBlocker blocker(checkBox);
    checkBox->setChecked(available && enabled);
    checkBox->setEnabled(available);
    comboBox->setEnabled(available && enabled && comboBox->model()->rowCount() > 1
                         && !portUsedByNetworkOrMouse(false, i));
    if (buttonCfg) {
        const int device = comboBox->currentData().toInt();
        buttonCfg->setEnabled(available && enabled && device_has_config(char_get_device(device)));
    }
    if (comList)
        comList->refresh();
}

void
SettingsPorts::updateDevicePortControls()
{
    for (int i = 0; i < PARALLEL_MAX; i++)
        updateLptPortControls(i);
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        updateComPortControls(i);
}

int
SettingsPorts::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    has_changed |= serial_board_cfg_changed;
    has_changed |= (serial_board_type != ui->comboBoxSerialBoard->currentData().toInt());
    has_changed |= (jumpered_internal_ecp_dma != ui->comboBoxLptECPDMA->currentData().toInt());
    has_changed |= (usb_card_type != ui->comboBoxUsbCard->currentData().toInt());
    for (int i = 0; i < USB_HUB_MAX; i++)
        has_changed |= (usb_hub_type[i] != findChild<QComboBox *>(QString("comboBoxUsbHub%1").arg(i + 1))->currentData().toInt());
    has_changed |= (usb_msd_type != ui->comboBoxUsbMsd->currentData().toInt());

    for (int i = 0; i < PARALLEL_MAX; i++) {
        auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
        if (checkBox != NULL)
            has_changed |= (lpt_ports[i].enabled != (checkBox->isChecked() ? 1 : 0));

        int device_changed = lpt_device_cfg_changed[i];
        auto *comboBox = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        if (comboBox != NULL) {
            int device = comboBox->currentData().toInt();
            device_changed |= (lpt_ports[i].device != device);
            if ((lpt_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG) || !(char_get_device(device)->flags & DEVICE_HOTPLUG_IN))
                has_changed |= device_changed;
            else
                soft_changed |= device_changed;
        } else {
            has_changed |= device_changed;
        }
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        has_changed |= (com_ports[i].enabled != ((requestedComPorts >> i) & 1));

        int device_changed = com_device_cfg_changed[i];
    	auto *comboBox = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        if (comboBox != NULL) {
            int device = comboBox->currentData().toInt();
            device_changed |= (com_ports[i].device != device);
            if ((com_ports[i].hotunplug >= CHAR_PORT_NOHOTUNPLUG) || !(char_get_device(device)->flags & DEVICE_HOTPLUG_IN))
                has_changed |= device_changed;
            else
                soft_changed |= device_changed;
        } else {
            has_changed |= device_changed;
        }
    }

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                         (soft_changed ? SETTINGS_CHANGED : 0);
}

void
SettingsPorts::restore()
{
}

void
SettingsPorts::save(int soft)
{
    for (int i = 0; i < PARALLEL_MAX; i++) {
        auto *cbox     = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(i + 1));
        if (cbox != NULL)
            lpt_ports[i].device = cbox->currentData().toInt();
        if (checkBox != NULL)
            lpt_ports[i].enabled = checkBox->isChecked() ? 1 : 0;
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        auto *cbox     = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        if (cbox != NULL)
            com_ports[i].device = cbox->currentData().toInt();
        com_ports[i].enabled = (requestedComPorts >> i) & 1;
    }

    if (soft)
        return;

    jumpered_internal_ecp_dma = ui->comboBoxLptECPDMA->currentData().toInt();
    serial_board_type         = ui->comboBoxSerialBoard->currentData().toInt();
    usb_card_type             = ui->comboBoxUsbCard->currentData().toInt();
    usb_msd_type              = ui->comboBoxUsbMsd->currentData().toInt();
    for (int i = 0; i < USB_HUB_MAX; i++)
        usb_hub_type[i] = findChild<QComboBox *>(QString("comboBoxUsbHub%1").arg(i + 1))->currentData().toInt();
}

int
SettingsPorts::usbMsd() const
{
    return (ui->comboBoxUsbMsd->count() > 0) ? ui->comboBoxUsbMsd->currentData().toInt() : usb_msd_type;
}

bool
SettingsPorts::lptEnabled(int port) const
{
    const auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(port + 1));

    return checkBox ? checkBox->isChecked() : (lpt_ports[port].enabled > 0);
}

QVector<int>
SettingsPorts::modemPorts() const
{
    const int    available = serial_board_get_ports(machineId, ui->comboBoxSerialBoard->currentData().toInt());
    QVector<int> ports;

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        const auto *cbox = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        if (cbox && (available & requestedComPorts & (1 << i)) &&
            (char_get_device(cbox->currentData().toInt()) == &char_modem_device))
            ports.append(i);
    }
    return ports;
}

void
SettingsPorts::configureModem(int port)
{
    com_device_cfg_changed[port] |= DeviceConfig::ConfigureDevice(&char_modem_device, port + 1);
    emit modemConfigured();
}

void
SettingsPorts::modemChanged(int port)
{
    com_device_cfg_changed[port] = 1;
}

/* The character devices, for the parallel and serial port lists alike. */
static const QVector<Models::Device> &
charDevices()
{
    return Models::Devices(
        char_get_device,
        [](int c) -> const char * {
            const device_t *dev = char_get_device(c);
            return (dev != nullptr) ? dev->internal_name : nullptr;
        },
        [](int c) -> int {
            const device_t *dev = char_get_device(c);
            return (dev != nullptr) && device_available(dev);
        },
        -1);
}

void
SettingsPorts::onCurrentMachineChanged(int machineId)
{
    this->machineId = machineId;

    auto *lptEcpDmaModel   = ui->comboBoxLptECPDMA->model();
    auto  removeRowsEcpDma = lptEcpDmaModel->rowCount();

    int has_jumpers = !!machine_has_jumpered_ecp_dma(machineId, DMA_ANY);

    int selectedRow           = 0;
    const QVariant currentDma = ui->comboBoxLptECPDMA->currentData();
    const int preferredDma    = currentDma.isValid() ? currentDma.toInt() : jumpered_internal_ecp_dma;

    Models::Batch ecpDmaRows(lptEcpDmaModel);
    for (int i = 0; i < 9; ++i) {
        int j = machine_map_jumpered_ecp_dma(i);

        if ((has_jumpers && ((j == DMA_NONE) || !machine_has_jumpered_ecp_dma(machineId, j))) || (!has_jumpers && (j != DMA_NONE)))
            continue;

        QString name = tr(machine_get_jumpered_ecp_dma_name(i));
        int     row  = ecpDmaRows.add(name, j);

        if (j == preferredDma)
            selectedRow = row - removeRowsEcpDma;
    }

    ecpDmaRows.commit();
    lptEcpDmaModel->removeRows(0, removeRowsEcpDma);
    ui->comboBoxLptECPDMA->setCurrentIndex(selectedRow);
    ui->comboBoxLptECPDMA->setEnabled(has_jumpers && lptEcpDmaModel->rowCount() > 1);

    requestedComPorts = (requestedComPorts & ~comPortsUsingDefaults) |
                        (serial_default_ports(machineId) & comPortsUsingDefaults);
    auto     *serialBoardModel = ui->comboBoxSerialBoard->model();
    const int removeRowsBoard  = serialBoardModel->rowCount();
    const int preferredBoard   = (preferredSerialBoard < 0) ? serial_board_get_default(machineId, requestedComPorts)
                                                           : preferredSerialBoard;
    selectedRow = 0;

    Models::Batch serialBoardRows(serialBoardModel);
    for (const auto &board : Models::Devices(serial_board_get_device, serial_board_get_internal_name, nullptr, 0)) {
        if (!serial_board_is_valid(machineId, board.id))
            continue;

        int row = serialBoardRows.add(board.name, board.id);
        if (board.id == preferredBoard)
            selectedRow = row - removeRowsBoard;
    }
    serialBoardRows.commit();
    serialBoardModel->removeRows(0, removeRowsBoard);
    {
        const QSignalBlocker blocker(ui->comboBoxSerialBoard);
        ui->comboBoxSerialBoard->setCurrentIndex(selectedRow);
    }
    updateSerialBoardControls();

    // LPT Device
#define CBOX_MAX MAX(PARALLEL_MAX, SERIAL_MAX_UI)
    QComboBox          *cbox[CBOX_MAX]         = { 0 };
    QAbstractItemModel *models[CBOX_MAX]       = { 0 };
    int                 removeRows_[CBOX_MAX]  = { 0 };
    int                 selectedRows[CBOX_MAX] = { 0 };
    int                 preferredDevices[CBOX_MAX] = { 0 };

    for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
        scLpt[i]->removeRows();
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxLpt%1").arg(i + 1));
        const QVariant current = cbox[i]->currentData();
        preferredDevices[i] = current.isValid() ? current.toInt() : lpt_ports[i].device;
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
    }

    const auto &chars = charDevices();

    std::vector<Models::Batch> lptRows(models, models + PARALLEL_MAX);
    for (const auto &device : chars) {
        if ((device.dev->flags & DEVICE_LPT) && device.available && device_is_valid(device.dev, machineId)) {
            for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
                int row = lptRows[i].add(device.name, device.id);
                scLpt[i]->addDevice(nullptr, device.name);

                if (device.id == preferredDevices[i])
                    selectedRows[i] = row - removeRows_[i];
            }
        }
    }

    for (uint8_t i = 0; i < PARALLEL_MAX; ++i) {
        {
            const QSignalBlocker blocker(cbox[i]);
            lptRows[i].commit();
            models[i]->removeRows(0, removeRows_[i]);
            cbox[i]->setCurrentIndex(selectedRows[i]);
        }
        updateLptPortControls(i);
        updateLptPortTracking(i);
    }

    // COM Device
    for (uint8_t i = 0; i < SERIAL_MAX_UI; ++i) {
        scCom[i]->removeRows();
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxCom%1").arg(i + 1));
        const QVariant current = cbox[i]->currentData();
        preferredDevices[i] = current.isValid() ? current.toInt() : com_ports[i].device;
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
        selectedRows[i] = 0;
    }

    std::vector<Models::Batch> comRows(models, models + SERIAL_MAX_UI);
    for (const auto &device : chars) {
        if ((device.dev->flags & DEVICE_COM) && device.available && device_is_valid(device.dev, machineId)) {
            for (uint8_t i = 0; i < SERIAL_MAX_UI; ++i) {
                int row = comRows[i].add(device.name, device.id);
                scCom[i]->addDevice(nullptr, device.name);

                if (device.id == preferredDevices[i])
                    selectedRows[i] = row - removeRows_[i];
            }
        }
    }

    for (int i = 0; i < SERIAL_MAX_UI; i++) {
        {
            const QSignalBlocker blocker(cbox[i]);
            comRows[i].commit();
            models[i]->removeRows(0, removeRows_[i]);
            cbox[i]->setCurrentIndex(selectedRows[i]);
        }
        updateComPortControls(i);
    }

    // USB card: a selection updates the hub list and the other pages, so the
    // signals are blocked while the list is rebuilt, and only the final
    // selection counts.
    auto *usbCardModel   = ui->comboBoxUsbCard->model();
    auto  removeRowsCard = usbCardModel->rowCount();
    int   curCard        = (removeRowsCard > 0) ? ui->comboBoxUsbCard->currentData().toInt() : usb_card_type;

    selectedRow = 0;
    {
        const QSignalBlocker blockCard(ui->comboBoxUsbCard);
        Models::Batch        usbCardRows(usbCardModel);

        for (const auto &card : Models::Devices(usb_card_get_device, usb_card_get_internal_name, nullptr, 0)) {
            if (device_is_valid(card.dev, machineId) == 0)
                continue;

            int row = usbCardRows.add(card.name, card.id);
            if (card.id == curCard)
                selectedRow = row - removeRowsCard;
        }
        usbCardRows.commit();
        usbCardModel->removeRows(0, removeRowsCard);
        ui->comboBoxUsbCard->setEnabled(usbCardModel->rowCount() > 1);
        ui->comboBoxUsbCard->setCurrentIndex(-1);
    }
    ui->comboBoxUsbCard->setCurrentIndex(selectedRow);
}

/* The hub is a USB device: it is offered only while the machine, or the
   USB card chosen, has a USB bus. */
void
SettingsPorts::updateUsbHubList()
{
    for (int i = 0; i < USB_HUB_MAX; i++) {
        auto *combo         = findChild<QComboBox *>(QString("comboBoxUsbHub%1").arg(i + 1));
        auto *usbHubModel   = combo->model();
        auto  removeRowsHub = usbHubModel->rowCount();
        int   curHub        = (removeRowsHub > 0) ? combo->currentData().toInt() : usb_hub_type[i];
        int   selectedRow   = 0;

        Models::Batch usbHubRows(usbHubModel);
        for (const auto &hub : Models::Devices(usb_hub_get_device, usb_hub_get_internal_name, nullptr, 0)) {
            if (device_is_valid(hub.dev, machineId) == 0)
                continue;

            int row = usbHubRows.add(hub.name, hub.id);
            if (hub.id == curHub)
                selectedRow = row - removeRowsHub;
        }
        usbHubRows.commit();
        usbHubModel->removeRows(0, removeRowsHub);
        combo->setEnabled(usbHubModel->rowCount() > 1);
        combo->setCurrentIndex(-1);
        combo->setCurrentIndex(selectedRow);
    }
}

void
SettingsPorts::on_comboBoxSerialBoard_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateSerialBoardControls();
    for (int i = 0; i < SERIAL_MAX_UI; i++)
        updateComPortControls(i);
}

void
SettingsPorts::on_pushButtonConfigureSerialBoard_clicked()
{
    const QVariant data  = ui->comboBoxSerialBoard->currentData();
    const int      board = data.isValid() ? data.toInt() : 0;
    if ((board <= 0) || (board >= serial_board_get_ndev()))
        return;

    const device_t *device = serial_board_get_device(board);
    if (device == NULL)
        return;

    if (DeviceConfig::ConfigureDevice(device)) {
        serial_board_cfg_changed = 1;
        for (int i = 0; i < SERIAL_MAX_UI; i++)
            updateComPortControls(i);
    }
}

void
SettingsPorts::on_comboBoxUsbCard_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    usb_card_pending = ui->comboBoxUsbCard->currentData().toInt();
    updateUsbHubList();
    updateUsbMsdList();
    emit usbBusChanged(machineId);
}

/* USB mass storage is offered like the hub. It holds no drives of its own:
   they sit on the SCSI bus it bridges, set up on the drive pages, which the
   two buttons under it open. */
void
SettingsPorts::updateUsbMsdList()
{
    auto *usbMsdModel   = ui->comboBoxUsbMsd->model();
    auto  removeRowsMsd = usbMsdModel->rowCount();
    int   curMsd        = (removeRowsMsd > 0) ? ui->comboBoxUsbMsd->currentData().toInt() : usb_msd_type;
    int   selectedRow   = 0;

    Models::Batch usbMsdRows(usbMsdModel);
    for (const auto &msd : Models::Devices(usb_msd_get_device, usb_msd_get_internal_name, nullptr, 0)) {
        if (device_is_valid(msd.dev, machineId) == 0)
            continue;

        int row = usbMsdRows.add(msd.name, msd.id);
        if (msd.id == curMsd)
            selectedRow = row - removeRowsMsd;
    }
    usbMsdRows.commit();
    usbMsdModel->removeRows(0, removeRowsMsd);
    ui->comboBoxUsbMsd->setEnabled(usbMsdModel->rowCount() > 1);
    ui->comboBoxUsbMsd->setCurrentIndex(-1);
    ui->comboBoxUsbMsd->setCurrentIndex(selectedRow);
}

void
SettingsPorts::on_comboBoxUsbMsd_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    const bool on = (ui->comboBoxUsbMsd->currentData().toInt() > 0);

    ui->labelUsbMsdDrives->setEnabled(on);
    ui->pushButtonUsbMsdHardDisks->setEnabled(on);
    ui->pushButtonUsbMsdCdrom->setEnabled(on);
    ui->pushButtonUsbMsdRemovable->setEnabled(on);
}

void
SettingsPorts::on_pushButtonUsbMsdHardDisks_clicked()
{
    emit drivePageRequested(DrivePage::HardDisks);
}

void
SettingsPorts::on_pushButtonUsbMsdCdrom_clicked()
{
    emit drivePageRequested(DrivePage::Cdrom);
}

void
SettingsPorts::on_pushButtonUsbMsdRemovable_clicked()
{
    emit drivePageRequested(DrivePage::Removable);
}

void
SettingsPorts::on_comboBoxLpt1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(0);
    updateLptPortControls(0);
}

void
SettingsPorts::on_pushButtonConfigureLpt1_clicked()
{
    int   lptDevice = ui->comboBoxLpt1->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[0] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_comboBoxLpt2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(1);
    updateLptPortControls(1);
}

void
SettingsPorts::on_pushButtonConfigureLpt2_clicked()
{
    int   lptDevice = ui->comboBoxLpt2->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[1] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_comboBoxLpt3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(2);
    updateLptPortControls(2);
}

void
SettingsPorts::on_pushButtonConfigureLpt3_clicked()
{
    int   lptDevice = ui->comboBoxLpt3->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[2] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_comboBoxLpt4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateLptPortTracking(3);
    updateLptPortControls(3);
}

void
SettingsPorts::on_pushButtonConfigureLpt4_clicked()
{
    int   lptDevice = ui->comboBoxLpt4->currentData().toInt();
    auto *device    = char_get_device(lptDevice);

    lpt_device_cfg_changed[3] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_checkBoxParallel1_stateChanged(int state)
{
    (void) state;
    updateLptPortControls(0);
    on_comboBoxLpt1_currentIndexChanged(0);
}

void
SettingsPorts::on_checkBoxParallel2_stateChanged(int state)
{
    (void) state;
    updateLptPortControls(1);
    on_comboBoxLpt2_currentIndexChanged(0);
}

void
SettingsPorts::on_checkBoxParallel3_stateChanged(int state)
{
    (void) state;
    updateLptPortControls(2);
    on_comboBoxLpt3_currentIndexChanged(0);
}

void
SettingsPorts::on_checkBoxParallel4_stateChanged(int state)
{
    (void) state;
    updateLptPortControls(3);
    on_comboBoxLpt4_currentIndexChanged(0);
}

void
SettingsPorts::on_comboBoxCom1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(0);
}

void
SettingsPorts::on_pushButtonConfigureCom1_clicked()
{
    int   comDevice = ui->comboBoxCom1->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    com_device_cfg_changed[0] = DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsPorts::on_comboBoxCom2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(1);
}

void
SettingsPorts::on_pushButtonConfigureCom2_clicked()
{
    int   comDevice = ui->comboBoxCom2->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    com_device_cfg_changed[1] = DeviceConfig::ConfigureDevice(device, 2);
}

void
SettingsPorts::on_comboBoxCom3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(2);
}

void
SettingsPorts::on_pushButtonConfigureCom3_clicked()
{
    int   comDevice = ui->comboBoxCom3->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    com_device_cfg_changed[2] = DeviceConfig::ConfigureDevice(device, 3);
}

void
SettingsPorts::on_comboBoxCom4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    updateComPortControls(3);
}

void
SettingsPorts::on_pushButtonConfigureCom4_clicked()
{
    int   comDevice = ui->comboBoxCom4->currentData().toInt();
    auto *device    = char_get_device(comDevice);

    com_device_cfg_changed[3] = DeviceConfig::ConfigureDevice(device, 4);
}
