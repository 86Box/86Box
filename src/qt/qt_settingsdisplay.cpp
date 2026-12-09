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
#include <86box/vid_pc98_wab.h>
#include <86box/vid_ddc.h>
#include <86box/vid_capture.h>
#include <86box/vid_video_input.h>
#include <86box/tv_station.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"

#include "qt_settings_completer.hpp"
#include "qt_settingsdisplay.hpp"
#include "ui_qt_settingsdisplay.h"
#include "qt_util.hpp"
#include "qt_defs.hpp"
#include "qt_settingsinput.hpp"
#include "qt_video_input.hpp"
#include "qt_tvstationsdialog.hpp"

SettingsDisplay::SettingsDisplay(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsDisplay)
{
    ui->setupUi(this);

    sc                              = new SettingsCompleter(ui->comboBoxVideo, nullptr);
    scSecondary                     = new SettingsCompleter(ui->comboBoxVideoSecondary, nullptr);

    connect(ui->comboBoxVideo, &QComboBox::currentTextChanged,
            ui->comboBoxVideo, &QComboBox::setToolTip);
    connect(ui->comboBoxVideoSecondary, &QComboBox::currentTextChanged,
            ui->comboBoxVideoSecondary, &QComboBox::setToolTip);

    for (uint8_t i = 0; i < GFXCARD_MAX; i++)
        gfxcard_cfg_changed[i]         = 0;
    voodoo_cfg_changed             = 0;
    capture_card_cfg_changed       = 0;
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
    ui->checkBoxWab->setChecked(pc98_wab_enabled);

    ui->comboBoxCaptureCard->addItem(tr("None"), CAPTURE_CARD_NONE);
    for (int card = CAPTURE_CARD_NONE + 1; card < CAPTURE_CARD_COUNT; ++card) {
        const device_t *device = capture_card_get_device(card);
        ui->comboBoxCaptureCard->addItem(DeviceConfig::DeviceName(device, device->internal_name, 0), card);
    }
    ui->comboBoxCaptureCard->setCurrentIndex(ui->comboBoxCaptureCard->findData(capture_card_type));
    connect(ui->comboBoxCaptureCard, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SettingsDisplay::updateVideoInputVisibility);
    connect(ui->comboBoxCaptureCard, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SettingsDisplay::updateCaptureCardConfigure);

    ui->comboBoxVideoInputMode->addItem(tr("Off"), VIDEO_INPUT_OFF);
    ui->comboBoxVideoInputMode->addItem(tr("Test pattern"), VIDEO_INPUT_PATTERN);
    ui->comboBoxVideoInputMode->addItem(tr("Image"), VIDEO_INPUT_IMAGE);
    ui->comboBoxVideoInputMode->addItem(tr("Local video"), VIDEO_INPUT_FILE);
    ui->comboBoxVideoInputMode->addItem(tr("Raw YUYV file"), VIDEO_INPUT_RAW);
    ui->comboBoxVideoInputMode->addItem(tr("Network stream"), VIDEO_INPUT_STREAM);
    const int modeIdx = ui->comboBoxVideoInputMode->findData(video_input_mode);
    ui->comboBoxVideoInputMode->setCurrentIndex(modeIdx >= 0 ? modeIdx : 0);

    const struct {
        QString name;
        video_input_standard_t standard;
    } standards[] = {
        { tr("NTSC-M"), VIDEO_INPUT_NTSC_M },
        { tr("NTSC-Japan (NTSC-M-JP)"), VIDEO_INPUT_NTSC_M_JP },
        { tr("NTSC-KR"), VIDEO_INPUT_NTSC_KR },
        { tr("PAL-B"), VIDEO_INPUT_PAL_B },
        { tr("PAL-G"), VIDEO_INPUT_PAL_G },
        { tr("PAL-H"), VIDEO_INPUT_PAL_H },
        { tr("PAL-I"), VIDEO_INPUT_PAL_I },
        { tr("PAL-D"), VIDEO_INPUT_PAL_D },
        { tr("PAL-M"), VIDEO_INPUT_PAL_M },
        { tr("PAL-N"), VIDEO_INPUT_PAL_N },
        { tr("PAL-Nc"), VIDEO_INPUT_PAL_NC },
        { tr("PAL-60"), VIDEO_INPUT_PAL_60 },
        { tr("SECAM-B"), VIDEO_INPUT_SECAM_B },
        { tr("SECAM-G"), VIDEO_INPUT_SECAM_G },
        { tr("SECAM-H"), VIDEO_INPUT_SECAM_H },
        { tr("SECAM-D"), VIDEO_INPUT_SECAM_D },
        { tr("SECAM-K"), VIDEO_INPUT_SECAM_K },
        { tr("SECAM-L"), VIDEO_INPUT_SECAM_L },
        { tr("SECAM-Lc"), VIDEO_INPUT_SECAM_LC },
    };
    for (const auto &entry : standards) {
        const double rate = video_input_standard_is_50hz(entry.standard) ? 50.0 : 59.94;
        const QString label = tr("%1 (%L2 fields/s)").arg(entry.name).arg(rate);
        ui->comboBoxVideoInputStandard->addItem(label, entry.standard);
    }
    const int stdIdx = ui->comboBoxVideoInputStandard->findData(video_input_standard);
    ui->comboBoxVideoInputStandard->setCurrentIndex(stdIdx >= 0 ? stdIdx : 0);
    updateVideoInputRfChannels(video_input_rf_channel);

    ui->comboBoxVideoInputAspect->addItem(tr("Letterbox"), VIDEO_INPUT_ASPECT_LETTERBOX);
    ui->comboBoxVideoInputAspect->addItem(tr("Stretch to 4:3"), VIDEO_INPUT_ASPECT_STRETCH_43);
    ui->comboBoxVideoInputAspect->addItem(tr("Stretch to 16:9 with letterbox"), VIDEO_INPUT_ASPECT_STRETCH_169);
    const int aspectIdx = ui->comboBoxVideoInputAspect->findData(video_input_aspect);
    ui->comboBoxVideoInputAspect->setCurrentIndex(aspectIdx >= 0 ? aspectIdx : 0);

    QStringList imageExts = qt_video_input_supported_image_extensions();
    if (imageExts.isEmpty())
        imageExts = QStringList{ QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("bmp"), QStringLiteral("gif") };
    ui->fileFieldVideoInputImage->setFilter(tr("Images") % util::DlgFilter(imageExts) % tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));

    ui->fileFieldVideoInputImage->setFileName(QString::fromUtf8(video_input_image));
    ui->fileFieldVideoInputFile->setFileName(QString::fromUtf8(video_input_file));
    ui->lineEditVideoInputUrl->setText(QString::fromUtf8(video_input_url));
    ui->labelVideoInputStatus->setStyleSheet(QStringLiteral("color: #c62828;"));

    connect(ui->comboBoxVideoInputMode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        updateVideoInputControls();
    });
    connect(ui->comboBoxVideoInputStandard, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        /* Keep the channel number when the new standard's plan has it. */
        updateVideoInputRfChannels(ui->comboBoxVideoInputRfChannel->currentData().toInt());
        updateVideoInputStatus();
    });
    connect(ui->fileFieldVideoInputImage, &FileField::fileSelected, this, [this](const QString &) { updateVideoInputStatus(); });
    connect(ui->fileFieldVideoInputImage, &FileField::fileTextEntered, this, [this](const QString &) { updateVideoInputStatus(); });
    connect(ui->fileFieldVideoInputFile, &FileField::fileSelected, this, [this](const QString &) { updateVideoInputStatus(); });
    connect(ui->fileFieldVideoInputFile, &FileField::fileTextEntered, this, [this](const QString &) { updateVideoInputStatus(); });
    connect(ui->lineEditVideoInputUrl, &QLineEdit::textChanged, this, [this](const QString &) { updateVideoInputStatus(); });

    tvStations.assign(tv_stations, tv_stations + tv_station_count);
    ui->pushButtonTVStations->setToolTip(
        tr("Virtual TV stations received by emulated TV tuners,\n"
           "such as the ones on the 3dfx Voodoo3 3500 TV and Bt848 cards."));

    updateVideoInputControls();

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

    has_changed  |= (capture_card_type != selectedCaptureCard());

    has_changed  |= (gfxcard[0]                 != ui->comboBoxVideo->currentData().toInt());
    for (uint8_t i = 1; i < GFXCARD_MAX; i++)
        has_changed  |= (gfxcard[1]                 != ui->comboBoxVideoSecondary->currentData().toInt());

    has_changed  |= (voodoo_enabled             != (ui->checkBoxVoodoo->isChecked() ? 1 : 0));
    has_changed  |= (powervr_enabled            != (ui->checkBoxPowerVR->isChecked() ? 1 : 0));
    has_changed  |= (ibm8514_standalone_enabled != (ui->checkBox8514->isChecked() ? 1 : 0));
    has_changed  |= (xga_standalone_enabled     != (ui->checkBoxXga->isChecked() ? 1 : 0));
    has_changed  |= (da2_standalone_enabled     != (ui->checkBoxDa2->isChecked() ? 1 : 0));
    has_changed  |= (pc98_wab_enabled           != (ui->checkBoxWab->isChecked() ? 1 : 0));
    has_changed  |= (monitor_edid               != (ui->radioButtonCustom->isChecked() ? 1 : 0));

    has_changed  |= strcmp(monitor_edid_path, ui->lineEditCustomEDID->fileName().toUtf8().data());

    for (uint8_t i = 0; i < GFXCARD_MAX; i++)
        has_changed  |= gfxcard_cfg_changed[i];
    has_changed  |= voodoo_cfg_changed;
    has_changed  |= capture_card_cfg_changed;
    has_changed  |= powervr_cfg_changed;
    has_changed  |= ibm8514_cfg_changed;
    has_changed  |= xga_cfg_changed;
    has_changed  |= ps55da2_cfg_changed;
    has_changed  |= wab_cfg_changed;

    soft_changed |= (video_grayscale                != ui->comboBoxScreenType->currentData().toInt());
    soft_changed |= (video_graytype                 != ui->comboBoxConversionType->currentData().toInt());

    soft_changed |= (enable_overscan                != (ui->checkBoxOverscan->isChecked() ? 1 : 0));
    soft_changed |= (vid_cga_contrast               != (ui->checkBoxContrast->isChecked() ? 1 : 0));

    soft_changed |= (invert_display                 != (ui->checkBoxInverted->isChecked() ? 1 : 0));
    soft_changed |= (disable_doubling               != (ui->checkBoxNoDoubling->isChecked() ? 1 : 0));

    int changed = has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                                (soft_changed ? SETTINGS_CHANGED : 0);
    if (ui->comboBoxVideoInputMode->currentData().toInt() != video_input_mode ||
        ui->comboBoxVideoInputStandard->currentData().toInt() != video_input_standard ||
        ui->comboBoxVideoInputAspect->currentData().toInt() != video_input_aspect ||
        ui->comboBoxVideoInputRfChannel->currentData().toInt() !=
            video_input_rf_channel_for(video_input_standard, video_input_rf_channel) ||
        ui->fileFieldVideoInputImage->fileName() != QString::fromUtf8(video_input_image) ||
        ui->fileFieldVideoInputFile->fileName() != QString::fromUtf8(video_input_file) ||
        ui->lineEditVideoInputUrl->text() != QString::fromUtf8(video_input_url) || tvStationsChanged()) {
        changed |= SETTINGS_VIDEO_INPUT_CHANGED;
    }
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

    const int        newMode     = ui->comboBoxVideoInputMode->currentData().toInt();
    const int        newStandard = ui->comboBoxVideoInputStandard->currentData().toInt();
    const int        newAspect   = ui->comboBoxVideoInputAspect->currentData().toInt();
    const QByteArray newImage    = ui->fileFieldVideoInputImage->fileName().toUtf8();
    const QByteArray newFile     = ui->fileFieldVideoInputFile->fileName().toUtf8();
    const QByteArray newUrl      = ui->lineEditVideoInputUrl->text().toUtf8();

    const bool videoInputChanged = (newMode != video_input_mode) ||
                                   (newStandard != video_input_standard) ||
                                   (newAspect != video_input_aspect) ||
                                   (newImage != video_input_image) ||
                                   (newFile != video_input_file) ||
                                   (newUrl != video_input_url);

    video_input_mode       = newMode;
    video_input_standard   = newStandard;
    video_input_aspect     = newAspect;
    /* The tuners read the channel as they go: no source restart. */
    video_input_rf_channel = selectedVideoInputRfChannel();
    video_input_configured = 1;
    strncpy(video_input_image, newImage.constData(), sizeof(video_input_image) - 1);
    video_input_image[sizeof(video_input_image) - 1] = '\0';
    strncpy(video_input_file, newFile.constData(), sizeof(video_input_file) - 1);
    video_input_file[sizeof(video_input_file) - 1] = '\0';
    strncpy(video_input_url, newUrl.constData(), sizeof(video_input_url) - 1);
    video_input_url[sizeof(video_input_url) - 1] = '\0';

    if (soft && videoInputChanged)
        video_input_apply();

    if (tvStationsChanged()) {
        tv_station_count = 0;
        for (const auto &station : tvStations)
            tv_stations[tv_station_count++] = station;
        tv_station_apply();
    }

    if (soft)
        goto end;

    capture_card_type = selectedCaptureCard();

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
    pc98_wab_enabled           = ui->checkBoxWab->isChecked() ? 1 : 0;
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
    ui->groupBoxCaptureCard->setVisible(machine_has_bus(machineId, MACHINE_BUS_PCI) > 0);
    updateCaptureCardConfigure();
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
    ui->comboBoxVideo->setToolTip(ui->comboBoxVideo->currentText());
}

