/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound/MIDI devices configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Jasmine Iwanek <jriwanek@gmail.com>
 *
 *          Copyright 2021      Joakim L. Gilje
 *          Copyright 2022-2025 Jasmine Iwanek
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/sound.h>
#include <86box/snd_speaker.h>
#ifdef PHYSICAL_STORAGE
#include <86box/storage_physics.h>
#include "cpu_table.h"
#include "../storage/physical/physical_storage.h"
#endif
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/input_routing.h>
#include <86box/midi.h>
#include <86box/snd_mpu401.h>
#include <86box/snd_opl.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_models_common.hpp"

#include "qt_defs.hpp"

#include "qt_settings_completer.hpp"

#include "qt_settingssound.hpp"
#include "qt_settingsmachine.hpp"
#include "qt_util.hpp"
#include "ui_qt_settingssound.h"
#include "qt_fmradiodialog.hpp"

#ifdef PHYSICAL_STORAGE
static const char *
selectedFan(unsigned role, const QComboBox *combo, const QSpinBox *speed)
{
    if (!speed->value())
        return nullptr;
    const auto *model = ps_fan_profile_find(role, combo->currentData().toByteArray().constData());
    return model ? model->id : nullptr;
}
#endif

SettingsSound::SettingsSound(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsSound)
{
    inMachineChange = true;
    ui->setupUi(this);
    ui->comboBoxSpeakerProfile->addItem(tr("Default"), SPEAKER_DEFAULT);
    ui->comboBoxSpeakerProfile->addItem(tr("Front panel piezo"), SPEAKER_FRONT_PIEZO);
    ui->comboBoxSpeakerProfile->addItem(tr("Front panel speaker"), SPEAKER_FRONT_CONE);
    ui->comboBoxSpeakerProfile->addItem(tr("Bottom panel speaker"), SPEAKER_BOTTOM_CONE);
    ui->comboBoxSpeakerProfile->addItem(tr("Onboard piezo"), SPEAKER_ONBOARD_PIEZO);
    ui->comboBoxSpeakerProfile->setCurrentIndex(ui->comboBoxSpeakerProfile->findData(speaker_profile));
#ifdef PHYSICAL_STORAGE
    for (unsigned i = 0; storage_case_name(i); ++i) {
        const QByteArray id(storage_case_name(i));
        QString label = QString::fromLatin1(id);
        if (id == "bench") label = tr("Open bench");
        else if (id == "pb300sx") label = tr("Packard Bell 300SX desktop");
        else if (id == "desktop") label = tr("Steel desktop");
        else if (id == "tower") label = tr("Tower with thin panels");
        else if (id == "damped") label = tr("Damped enclosure");
        else if (id == "pb300sx-room") label = tr("Packard Bell 300SX desktop + room");
        else if (id == "desktop-room") label = tr("Steel desktop + room");
        else if (id == "tower-room") label = tr("Tower with thin panels + room");
        else if (id == "damped-room") label = tr("Damped enclosure + room");
        else if (id == "pb300sx-coupled") label = tr("Packard Bell 300SX desktop + desk and room");
        else if (id == "desktop-coupled") label = tr("Steel desktop + desk and room");
        else if (id == "tower-coupled") label = tr("Tower with thin panels + desk and room");
        else if (id == "damped-coupled") label = tr("Damped enclosure + desk and room");
        ui->comboBoxStorageCase->addItem(label, i);
    }
    ui->comboBoxStorageCase->setCurrentIndex(static_cast<int>(storage_case));
    ui->comboFanControl->addItem(tr("Automatic"), FAN_AUTO);
    ui->comboFanControl->addItem(tr("Fan thermistor"), FAN_THERMISTOR);
    ui->comboFanControl->addItem(tr("Motherboard"), FAN_MOTHERBOARD);
    ui->comboFanControl->addItem(tr("Fixed speed"), FAN_FIXED);
    ui->comboFanControl->setCurrentIndex(ui->comboFanControl->findData(fan_control));
    auto setupFan = [](unsigned role, QComboBox *combo, QSpinBox *speed, int rpm) {
        speed->setRange(0, FAN_RPM_MAX);
        speed->setSingleStep(100);
        speed->setSpecialValueText(tr("Off"));
        speed->setSuffix(tr(" RPM"));
        speed->setValue(rpm);
        combo->addItem(tr("Custom"), QByteArray());
        for (unsigned j = 0; const auto *model = ps_fan_profile_at(role, j); ++j) {
            combo->addItem(tr("%1 (%2 mm)").arg(QString::fromLatin1(model->name)).arg(model->width_mm),
                           QByteArray(model->id));
            if (model->id == fan_models[role])
                combo->setCurrentIndex(combo->count() - 1);
        }
        connect(combo, QOverload<int>::of(&QComboBox::activated), speed, [role, combo, speed](int) {
            const auto *model = ps_fan_profile_find(role, combo->currentData().toByteArray().constData());
            if (model)
                speed->setValue(model->rpm);
        });
    };
    setupFan(PS_FAN_CPU, ui->comboFanCpu, ui->spinFanCpu, fan_cpu_rpm);
    setupFan(PS_FAN_PSU, ui->comboFanPsu, ui->spinFanPsu, fan_psu_rpm);
    setupFan(PS_FAN_CASE, ui->comboFanCase, ui->spinFanCase, fan_case_rpm);

    auto *page = parent ? parent->findChild<SettingsMachine *>() : nullptr;
    auto *family = page ? page->findChild<QComboBox *>("comboBoxCPU") : nullptr;
    auto *builtinFan = new QLabel(tr("OverDrive (built-in)"), this);
    ui->layoutFanCpu->addWidget(builtinFan);
    const auto updateCooling = [this, family, builtinFan] {
        const auto *selected = family && family->currentData().isValid()
                               ? &cpu_families[family->currentData().toInt()] : cpu_f;
        const bool builtin = selected && storage_cpu_builtin_fan(selected->internal_name);
        const bool available = selected && !builtin && storage_cpu_fan_supported(selected->package);
        builtinFan->setVisible(builtin);
        ui->labelFanCpu->setVisible(available || builtin);
        ui->comboFanCpu->setVisible(available);
        ui->spinFanCpu->setVisible(available);
        ui->labelFanControl->setVisible(available);
        ui->comboFanControl->setVisible(available);
    };
    if (family) {
        connect(family, QOverload<int>::of(&QComboBox::currentIndexChanged), this, updateCooling);
        // Repopulating the family list blocks the combo's own signal.
        connect(page, &SettingsMachine::currentMachineChanged, this, updateCooling);
    }
    updateCooling();
#else
    ui->tabWidgetSound->removeTab(ui->tabWidgetSound->indexOf(ui->tabFans));
    ui->labelStorageCase->hide();
    ui->comboBoxStorageCase->hide();
#endif
    connect(ui->comboBoxAudioInputDevice, &QComboBox::currentTextChanged,
            ui->comboBoxAudioInputDevice, &QComboBox::setToolTip);

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
        sound_card_cfg_changed[i] = 0;
        scSound[i]                = new SettingsCompleter(findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i + 1)), nullptr);
        soundCardCurrent[i] = sound_card_current[i];
    }

    mpu401_cfg_changed             = 0;

    midi_output_device_cfg_changed = 0;
    midi_input_device_cfg_changed  = 0;

    midiOutCurrent = midi_output_device_current;
    midiInCurrent  = midi_input_device_current;
    mpu401Enabled  = mpu401_standalone_enable;

    scMidiOut              = new SettingsCompleter(ui->comboBoxMidiOut, nullptr);
    scMidiIn               = new SettingsCompleter(ui->comboBoxMidiIn, nullptr);

    // Wide enough for the sound cards of every machine, not only this one's.
    {
        QComboBox allCards;
        for (const auto &card : Models::Devices(sound_card_getdevice, sound_card_get_internal_name, sound_card_available, 1)) {
            if (card.available)
                allCards.addItem(card.name);
        }
        for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i)
            findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i + 1))->setMinimumWidth(allCards.sizeHint().width());
    }

    // FM driver does not need to be changed with machine changes.
    {
        // FM
        auto *modelFM      = ui->comboBoxFM->model();
        auto  removeRowsFM = modelFM->rowCount();
        auto selectedRow   = 0;

        int rowFM = Models::AddEntry(modelFM, tr("Nuked (more accurate)"), 0);
        if (fm_driver != FM_DRV_YMFM)
            selectedRow = rowFM - removeRowsFM;
        rowFM = Models::AddEntry(modelFM, tr("YMFM (faster)"), 1);
        if (fm_driver == FM_DRV_YMFM)
            selectedRow = rowFM - removeRowsFM;

        modelFM->removeRows(0, removeRowsFM);
        ui->comboBoxFM->setEnabled(modelFM->rowCount() > 0);
        ui->comboBoxFM->setCurrentIndex(-1);
        ui->comboBoxFM->setCurrentIndex(selectedRow);
    }

    {
        // C/MS
        auto *modelCMS      = ui->comboBoxCMS->model();
        auto  removeRowsCMS = modelCMS->rowCount();
        auto  selectedRow   = 0;

        int rowCMS = Models::AddEntry(modelCMS, tr("SAASound (more accurate)"), 0);
        if (!cms_legacy)
            selectedRow = rowCMS - removeRowsCMS;
        rowCMS = Models::AddEntry(modelCMS, tr("Legacy"), 1);
        if (cms_legacy)
            selectedRow = rowCMS - removeRowsCMS;

        modelCMS->removeRows(0, removeRowsCMS);
        ui->comboBoxCMS->setEnabled(modelCMS->rowCount() > 0);
        ui->comboBoxCMS->setCurrentIndex(-1);
        ui->comboBoxCMS->setCurrentIndex(selectedRow);
    }

    populateAudioDevices(sound_backend_current);

    {
        auto *modelInRate      = ui->comboBoxAudioInputRate->model();
        auto  removeRowsInRate = modelInRate->rowCount();
        int   selectedInRate   = 0;
        const int inRates[2]   = { FREQ_44100, FREQ_48000 };

        Models::Batch rateRows(modelInRate);
        for (int i = 0; i < 2; i++) {
            int row = rateRows.add(tr("%1 Hz").arg(inRates[i]), inRates[i]);
            if (inRates[i] == sb_input_rate)
                selectedInRate = row - removeRowsInRate;
        }
        rateRows.commit();
        modelInRate->removeRows(0, removeRowsInRate);
        ui->comboBoxAudioInputRate->setCurrentIndex(-1);
        ui->comboBoxAudioInputRate->setCurrentIndex(selectedInRate);
    }

    ui->comboBoxAudioInputRate->setToolTip(
        tr("Rate the host input capture device is opened at.\n\n"
           "44100 divides evenly by SB16/AWE32 rates of 44.1/22/11 kHz."));

    ui->checkBoxSoundInput->setChecked(sound_input_enabled > 0);

    fmRadioStations.assign(fm_radio_stations, fm_radio_stations + fm_radio_station_count);
    ui->pushButtonFMRadio->setToolTip(
        tr("Virtual FM radio stations received by emulated FM tuners,\n"
           "such as the one on the 3dfx Voodoo3 3500 TV (NTSC)."));

    onCurrentMachineChanged(machine);
}

