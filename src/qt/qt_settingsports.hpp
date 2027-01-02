#ifndef QT_SETTINGSPORTS_HPP
#define QT_SETTINGSPORTS_HPP

#include <QWidget>

#include "qt_expansion_controls.hpp"

#define SERIAL_MAX_UI 4

namespace Ui {
class SettingsPorts;
}

class SettingsPorts : public QWidget {
    Q_OBJECT

public:
    /* The drive pages that can hold a USB mass storage device's drives. */
    enum class DrivePage { HardDisks, Cdrom, Removable };

    /* What a device on a serial or parallel port is for. */
    struct Family {
        QString                 name;
        QString                 icon;
        Expansion::TreeCategory treeCategory = Expansion::TreeCategory::Uncategorized;
    };
    static Family deviceFamily(const struct _device_ *dev);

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
    /* The COM ports with a modem chosen in the dialog, and its Configure window. */
    QVector<int> modemPorts() const;
    void         configureModem(int port);
    /* The modem on this port has a changed setting, as after its Configure window. */
    void modemChanged(int port);
    /* Which ports take a device, after a change on the Network or Input page. */
    void updatePortControls();
    void updateDevicePortControls();

public slots:
    void onCurrentMachineChanged(int machineId);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    /* The USB card choice changed which USB devices the machine can take. */
    void usbBusChanged(int machineId);
    /* A button under USB mass storage asked for a drive page. */
    void drivePageRequested(DrivePage page);
    /* The window of configureModem() was closed. */
    void modemConfigured();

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

private:
    Ui::SettingsPorts *ui;
    const bool         expansionMode;
    int                machineId             = 0;
    int                preferredSerialBoard  = -1;
    int                requestedComPorts     = 0;
    int                comPortsUsingDefaults = 0;

    class PortList;
    PortList *lptList = nullptr;
    PortList *comList = nullptr;
    PortList *usbList = nullptr;
    void setupPortLists();

    void updateLptPortTracking(int i);
    void updateLptPortControls(int i);
    void updateComPortControls(int i);
    bool portUsedByNetworkOrMouse(bool parallel, int port) const;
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
