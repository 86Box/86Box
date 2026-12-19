#ifndef QT_SETTINGSSTORAGECONTROLLERS_HPP
#define QT_SETTINGSSTORAGECONTROLLERS_HPP

#include <QWidget>

namespace Ui {
class SettingsStorageControllers;
}

class SettingsStorageControllers : public QWidget {
    Q_OBJECT

public:
    explicit SettingsStorageControllers(QWidget *parent = nullptr);
    ~SettingsStorageControllers();

    int  changed();
    /* The SCSI card chosen in row i of the page, as the settings stand
       now: what the EISA slot picker greys out against. */
    int scsiCard(int i) const;
    int hdcCard(int i) const;
    /* The floppy disk controller chosen on the page, FDC_*. */
    int fdcCard() const;

    void restore();
    void save(int soft);

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
    void on_comboBoxFD_currentIndexChanged(int index);
    void on_pushButtonFD_clicked();

    void on_comboBoxHD1_currentIndexChanged(int index);
    void on_pushButtonHD1_clicked();
    void on_comboBoxHD2_currentIndexChanged(int index);
    void on_pushButtonHD2_clicked();
    void on_comboBoxHD3_currentIndexChanged(int index);
    void on_pushButtonHD3_clicked();
    void on_comboBoxHD4_currentIndexChanged(int index);
    void on_pushButtonHD4_clicked();

    void on_comboBoxCDInterface_currentIndexChanged(int index);
    void on_pushButtonCDInterface_clicked();

    void on_comboBoxSCSI1_currentIndexChanged(int index);
    void on_pushButtonSCSI1_clicked();
    void on_comboBoxSCSI2_currentIndexChanged(int index);
    void on_pushButtonSCSI2_clicked();
    void on_comboBoxSCSI3_currentIndexChanged(int index);
    void on_pushButtonSCSI3_clicked();
    void on_comboBoxSCSI4_currentIndexChanged(int index);
    void on_pushButtonSCSI4_clicked();

private:
    Ui::SettingsStorageControllers *ui;
    int                             machineId = 0;

    int                             hdc_cfg_changed[4]          = { 0, 0, 0, 0 };
    int                             scsi_card_cfg_changed[4]    = { 0, 0, 0, 0 };
    int                             fdc_cfg_changed             = 0;
    int                             cdrom_interface_cfg_changed = 0;

    SettingsCompleter *scFD;
    SettingsCompleter *scHD[4];
    SettingsCompleter *scCDInterface;
    SettingsCompleter *scSCSI[4];

    int hdcCurrent[4];
    int scsiCardCurrent[4];
    int fdcCurrent[2];
    int cdromInterfaceCurrent;

    bool inMachineChange;
};

#endif // QT_SETTINGSSTORAGECONTROLLERS_HPP
