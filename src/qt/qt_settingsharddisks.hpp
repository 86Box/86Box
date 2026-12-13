#ifndef QT_SETTINGSHARDDISKS_HPP
#define QT_SETTINGSHARDDISKS_HPP

#include <QModelIndex>
#include <QWidget>

namespace Ui {
class SettingsHarddisks;
}

class SettingsHarddisks : public QWidget {
    Q_OBJECT

public:
    explicit SettingsHarddisks(QWidget *parent = nullptr);
    ~SettingsHarddisks();
    void reloadBusChannels();

    int  changed();

    void restore();
    void save(int soft);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void driveChannelChanged();

private slots:
    void on_comboBoxBus_currentIndexChanged(int index);
    void on_comboBoxChannel_currentIndexChanged(int index);
    void on_comboBoxSpeed_currentIndexChanged(int index);
    void on_comboBoxAudio_currentIndexChanged(int index);
    void on_pushButtonConfigure_clicked();

    void on_pushButtonNew_clicked();
    void on_pushButtonExisting_clicked();
    void on_pushButtonRemove_clicked();

    void onTableRowChanged(const QModelIndex &current);

private:
    Ui::SettingsHarddisks *ui;
    void                   enableCurrentlySelectedChannel();
    void                   populateAudioProfiles();
    void                   repopulateSpeeds(int bus, int channel, uint32_t preferredSpeed, bool updateSelectedRow);
    class QCheckBox       *checkBoxSafeWrites = nullptr;
    void                   addRow(void *priv, int slot);
    void                   addDriveFromDialog(Ui::SettingsHarddisks *ui, const HarddiskDialog &dlg);
    QModelIndex            currentDisk() const;
    QList<QModelIndex>     disks() const;
    void                   regroup();
    void                   updateAddButtons();

    class QStandardItemModel *model      = nullptr;
    int                       org_rows   = 0;
    bool                      regrouping = false;
    bool                      loadingRow = false;
    int                       newDisks   = 0;

    SettingsCompleter     *scSpeed;
};

#endif // QT_SETTINGSHARDDISKS_HPP
