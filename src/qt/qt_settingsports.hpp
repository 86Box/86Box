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

    SettingsPorts(QWidget *parent, bool useExpansion);
    ~SettingsPorts();

    int  changed();

    void restore();
    void save(int soft);

    /* The USB mass storage choice in the dialog. */
    int usbMsd() const;
    /**
     * @brief Whether a parallel port is enabled in the dialog, saved or not.
     *
     * @param port Port number, 0 for LPT1.
     */
    bool lptEnabled(int port) const;

public slots:
    void onCurrentMachineChanged(int machineId);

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

    void on_checkBoxSerial1_stateChanged(int state);
    void on_checkBoxSerial2_stateChanged(int state);
    void on_checkBoxSerial3_stateChanged(int state);
    void on_checkBoxSerial4_stateChanged(int state);

private:
    Ui::SettingsPorts *ui;
    const bool         expansionMode;
    int                machineId = 0;

    class PortList;
    PortList *lptList = nullptr;
    PortList *comList = nullptr;
    PortList *usbList = nullptr;
    void setupPortLists();

    void updateLptPortTracking(int i);
    void updateLptPortControls(int i);
    void updateComPortControls(int i);
    void updateSerialBoardControls();
    void updateUsbHubList();
    void updateUsbMsdList();

    int                serial_board_cfg_changed  = 0;
    int                lpt_device_cfg_changed[4] = { 0, 0, 0, 0 };
    int                com_device_cfg_changed[SERIAL_MAX_UI] = { 0 };

    SettingsCompleter *scLpt[4];
    SettingsCompleter *scCom[SERIAL_MAX_UI];
};

#endif // QT_SETTINGSPORTS_HPP
