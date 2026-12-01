/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Display settings UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include <QDebug>
#include <QFileDialog>
#include <QMessageBox>
#include <QStringBuilder>
#include <QLineEdit>
#include <QSignalBlocker>

#include <cstdint>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/video.h>
#include <86box/vid_ega.h>
#include <86box/vid_8514a_device.h>
#include <86box/vid_xga_device.h>
#include <86box/vid_ps55da2.h>
#include <86box/vid_ddc.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settingsdisplay.hpp"
#include "ui_qt_settingsdisplay.h"
#include "qt_util.hpp"
#include "qt_defs.hpp"
#include "qt_settingsinput.hpp"
#ifdef RDV2X_HOST_VIDEO
#    include "../video/rendition/v2x00/src/video_input/host_video.h"
#endif

SettingsDisplay::SettingsDisplay(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsDisplay)
{
    ui->setupUi(this);

    sc                              = new SettingsCompleter(ui->comboBoxVideo, nullptr);
    scSecondary                     = new SettingsCompleter(ui->comboBoxVideoSecondary, nullptr);

    for (uint8_t i = 0; i < GFXCARD_MAX; i++)
        gfxcard_cfg_changed[i]         = 0;
    voodoo_cfg_changed             = 0;
    powervr_cfg_changed            = 0;
    ibm8514_cfg_changed            = 0;
    xga_cfg_changed                = 0;
    ps55da2_cfg_changed            = 0;

    for (uint8_t i = 0; i < GFXCARD_MAX; i++)
        videoCard[i] = gfxcard[i];

    ui->lineEditCustomEDID->setFilter(tr("EDID") % util::DlgFilter({ "bin", "dat", "edid", "txt" }) % tr("All files") % util::DlgFilter({ "*" }, true));
    connect(ui->lineEditCustomEDID, &FileField::fileSelected, [this](const QString &fileName) {
        uint8_t dummyBuffer[384] = { 0 };
        size_t size = ddc_load_edid(fileName.toUtf8().data(), dummyBuffer, sizeof(dummyBuffer));
        if ((size == 0) || (size > 256)) {
            QMessageBox::critical(this, "EDID", tr((size == 0) ? "EDID file \"%s\" is invalid." : "EDID file \"%s\" is too large.").replace("%s", "%1").arg(fileName));
            this->ui->lineEditCustomEDID->setFileName(this->previousEDIDPath);
        } else
            this->previousEDIDPath = fileName;
    });

    ui->comboBoxScreenType->addItem(tr("RGB Color"), 0);
    ui->comboBoxScreenType->addItem(tr("RGB Grayscale"), 1);
    ui->comboBoxScreenType->addItem(tr("Amber monitor"), 2);
    ui->comboBoxScreenType->addItem(tr("Green monitor"), 3);
    ui->comboBoxScreenType->addItem(tr("White monitor"), 4);
    ui->comboBoxScreenType->setCurrentIndex(video_grayscale);

    ui->comboBoxConversionType->addItem(tr("BT601 (NTSC/PAL)"), 0);
    ui->comboBoxConversionType->addItem(tr("BT709 (HDTV)"), 1);
    ui->comboBoxConversionType->addItem(tr("Average"), 2);
    ui->comboBoxConversionType->setCurrentIndex(video_graytype);

    ui->checkBoxOverscan->setChecked(enable_overscan);
    ui->checkBoxContrast->setChecked(vid_cga_contrast);

    ui->checkBoxInverted->setChecked(invert_display);
    ui->checkBoxNoDoubling->setChecked(disable_doubling);

    ui->radioButtonDefault->setChecked(monitor_edid == 0);
    ui->radioButtonCustom->setChecked(monitor_edid == 1);
    ui->lineEditCustomEDID->setFileName(monitor_edid_path);
    ui->lineEditCustomEDID->setEnabled(monitor_edid == 1);
    previousEDIDPath = ui->lineEditCustomEDID->fileName();

    ui->checkBoxVoodoo->setChecked(voodoo_enabled);
    ui->checkBoxPowerVR->setChecked(powervr_enabled);
    ui->checkBox8514->setChecked(ibm8514_standalone_enabled);
    ui->checkBoxXga->setChecked(xga_standalone_enabled);
    ui->checkBoxDa2->setChecked(da2_standalone_enabled);

    onCurrentMachineChanged(machine);
}