void
SettingsSound::populateAudioDevices(const int backend)
{
    /* The selected devices only mean something to the backend they were selected for. */
    const bool    current = (backend == sound_backend_current);
    const QString inName  = current ? QString(sound_input_dev_name) : QString();

    {
        // Audio Input Device
        auto *modelAudioIn      = ui->comboBoxAudioInputDevice->model();
        auto  removeRowsAudioIn = modelAudioIn->rowCount();
        int   selectedInputRow  = 0;

        Models::Batch inputRows(modelAudioIn);
        int inputRow = inputRows.add(tr("System Default"), QString(""));
        if (inName.isEmpty())
            selectedInputRow = inputRow - removeRowsAudioIn;

        bool inputDevMatched = (inName.isEmpty());

        const char *inDevList = sound_backend_get_input_devices_of(backend);
        if (inDevList != nullptr) {
            const char *dev = inDevList;
            while (*dev != '\0') {
                QString devName = QString::fromUtf8(dev);
                inputRow        = inputRows.add(devName, devName);
                if (devName == inName) {
                    selectedInputRow = inputRow - removeRowsAudioIn;
                    inputDevMatched  = true;
                }
                dev += strlen(dev) + 1;
            }
        }

        if (!inputDevMatched) {
            inputRow         = inputRows.add(tr("%1 (not detected)").arg(inName),
                                             inName);
            selectedInputRow = inputRow - removeRowsAudioIn;
        }
        inputRows.commit();

        modelAudioIn->removeRows(0, removeRowsAudioIn);
        ui->comboBoxAudioInputDevice->setCurrentIndex(-1);
        ui->comboBoxAudioInputDevice->setCurrentIndex(selectedInputRow);
    }
}

