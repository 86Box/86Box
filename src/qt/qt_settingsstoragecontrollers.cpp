/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Storage devices configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <QStringBuilder>
extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/fdc_ext.h>
#include <86box/cdrom_interface.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/cassette.h>
#include <86box/fdd.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_filefield.hpp"
#include "qt_models_common.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"
#include "qt_util.hpp"

#include "qt_settingsstoragecontrollers.hpp"
#include "ui_qt_settingsstoragecontrollers.h"

SettingsStorageControllers::SettingsStorageControllers(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsStorageControllers)
{
    inMachineChange = true;
    ui->setupUi(this);

    for (uint8_t i = 0; i < HDC_MAX; ++i) {
        scHD[i]       = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxHD%1").arg(i + 1)), nullptr);
        hdc_cfg_changed[i] = 0;
        hdcCurrent[i] = hdc_current[i];
    }

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
        scSCSI[i]     = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxSCSI%1").arg(i + 1)), nullptr);
        scsi_card_cfg_changed[i] = 0;
        scsiCardCurrent[i] = scsi_card_current[i];
    }

    scFD          = new SettingsCompleter(ui->comboBoxFD, nullptr);
    scCDInterface = new SettingsCompleter(ui->comboBoxCDInterface, nullptr);

    fdc_cfg_changed             = 0;
    cdrom_interface_cfg_changed = 0;

    fdcCurrent[0]         = fdc_current[0];
    cdromInterfaceCurrent = cdrom_interface_current;

    ui->checkBoxIDETurbo->setChecked(ide_turbo > 0);

    ui->checkBoxCassette->setChecked(cassette_enable > 0);

    onCurrentMachineChanged(machine);
}

SettingsStorageControllers::~SettingsStorageControllers()
{
    delete scCDInterface;
    delete scFD;

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i)
        delete scSCSI[i];

    for (uint8_t i = 0; i < HDC_MAX; ++i)
        delete scHD[i];

    delete ui;
}

int
SettingsStorageControllers::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    for (uint8_t i = 0; i < HDC_MAX; ++i) {
        QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxHD%1").arg(i + 1));
        has_changed |= (hdc_current[i]          != cbox->currentData().toInt());
        has_changed |= hdc_cfg_changed[i];
    }

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
        QComboBox *cbox      = findChild<QComboBox *>(QString("comboBoxSCSI%1").arg(i + 1));
        has_changed |= (scsi_card_current[i]    != cbox->currentData().toInt());
        has_changed |= scsi_card_cfg_changed[i];
    }

    has_changed |= (fdc_current[0]          != ui->comboBoxFD->currentData().toInt());
    has_changed |= fdc_cfg_changed;
    has_changed |= (cdrom_interface_current != ui->comboBoxCDInterface->currentData().toInt());
    has_changed |= cdrom_interface_cfg_changed;
    has_changed |= (cassette_enable         != (ui->checkBoxCassette->isChecked() ? 1 : 0));

    soft_changed |= (ide_turbo != (ui->checkBoxIDETurbo->isChecked() ? 1 : 0));

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : (soft_changed ? SETTINGS_CHANGED : 0);
}

void
SettingsStorageControllers::restore()
{
}

int
SettingsStorageControllers::hdcCard(int i) const
{
    const QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxHD%1").arg(i + 1));

    return cbox ? cbox->currentData().toInt() : 0;
}

int
SettingsStorageControllers::fdcCard() const
{
    return (ui->comboBoxFD->currentIndex() >= 0) ? ui->comboBoxFD->currentData().toInt() : fdc_current[0];
}

int
SettingsStorageControllers::scsiCard(int i) const
{
    const QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxSCSI%1").arg(i + 1));

    return cbox ? cbox->currentData().toInt() : 0;
}

void
SettingsStorageControllers::save(int soft)
{
    ide_turbo = ui->checkBoxIDETurbo->isChecked() ? 1 : 0;
    ide_turbo_update();

    if (soft)
        return;

    /* Storage devices category */
    for (uint8_t i = 0; i < HDC_MAX; ++i) {
        QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxHD%1").arg(i + 1));
        hdc_current[i]  = cbox->currentData().toInt();
    }

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
        QComboBox *cbox      = findChild<QComboBox *>(QString("comboBoxSCSI%1").arg(i + 1));
        scsi_card_current[i] = cbox->currentData().toInt();
    }

    fdc_current[0]          = ui->comboBoxFD->currentData().toInt();
    cdrom_interface_current = ui->comboBoxCDInterface->currentData().toInt();
    cassette_enable         = ui->checkBoxCassette->isChecked() ? 1 : 0;
}

