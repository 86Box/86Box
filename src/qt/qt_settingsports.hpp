#ifndef QT_SETTINGSPORTS_HPP
#define QT_SETTINGSPORTS_HPP

#include <QWidget>

#define SERIAL_MAX_UI 4

namespace Ui {
class SettingsPorts;
}

class SettingsPorts : public QWidget {
    Q_OBJECT

public:
    /* The drive pages that can hold a USB mass storage device's drives. */
    enum class DrivePage { HardDisks, Cdrom, Removable };

    explicit SettingsPorts(QWidget *parent = nullptr);
    ~SettingsPorts();

    int  changed();

    void restore();
    void save(int soft);

    /* The USB mass storage choice in the dialog. */
    int usbMsd() const;
    /* The FireWire mass storage choice in the dialog. */
    int fireWireMsd() const;
    /**
     * @brief Whether a parallel port is enabled in the dialog, saved or not.
     *
     * @param port Port number, 0 for LPT1.
     */
    bool lptEnabled(int port) const;
    void updateDevicePortControls();

public slots:
    void onCurrentMachineChanged(int machineId);
    /* The USB bus came or went elsewhere (a CardBus USB card): the hub and
       mass storage lists again. */
    void refreshUsbLists();

signals:
    /* The USB card choice changed which USB devices the machine can take. */
    void usbBusChanged(int machineId);
    /* A button under USB mass storage asked for a drive page. */
    void drivePageRequested(DrivePage page);

private slots:
    void on_comboBoxUsbCard_currentIndexChanged(int index);
    void on_comboBoxUsbMsd_currentIndexChanged(int index);
    void on_pushButtonUsbMsdHardDisks_clicked();
    void on_pushButtonUsbMsdCdrom_clicked();
    void on_pushButtonUsbMsdRemovable_clicked();
    void on_comboBoxFireWireCard_currentIndexChanged(int index);
    void on_comboBoxFireWireMsd_currentIndexChanged(int index);
    void on_pushButtonFireWireMsdHardDisks_clicked();
    void on_pushButtonFireWireMsdCdrom_clicked();
    void on_pushButtonFireWireMsdRemovable_clicked();
    void on_comboBoxFireWireKd_currentIndexChanged(int index);
    void on_pushButtonConfigureFireWireKd_clicked();

    void on_comboBoxLpt1_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt1_clicked();
    void on_comboBoxLpt2_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt2_clicked();
    void on_comboBoxLpt3_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt3_clicked();
    void on_comboBoxLpt4_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt4_clicked();

    void on_checkBoxParallel1_stateChanged(int state);
    void on_checkBoxParallel2_stateChanged(int state);
    void on_checkBoxParallel3_stateChanged(int state);
    void on_checkBoxParallel4_stateChanged(int state);

    void on_comboBoxSerialBoard_currentIndexChanged(int index);
    void on_pushButtonConfigureSerialBoard_clicked();

    void on_comboBoxCom1_currentIndexChanged(int index);
    void on_pushButtonConfigureCom1_clicked();
    void on_comboBoxCom2_currentIndexChanged(int index);
    void on_pushButtonConfigureCom2_clicked();
    void on_comboBoxCom3_currentIndexChanged(int index);
    void on_pushButtonConfigureCom3_clicked();
    void on_comboBoxCom4_currentIndexChanged(int index);
    void on_pushButtonConfigureCom4_clicked();

private:
    Ui::SettingsPorts *ui;
    int                machineId             = 0;
    int                preferredSerialBoard  = -1;
    int                requestedComPorts     = 0;
    int                comPortsUsingDefaults = 0;

    void updateLptPortTracking(int i);
    void updateLptPortControls(int i);
    void updateComPortControls(int i);
    bool portUsedByNetworkOrMouse(bool parallel, int port) const;
    void updateSerialBoardControls();
    void updateUsbHubList();
    void updateUsbMsdList();
    void updateFireWireMsdList();
    void updateFireWireKdList();

    int                serial_board_cfg_changed  = 0;
    int                firewire_kd_cfg_changed   = 0;
    int                lpt_device_cfg_changed[4] = { 0, 0, 0, 0 };
    int                com_device_cfg_changed[SERIAL_MAX_UI] = { 0 };

    SettingsCompleter *scLpt[4];
    SettingsCompleter *scCom[SERIAL_MAX_UI];
};

#endif // QT_SETTINGSPORTS_HPP