SettingsSound::~SettingsSound()
{
    delete scMidiIn;
    delete scMidiOut;

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i)
        delete scSound[i];

    delete ui;
}

int
SettingsSound::changed()
{
    int has_changed  = 0;
    int soft_changed = 0;

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
        QComboBox *cbox  = findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i + 1));
        has_changed     |= (sound_card_current[i]      != cbox->currentData().toInt());
        has_changed     |= sound_card_cfg_changed[i];
    }

    has_changed |= speaker_profile != ui->comboBoxSpeakerProfile->currentData().toInt();
#ifdef PHYSICAL_STORAGE
    has_changed |= storage_case != ui->comboBoxStorageCase->currentData().toUInt();
    has_changed |= fan_control != ui->comboFanControl->currentData().toInt();
    has_changed |= fan_cpu_rpm != ui->spinFanCpu->value();
    has_changed |= fan_psu_rpm != ui->spinFanPsu->value();
    has_changed |= fan_case_rpm != ui->spinFanCase->value();
    has_changed |= fan_models[PS_FAN_CPU] != selectedFan(PS_FAN_CPU, ui->comboFanCpu, ui->spinFanCpu);
    has_changed |= fan_models[PS_FAN_PSU] != selectedFan(PS_FAN_PSU, ui->comboFanPsu, ui->spinFanPsu);
    has_changed |= fan_models[PS_FAN_CASE] != selectedFan(PS_FAN_CASE, ui->comboFanCase, ui->spinFanCase);