void
SettingsStorageControllers::onCurrentMachineChanged(int machineId)
{
    inMachineChange = true;
    this->machineId = machineId;

    for (uint8_t i = 0; i < HDC_MAX; ++i)
        scHD[i]->removeRows();

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i)
        scSCSI[i]->removeRows();

    scFD->removeRows();
    scCDInterface->removeRows();

    /* FD controller config */
    int   c           = 0;
    auto *model       = ui->comboBoxFD->model();
    auto  removeRows  = model->rowCount();
    int   selectedRow = 0;

    const auto &fdcs = Models::Devices(fdc_card_getdevice, fdc_card_get_internal_name, fdc_card_available, 1);
    Models::Batch fdcRows(model);
    while (c < fdcs.size()) {
#if 0
        /* Skip "internal" if machine doesn't have it. */
        if ((c == 1) && (machine_has_flags(machineId, MACHINE_FDC) == 0)) {
            c++;
            continue;
        }
#endif

        if (fdcs[c].available && device_is_valid(fdcs[c].dev, machineId)) {
            int row = fdcRows.add(fdcs[c].name, fdcs[c].id);
            scFD->addDevice(nullptr, fdcs[c].name);
            if (fdcs[c].id == fdcCurrent[0]) {
                selectedRow = row - removeRows;
            }
        }
        c++;
    }
    fdcRows.commit();
    model->removeRows(0, removeRows);
    ui->comboBoxFD->setEnabled(model->rowCount() > 0);
    ui->comboBoxFD->setCurrentIndex(-1);
    ui->comboBoxFD->setCurrentIndex(selectedRow);

    /*CD interface controller config*/
    ui->labelCDInterface->setVisible(true);
    ui->comboBoxCDInterface->setVisible(true);
    ui->pushButtonCDInterface->setVisible(true);

    model       = ui->comboBoxCDInterface->model();
    removeRows  = model->rowCount();
    selectedRow = 0;

    Models::Batch cdInterfaceRows(model);
    for (const auto &cdInterface : Models::Devices(cdrom_interface_get_device, cdrom_interface_get_internal_name,
                                                   cdrom_interface_available, 1)) {
        if (cdInterface.available && !cdrom_interface_hidden(cdInterface.id) && device_is_valid(cdInterface.dev, machineId)) {
            int row = cdInterfaceRows.add(cdInterface.name, cdInterface.id);
            scCDInterface->addDevice(nullptr, cdInterface.name);
            if (cdInterface.id == cdromInterfaceCurrent) {
                selectedRow = row - removeRows;
            }
        }
    }
    cdInterfaceRows.commit();
    model->removeRows(0, removeRows);
    ui->comboBoxCDInterface->setEnabled(model->rowCount() > 0);
    ui->comboBoxCDInterface->setCurrentIndex(-1);
    ui->comboBoxCDInterface->setCurrentIndex(selectedRow);

    // HD Controller
    QComboBox          *hd_cbox[HDC_MAX]         = { 0 };
    QAbstractItemModel *hd_models[HDC_MAX]       = { 0 };
    int                 hd_removeRows_[HDC_MAX]  = { 0 };
    int                 hd_selectedRows[HDC_MAX] = { 0 };

    for (uint8_t i = 0; i < HDC_MAX; ++i) {
        hd_cbox[i]        = findChild<QComboBox *>(QString("comboBoxHD%1").arg(i + 1));
        hd_models[i]      = hd_cbox[i]->model();
        hd_removeRows_[i] = hd_models[i]->rowCount();
    }

    std::vector<Models::Batch> hd_rows(hd_models, hd_models + HDC_MAX);
    for (const auto &hdc : Models::Devices(hdc_get_device, hdc_get_internal_name, hdc_available, 1)) {
        if (hdc.available && device_is_valid(hdc.dev, machineId)) {
            for (uint8_t i = 0; i < HDC_MAX; ++i) {
                /* Skip "internal" if machine doesn't have it. */
                if ((hdc.id == 1) && ((i > 0) || (machine_has_flags_64(machineId, MACHINE_HDC) == 0)))
                    continue;

                int row = hd_rows[i].add(hdc.name, hdc.id);
                scHD[i]->addDevice(nullptr, hdc.name);

                if (hdc.id == hdcCurrent[i])
                    hd_selectedRows[i] = row - hd_removeRows_[i];
            }
        }
    }

    for (uint8_t i = 0; i < HDC_MAX; ++i) {
        hd_rows[i].commit();
        hd_models[i]->removeRows(0, hd_removeRows_[i]);
        hd_cbox[i]->setEnabled(hd_models[i]->rowCount() > 1);
        hd_cbox[i]->setCurrentIndex(-1);
        hd_cbox[i]->setCurrentIndex(hd_selectedRows[i]);
    }

    // SCSI Card
    QComboBox          *cbox[SCSI_CARD_MAX]         = { 0 };
    QAbstractItemModel *models[SCSI_CARD_MAX]       = { 0 };
    int                 removeRows_[SCSI_CARD_MAX]  = { 0 };
    int                 selectedRows[SCSI_CARD_MAX] = { 0 };

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxSCSI%1").arg(i + 1));
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
    }

    std::vector<Models::Batch> scsi_rows(models, models + SCSI_CARD_MAX);
    const device_t            *internal   = machine_get_scsi_device(machineId);
    const bool                 m_has_scsi = machine_has_flags(machineId, MACHINE_SCSI) && internal && device_available(internal);
    for (const auto &card : Models::Devices(scsi_card_getdevice, scsi_card_get_internal_name, scsi_card_available, 1)) {
        if (card.available && device_is_valid(card.dev, machineId)) {
            if ((card.id == SCSI_CARD_INTERNAL) && !m_has_scsi)
                continue;

            QString entry_name = card.name;
            if (card.id == SCSI_CARD_INTERNAL)
                entry_name += QString(" (%1)").arg(DeviceConfig::DeviceName(internal, internal->internal_name, 0));

            for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
                if ((card.id == SCSI_CARD_INTERNAL) && (i > 0))
                    continue;

                int row = scsi_rows[i].add(entry_name, card.id);
                scSCSI[i]->addDevice(nullptr, entry_name);

                if (card.id == scsiCardCurrent[i])
                    selectedRows[i] = row - removeRows_[i];
            }
        }
    }

    for (uint8_t i = 0; i < SCSI_CARD_MAX; ++i) {
        scsi_rows[i].commit();
        models[i]->removeRows(0, removeRows_[i]);
        cbox[i]->setEnabled(models[i]->rowCount() > 1);
        cbox[i]->setCurrentIndex(-1);
        cbox[i]->setCurrentIndex(selectedRows[i]);
    }

    if (machine_has_bus(machineId, MACHINE_BUS_CASSETTE)) {
        ui->checkBoxCassette->setEnabled(true);
    } else {
        ui->checkBoxCassette->setChecked(false);
        ui->checkBoxCassette->setEnabled(false);
    }

    cdromInterfaceCurrent = ui->comboBoxCDInterface->currentData().toInt();
    fdcCurrent[0]         = ui->comboBoxFD->currentData().toInt();
    hdcCurrent[0]         = ui->comboBoxHD1->currentData().toInt();
    hdcCurrent[1]         = ui->comboBoxHD2->currentData().toInt();
    hdcCurrent[2]         = ui->comboBoxHD3->currentData().toInt();
    hdcCurrent[3]         = ui->comboBoxHD4->currentData().toInt();
    scsiCardCurrent[0]    = ui->comboBoxSCSI1->currentData().toInt();
    scsiCardCurrent[1]    = ui->comboBoxSCSI2->currentData().toInt();
    scsiCardCurrent[2]    = ui->comboBoxSCSI3->currentData().toInt();
    scsiCardCurrent[3]    = ui->comboBoxSCSI4->currentData().toInt();

    inMachineChange = false;
}