SettingsDisplay::~SettingsDisplay()
{
    delete scSecondary;
    delete sc;

    delete ui;
}

int
SettingsDisplay::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    has_changed  |= (gfxcard[0]                 != ui->comboBoxVideo->currentData().toInt());
    for (uint8_t i = 1; i < GFXCARD_MAX; i++)
        has_changed  |= (gfxcard[1]                 != ui->comboBoxVideoSecondary->currentData().toInt());

    has_changed  |= (voodoo_enabled             != (ui->checkBoxVoodoo->isChecked() ? 1 : 0));
    has_changed  |= (powervr_enabled            != (ui->checkBoxPowerVR->isChecked() ? 1 : 0));
    has_changed  |= (ibm8514_standalone_enabled != (ui->checkBox8514->isChecked() ? 1 : 0));
    has_changed  |= (xga_standalone_enabled     != (ui->checkBoxXga->isChecked() ? 1 : 0));
    has_changed  |= (da2_standalone_enabled     != (ui->checkBoxDa2->isChecked() ? 1 : 0));
    has_changed  |= (monitor_edid               != (ui->radioButtonCustom->isChecked() ? 1 : 0));

    has_changed  |= strcmp(monitor_edid_path, ui->lineEditCustomEDID->fileName().toUtf8().data());

    for (uint8_t i = 0; i < GFXCARD_MAX; i++)
        has_changed  |= gfxcard_cfg_changed[i];
    has_changed  |= voodoo_cfg_changed;
    has_changed  |= powervr_cfg_changed;
    has_changed  |= ibm8514_cfg_changed;
    has_changed  |= xga_cfg_changed;
    has_changed  |= ps55da2_cfg_changed;

    soft_changed |= (video_grayscale                != ui->comboBoxScreenType->currentData().toInt());
    soft_changed |= (video_graytype                 != ui->comboBoxConversionType->currentData().toInt());

    soft_changed |= (enable_overscan                != (ui->checkBoxOverscan->isChecked() ? 1 : 0));
    soft_changed |= (vid_cga_contrast               != (ui->checkBoxContrast->isChecked() ? 1 : 0));

    soft_changed |= (invert_display                 != (ui->checkBoxInverted->isChecked() ? 1 : 0));
    soft_changed |= (disable_doubling               != (ui->checkBoxNoDoubling->isChecked() ? 1 : 0));

    int changed = has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                                (soft_changed ? SETTINGS_CHANGED : 0);
#ifdef RDV2X_HOST_VIDEO
    for (const auto &input : videoInput) {
        if (input.staged != input.original)
            changed |= SETTINGS_VIDEO_INPUT_CHANGED;
    }
#endif
    return changed;
}

void
SettingsDisplay::save(int soft)
{
    video_grayscale = ui->comboBoxScreenType->currentData().toInt();
    video_graytype  = ui->comboBoxConversionType->currentData().toInt();

    update_overscan = 1;

    enable_overscan  = ui->checkBoxOverscan->isChecked() ? 1 : 0;
    vid_cga_contrast = ui->checkBoxContrast->isChecked() ? 1 : 0;

    invert_display = ui->checkBoxInverted->isChecked() ? 1 : 0;
    disable_doubling = ui->checkBoxNoDoubling->isChecked() ? 1 : 0;

#ifdef RDV2X_HOST_VIDEO
    saveVideoInput(soft != 0);
#endif

    if (soft)
        goto end;

    // TODO
#if 0
    for (uint8_t i = 0; i < GFXCARD_MAX; ++i) {
        QComboBox *cbox = findChild<QComboBox *>(QString("comboBoxVideo%1").arg(i + 1));
        gfxcard[i]      = cbox->currentData().toInt();
    }
#else
    gfxcard[0] = ui->comboBoxVideo->currentData().toInt();
    for (uint8_t i = 1; i < GFXCARD_MAX; i++)
        gfxcard[i] = ui->comboBoxVideoSecondary->currentData().toInt();
#endif

    voodoo_enabled             = ui->checkBoxVoodoo->isChecked() ? 1 : 0;
    powervr_enabled            = ui->checkBoxPowerVR->isChecked() ? 1 : 0;
    ibm8514_standalone_enabled = ui->checkBox8514->isChecked() ? 1 : 0;
    xga_standalone_enabled     = ui->checkBoxXga->isChecked() ? 1 : 0;
    da2_standalone_enabled     = ui->checkBoxDa2->isChecked() ? 1 : 0;
    monitor_edid               = ui->radioButtonCustom->isChecked() ? 1 : 0;

    strncpy(monitor_edid_path, ui->lineEditCustomEDID->fileName().toUtf8().data(), sizeof(monitor_edid_path) - 1);

end:
    for (int i = 0; i < MONITORS_NUM; i++)
        cgapal_rebuild_monitor(i);
}