#endif
    has_changed  |= (fm_driver                  != ui->comboBoxFM->currentData().toInt());
    has_changed  |= (cms_legacy                 != ui->comboBoxCMS->currentData().toInt());
    has_changed  |= (mpu401_standalone_enable   != (ui->checkBoxMPU401->isChecked() ? 1 : 0));
    has_changed  |= mpu401_cfg_changed;

    soft_changed |= inputChanged();

    soft_changed |= fmRadioStationsChanged();

    soft_changed |= (midi_output_device_current != ui->comboBoxMidiOut->currentData().toInt());
    soft_changed |= midi_output_device_cfg_changed;
    soft_changed |= (midi_input_device_current  != ui->comboBoxMidiIn->currentData().toInt());
    soft_changed |= midi_input_device_cfg_changed;

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                         (soft_changed ? SETTINGS_CHANGED : 0);
}

void
SettingsSound::restore()
{
}

QComboBox *
SettingsSound::soundCardCombo(int slot) const
{
    return findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(slot + 1));
}

int
SettingsSound::soundCard(int i) const
{
    const auto *combo = soundCardCombo(i);
    return combo ? combo->currentData().toInt() : SOUND_NONE;
}

int
SettingsSound::firstVacantSoundSlot() const
{
    for (int slot = 0; slot < SOUND_CARD_MAX; ++slot)
        if (soundCard(slot) == SOUND_NONE)
            return slot;
    return -1;
}

bool
SettingsSound::midiInputSelected() const
{
    return midiInCurrent > 0;
}

QVector<QPair<int, QString>>
SettingsSound::midiOutputChoices() const
{
    QVector<QPair<int, QString>> choices;
    const auto *combo = ui->comboBoxMidiOut;
    for (int row = 0; row < combo->count(); ++row) {
        const auto device = combo->itemData(row);
        if (device.isValid())
            choices.append({ device.toInt(), combo->itemText(row) });
    }
    return choices;
}

int
SettingsSound::midiOutput() const
{
    return ui->comboBoxMidiOut->currentData().toInt();
}

void
SettingsSound::selectMidiOutput(int device)
{
    const int row = ui->comboBoxMidiOut->findData(device);
    if (row >= 0)
        ui->comboBoxMidiOut->setCurrentIndex(row);
}

void
SettingsSound::configureMidiOutput(int device)
{
    midi_output_device_cfg_changed |= DeviceConfig::ConfigureDevice(midi_out_device_getdevice(device));
}

QVector<QPair<int, QString>>
SettingsSound::inputCardChoices(int slot, bool audio) const
{
    QVector<QPair<int, QString>> options;
    const auto *combo = soundCardCombo(slot);
    if (!combo)
        return options;
    for (int row = 0; row < combo->count(); ++row) {
        const int card = combo->itemData(row).toInt();
        const auto *dev = card == SOUND_INTERNAL ? machine_get_snd_device(machineId) : sound_card_getdevice(card);
        if (dev && card != SOUND_NONE && (!audio || (dev->flags & DEVICE_AUDIO_IN)))
            options.append({ card, card == SOUND_INTERNAL ? combo->itemText(row) :
                                                            DeviceConfig::DeviceName(dev, dev->internal_name, 0) });
    }
    return options;
}

QString
SettingsSound::soundCardName(int slot) const
{
    const int card = soundCard(slot);
    const auto *dev = card == SOUND_INTERNAL ? machine_get_snd_device(machineId) : sound_card_getdevice(card);
    return card != SOUND_NONE && dev ? DeviceConfig::DeviceName(dev, dev->internal_name, 0) : QString();
}

bool
SettingsSound::selectSoundCard(int slot, int card)
{
    auto *combo = soundCardCombo(slot);
    if (!combo)
        return false;
    const int index = combo->findData(card);
    if (index < 0)
        return false;
    combo->setCurrentIndex(index);
    return true;
}

bool
SettingsSound::canConfigureSoundCard(int slot) const
{
    const int card = soundCard(slot);
    return card == SOUND_INTERNAL ? device_has_config(machine_get_snd_device(machineId)) : sound_card_has_config(card);
}

void
SettingsSound::configureSoundCard(int slot)
{
    const int card = soundCard(slot);
    if (card == SOUND_INTERNAL)
        sound_card_cfg_changed[slot] |= DeviceConfig::ConfigureDevice(machine_get_snd_device(machineId));
    else if (card != SOUND_NONE)
        sound_card_cfg_changed[slot] |= DeviceConfig::ConfigureDevice(sound_card_getdevice(card), slot + 1);
}