void
SettingsDisplay::configureVideoDevice(const _device_ *device, int slot, int instance)
{
    gfxcard_cfg_changed[slot] |= DeviceConfig::ConfigureDevice(device, instance);
    updateVideoInputVisibility();
}

void
SettingsDisplay::updateVideoInputVisibility()
{
    const bool capable = selectedCaptureCard() != CAPTURE_CARD_NONE ||
                         video_input_vm_is_capable(machineId, videoCard[0], videoCard[1]);
    ui->groupBoxVideoInput->setVisible(capable);
}

void
SettingsDisplay::updateCaptureCardConfigure()
{
    const int card = selectedCaptureCard();

    ui->pushButtonConfigureCaptureCard->setEnabled((card != CAPTURE_CARD_NONE) &&
                                                   device_has_config(capture_card_get_device(card)));
}

void
SettingsDisplay::on_pushButtonConfigureCaptureCard_clicked()
{
    const int card = selectedCaptureCard();

    if (card != CAPTURE_CARD_NONE)
        capture_card_cfg_changed |= DeviceConfig::ConfigureDevice(capture_card_get_device(card));
}

int
SettingsDisplay::selectedCaptureCard() const
{
    return machine_has_bus(machineId, MACHINE_BUS_PCI) > 0 ?
           ui->comboBoxCaptureCard->currentData().toInt() : CAPTURE_CARD_NONE;
}

