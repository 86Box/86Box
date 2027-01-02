#pragma once

#include <cstdint>
#include <QList>
#include "qt_settings_bus_tracking.hpp"

extern "C" {
#include <86box/device.h>
}

class QString;
class QIcon;
class QAbstractItemModel;
class QComboBox;
class QWidget;
struct hdd_image_info_t;
class SettingsBusTracking;
class SettingsCompleter;
struct ide_conflict_t;

namespace Harddrives {
void                        populateImageFormats(QComboBox *combo);
QString                     imageSuffix(int format);
void                        sasiGeometry(uint32_t sizeMiB, uint32_t &cylinders, uint32_t &heads, uint32_t &sectors);
constexpr int IdeMaxCylinders = 266305;
constexpr int IdeMaxHeads = 255;
constexpr int IdeMaxSectors = 255;
QString                     imageFilter();
QString                     capacityText(uint32_t cylinders, uint32_t heads, uint32_t sectors, uint32_t sectorBytes);
bool                        prepareSasiImage(QWidget *parent, QString &path, hdd_image_info_t &info);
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
/**
 * @brief The bus for a PC-98 image with 256-byte sectors.
 *
 * @param bus The bus selected now. It is kept if it is SCSI and the machine
 *            has a NEC SCSI card, or if the machine has neither that nor a
 *            SASI controller; some onboard IDE takes these images too.
 */
int                         pc98Bus256(int bus);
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
 * @brief The icon of a group of drives.
 *
 * @param bus     Bus of the group's drives.
 * @param unowned Whether the group holds the drives without a controller.
 */
QIcon                       controllerIcon(int bus, bool unowned);

/**
 * @brief The controllers that own the drive buses, to group drives by.
 *
 * Reflects the settings dialog as it is now. There is one group per owning
 * device, for the machine's own controller, for the floppy disk controller,
 * for each bridge or tape drive on an enabled parallel port and for each
 * proprietary CD-ROM interface, plus one for the channels nothing owns.
 */
class ControllerGroups {
public:
    ControllerGroups();

    /**
     * @brief Finds the group of a drive, adding the group if it is new.
     *
     * @param bus     Bus: HDD_BUS_*, CDROM_BUS_* or TAPE_BUS_*.
     * @param channel Channel on that bus, or CHANNEL_NONE. On bus LPT, the
     *                port in bits 0-1 and the bridge above them; on bus FDC,
     *                the drive line.
     * @param device  The kind of drive, DEV_*: a tape drive on bus LPT
     *                needs no bridge.
     * @return Index of the group.
     */
    int     groupOf(int bus, int channel, int device = 0, int slot = -1);
    QString title(int group) const;
    bool    unowned(int group) const { return groups[group].type == GroupNone; }
    /** @brief The card or onboard device that owns a group, or nullptr. */
    const device_t *owner(int group) const { return groups[group].device; }
    int ownerInstance(int group) const { return groups[group].instance; }
    bool onboard(int group) const { return groups[group].onboard; }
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
    enum { GroupOwner, GroupNone, GroupBridge, GroupFdc, GroupPort, GroupInterface };
    struct Group {
        int             type     = GroupOwner;
        const device_t *device   = nullptr;
        int             instance = 0;
        int             onboard  = 0;
        int             bridge   = 0;
        int             bus      = 0;
        QList<int>      units;
    };
    struct Instance {
        const device_t *device;
        int             instance;
    };

    void            addOwner(const bus_owner_t &owner, int unit);
    void            addInstance(const device_t *device, int instance);
    int             addGroup(int type, int unit, int bus = 0);
    int             noneGroup();
    QString         deviceName(const Group &group) const;

    QList<Group>    groups;
    QList<Instance> instances;
};
};