InputGraph::Endpoints
SettingsSound::inputEndpoints(bool audio, bool configured) const
{
    InputGraph::Endpoints endpoints;
    auto add = [&](const device_t *dev, int instance, const QString &label, int slot) {
        if (!dev)
            return;
        const bool standalone = slot < 0;
        auto port = [&](const char *suffix, const QString &portName, int enabled) {
            char key[INPUT_ROUTE_KEY_SIZE];
            input_route_key(key, sizeof(key), dev, instance, suffix);
            endpoints.append({ QString::fromUtf8(key), portName.isEmpty() ? label :
                                tr("%1 (%2)").arg(label, portName), enabled, -1, slot });
        };
        if (audio) {
            if (dev->flags & DEVICE_AUDIO_IN)
                port("", {}, 1);
            return;
        }

        device_context_t context;
        device_set_context(&context, dev, instance);
        bool hasOption = false;
        for (const auto *option = dev->config; option && option->type != CONFIG_END; ++option) {
            if (!option->name)
                continue;
            const bool mpu = !strcmp(option->name, "receive_input401") ||
                             (dev == &jazz16_device && !strcmp(option->name, "mpu401"));
            if (!mpu && strcmp(option->name, "receive_input"))
                continue;
            hasOption = true;
            const int enabled = config_get_int(context.name, option->name, option->default_int);
            port(mpu || standalone ? "/mpu" : "/midi",
                 standalone ? QString() : (mpu ? tr("MPU-401") : tr("MIDI")), enabled);
        }
        if (dev == &ps1snd_device) {
            port("/midi", tr("MIDI"), 1);
            return;
        }
        if (!hasOption && (dev == &sb_awe64d_device || dev == &sb_pro_mcv_device || dev == &sb_16_compat_device))
            port("/mpu", tr("MPU-401"), 1);
    };

    const int selectedMachine = configured ? machine : machineId;
    for (int i = 0; i < SOUND_CARD_MAX; ++i) {
        const int id = configured ? sound_card_current[i] : soundCard(i);
        if (id <= 0)
            continue;
        const bool internal = id == SOUND_INTERNAL;
        const auto *dev = internal ? machine_get_snd_device(selectedMachine) : sound_card_getdevice(id);
        if (dev)
            add(dev, internal ? 0 : i + 1,
                tr("%1 [%2]").arg(DeviceConfig::DeviceName(dev, dev->internal_name, 0)).arg(i + 1), i);
    }
    const bool standalone = configured ? mpu401_standalone_enable :
                            ui->checkBoxMPU401->isChecked() && ui->checkBoxMPU401->isEnabled();
    if (!audio && standalone) {
        const auto *dev = machine_has_bus(selectedMachine, MACHINE_PC98) ? &mpu401_pc98_device :
                          machine_has_bus(selectedMachine, MACHINE_BUS_MCA) ? &mpu401_mca_device : &mpu401_device;
        add(dev, 0, DeviceConfig::DeviceName(dev, dev->internal_name, 0), -1);
    }
    return endpoints;
}

bool
SettingsSound::inputChanged() const
{
    return QString::fromUtf8(sound_input_dev_name) != ui->comboBoxAudioInputDevice->currentData().toString()
        || sound_input_enabled != (ui->checkBoxSoundInput->isChecked() ? 1 : 0)
        || sb_input_rate != ui->comboBoxAudioInputRate->currentData().toInt();
}

void
SettingsSound::save(int soft)
{
    midi_output_device_current = ui->comboBoxMidiOut->currentData().toInt();

    midi_input_device_current = ui->comboBoxMidiIn->currentData().toInt();

    sound_input_enabled = ui->checkBoxSoundInput->isChecked() ? 1 : 0;

    QByteArray inDevName = ui->comboBoxAudioInputDevice->currentData().toString().toUtf8();
    strncpy(sound_input_dev_name, inDevName.constData(), sizeof(sound_input_dev_name) - 1);
    sound_input_dev_name[sizeof(sound_input_dev_name) - 1] = '\0';

    sb_input_rate = ui->comboBoxAudioInputRate->currentData().toInt();
    if (sb_input_rate != FREQ_44100 && sb_input_rate != FREQ_48000)
        sb_input_rate = FREQ_44100;

    if (fmRadioStationsChanged()) {
        fm_radio_station_count = 0;
        for (const auto &station : fmRadioStations)
            fm_radio_stations[fm_radio_station_count++] = station;
        fm_radio_apply();
    }

    if (soft)
        return;

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
        QComboBox *cbox       = findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i + 1));
        sound_card_current[i] = cbox->currentData().toInt();
    }

    speaker_profile = ui->comboBoxSpeakerProfile->currentData().toInt();