void
SettingsDisplay::onCurrentMachineChanged(int machineId)
{
    // win_settings_video_proc, WM_INITDIALOG
    this->machineId   = machineId;
    auto curVideoCard = videoCard[0];

    fillingVideo = true;

    sc->removeRows();

    auto *model      = ui->comboBoxVideo->model();
    auto  removeRows = model->rowCount();

    int           selectedRow = 0;
    Models::Batch rows(model);
    for (const auto &card : Models::Devices(video_card_getdevice, video_get_internal_name, video_card_available, 1)) {
        const int c = card.id;

        /* The external display entry belongs to the secondary list only. */
        if (c == VID_EXTERNAL)
            continue;

        /* Skip "internal" if machine doesn't have it. */
        if ((c == 1) && (machine_has_flags(machineId, MACHINE_VIDEO) == 0))
            continue;

        if (card.available && device_is_valid(card.dev, machineId)) {
            QString name = card.name;
            if (c == 1 && machine_get_vid_device(machineId) && device_available(machine_get_vid_device(machineId))) {
                name += QString(" (%1)").arg(DeviceConfig::DeviceName(machine_get_vid_device(machineId), machine_get_vid_device(machineId)->internal_name, 0));
            }
            int row = rows.add(name, c);
            sc->addDevice(card.dev, name);
            if (c == curVideoCard)
                selectedRow = row - removeRows;
        }
    }
    rows.commit();
    model->removeRows(0, removeRows);

    // TODO
    if (machine_has_flags(machineId, MACHINE_VIDEO_ONLY) > 0) {
        const bool ext = machine_has_flags(machineId, MACHINE_VIDEO_EXT) > 0;

        ui->comboBoxVideo->setEnabled(false);
        ui->comboBoxVideoSecondary->setEnabled(ext);
        ui->pushButtonConfigureVideoSecondary->setEnabled(ext);
        selectedRow = 1;
    } else {
        ui->comboBoxVideo->setEnabled(true);
        ui->comboBoxVideoSecondary->setEnabled(true);
        ui->pushButtonConfigureVideoSecondary->setEnabled(true);
    }
    ui->comboBoxVideo->setCurrentIndex(selectedRow);
    fillingVideo = false;
    on_comboBoxVideo_currentIndexChanged(ui->comboBoxVideo->currentIndex());
}

void
SettingsDisplay::configureVideoDevice(const _device_ *device, int slot, int instance)
{
#ifdef RDV2X_HOST_VIDEO
    if (rdv86_has_video_input(device)) {
        auto &input = videoInput[slot];
        if (input.device != device || input.instance != instance) {
            input = {};
            input.device = device;
            input.instance = instance;
            device_context_t context;
            device_set_context(&context, device, instance);
            for (const auto *name : { "vin_source_mode", "vin_standard" })
                input.original.insert(QLatin1String(name), config_get_int(context.name, name, 0));
            for (const auto *name : { "vin_file", "vin_url", "vin_ffmpeg" })
                input.original.insert(QLatin1String(name), QString::fromUtf8(config_get_string(context.name, name, nullptr)));
            input.staged = input.original;
        }
        gfxcard_cfg_changed[slot] |= DeviceConfig::ConfigureDevice(device, instance, Settings::settings, &input.staged);
        return;
    }
#endif
    gfxcard_cfg_changed[slot] |= DeviceConfig::ConfigureDevice(device, instance);
}