void
SettingsStorageControllers::on_comboBoxFD_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonFD->setEnabled(fdc_card_has_config(ui->comboBoxFD->currentData().toInt()) > 0);
    if (!inMachineChange)
        fdcCurrent[0] = ui->comboBoxFD->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxHD1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonHD1->setEnabled(hdc_has_config(ui->comboBoxHD1->currentData().toInt()) > 0);
    if (!inMachineChange)
        hdcCurrent[0] = ui->comboBoxHD1->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxHD2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonHD2->setEnabled(hdc_has_config(ui->comboBoxHD2->currentData().toInt()) > 0);
    if (!inMachineChange)
        hdcCurrent[1] = ui->comboBoxHD2->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxHD3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonHD3->setEnabled(hdc_has_config(ui->comboBoxHD3->currentData().toInt()) > 0);
    if (!inMachineChange)
        hdcCurrent[2] = ui->comboBoxHD3->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxHD4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonHD4->setEnabled(hdc_has_config(ui->comboBoxHD4->currentData().toInt()) > 0);
    if (!inMachineChange)
        hdcCurrent[3] = ui->comboBoxHD4->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxCDInterface_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonCDInterface->setEnabled(cdrom_interface_has_config(ui->comboBoxCDInterface->currentData().toInt()) > 0);
    if (!inMachineChange)
        cdromInterfaceCurrent = ui->comboBoxCDInterface->currentData().toInt();
}