#ifdef PHYSICAL_STORAGE
    storage_case = ui->comboBoxStorageCase->currentData().toUInt();
    fan_control  = ui->comboFanControl->currentData().toInt();
    fan_cpu_rpm  = ui->labelFanCpu->isHidden() ? 0 : ui->spinFanCpu->value();
    fan_psu_rpm  = ui->spinFanPsu->value();
    fan_case_rpm = ui->spinFanCase->value();
    fan_models[PS_FAN_CPU] = fan_cpu_rpm ? selectedFan(PS_FAN_CPU, ui->comboFanCpu, ui->spinFanCpu) : nullptr;
    fan_models[PS_FAN_PSU] = selectedFan(PS_FAN_PSU, ui->comboFanPsu, ui->spinFanPsu);
    fan_models[PS_FAN_CASE] = selectedFan(PS_FAN_CASE, ui->comboFanCase, ui->spinFanCase);
#endif
    fm_driver  = ui->comboBoxFM->currentData().toInt();
    cms_legacy = ui->comboBoxCMS->currentData().toInt();

    mpu401_standalone_enable = ui->checkBoxMPU401->isChecked() ? 1 : 0;

}

static bool
allowMpu401(Ui::SettingsSound *ui)
{
    QString midiOut = midi_out_device_get_internal_name(ui->comboBoxMidiOut->currentData().toInt());
    QString midiIn  = midi_in_device_get_internal_name(ui->comboBoxMidiIn->currentData().toInt());

    if (midiOut.isEmpty())
        return false;

    if (midiOut == QStringLiteral("none") && midiIn == QStringLiteral("none"))
        return false;

    return true;
}

/* Lists the MIDI devices there are or, without asking the host, only the one
   in use. */
static void
fillMidiList(QComboBox *box, SettingsCompleter *completer, int current, bool askHost,
             Models::DeviceFn device, Models::NameFn internalName, Models::AvailableFn available)
{
    auto     *model       = box->model();
    const int removeRows  = model->rowCount();
    int       selectedRow = 0;

    Models::Batch rows(model);
    if (askHost) {
        for (const auto &midi : Models::Devices(device, internalName, available, 0)) {
            if (midi.available) {
                int row = rows.add(midi.name, midi.id);
                completer->addDevice(nullptr, midi.name);
                if (midi.id == current)
                    selectedRow = row - removeRows;
            }
        }
    } else
        rows.add(DeviceConfig::DeviceName(device(current), internalName(current), 0), current);
    rows.commit();

    model->removeRows(0, removeRows);
    box->setEnabled(model->rowCount() > 0);
    box->setCurrentIndex(-1);
    box->setCurrentIndex(selectedRow);
}

/* Asking the host for its MIDI devices can take half a second, so it waits
   until the page is looked at or saved. Until then the MIDI lists only hold
   the devices in use. */
void
SettingsSound::listMidiDevices()
{
    if (midiListed)
        return;

    midiListed = true;
    onCurrentMachineChanged(machineId);
}

void
SettingsSound::showEvent(QShowEvent *event)
{
    listMidiDevices();
    QWidget::showEvent(event);
}

