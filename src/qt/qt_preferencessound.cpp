/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Sound preferences UI module, shared by the emulator and the
 *          VM manager.
 */
#include "qt_preferencessound.hpp"
#include "qt_util.hpp"
#include "ui_qt_preferencessound.h"

#include <cstring>

#include <QStringList>

extern "C" {
#include <86box/86box.h>
#include <86box/sound.h>
}

PreferencesSound::PreferencesSound(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::PreferencesSound)
{
    ui->setupUi(this);
    connect(ui->comboBoxAudioOutputDevice, &QComboBox::currentTextChanged,
            ui->comboBoxAudioOutputDevice, &QComboBox::setToolTip);

    populatingBackend = true;
    for (int i = 0; i < sound_backend_get_count(); i++) {
        ui->comboBoxSoundBackend->addItem(QString::fromUtf8(sound_backend_get_name(i)), i);
        if (i == sound_backend_current)
            ui->comboBoxSoundBackend->setCurrentIndex(ui->comboBoxSoundBackend->count() - 1);
    }
    populatingBackend = false;
    populateAudioOutputDevices(sound_backend_current);
    populateResamplers(sound_backend_current);
}

PreferencesSound::~PreferencesSound()
{
    delete ui;
}

void
PreferencesSound::save()
{
    const int      backend   = ui->comboBoxSoundBackend->currentData().toInt();
    const QString  outDev    = ui->comboBoxAudioOutputDevice->currentData().toString();
    const QString  resampler = ui->comboBoxResampler->currentData().toString();
    const bool     outMoved  = (backend != sound_backend_current) || (outDev != QString(sound_output_device)) ||
                               (resampler != QString(sound_resampler));

    sound_backend_current = backend;
    qstrncpy(sound_output_device, outDev.toUtf8().constData(), sizeof(sound_output_device));
    qstrncpy(sound_resampler, resampler.toUtf8().constData(), sizeof(sound_resampler));

    /* The manager has no sound running, only the emulator needs to switch. */
    if (outMoved && sound_output_is_open())
        sound_reopen_output();
}

void
PreferencesSound::populateAudioOutputDevices(const int backend)
{
    /* The selected device only means something to the backend it was selected for. */
    const QString outName = (backend == sound_backend_current) ? QString(sound_output_device) : QString();

    ui->comboBoxAudioOutputDevice->clear();
    ui->comboBoxAudioOutputDevice->addItem(tr("System Default"), QString(""));
    int selected = 0;

    const char *devList = sound_backend_get_output_devices_of(backend);
    if (devList != nullptr) {
        for (const char *dev = devList; *dev != '\0';) {
            const size_t devLen = strnlen(dev, 1024);
            const QString devName = QString::fromUtf8(dev, static_cast<qsizetype>(devLen));
            ui->comboBoxAudioOutputDevice->addItem(devName, devName);
            if (devName == outName)
                selected = ui->comboBoxAudioOutputDevice->count() - 1;
            dev += devLen + 1;
        }
    }

    if (!selected && !outName.isEmpty()) {
        selected = ui->comboBoxAudioOutputDevice->count();
        ui->comboBoxAudioOutputDevice->addItem(tr("%1 (not detected)").arg(outName), outName);
    }
    ui->comboBoxAudioOutputDevice->setCurrentIndex(selected);
}

void
PreferencesSound::populateResamplers(const int backend)
{
    /* Like the device, the selected resampler belongs to its backend. */
    const QString resName  = (backend == sound_backend_current) ? QString(sound_resampler) : QString();
    int           defIndex = -1;
    const char   *list     = sound_backend_get_resamplers_of(backend, &defIndex);
    QStringList   names;

    if (list != nullptr) {
        for (const char *name = list; *name != '\0'; name += strlen(name) + 1)
            names.append(QString::fromUtf8(name));
    }
    if (defIndex >= names.size())
        defIndex = -1;

    ui->comboBoxResampler->clear();

    /* The backend's default saves an empty name, so the setting follows the
       default when another backend version changes it. Without a known
       default, an entry of its own stands for it. */
    if (defIndex < 0)
        ui->comboBoxResampler->addItem(tr("Default"), QString(""));

    for (int i = 0; i < names.size(); i++) {
        /* The list goes from the fastest and lowest quality resampler to the
           slowest and best one. */
        QStringList notes;
        if (i == defIndex)
            notes.append(tr("Default"));
        if (i == 0)
            notes.append(tr("fastest, lowest quality"));
        else if (i == (names.size() - 1))
            notes.append(tr("slowest, best quality"));

        /* Brackets, since OpenAL's names use parentheses, e.g. "(fast)". */
        const QString label = notes.isEmpty() ? names[i] : QString("%1 [%2]").arg(names[i], notes.join(", "));
        ui->comboBoxResampler->addItem(label, (i == defIndex) ? QString("") : names[i]);
    }

    /* An empty or unknown name plays the default. */
    int selected = ui->comboBoxResampler->findData(resName);
    if (selected < 0)
        selected = ui->comboBoxResampler->findData(QString(""));

    ui->comboBoxResampler->setCurrentIndex(selected);
    ui->comboBoxResampler->setEnabled(list != nullptr);
}

void
PreferencesSound::on_comboBoxSoundBackend_currentIndexChanged(int index)
{
    if ((index < 0) || populatingBackend)
        return;

    populateAudioOutputDevices(ui->comboBoxSoundBackend->currentData().toInt());
    populateResamplers(ui->comboBoxSoundBackend->currentData().toInt());
}
