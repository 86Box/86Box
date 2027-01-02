#ifndef QT_SETTINGSSOUND_HPP
#define QT_SETTINGSSOUND_HPP

#include <QWidget>
#include "qt_inputgraph.hpp"

class QComboBox;
class SettingsCompleter;

#include <vector>

extern "C" {
#include <86box/fm_radio.h>
}

namespace Ui {
class SettingsSound;
}

class SettingsSound : public QWidget {
    Q_OBJECT

public:
    InputGraph::Endpoints inputEndpoints(bool audio, bool configured = false) const;
    explicit SettingsSound(QWidget *parent = nullptr);
    ~SettingsSound();

    bool editCooling(QWidget *parent);
    QPair<QByteArray, int> cpuCooling() const;
    int  changed();
    bool inputChanged() const;

    void restore();
    void save(int soft);
    int  soundCard(int i) const;
    int  firstVacantSoundSlot() const;
    bool midiInputSelected() const;
    QVector<QPair<int, QString>> midiOutputChoices() const;
    int midiOutput() const;
    void selectMidiOutput(int device);
    void configureMidiOutput(int device);
    QVector<QPair<int, QString>> inputCardChoices(int slot, bool audio) const;
    QString soundCardName(int slot) const;
    bool selectSoundCard(int slot, int card);
    bool canConfigureSoundCard(int slot) const;
    void configureSoundCard(int slot);
    void listMidiDevices();

public slots:
    void onCurrentMachineChanged(int machineId);

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void on_comboBoxSoundCard1_currentIndexChanged(int index);
    void on_pushButtonConfigureSoundCard1_clicked();

    void on_comboBoxSoundCard2_currentIndexChanged(int index);
    void on_pushButtonConfigureSoundCard2_clicked();

    void on_comboBoxSoundCard3_currentIndexChanged(int index);
    void on_pushButtonConfigureSoundCard3_clicked();

    void on_comboBoxSoundCard4_currentIndexChanged(int index);
    void on_pushButtonConfigureSoundCard4_clicked();

    void on_checkBoxSoundInput_stateChanged(int state);
    void on_pushButtonFMRadio_clicked();

private:
    QComboBox *soundCardCombo(int slot) const;
    void updateSoundInputEnabled();
    void populateAudioDevices(int backend);

private slots:

    void on_comboBoxMidiOut_currentIndexChanged(int index);
    void on_pushButtonConfigureMidiOut_clicked();

    void on_comboBoxMidiIn_currentIndexChanged(int index);
    void on_pushButtonConfigureMidiIn_clicked();

    void on_checkBoxMPU401_stateChanged(int arg1);
    void on_pushButtonConfigureMPU401_clicked();

private:
    Ui::SettingsSound *ui;
    int                machineId = 0;
    bool               midiListed = false;

    int                sound_card_cfg_changed[4]      = { 0, 0, 0, 0 };
    int                mpu401_cfg_changed             = 0;
    int                midi_output_device_cfg_changed = 0;
    int                midi_input_device_cfg_changed  = 0;

    SettingsCompleter   *scSound[4];

    SettingsCompleter   *scMidiOut;
    SettingsCompleter   *scMidiIn;


    int soundCardCurrent[4];
    int mpu401Enabled;
    int midiOutCurrent;
    int midiInCurrent;

    bool inMachineChange;

    std::vector<fm_radio_station_t> fmRadioStations;
    bool                            fmRadioStationsChanged() const;
};

#endif // QT_SETTINGSSOUND_HPP
