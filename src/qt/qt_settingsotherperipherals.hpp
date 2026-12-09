#ifndef QT_SETTINGSOTHERPERIPHERALS_HPP
#define QT_SETTINGSOTHERPERIPHERALS_HPP

#include <QWidget>
#ifdef USE_VFIO
#    include <tuple>

#    include <QHash>
#    include <QList>
#    include <QString>
#endif

namespace Ui {
class SettingsOtherPeripherals;
}

#ifdef USE_VFIO
class QProcess;
class VFIODeviceModel;
#endif
class SettingsPcmcia;

class SettingsOtherPeripherals : public QWidget {
    Q_OBJECT

public:
    explicit SettingsOtherPeripherals(QWidget *parent = nullptr);
    ~SettingsOtherPeripherals();

    int  changed();
    int  pcmciaCard(int s) const; /* the PC Card chosen for socket s now */

    void restore();
    void save(int soft);

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
    void on_comboBoxRTC_currentIndexChanged(int index);
    void on_pushButtonConfigureRTC_clicked();

    void on_comboBoxMemExpCard1_currentIndexChanged(int index);
    void on_pushButtonConfigureMemExpCard1_clicked();
    void on_comboBoxMemExpCard2_currentIndexChanged(int index);
    void on_pushButtonConfigureMemExpCard2_clicked();
    void on_comboBoxMemExpCard3_currentIndexChanged(int index);
    void on_pushButtonConfigureMemExpCard3_clicked();
    void on_comboBoxMemExpCard4_currentIndexChanged(int index);
    void on_pushButtonConfigureMemExpCard4_clicked();

    void on_comboBoxIsaRomCard1_currentIndexChanged(int index);
    void on_pushButtonConfigureIsaRomCard1_clicked();
    void on_comboBoxIsaRomCard2_currentIndexChanged(int index);
    void on_pushButtonConfigureIsaRomCard2_clicked();
    void on_comboBoxIsaRomCard3_currentIndexChanged(int index);
    void on_pushButtonConfigureIsaRomCard3_clicked();
    void on_comboBoxIsaRomCard4_currentIndexChanged(int index);
    void on_pushButtonConfigureIsaRomCard4_clicked();

    void on_checkBoxUnitTester_stateChanged(int arg1);
    void on_pushButtonConfigureUT_clicked();

    void on_checkBoxKeyCard_stateChanged(int arg1);
    void on_pushButtonConfigureKeyCard_clicked();

    void on_checkBoxSoftPower_stateChanged(int arg1);
    void on_pushButtonConfigureSoftPower_clicked();

    void on_checkBoxNvram4690_stateChanged(int arg1);
    void on_pushButtonConfigureNvram4690_clicked();

private:
    Ui::SettingsOtherPeripherals *ui;
    int                           machineId { -1 };
    SettingsPcmcia               *pcmcia; /* the PCMCIA tab */

    int                           memexp_cfg_changed[4]      = { 0, 0, 0, 0 };
    int                           isarom_cfg_changed[4]      = { 0, 0, 0, 0 };
    int                           isartc_cfg_changed         = 0;
    int                           unittester_cfg_changed     = 0;
    int                           novell_keycard_cfg_changed = 0;
    int                           softpower_cfg_changed      = 0;
    bool                          softpower_card_enabled     = false;

    int                           isaMemoryCards[4] = {};
    int                           mcaMemoryCards[4] = {};

    SettingsCompleter            *scRTC;

    SettingsCompleter            *scMemExpCard[4];
    SettingsCompleter            *scIsaRomCard[4];

#ifdef USE_VFIO
    /* Location, custom ROM enabled and custom ROM file of each device to pass through. */
    using VFIODeviceList = QList<std::tuple<QString, bool, QString>>;

    void           vfioEnumerate();
    void           vfioRestore();
    void           vfioRequestNames();
    void           vfioSetNames(const QHash<QString, QString> &names);
    void           vfioUpdateControls();
    VFIODeviceList vfioSelectedDevices() const;
    int            vfioChanged() const;
    void           vfioSave();

    VFIODeviceModel              *vfioModel;
    QProcess                     *vfioLspci          = nullptr;
    bool                          vfioUpdating       = false;
    bool                          vfioNamesRequested = false;
#endif
};

#endif // QT_SETTINGSOTHERPERIPHERALS_HPP
