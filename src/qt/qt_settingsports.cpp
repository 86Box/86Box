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
#include <86box/mouse.h>
#include <86box/network.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/serial.h>
#include <86box/char.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/firewire.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"
#include "qt_preferences.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settings_bus_tracking.hpp"
#include "qt_harddrive_common.hpp"

#include "qt_settingsports.hpp"
#include "qt_settings.hpp"
#include "qt_settingsinput.hpp"
#include "qt_settingsnetwork.hpp"
#include "ui_qt_settingsports.h"

#include <QSignalBlocker>
#include <QStandardItem>

static int
configured_port(const device_t *device, int instance)
{
    if (!device)
        return -1;

    if (instance > 0)
        device_context_inst(device, instance);
    else
        device_context(device);

    const int port = device_get_config_int("port");
    device_context_restore();
    return port;
}

bool
SettingsPorts::portUsedByNetworkOrMouse(bool parallel, int port) const
{
    const uint32_t bus_flag = parallel ? DEVICE_LPT : DEVICE_COM;

    for (int i = 0; i < NET_CARD_MAX; i++) {
        const int card = (Settings::settings && Settings::settings->network)
                           ? Settings::settings->network->netCard(i)
                           : net_cards_conf[i].device_num;
        const device_t *device = (card == NET_INTERNAL)
                                   ? machine_get_net_device(Settings::settings ? Settings::settings->currentMachine() : machine)
                                   : network_card_getdevice(card);
        if (device && (device->flags & bus_flag)
            && configured_port(device, i + 1) == port)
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
            && configured_port(device, 0) == port)
            return true;
    }

    return false;
}

SettingsPorts::SettingsPorts(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsPorts)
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
    firewire_card_pending = -1;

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
    comboBox->setEnabled(available && enabled && comboBox->model()->rowCount() > 1
                         && !portUsedByNetworkOrMouse(true, i));
    if (buttonCfg) {
        const int device = comboBox->currentData().toInt();
        buttonCfg->setEnabled(enabled && device_has_config(char_get_device(device)));
    }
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
    has_changed |= (firewire_card_type != ui->comboBoxFireWireCard->currentData().toInt());
    has_changed |= (firewire_msd_type != ui->comboBoxFireWireMsd->currentData().toInt());
    has_changed |= firewire_kd_cfg_changed;
    has_changed |= (firewire_kd_type != ui->comboBoxFireWireKd->currentData().toInt());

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
    firewire_card_type        = ui->comboBoxFireWireCard->currentData().toInt();
    firewire_msd_type         = ui->comboBoxFireWireMsd->currentData().toInt();
    firewire_kd_type          = ui->comboBoxFireWireKd->currentData().toInt();
    for (int i = 0; i < USB_HUB_MAX; i++)
        usb_hub_type[i] = findChild<QComboBox *>(QString("comboBoxUsbHub%1").arg(i + 1))->currentData().toInt();
}

int
SettingsPorts::usbMsd() const
{
    return (ui->comboBoxUsbMsd->count() > 0) ? ui->comboBoxUsbMsd->currentData().toInt() : usb_msd_type;
}

int
SettingsPorts::fireWireMsd() const
{
    return (ui->comboBoxFireWireMsd->count() > 0) ? ui->comboBoxFireWireMsd->currentData().toInt() : firewire_msd_type;
}

bool
SettingsPorts::lptEnabled(int port) const
{
    const auto *checkBox = findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(port + 1));

    return checkBox ? checkBox->isChecked() : (lpt_ports[port].enabled > 0);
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

    auto *fwCardModel   = ui->comboBoxFireWireCard->model();
    auto  removeRowsFw  = fwCardModel->rowCount();
    int   curFwCard     = (removeRowsFw > 0) ? ui->comboBoxFireWireCard->currentData().toInt() : firewire_card_type;

    selectedRow = 0;
    {
        const QSignalBlocker blockFw(ui->comboBoxFireWireCard);
        Models::Batch        fwCardRows(fwCardModel);

        for (const auto &card : Models::Devices(firewire_card_get_device, firewire_card_get_internal_name, nullptr, 0)) {
            if (device_is_valid(card.dev, machineId) == 0)
                continue;

            int row = fwCardRows.add(card.name, card.id);
            if (card.id == curFwCard)
                selectedRow = row - removeRowsFw;
        }
        fwCardRows.commit();
        fwCardModel->removeRows(0, removeRowsFw);
        ui->comboBoxFireWireCard->setEnabled(fwCardModel->rowCount() > 1);
        ui->comboBoxFireWireCard->setCurrentIndex(-1);
    }
    ui->comboBoxFireWireCard->setCurrentIndex(selectedRow);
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