void
SettingsStorageControllers::on_pushButtonFD_clicked()
{
    fdc_cfg_changed |= DeviceConfig::ConfigureDevice(fdc_card_getdevice(ui->comboBoxFD->currentData().toInt()));
}

void
SettingsStorageControllers::on_pushButtonHD1_clicked()
{
    hdc_cfg_changed[0] |= DeviceConfig::ConfigureDevice(hdc_get_device(ui->comboBoxHD1->currentData().toInt()), 1);
}

void
SettingsStorageControllers::on_pushButtonHD2_clicked()
{
    hdc_cfg_changed[1] |= DeviceConfig::ConfigureDevice(hdc_get_device(ui->comboBoxHD2->currentData().toInt()), 2);
}

void
SettingsStorageControllers::on_pushButtonHD3_clicked()
{
    hdc_cfg_changed[2] |= DeviceConfig::ConfigureDevice(hdc_get_device(ui->comboBoxHD3->currentData().toInt()), 3);
}

void
SettingsStorageControllers::on_pushButtonHD4_clicked()
{
    hdc_cfg_changed[3] |= DeviceConfig::ConfigureDevice(hdc_get_device(ui->comboBoxHD4->currentData().toInt()), 4);
}

void
SettingsStorageControllers::on_pushButtonCDInterface_clicked()
{
    cdrom_interface_cfg_changed |= DeviceConfig::ConfigureDevice(cdrom_interface_get_device(ui->comboBoxCDInterface->currentData().toInt()));
}

void
SettingsStorageControllers::on_comboBoxSCSI1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    int scsiCard = ui->comboBoxSCSI1->currentData().toInt();

    if (scsiCard == SCSI_CARD_INTERNAL)
        ui->pushButtonSCSI1->setEnabled(machine_has_flags(machineId, MACHINE_SCSI) &&
                                        machine_get_scsi_device(machineId) &&
                                        device_has_config(machine_get_scsi_device(machineId)));
    else
        ui->pushButtonSCSI1->setEnabled(scsi_card_has_config(scsiCard) > 0);
    if (!inMachineChange)
        scsiCardCurrent[0] = ui->comboBoxSCSI1->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxSCSI2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonSCSI2->setEnabled(scsi_card_has_config(ui->comboBoxSCSI2->currentData().toInt()) > 0);
    if (!inMachineChange)
        scsiCardCurrent[1] = ui->comboBoxSCSI2->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxSCSI3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonSCSI3->setEnabled(scsi_card_has_config(ui->comboBoxSCSI3->currentData().toInt()) > 0);
    if (!inMachineChange)
        scsiCardCurrent[2] = ui->comboBoxSCSI3->currentData().toInt();
}

void
SettingsStorageControllers::on_comboBoxSCSI4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonSCSI4->setEnabled(scsi_card_has_config(ui->comboBoxSCSI4->currentData().toInt()) > 0);
    if (!inMachineChange)
        scsiCardCurrent[3] = ui->comboBoxSCSI4->currentData().toInt();
}

void
SettingsStorageControllers::on_pushButtonSCSI1_clicked()
{
    int             scsiCard = ui->comboBoxSCSI1->currentData().toInt();
    const device_t *device   = scsi_card_getdevice(scsiCard);

    if (scsiCard == SCSI_CARD_INTERNAL)
        device = machine_get_scsi_device(machineId);
    scsi_card_cfg_changed[0] |= DeviceConfig::ConfigureDevice(device, 1);
}

void
SettingsStorageControllers::on_pushButtonSCSI2_clicked()
{
    scsi_card_cfg_changed[1] |= DeviceConfig::ConfigureDevice(scsi_card_getdevice(ui->comboBoxSCSI2->currentData().toInt()), 2);
}

void
SettingsStorageControllers::on_pushButtonSCSI3_clicked()
{
    scsi_card_cfg_changed[2] |= DeviceConfig::ConfigureDevice(scsi_card_getdevice(ui->comboBoxSCSI3->currentData().toInt()), 3);
}

void
SettingsStorageControllers::on_pushButtonSCSI4_clicked()
{
    scsi_card_cfg_changed[3] |= DeviceConfig::ConfigureDevice(scsi_card_getdevice(ui->comboBoxSCSI4->currentData().toInt()), 4);
}
