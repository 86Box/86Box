#ifndef QT_SETTINGSDISPLAY_HPP
#define QT_SETTINGSDISPLAY_HPP

#include <QWidget>

#include <utility>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/tv_station.h>
}

class QComboBox;
class QPushButton;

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
    bool isEgaLightPenUsable();

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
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

    void on_comboBoxCaptureCard_currentIndexChanged(int index);

    void on_radioButtonDefault_clicked();

    void on_radioButtonCustom_clicked();

    void on_pushButtonExportDefault_clicked();

    void on_pushButtonTVStations_clicked();

private:
    Ui::SettingsDisplay *ui;

    int                  gfxcard_cfg_changed[GFXCARD_MAX]{};
    int                  voodoo_cfg_changed                 = 0;
    int                  capture_card_cfg_changed           = 0;
    int                  powervr_cfg_changed                = 0;
    int                  ibm8514_cfg_changed                = 0;
    int                  xga_cfg_changed                    = 0;
    int                  ps55da2_cfg_changed                = 0;
    int                  wab_cfg_changed                    = 0;

    int machineId = 0;
    int videoCard[GFXCARD_MAX]{};
    QComboBox *videoSelectors[GFXCARD_MAX];
    QPushButton *videoConfigureButtons[GFXCARD_MAX];
    SettingsCompleter *videoCompleters[GFXCARD_MAX];
    SettingsCompleter *scCaptureCard;

    QString previousEDIDPath;

    void updateVideoSelectors();
    void updateAccelerators();
    void configureVideoCard(int slot);
    void updateVideoInputVisibility();
    void updateVideoInputLineIn();
    std::vector<std::pair<QString, QString>> lineInSources() const;
    QString selectedVideoInputLineIn() const;
    void updateCaptureCardConfigure();
    int  selectedCaptureCard() const;
    void updateVideoInputControls();
    void updateVideoInputStatus();
    void updateVideoInputRfChannels(int channel);
    int  selectedVideoInputRfChannel() const;

    std::vector<tv_station_t> tvStations;
    bool                      tvStationsChanged() const;

    int cga_hue, cga_saturation, cga_sharpness, cga_brightness, cga_contrast;
};

#endif // QT_SETTINGSDISPLAY_HPP