void
SettingsPorts::refreshUsbLists()
{
    updateUsbHubList();
    updateUsbMsdList();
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
SettingsPorts::updateFireWireMsdList()
{
    auto *fwMsdModel   = ui->comboBoxFireWireMsd->model();
    auto  removeRowsFw = fwMsdModel->rowCount();
    int   curFwMsd     = (removeRowsFw > 0) ? ui->comboBoxFireWireMsd->currentData().toInt() : firewire_msd_type;
    int   selectedRow  = 0;
    bool  hasBus       = firewire_has_bus(machineId) != 0;

    Models::Batch fwMsdRows(fwMsdModel);
    for (const auto &msd : Models::Devices(firewire_msd_get_device, firewire_msd_get_internal_name, nullptr, 0)) {
        if (msd.id > 0 && !hasBus)
            continue;

        int row = fwMsdRows.add(msd.name, msd.id);
        if (msd.id == curFwMsd)
            selectedRow = row - removeRowsFw;
    }
    fwMsdRows.commit();
    fwMsdModel->removeRows(0, removeRowsFw);
    ui->comboBoxFireWireMsd->setEnabled(fwMsdModel->rowCount() > 1);
    ui->comboBoxFireWireMsd->setCurrentIndex(-1);
    ui->comboBoxFireWireMsd->setCurrentIndex(selectedRow);
}

void
SettingsPorts::on_comboBoxFireWireCard_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    firewire_card_pending = ui->comboBoxFireWireCard->currentData().toInt();
    updateFireWireMsdList();
    updateFireWireKdList();
}

void
SettingsPorts::on_comboBoxFireWireMsd_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    const bool on = (ui->comboBoxFireWireMsd->currentData().toInt() > 0);

    ui->labelFireWireMsdDrives->setEnabled(on);
    ui->pushButtonFireWireMsdHardDisks->setEnabled(on);
    ui->pushButtonFireWireMsdCdrom->setEnabled(on);
    ui->pushButtonFireWireMsdRemovable->setEnabled(on);
}

void
SettingsPorts::on_pushButtonFireWireMsdHardDisks_clicked()
{
    emit drivePageRequested(DrivePage::HardDisks);
}

void
SettingsPorts::on_pushButtonFireWireMsdCdrom_clicked()
{
    emit drivePageRequested(DrivePage::Cdrom);
}

void
SettingsPorts::on_pushButtonFireWireMsdRemovable_clicked()
{
    emit drivePageRequested(DrivePage::Removable);
}

void
SettingsPorts::updateFireWireKdList()
{
    auto *fwKdModel   = ui->comboBoxFireWireKd->model();
    auto  removeRows  = fwKdModel->rowCount();
    int   curFwKd     = (removeRows > 0) ? ui->comboBoxFireWireKd->currentData().toInt() : firewire_kd_type;
    int   selectedRow = 0;
    bool  hasBus      = firewire_has_bus(machineId) != 0;

    Models::Batch fwKdRows(fwKdModel);
    for (const auto &kd : Models::Devices(firewire_kd_get_device, firewire_kd_get_internal_name, nullptr, 0)) {
        if (kd.id > 0 && !hasBus)
            continue;

        int row = fwKdRows.add(kd.name, kd.id);
        if (kd.id == curFwKd)
            selectedRow = row - removeRows;
    }
    fwKdRows.commit();
    fwKdModel->removeRows(0, removeRows);
    ui->comboBoxFireWireKd->setEnabled(fwKdModel->rowCount() > 1);
    ui->comboBoxFireWireKd->setCurrentIndex(-1);
    ui->comboBoxFireWireKd->setCurrentIndex(selectedRow);
}

void
SettingsPorts::on_comboBoxFireWireKd_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    const int kd = ui->comboBoxFireWireKd->currentData().toInt();
    ui->pushButtonConfigureFireWireKd->setEnabled((kd > 0) && device_has_config(firewire_kd_get_device(kd)));
}

void
SettingsPorts::on_pushButtonConfigureFireWireKd_clicked()
{
    const int kd = ui->comboBoxFireWireKd->currentData().toInt();
    if (kd <= 0 || kd >= firewire_kd_get_ndev())
        return;

    if (DeviceConfig::ConfigureDevice(firewire_kd_get_device(kd)))
        firewire_kd_cfg_changed = 1;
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
