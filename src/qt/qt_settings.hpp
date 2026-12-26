#ifndef QT_SETTINGS_HPP
#define QT_SETTINGS_HPP

#include "qt_pageddialog.hpp"
#include <QHash>
#include <QMap>

class DriveTreeView;

class SettingsMachine;
class SettingsDisplay;
class SettingsInputRouting;
class QTabWidget;
class SettingsInput;
class SettingsSound;
class SettingsNetwork;
class SettingsPhoneBook;
class SettingsPorts;
class SettingsStorageControllers;
class SettingsHarddisks;
class SettingsFloppyCDROM;
class SettingsOtherRemovable;
class SettingsOtherPeripherals;
class SettingsPcmcia;
class SettingsExpansion;

class Settings : public PagedDialog {
    Q_OBJECT

public:
    explicit Settings(QWidget *parent = nullptr);
    ~Settings();
    void save(int soft);
    void showManagerProperty(const QString &target, int row);

    /* What the dialog holds now, or what is saved for a page not built. */
    int currentMachine() const;
    int currentHdc(int i) const;
    int currentFdc() const;
    int currentSoundCard(int i) const;
    int currentScsiCard(int i) const;
    int currentNetCard(int i) const;
    int currentUsbMsd() const;
    int currentPcmciaCard(int s) const;
    bool currentLptEnabled(int port) const;
    int currentCaptureCard(int slot) const;
    void setCaptureCard(int slot, int type);
    QVector<QPair<int, QString>> configuredCdroms() const;

    static Settings *settings;

protected slots:
    void accept() override;
    void reject() override;

private:
    /* The pages in the order of the list beside them. */
    enum {
        PAGE_MACHINE = 0,
        PAGE_DISPLAY,
        PAGE_ROUTING,
        PAGE_INPUT,
        PAGE_SOUND,
        PAGE_NETWORK,
        PAGE_PORTS,
        PAGE_STORAGE,
        PAGE_HARDDISKS,
        PAGE_FLOPPYCDROM,
        PAGE_REMOVABLE,
        PAGE_OTHER,
        PAGE_PCMCIA,
        PAGE_EXPANSION,
        PAGE_COUNT
    };

    Settings(QWidget *parent, int layout); // 0 classic, 1 board, 2 device tree
    QSize aboutToShowPage(int index, int previous) override;
    QWidget *pageWidget(int index) const;
    void placePage(int index, QWidget *page);
    void ensurePage(int index);
    void ensureAllPages();
    void openPageDialog(int index, const QString &tab = {}, int tabIndex = -1);
    struct HeaderDrives {
        struct Drive {
            DriveTreeView *view;
            int            slot;
            QString        channel;
            QString        name;
        };
        QString text;
        QList<DriveTreeView *> views;
        QMultiMap<int, Drive> units;
    };
    HeaderDrives headerDrives(int page, int channel);
    void openDriveHeader(int page, int channel);
    void openPorts(const QString &tab = {});
    void openRouting(int tab = -1);

    const bool                  expansionMode;
    const bool                  treeMode;
    QSize                       boardSize;
    QSize                       editorSize;
    SettingsMachine            *machine;
    SettingsDisplay            *display;
    QTabWidget                 *routingTabs;
    SettingsInputRouting       *videoRouting;
    SettingsInputRouting       *videoOutputRouting;
    SettingsInputRouting       *audioRouting;
    SettingsInputRouting       *audioOutputRouting;
    SettingsInputRouting       *midiRouting;
    SettingsInputRouting       *midiOutputRouting;
    SettingsInputRouting       *networkRouting;
    SettingsPhoneBook          *phoneBook;
    SettingsInput              *input;
    SettingsSound              *sound;
    SettingsNetwork            *network;
    SettingsPorts              *ports;
    QHash<int, QDialog *>       pageDialogs;
    int                         directPage = -1;
    SettingsStorageControllers *storageControllers;
    SettingsHarddisks          *harddisks;
    SettingsFloppyCDROM        *floppyCdrom;
    SettingsOtherRemovable     *otherRemovable;
    SettingsOtherPeripherals   *otherPeripherals;
    SettingsPcmcia             *pcmcia;
    SettingsExpansion          *expansion;

    friend class SettingsExpansion;
    friend class ExpansionTreeBinding;
    friend class SettingsMachine;
    friend class SettingsDisplay;
    friend class SettingsInput;
    friend class SettingsSound;
    friend class SettingsNetwork;
    friend class SettingsPorts;
    friend class SettingsStorageControllers;
    friend class SettingsHarddisks;
    friend class SettingsFloppyCDROM;
    friend class SettingsOtherRemovable;
    friend class SettingsOtherPeripherals;
    friend class SettingsPcmcia;
    friend class DeviceConfig;
};

#endif // QT_SETTINGS_HPP