#ifdef RDV2X_HOST_VIDEO
void
SettingsDisplay::saveVideoInput(bool live)
{
    for (int slot = 0; slot < VIDEOCARD_MAX; ++slot) {
        const auto &input = videoInput[slot];
        if (!input.device || input.staged == input.original)
            continue;

        device_context_t context;
        device_set_context(&context, input.device, input.instance);
        for (const auto *name : { "vin_source_mode", "vin_standard" })
            config_set_int(context.name, name, input.staged.value(QLatin1String(name)).toInt());
        for (const auto *name : { "vin_file", "vin_url", "vin_ffmpeg" })
            config_set_string(context.name, name, input.staged.value(QLatin1String(name)).toString().toUtf8().constData());

        const int mode = input.staged.value(QStringLiteral("vin_source_mode")).toInt();
        const auto sourceKey = QLatin1String(mode == 2 ? "vin_url" : "vin_file");
        const auto ffmpegKey = QStringLiteral("vin_ffmpeg");
        const auto standardKey = QStringLiteral("vin_standard");
        const bool modeChanged = input.original.value(QStringLiteral("vin_source_mode")).toInt() != mode;
        const bool standardChanged = input.original.value(standardKey) != input.staged.value(standardKey);
        const bool sourceChanged = input.original.value(sourceKey) != input.staged.value(sourceKey) ||
                                   input.original.value(ffmpegKey) != input.staged.value(ffmpegKey);
        if (live && (modeChanged || standardChanged || (mode != 0 && sourceChanged))) {
            // MainWindow parks the CPU for the lifetime of the settings dialog.
            rdv86_video_input_apply(input.device, input.instance, mode, input.staged.value(sourceKey).toString().toUtf8().constData(),
                                   input.staged.value(ffmpegKey).toString().toUtf8().constData(),
                                   input.staged.value(standardKey).toInt() == 1);
        }
    }
}
#endif

void
SettingsDisplay::on_pushButtonConfigureVideo_clicked()
{
    int   videoCard = ui->comboBoxVideo->currentData().toInt();
    auto *device    = video_card_getdevice(videoCard);
    if (videoCard == VID_INTERNAL) {
        device = machine_get_vid_device(machineId);
        configureVideoDevice(device, 0, 0);
    } else
        configureVideoDevice(device, 0, 1);
}

void
SettingsDisplay::on_pushButtonConfigureVoodoo_clicked()
{
    voodoo_cfg_changed |= DeviceConfig::ConfigureDevice(&voodoo_device);
}

void
SettingsDisplay::on_pushButtonConfigurePowerVR_clicked()
{
    powervr_cfg_changed |= DeviceConfig::ConfigureDevice(&powervr_pcx_device);
}

void
SettingsDisplay::on_checkBoxPowerVR_stateChanged(int state)
{
    ui->pushButtonConfigurePowerVR->setEnabled(state == Qt::Checked);
}

void
SettingsDisplay::on_pushButtonConfigure8514_clicked()
{
    if (machine_has_bus(machineId, MACHINE_BUS_MCA) > 0) {
        ibm8514_cfg_changed |= DeviceConfig::ConfigureDevice(&ibm8514_mca_device);
    } else {
        ibm8514_cfg_changed |= DeviceConfig::ConfigureDevice(&gen8514_isa_device);
    }
}

void
SettingsDisplay::on_pushButtonConfigureXga_clicked()
{
    if (machine_has_bus(machineId, MACHINE_BUS_MCA) > 0)
        xga_cfg_changed |= DeviceConfig::ConfigureDevice(&xga_device);
}

void
SettingsDisplay::on_pushButtonConfigureDa2_clicked()
{
    ps55da2_cfg_changed |= DeviceConfig::ConfigureDevice(&ps55da2_device);
}