void
SettingsSound::onCurrentMachineChanged(const int machineId)
{
    inMachineChange = true;
    this->machineId = machineId;
    ui->comboBoxSpeakerProfile->setEnabled(!IS_ARCH(machineId, MACHINE_PC98));
    ui->labelSpeakerProfile->setEnabled(ui->comboBoxSpeakerProfile->isEnabled());

    int c;

    // Sound Cards
    QComboBox          *cbox[SOUND_CARD_MAX]         = { 0 };
    QAbstractItemModel *models[SOUND_CARD_MAX]       = { 0 };
    int                 removeRows_[SOUND_CARD_MAX]  = { 0 };
    int                 selectedRows[SOUND_CARD_MAX] = { 0 };
    int                 m_has_snd                    = machine_has_flags(machineId, MACHINE_SOUND);
    const bool          m_fixed_snd                  = machine_has_flags_64(machineId, MACHINE_SOUND_FIXED);

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
        scSound[i]->removeRows();
        cbox[i]        = findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i + 1));
        models[i]      = cbox[i]->model();
        removeRows_[i] = models[i]->rowCount();
    }

    scMidiOut->removeRows();
    scMidiIn->removeRows();

    std::vector<Models::Batch> rows(models, models + SOUND_CARD_MAX);
    for (const auto &card : Models::Devices(sound_card_getdevice, sound_card_get_internal_name, sound_card_available, 1)) {
        c = card.id;
        if (!card.available || !device_is_valid(card.dev, machineId))
            continue;

        for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
            if (m_fixed_snd) {
                /* Slot 1 is the machine's onboard sound and cannot be replaced. */
                if (i == 0) {
                    if (c != SOUND_INTERNAL)
                        continue;
                } else if (c == SOUND_INTERNAL) {
                    continue;
                }
            } else if ((c == SOUND_INTERNAL) && ((i != 0) || !m_has_snd)) {
                continue;
            }

            QString name = card.name;
            if (i == 0 && c == SOUND_INTERNAL && m_has_snd && machine_get_snd_device(machineId)) {
                const QString devName = DeviceConfig::DeviceName(machine_get_snd_device(machineId), machine_get_snd_device(machineId)->internal_name, 0);
                name += QStringLiteral(" (%1)").arg(devName);
            }
            int row = rows[i].add(name, c);
            scSound[i]->addDevice(card.dev, name);

            if (c == soundCardCurrent[i])
                selectedRows[i] = row - removeRows_[i];
        }
    }

    for (uint8_t i = 0; i < SOUND_CARD_MAX; ++i) {
        rows[i].commit();
        models[i]->removeRows(0, removeRows_[i]);
        cbox[i]->setEnabled(models[i]->rowCount() > 1 && !(m_fixed_snd && i == 0));
        cbox[i]->setCurrentIndex(-1);
        cbox[i]->setCurrentIndex(selectedRows[i]);
    }
    if (m_fixed_snd)
        ui->pushButtonConfigureSoundCard1->setEnabled(m_has_snd && device_has_config(machine_get_snd_device(machineId)));

    fillMidiList(ui->comboBoxMidiOut, scMidiOut, midiOutCurrent, midiListed, midi_out_device_getdevice,
                 midi_out_device_get_internal_name, midi_out_device_available);
    fillMidiList(ui->comboBoxMidiIn, scMidiIn, midiInCurrent, midiListed, midi_in_device_getdevice,
                 midi_in_device_get_internal_name, midi_in_device_available);

    // Standalone MPU401
    ui->checkBoxMPU401->setChecked(mpu401Enabled > 0 && allowMpu401(ui));

    updateSoundInputEnabled();

    mpu401Enabled = ui->checkBoxMPU401->isChecked();
    midiInCurrent       = ui->comboBoxMidiIn->currentData().toInt();
    midiOutCurrent      = ui->comboBoxMidiOut->currentData().toInt();
    soundCardCurrent[0] = ui->comboBoxSoundCard1->currentData().toInt();
    soundCardCurrent[1] = ui->comboBoxSoundCard2->currentData().toInt();
    soundCardCurrent[2] = ui->comboBoxSoundCard3->currentData().toInt();
    soundCardCurrent[3] = ui->comboBoxSoundCard4->currentData().toInt();
    inMachineChange = false;
}

void
SettingsSound::updateSoundInputEnabled()
{
    bool hasInput = false;

    for (int i = 1; i <= 4; i++) {
        auto *cbox = findChild<QComboBox *>(QString("comboBoxSoundCard%1").arg(i));
        if (cbox == nullptr)
            continue;

        const int sndCard = cbox->currentData().toInt();
        if (sndCard == SOUND_INTERNAL) {
            const device_t *dev = machine_get_snd_device(machineId);
            if (machine_has_flags(machineId, MACHINE_SOUND) && (dev != nullptr) &&
                (dev->flags & DEVICE_AUDIO_IN))
                hasInput = true;
        } else if (sound_card_has_input(sndCard)) {
            hasInput = true;
        }
    }

    ui->checkBoxSoundInput->setEnabled(hasInput);
    ui->labelAudioInputDevice->setEnabled(hasInput);
    ui->labelAudioInputRate->setEnabled(hasInput);

    const bool on = hasInput && ui->checkBoxSoundInput->isChecked();
    ui->comboBoxAudioInputDevice->setEnabled(on);
    ui->comboBoxAudioInputRate->setEnabled(on);
}

void
SettingsSound::on_comboBoxSoundCard1_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    int sndCard = ui->comboBoxSoundCard1->currentData().toInt();

    if (sndCard == SOUND_INTERNAL)
        ui->pushButtonConfigureSoundCard1->setEnabled(machine_has_flags(machineId, MACHINE_SOUND) && device_has_config(machine_get_snd_device(machineId)));
    else
        ui->pushButtonConfigureSoundCard1->setEnabled(sound_card_has_config(sndCard));
    if (!inMachineChange)
        soundCardCurrent[0] = sndCard;
    updateSoundInputEnabled();
}

void
SettingsSound::on_pushButtonConfigureSoundCard1_clicked()
{
    configureSoundCard(0);
}

void
SettingsSound::on_comboBoxSoundCard2_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    int sndCard = ui->comboBoxSoundCard2->currentData().toInt();

    ui->pushButtonConfigureSoundCard2->setEnabled(sound_card_has_config(sndCard));
    if (!inMachineChange)
        soundCardCurrent[1] = sndCard;
    updateSoundInputEnabled();
}

