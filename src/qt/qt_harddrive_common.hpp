#pragma once

#include <cstdint>
#include <QList>
#include "qt_settings_bus_tracking.hpp"

extern "C" {
#include <86box/device.h>
}

class QString;
class QAbstractItemModel;
class QComboBox;
class SettingsBusTracking;
class SettingsCompleter;
struct ide_conflict_t;

namespace Harddrives {
void                        populateBuses(QAbstractItemModel *model);
void                        populateCDROMBuses(QAbstractItemModel *model);
void                        populateRemovableBuses(QAbstractItemModel *model);
/**
 * @brief How populateBusChannels() lists bus LPT: each port once per bridge
 *        (LptBridgesHdd), or once per bridge a CD-ROM drive can sit behind
 *        (LptBridgesCdrom).
 */
enum { LptBridgesNone = 0, LptBridgesHdd = 1, LptBridgesCdrom = 2 };
void                        populateBusChannels(QAbstractItemModel *model, int bus, SettingsBusTracking *sbt = nullptr, int lptBridges = LptBridgesNone);
/**
 * @brief The name of a parallel port bridge.
 *
 * Hard disks on bus LPT have one channel per port and bridge,
 * port | bridge << 2.
 */
QString                     lptBridgeName(int bridge);
bool                        lptPortEnabled(int port);
void                        populateSpeeds(QAbstractItemModel *model, SettingsCompleter *sc, int bus, int channel = -1);
const char                 *scsiBusOwnerInternalName(int channel);
QString                     BusChannelName(uint8_t bus, uint8_t channel);
/**
 * @brief Names a bus and channel without the channel's owner.
 *
 * BusChannelName() adds the owner in brackets, as in "IDE 0:1 (Onboard)".
 *
 * @param bus     Bus type: HDD_BUS_*, CDROM_BUS_* or TAPE_BUS_*.
 * @param channel Channel on that bus, or CHANNEL_NONE.
 * @return The name, as in "IDE 0:1", or the bus alone for CHANNEL_NONE.
 */
QString                     channelName(uint8_t bus, uint8_t channel);
/**
 * @brief Names a parallel port channel together with its bridge.
 *
 * @param channel The port in bits 0-1, the bridge above them.
 * @return The name, as in "LPT1 (OnSpec 90c26)".
 */
QString                     lptChannelName(uint8_t channel);
int                         idePlan(bus_owner_t *owners, ide_conflict_t *conflicts = nullptr, int *conflictCount = nullptr);
int                         scsiPlan(bus_owner_t *owners);
int                         hdcPlan(bus_owner_t *owner, int bus);
QString                     ownerName(int bus, const bus_owner_t *owners, int count,
                                      const ide_conflict_t *conflicts = nullptr, int conflictCount = 0);
QString                     conflictText(int index, const bus_owner_t *owners, int count,
                                         const ide_conflict_t *conflicts, int conflictCount);
void                        refreshBusNames(QAbstractItemModel *model);
void                        widenPopup(QComboBox *cbox);
inline SettingsBusTracking *busTrackClass = nullptr;

/**
 * @brief The controllers that own the hard disk buses, to group drives by.
 *
 * Reflects the settings dialog as it is now. There is one group per owning
 * device, for the machine's own controller, and for each bridge on an
 * enabled parallel port, plus one for the channels nothing owns.
 */
class ControllerGroups {
public:
    ControllerGroups();

    /**
     * @brief Finds the group of a drive, adding the group if it is new.
     *
     * @param bus     Hard disk bus, HDD_BUS_*.
     * @param channel Channel on that bus, or CHANNEL_NONE. On bus LPT, the
     *                port in bits 0-1 and the bridge above them.
     * @return Index of the group.
     */
    int     groupOf(int bus, int channel);
    QString title(int group) const;
    bool    unowned(int group) const { return groups[group].type == GroupNone; }
    /**
     * @brief Sort key of a group.
     *
     * Groups sort by bus, in the order of the bus list, then by their first
     * board or bus. The group of drives without a controller sorts last.
     */
    int     order(int group) const;
    /** @brief Sort key of a drive within its group. */
    static int channelOrder(int bus, int channel);

private:
    enum { GroupOwner, GroupNone, GroupBridge };
    struct Group {
        int             type     = GroupOwner;
        const device_t *device   = nullptr;
        int             instance = 0;
        int             onboard  = 0;
        int             bridge   = 0;
        QList<int>      units;
    };
    struct Instance {
        const device_t *device;
        int             instance;
    };

    void            addOwner(const bus_owner_t &owner, int unit);
    void            addInstance(const device_t *device, int instance);
    QString         deviceName(const Group &group) const;

    QList<Group>    groups;
    QList<Instance> instances;
};
};