void
SettingsDisplay::updateVideoInputControls()
{
    const int mode = ui->comboBoxVideoInputMode->currentData().toInt();
    const bool off    = (mode == VIDEO_INPUT_OFF);
    const bool image  = (mode == VIDEO_INPUT_IMAGE);
    const bool file   = (mode == VIDEO_INPUT_FILE);
    const bool raw    = (mode == VIDEO_INPUT_RAW);
    const bool stream = (mode == VIDEO_INPUT_STREAM);

    /* The stations use the standard's channel plan; the video input's own
       RF channel is only for when there are none. */
    ui->labelVideoInputStandard->setVisible(!off || !tvStations.empty());
    ui->comboBoxVideoInputStandard->setVisible(!off || !tvStations.empty());
    ui->labelVideoInputRfChannel->setVisible(!off && tvStations.empty());
    ui->comboBoxVideoInputRfChannel->setVisible(!off && tvStations.empty());
    /* Image, file and stream sources are fitted to the frame; so are the
       stations' programmes. */
    const bool fitted = image || file || stream || !tvStations.empty();
    ui->labelVideoInputAspect->setVisible(fitted);
    ui->comboBoxVideoInputAspect->setVisible(fitted);
    ui->labelVideoInputImage->setVisible(image);
    ui->fileFieldVideoInputImage->setVisible(image);
    ui->labelVideoInputFile->setVisible(file || raw);
    ui->fileFieldVideoInputFile->setVisible(file || raw);
    if (raw)
        ui->fileFieldVideoInputFile->setFilter(tr("Raw YUYV video") % util::DlgFilter({ "yuv", "raw" }) % tr("All files") % util::DlgFilter({ "*" }, true));
    else
        ui->fileFieldVideoInputFile->setFilter(tr("Video files") % util::DlgFilter({ QStringLiteral("mp4"), QStringLiteral("mkv"), QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("webm"), QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("m4v"), QStringLiteral("wmv"), QStringLiteral("ts"), QStringLiteral("gif") }) % tr("All files") % util::DlgFilter({ QStringLiteral("*") }, true));
    ui->labelVideoInputUrl->setVisible(stream);
    ui->lineEditVideoInputUrl->setVisible(stream);

    updateVideoInputStatus();
}