void
SettingsDisplay::on_comboBoxVideo_currentIndexChanged(int index)
{
    if ((index < 0) || fillingVideo)
        return;

    static QRegularExpression voodooRegex("3dfx|voodoo|banshee|raven", QRegularExpression::CaseInsensitiveOption);
    auto                      curVideoCard_2 = videoCard[1];
    videoCard[0]                             = ui->comboBoxVideo->currentData().toInt();
    if (videoCard[0] == VID_INTERNAL)
        ui->pushButtonConfigureVideo->setEnabled(machine_has_flags(machineId, MACHINE_VIDEO) && device_has_config(machine_get_vid_device(machineId)) && device_available(machine_get_vid_device(machineId)));
    else
        ui->pushButtonConfigureVideo->setEnabled(video_card_has_config(videoCard[0]) > 0);
    bool machineHasPci = machine_has_bus(machineId, MACHINE_BUS_PCI) > 0;
    ui->checkBoxPowerVR->setEnabled(machineHasPci);
    if (!machineHasPci)
        ui->checkBoxPowerVR->setChecked(false);
    ui->pushButtonConfigurePowerVR->setEnabled(machineHasPci && ui->checkBoxPowerVR->isChecked());

    bool machineHasIsa16 = machine_has_bus(machineId, MACHINE_BUS_ISA16) > 0;
    bool machineHasMca   = machine_has_bus(machineId, MACHINE_BUS_MCA) > 0;

    bool videoCardHas8514 = (video_get_primary_flags(machineId, videoCard[0]) == VIDEO_FLAG_TYPE_8514);
    bool videoCardHasXga  = (video_get_primary_flags(machineId, videoCard[0]) == VIDEO_FLAG_TYPE_XGA);
    bool videoCardHasDa2  = (video_get_primary_flags(machineId, videoCard[0]) == VIDEO_FLAG_TYPE_DA2);

    bool machineSupports8514 = ((machineHasIsa16 || machineHasMca) && !videoCardHas8514);
    bool machineSupportsXga  = ((machineHasMca && device_available(&xga_device)) && !videoCardHasXga);
    bool machineSupportsDa2  = (machineHasMca && device_available(&ps55da2_device) && !videoCardHasDa2);

    ui->checkBox8514->setEnabled(machineSupports8514);
    if (!machineSupports8514)
        ui->checkBox8514->setChecked(false);

    ui->pushButtonConfigure8514->setEnabled(ui->checkBox8514->isEnabled() && ui->checkBox8514->isChecked());

    ui->checkBoxXga->setEnabled(machineSupportsXga);
    if (!machineSupportsXga)
        ui->checkBoxXga->setChecked(false);

    ui->checkBoxDa2->setEnabled(machineSupportsDa2);
    if (!machineSupportsDa2)
        ui->checkBoxDa2->setChecked(false);

    ui->pushButtonConfigureXga->setEnabled(ui->checkBoxXga->isEnabled() && ui->checkBoxXga->isChecked());
    ui->pushButtonConfigureDa2->setEnabled(ui->checkBoxDa2->isEnabled() && ui->checkBoxDa2->isChecked());

    scSecondary->removeRows();

    QSignalBlocker secondarySignals(ui->comboBoxVideoSecondary);
    ui->comboBoxVideoSecondary->clear();
    Models::Batch secondaryRows(ui->comboBoxVideoSecondary->model());
    secondaryRows.add(QObject::tr("None"), 0);
    scSecondary->addDevice(NULL, "None");

    int selectedSecondaryRow = 0;
    /* The machine's own external display is not a card, so it is not part of the loop below, and
       it is only offered when the machine's fixed video can drive one. */
    if (machine_has_flags(machineId, MACHINE_VIDEO_EXT) > 0) {
        int row = secondaryRows.add(QObject::tr("External"), VID_EXTERNAL);
        scSecondary->addDevice(&device_external, QObject::tr("External"));
        if (curVideoCard_2 == VID_EXTERNAL)
            selectedSecondaryRow = row;
    }
    for (const auto &card : Models::Devices(video_card_getdevice, video_get_internal_name, video_card_available, 1)) {
        const int c = card.id;

        /* None, Internal and External are the list's own entries, not cards to drive a monitor. */
        if ((c == VID_NONE) || (c == VID_INTERNAL) || (c == VID_EXTERNAL))
            continue;

        const device_t *video_dev = card.dev;
        const QString  &name      = card.name;

        const device_t *primary_dev = video_card_getdevice(videoCard[0]);
        const bool primary_is_agp   = primary_dev && (primary_dev->flags & DEVICE_AGP);
        const bool secondary_is_agp = video_dev   && (video_dev->flags   & DEVICE_AGP);

        /* Cards that cannot drive a second monitor are not offered here. */
        if (card.available && device_is_valid(video_dev, machineId)
            && video_card_is_secondary(machineId, videoCard[0], c)
            && !(primary_is_agp && secondary_is_agp)) {
            int row = secondaryRows.add(name, c);
            scSecondary->addDevice(video_dev, name);
            if (c == curVideoCard_2)
                selectedSecondaryRow = row;
        }
    }
    secondaryRows.commit();
    if (machine_has_flags(machineId, MACHINE_VIDEO_ONLY) && !machine_has_flags(machineId, MACHINE_VIDEO_EXT))
        selectedSecondaryRow = 0;

    ui->comboBoxVideoSecondary->setCurrentIndex(selectedSecondaryRow);
    secondarySignals.unblock();
    on_comboBoxVideoSecondary_currentIndexChanged(ui->comboBoxVideoSecondary->currentIndex());

    // Is the currently selected video card a voodoo?
    if (ui->comboBoxVideo->currentText().contains(voodooRegex)) {
        // Get the name of the video card currently in use
        const device_t *video_dev        = video_card_getdevice(gfxcard[0]);
        const QString   currentVideoName = DeviceConfig::DeviceName(video_dev, video_get_internal_name(gfxcard[0]), 1);
        // Is it a voodoo?
        const bool currentCardIsVoodoo = currentVideoName.contains(voodooRegex);
        // Don't uncheck if
        // * Current card is voodoo
        // * Add-on voodoo was manually overridden in config
        if (ui->checkBoxVoodoo->isChecked() && !currentCardIsVoodoo) {
            // Otherwise, uncheck the add-on voodoo when a main voodoo is selected
            ui->checkBoxVoodoo->setCheckState(Qt::Unchecked);
        }
        ui->checkBoxVoodoo->setDisabled(true);
    } else {
        ui->checkBoxVoodoo->setEnabled(machineHasPci);
        if (!machineHasPci)
            ui->checkBoxVoodoo->setChecked(false);
    }

    ui->pushButtonConfigureVoodoo->setEnabled(machineHasPci && ui->checkBoxVoodoo->isChecked());

    if (Settings::settings->input != nullptr)
        Settings::settings->input->onCurrentMachineChanged(machineId);
}

