#ifndef QT_SETTINGSDISPLAY_HPP
#define QT_SETTINGSDISPLAY_HPP

#include <QWidget>

#include <vector>

extern "C" {
#include <86box/tv_station.h>
}

#define VIDEOCARD_MAX 2

namespace Ui {
class SettingsDisplay;
}

class SettingsCompleter;
struct _device_;

class SettingsDisplay : public QWidget {
    Q_OBJECT

public:
    explicit SettingsDisplay(QWidget *parent = nullptr);
    ~SettingsDisplay();

    int  changed();

    void save(int soft);

    bool isLightPenUsable();

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
    void on_comboBoxVideo_currentIndexChanged(int index);
    void on_pushButtonConfigureVideo_clicked();

    void on_comboBoxVideoSecondary_currentIndexChanged(int index);
    void on_pushButtonConfigureVideoSecondary_clicked();

    void on_checkBoxVoodoo_stateChanged(int state);
    void on_pushButtonConfigureVoodoo_clicked();

    void on_pushButtonConfigureCaptureCard_clicked();
    void on_checkBoxPowerVR_stateChanged(int state);
    void on_pushButtonConfigurePowerVR_clicked();

    void on_checkBox8514_stateChanged(int state);
    void on_pushButtonConfigure8514_clicked();

    void on_checkBoxXga_stateChanged(int state);
    void on_pushButtonConfigureXga_clicked();

    void on_checkBoxDa2_stateChanged(int state);
    void on_pushButtonConfigureDa2_clicked();

    void on_checkBoxWab_stateChanged(int state);
    void on_pushButtonConfigureWab_clicked();

    void on_radioButtonDefault_clicked();

    void on_radioButtonCustom_clicked();

    void on_pushButtonExportDefault_clicked();

    void on_pushButtonTVStations_clicked();

private:
    Ui::SettingsDisplay *ui;

    int                  gfxcard_cfg_changed[VIDEOCARD_MAX] = { 0, 0 };
    int                  voodoo_cfg_changed                 = 0;
    int                  capture_card_cfg_changed           = 0;
    int                  powervr_cfg_changed                = 0;
    int                  ibm8514_cfg_changed                = 0;
    int                  xga_cfg_changed                    = 0;
    int                  ps55da2_cfg_changed                = 0;
    int                  wab_cfg_changed                    = 0;

    int                  machineId                = 0;
    int                  videoCard[VIDEOCARD_MAX] = { 0, 0 };
    /* The primary card's list is being filled: its selection passes through
       rows on the way, and the secondary list is built once, at the end. */
    bool                 fillingVideo             = false;

    QString previousEDIDPath;

    void configureVideoDevice(const _device_ *device, int slot, int instance);
    void updateVideoInputVisibility();
    void updateCaptureCardConfigure();
    int  selectedCaptureCard() const;
    void updateVideoInputControls();
    void updateVideoInputStatus();
    void updateVideoInputRfChannels(int channel);
    int  selectedVideoInputRfChannel() const;

    void updateDisplay();

    std::vector<tv_station_t> tvStations;
    bool                      tvStationsChanged() const;

    int cga_hue, cga_saturation, cga_sharpness, cga_brightness, cga_contrast;

    SettingsCompleter   *sc;
    SettingsCompleter   *scSecondary;
};

#endif // QT_SETTINGSDISPLAY_HPP