void
SettingsDisplay::updateVideoInputRfChannels(int channel)
{
    const int standard = ui->comboBoxVideoInputStandard->currentData().toInt();
    const int count    = video_input_rf_channel_count(standard);

    channel = video_input_rf_channel_for(standard, channel);
    ui->comboBoxVideoInputRfChannel->blockSignals(true);
    ui->comboBoxVideoInputRfChannel->clear();
    for (int i = 0; i < count; i++) {
        const int    ch  = video_input_rf_channel_at(standard, i);
        const double mhz = video_input_rf_channel_hz(standard, ch) / 1000000.0;
        char         buf[16];
        QString      name;
        switch (video_input_rf_channel_name(standard, ch, buf, sizeof(buf))) {
            case VIDEO_INPUT_RF_NAME_PLAIN:
                name = tr("Channel %1").arg(QString::fromLatin1(buf));
                break;
            case VIDEO_INPUT_RF_NAME_CABLE:
                name = tr("Cable %1").arg(QString::fromLatin1(buf));
                break;
            default:
                name = QString::fromLatin1(buf);
                break;
        }
        ui->comboBoxVideoInputRfChannel->addItem(tr("%1 (%L2 MHz)").arg(name).arg(mhz, 0, 'f', 2), ch);
    }
    ui->comboBoxVideoInputRfChannel->setCurrentIndex(ui->comboBoxVideoInputRfChannel->findData(channel));
    ui->comboBoxVideoInputRfChannel->blockSignals(false);
}