void
SettingsSound::on_pushButtonConfigureSoundCard2_clicked()
{
    configureSoundCard(1);
}

void
SettingsSound::on_comboBoxSoundCard3_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    int sndCard = ui->comboBoxSoundCard3->currentData().toInt();

    ui->pushButtonConfigureSoundCard3->setEnabled(sound_card_has_config(sndCard));
    if (!inMachineChange)
        soundCardCurrent[2] = sndCard;
    updateSoundInputEnabled();
}

void
SettingsSound::on_pushButtonConfigureSoundCard3_clicked()
{
    configureSoundCard(2);
}

void
SettingsSound::on_comboBoxSoundCard4_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    int sndCard = ui->comboBoxSoundCard4->currentData().toInt();

    ui->pushButtonConfigureSoundCard4->setEnabled(sound_card_has_config(sndCard));
    if (!inMachineChange)
        soundCardCurrent[3] = sndCard;
    updateSoundInputEnabled();
}

void
SettingsSound::on_pushButtonConfigureSoundCard4_clicked()
{
    configureSoundCard(3);
}

void
SettingsSound::on_checkBoxSoundInput_stateChanged(int state)
{
    (void) state;
    updateSoundInputEnabled();
}

void
SettingsSound::on_comboBoxMidiOut_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonConfigureMidiOut->setEnabled(midi_out_device_has_config(ui->comboBoxMidiOut->currentData().toInt()));
    ui->checkBoxMPU401->setEnabled(allowMpu401(ui) && (machine_has_bus(machineId, MACHINE_BUS_ISA) || machine_has_bus(machineId, MACHINE_BUS_MCA) || machine_has_bus(machineId, MACHINE_PC98)));
    ui->pushButtonConfigureMPU401->setEnabled(allowMpu401(ui) && ui->checkBoxMPU401->isChecked());

    if (!inMachineChange)
        midiOutCurrent = ui->comboBoxMidiOut->currentData().toInt();
}

void
SettingsSound::on_pushButtonConfigureMidiOut_clicked()
{
    configureMidiOutput(midiOutput());
}

void
SettingsSound::on_comboBoxMidiIn_currentIndexChanged(int index)
{
    if (index < 0)
        return;

    ui->pushButtonConfigureMidiIn->setEnabled(midi_in_device_has_config(ui->comboBoxMidiIn->currentData().toInt()));
    ui->checkBoxMPU401->setEnabled(allowMpu401(ui) && (machine_has_bus(machineId, MACHINE_BUS_ISA) || machine_has_bus(machineId, MACHINE_BUS_MCA) || machine_has_bus(machineId, MACHINE_PC98)));
    ui->pushButtonConfigureMPU401->setEnabled(allowMpu401(ui) && ui->checkBoxMPU401->isChecked());

    if (!inMachineChange)
        midiInCurrent = ui->comboBoxMidiIn->currentData().toInt();
}

void
SettingsSound::on_pushButtonConfigureMidiIn_clicked()
{
    midi_input_device_cfg_changed |= DeviceConfig::ConfigureDevice(midi_in_device_getdevice(ui->comboBoxMidiIn->currentData().toInt()));
}

void
SettingsSound::on_checkBoxMPU401_stateChanged(int state)
{
    ui->pushButtonConfigureMPU401->setEnabled(state == Qt::Checked);
    mpu401Enabled = (state == Qt::Checked);
}

void
SettingsSound::on_pushButtonConfigureMPU401_clicked()
{
    if (machine_has_bus(machineId, MACHINE_PC98) > 0)
        mpu401_cfg_changed |= DeviceConfig::ConfigureDevice(&mpu401_pc98_device);
    else if (machine_has_bus(machineId, MACHINE_BUS_MCA) > 0)
        mpu401_cfg_changed |= DeviceConfig::ConfigureDevice(&mpu401_mca_device);
    else
        mpu401_cfg_changed |= DeviceConfig::ConfigureDevice(&mpu401_device);
}

bool
SettingsSound::fmRadioStationsChanged() const
{
    if (fmRadioStations.size() != static_cast<size_t>(fm_radio_station_count))
        return true;
    for (size_t i = 0; i < fmRadioStations.size(); ++i) {
        const fm_radio_station_t &a = fmRadioStations[i];
        const fm_radio_station_t &b = fm_radio_stations[i];
        if (a.freq_khz != b.freq_khz || a.source != b.source || a.stereo != b.stereo ||
            strcmp(a.name, b.name) || strcmp(a.path, b.path))
            return true;
    }
    return false;
}

void
SettingsSound::on_pushButtonFMRadio_clicked()
{
    FMRadioDialog dialog(fmRadioStations, this);
    if (dialog.exec() == QDialog::Accepted)
        fmRadioStations = dialog.stations();
}
