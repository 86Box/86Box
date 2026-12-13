#ifndef QT_SETTINGSFLOPPYCDROM_HPP
#define QT_SETTINGSFLOPPYCDROM_HPP

#include <QWidget>
#include <QVector>
#include <QStandardItemModel>

namespace Ui {
class SettingsFloppyCDROM;
}

class SettingsFloppyCDROM : public QWidget {
    Q_OBJECT

public:
    explicit SettingsFloppyCDROM(QWidget *parent = nullptr);
    ~SettingsFloppyCDROM();
    void reloadBusChannels();

    int  changed();

    void restore();
    void save(int soft);

public slots:
    void onCurrentMachineChanged(int machineId);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void cdromChannelChanged();

private slots:
    void onFloppyRowChanged(const QModelIndex &current);
    void on_comboBoxFloppyType_activated(int index);
    void on_checkBoxTurboTimings_stateChanged(int arg1);
    void on_checkBoxCheckBPB_stateChanged(int arg1);
    void on_comboBoxFloppyAudio_activated(int index);

    void onCDROMRowChanged(const QModelIndex &current);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    void onUnlimitedCapacityChanged(Qt::CheckState state);
#else
    void onUnlimitedCapacityChanged(int state);
#endif
    void on_comboBoxBus_activated(int index);
    void on_comboBoxBus_currentIndexChanged(int index);
    void on_comboBoxChannel_activated(int index);
    void on_comboBoxCDROMType_activated(int index);
    void on_comboBoxCDROMType_currentIndexChanged(int index);
    void on_comboBoxCDSpeed_activated(int index);
    void on_comboBoxDVDSpeed_activated(int index);
    void on_comboBoxHDBDSpeed_activated(int index);
    void on_checkBoxErrorCheck_stateChanged(int arg1);

private:
    Ui::SettingsFloppyCDROM *ui;
    void                     setFloppyType(QAbstractItemModel *model, const QModelIndex &idx, int type);
    void                     setCDROMBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint32_t type, uint8_t channel);
    void                     enableCurrentlySelectedChannel();

    struct FloppySettings {
        int type;
        bool turbo;
        quint64 audioProfile;
    };
    enum class FloppyLayout { Configurable, Convertible, NoDrives };
    FloppyLayout floppyLayout = FloppyLayout::Configurable;
    QVector<FloppySettings> pendingFloppies;

    QIcon floppy_disabled_icon;
    QIcon floppy_525_icon;
    QIcon floppy_35_icon;
    QIcon cdrom_disabled_icon;
    QIcon cdrom_icon;
    QIcon cdr_icon;
    QIcon cdrw_icon;
    QIcon dvdrom_icon;
    QIcon dvdram_icon;
    QIcon hd_dvdrom_icon;
    QIcon bdrom_icon;

    SettingsCompleter *scFloppyType;
    SettingsCompleter *scCDROMType;
};

#endif // QT_SETTINGSFLOPPYCDROM_HPP
