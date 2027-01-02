#ifndef QT_SETTINGS_HPP
#define QT_SETTINGS_HPP

#include "qt_pageddialog.hpp"

class SettingsMachine;
class SettingsDisplay;
class SettingsInput;
class SettingsSound;
class SettingsNetwork;
class SettingsPorts;
class SettingsStorageControllers;
class SettingsHarddisks;
class SettingsFloppyCDROM;
class SettingsOtherRemovable;
class SettingsOtherPeripherals;
class SettingsPcmcia;

class Settings : public PagedDialog {
    Q_OBJECT

public:
    explicit Settings(QWidget *parent = nullptr);
    ~Settings();
    void save(int soft);

    /* What the dialog holds now, or what is saved for a page not built. */
    int currentMachine() const;
    int currentHdc(int i) const;
    int currentFdc() const;
    int currentSoundCard(int i) const;
    int currentScsiCard(int i) const;
    int currentNetCard(int i) const;
    int currentUsbMsd() const;
    int currentFireWireMsd() const;
    int currentPcmciaCard(int s) const;
    bool currentLptEnabled(int port) const;

    static Settings *settings;
protected slots:
    void accept() override;
    void reject() override;

private:
    /* The pages in the order of the list beside them. */
    enum {
        PAGE_MACHINE = 0,
        PAGE_DISPLAY,
        PAGE_INPUT,
        PAGE_SOUND,
        PAGE_NETWORK,
        PAGE_PORTS,
        PAGE_STORAGE,
        PAGE_HARDDISKS,
        PAGE_FLOPPYCDROM,
        PAGE_REMOVABLE,
        PAGE_PCMCIA,
        PAGE_OTHER,
        PAGE_COUNT
    };

    void aboutToShowPage(int index) override;
    void placePage(int index, QWidget *page);
    /* A USB card gives the machine a USB bus, so a change of card
       refreshes the pages that list USB devices. */
    void refreshUsbPages(int id);
    void ensurePage(int index);
    void ensureAllPages();

    SettingsMachine            *machine;
    SettingsDisplay            *display;
    SettingsInput              *input;
    SettingsSound              *sound;
    SettingsNetwork            *network;
    SettingsPorts              *ports;
    SettingsStorageControllers *storageControllers;
    SettingsHarddisks          *harddisks;
    SettingsFloppyCDROM        *floppyCdrom;
    SettingsOtherRemovable     *otherRemovable;
    SettingsPcmcia             *pcmcia;
    SettingsOtherPeripherals   *otherPeripherals;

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
    friend class SettingsPcmcia;
    friend class SettingsOtherPeripherals;
    friend class DeviceConfig;
};

#endif // QT_SETTINGS_HPP