bool
SettingsDisplay::isLightPenUsable()
{
    if (ui->comboBoxVideo->currentIndex() < 0)
        return false;

    return !strcmp(video_get_internal_name(ui->comboBoxVideo->currentData().toInt()), "cga") || !strcmp(video_get_internal_name(ui->comboBoxVideoSecondary->currentData().toInt()), "cga")
            || !strcmp(video_get_internal_name(ui->comboBoxVideo->currentData().toInt()), "plantronics") || !strcmp(video_get_internal_name(ui->comboBoxVideoSecondary->currentData().toInt()), "plantronics");
}

void
SettingsDisplay::on_checkBoxVoodoo_stateChanged(int state)
{
    ui->pushButtonConfigureVoodoo->setEnabled(state == Qt::Checked);
}

void
SettingsDisplay::on_checkBox8514_stateChanged(int state)
{
    ui->pushButtonConfigure8514->setEnabled(state == Qt::Checked);
}

void
SettingsDisplay::on_checkBoxXga_stateChanged(int state)
{
    ui->pushButtonConfigureXga->setEnabled(state == Qt::Checked);
}

void
SettingsDisplay::on_checkBoxDa2_stateChanged(int state)
{
    ui->pushButtonConfigureDa2->setEnabled(state == Qt::Checked);
}

void
SettingsDisplay::on_comboBoxVideoSecondary_currentIndexChanged(int index)
{
    if (index < 0) {
        ui->pushButtonConfigureVideoSecondary->setEnabled(false);
        return;
    }
    videoCard[1] = ui->comboBoxVideoSecondary->currentData().toInt();
    ui->pushButtonConfigureVideoSecondary->setEnabled(index != 0 && video_card_has_config(videoCard[1]) > 0);
}

void
SettingsDisplay::on_pushButtonConfigureVideoSecondary_clicked()
{
    auto *device = video_card_getdevice(ui->comboBoxVideoSecondary->currentData().toInt());
    configureVideoDevice(device, 1, 2);
}

void
SettingsDisplay::on_radioButtonDefault_clicked()
{
    ui->radioButtonDefault->setChecked(true);
    ui->radioButtonCustom->setChecked(false);
    ui->lineEditCustomEDID->setEnabled(false);
}

void
SettingsDisplay::on_radioButtonCustom_clicked()
{
    ui->radioButtonDefault->setChecked(false);
    ui->radioButtonCustom->setChecked(true);
    ui->lineEditCustomEDID->setEnabled(true);
}

void
SettingsDisplay::on_pushButtonExportDefault_clicked()
{
    auto str = QFileDialog::getSaveFileName(this, tr("Export EDID"));
    if (!str.isEmpty()) {
        QFile file(str);
        if (file.open(QFile::WriteOnly)) {
            uint8_t *bytes = nullptr;
            auto     size  = ddc_create_default_edid(&bytes);
            file.write((char *) bytes, size);
            file.close();
            free(bytes);
        }
    }
}
