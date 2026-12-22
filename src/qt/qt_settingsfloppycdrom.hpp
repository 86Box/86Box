#ifndef QT_SETTINGSFLOPPYCDROM_HPP
#define QT_SETTINGSFLOPPYCDROM_HPP

#include <QWidget>
#include <QVector>
#include <QStandardItemModel>

namespace Harddrives { class DriveList; }

namespace Ui {
class SettingsFloppyCDROM;
}

class SettingsFloppyCDROM : public QWidget {
    Q_OBJECT

public:
    explicit SettingsFloppyCDROM(QWidget *parent = nullptr);
    ~SettingsFloppyCDROM();
    void reloadBusChannels();
    /** @brief The model of a listed optical drive. */
    static QString modelName(const QModelIndex &idx);

    int  changed();

    void restore();
    void save(int soft);

public slots:
    void onCurrentMachineChanged(int machineId);

protected:
    void showEvent(QShowEvent *event) override;

signals:
    void cdromChannelChanged();
    void floppyChannelChanged();

private slots:
    void onFloppyRowChanged(const QModelIndex &current);
    void on_comboBoxFloppyType_activated(int index);
    void on_checkBoxTurboTimings_stateChanged(int arg1);
    void on_checkBoxCheckBPB_stateChanged(int arg1);
    void on_comboBoxFloppyAudio_activated(int index);

    void onCDROMRowChanged(const QModelIndex &current);
    void on_comboBoxBus_activated(int index);
    void on_comboBoxBus_currentIndexChanged(int index);
    void on_comboBoxChannel_activated(int index);
    void changeCDROMType(int index);

private:
    Ui::SettingsFloppyCDROM *ui;
    void                     refreshOpticalSpeeds();
    void                     setFloppyType(QAbstractItemModel *model, const QModelIndex &idx, int type);
    void                     setCDROMBus(QAbstractItemModel *model, const QModelIndex &idx, uint8_t bus, uint32_t type, uint8_t channel);
    void                     enableCurrentlySelectedChannel();
    QModelIndex              addFloppy(int slot, int type, bool turbo, bool checkBpb);

    /** @brief A floppy drive set up by hand, kept while the machine fixes the drives. */
    struct FloppySettings {
        int     slot;
        int     type;
        bool    turbo;
        bool    checkBpb;
        quint64 audioProfile;
    };
    enum class FloppyLayout { Configurable, Convertible, NoDrives };
    FloppyLayout floppyLayout = FloppyLayout::Configurable;
    QVector<FloppySettings> pendingFloppies;
    Harddrives::DriveList *floppyList;

    QIcon floppy_disabled_icon;
    QIcon floppy_525_icon;
    QIcon floppy_35_icon;
    QIcon cdrom_disabled_icon;
    QIcon cdrom_icon;
    QIcon cdr_icon;
    QIcon cdrw_icon;
    QIcon dvdrom_icon;
    QIcon dvdram_icon;
    QIcon pd_icon;
    QIcon hd_dvdrom_icon;
    QIcon bdrom_icon;

    SettingsCompleter *scFloppyType;
    SettingsCompleter *scCDROMType;
};

#endif // QT_SETTINGSFLOPPYCDROM_HPP