/* The channel to save: 0 for the plan's default, so a standard change keeps the default. */
int
SettingsDisplay::selectedVideoInputRfChannel() const
{
    const int standard = ui->comboBoxVideoInputStandard->currentData().toInt();
    const int channel  = ui->comboBoxVideoInputRfChannel->currentData().toInt();

    return (channel == video_input_rf_default_channel(standard)) ? 0 : channel;
}

void
SettingsDisplay::updateVideoInputStatus()
{
    const int mode = ui->comboBoxVideoInputMode->currentData().toInt();
    if (mode == VIDEO_INPUT_OFF) {
        ui->labelVideoInputStatus->clear();
        ui->labelVideoInputStatus->setVisible(false);
        return;
    }

    const QByteArray image  = ui->fileFieldVideoInputImage->fileName().toUtf8();
    const QByteArray file   = ui->fileFieldVideoInputFile->fileName().toUtf8();
    const QByteArray url    = ui->lineEditVideoInputUrl->text().toUtf8();

    video_input_config_t cfg{};
    cfg.mode        = mode;
    cfg.standard    = ui->comboBoxVideoInputStandard->currentData().toInt();
    cfg.image_path  = image.constData();
    cfg.file_path   = file.constData();
    cfg.stream_url  = url.constData();
    cfg.ffmpeg_path = video_input_ffmpeg;

    char err[256] = {};
    if (video_input_validate_config(&cfg, err, sizeof(err))) {
        ui->labelVideoInputStatus->clear();
        ui->labelVideoInputStatus->setVisible(false);
    } else {
        ui->labelVideoInputStatus->setText(QString::fromUtf8(err));
        ui->labelVideoInputStatus->setVisible(true);
    }
}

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
SettingsDisplay::on_checkBoxWab_stateChanged(int state)
{
    ui->pushButtonConfigureWab->setEnabled(ui->checkBoxWab->isEnabled() && state == Qt::Checked);
}

void
SettingsDisplay::on_pushButtonConfigureWab_clicked()
{
    wab_cfg_changed |= DeviceConfig::ConfigureDevice(&pc98_wab_device);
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

    bool machineHasCbus = machine_has_bus(machineId, MACHINE_BUS_CBUS) > 0;
    ui->checkBoxWab->setEnabled(machineHasCbus);
    if (!machineHasCbus)
        ui->checkBoxWab->setChecked(false);
    ui->pushButtonConfigureWab->setEnabled(machineHasCbus && ui->checkBoxWab->isChecked());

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
    ui->comboBoxVideoSecondary->setToolTip(ui->comboBoxVideoSecondary->currentText());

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

    updateVideoInputVisibility();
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
    updateVideoInputVisibility();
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

bool
SettingsDisplay::tvStationsChanged() const
{
    if (tvStations.size() != static_cast<size_t>(tv_station_count))
        return true;
    for (size_t i = 0; i < tvStations.size(); ++i) {
        const tv_station_t &a = tvStations[i];
        const tv_station_t &b = tv_stations[i];
        if (a.channel != b.channel || a.source != b.source || strcmp(a.name, b.name) || strcmp(a.path, b.path))
            return true;
    }
    return false;
}

void
SettingsDisplay::on_pushButtonTVStations_clicked()
{
    TVStationsDialog dialog(tvStations, ui->comboBoxVideoInputStandard->currentData().toInt(), this);
    if (dialog.exec() == QDialog::Accepted) {
        tvStations = dialog.stations();
        updateVideoInputControls();
    }
}
