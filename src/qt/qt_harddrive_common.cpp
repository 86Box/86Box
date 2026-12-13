/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common storage devices module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Marcos Alves
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2026 Marcos Alves
 */
#include <algorithm>
#include <cstdint>

#include "qt_settings_completer.hpp"
#include "qt_models_common.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_util.hpp"
#include <QCoreApplication>
#include <QStringBuilder>

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/hdd.h>
#include <86box/device.h>
#include <86box/scsi.h>
#include <86box/pcmcia.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/lpt.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/sound.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/thread.h>
#include <86box/network.h>
}

#include "qt_settings.hpp"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QComboBox>
#include <QScrollBar>
#include <QTimer>
#include <QStandardItemModel>

QString
Harddrives::capacityText(uint32_t cylinders, uint32_t heads, uint32_t sectors, uint32_t sectorBytes)
{
    const uint64_t bytes = uint64_t(cylinders) * heads * sectors * sectorBytes;
    // Settings rounds up for SASI images with 256-byte sectors.
    const uint64_t shownMiB = (bytes + (sectorBytes == 256 ? 0xfffffu : 0)) >> 20;
    return QString::number(shownMiB) + " " + QCoreApplication::translate("SettingsHarddisks", "MiB");
}

namespace {
constexpr struct {
    int id;
    const char *name;
    const char *suffix;
} diskFormats[] = {
    { IMG_FMT_RAW, QT_TRANSLATE_NOOP("HarddiskDialog", "Raw image (.img)"), "img" },
    { IMG_FMT_HDI, QT_TRANSLATE_NOOP("HarddiskDialog", "HDI image (.hdi)"), "hdi" },
    { IMG_FMT_HDX, QT_TRANSLATE_NOOP("HarddiskDialog", "HDX image (.hdx)"), "hdx" },
    { IMG_FMT_VHD_FIXED, QT_TRANSLATE_NOOP("HarddiskDialog", "Fixed-size VHD (.vhd)"), "vhd" },
    { IMG_FMT_VHD_DYNAMIC, QT_TRANSLATE_NOOP("HarddiskDialog", "Dynamic-size VHD (.vhd)"), "vhd" },
    { IMG_FMT_VHD_DIFF, QT_TRANSLATE_NOOP("HarddiskDialog", "Differencing VHD (.vhd)"), "vhd" },
    { IMG_FMT_QCOW2, QT_TRANSLATE_NOOP("HarddiskDialog", "QCOW2 image (.qcow2)"), "qcow2" },
    { IMG_FMT_QCOW2_DIFF, QT_TRANSLATE_NOOP("HarddiskDialog", "Differencing QCOW2 image (.qcow2)"), "qcow2" },
    { IMG_FMT_NHD, QT_TRANSLATE_NOOP("HarddiskDialog", "NHD image (.nhd)"), "nhd" },
};
}

void
Harddrives::populateImageFormats(QComboBox *combo)
{
    Models::Batch rows(combo->model());
    for (const auto &format : diskFormats)
        rows.add(QCoreApplication::translate("HarddiskDialog", format.name), format.id);
    rows.commit();
}

QString
Harddrives::imageSuffix(int id)
{
    for (const auto &format : diskFormats)
        if (id == format.id)
            return QString::fromLatin1(format.suffix);
    return {};
}

void
Harddrives::sasiGeometry(uint32_t sizeMiB, uint32_t &cylinders, uint32_t &heads, uint32_t &sectors)
{
    // PC-9801-27 BIOS drive types, in 256-byte sectors.
    cylinders = sizeMiB <= 5 ? 153 : sizeMiB <= 20 ? 310 : 615;
    heads = sizeMiB <= 10 ? 4 : sizeMiB <= 15 ? 6 : sizeMiB <= 20 ? 8 : sizeMiB <= 30 ? 6 : 8;
    sectors = 33;
}

QString
Harddrives::imageFilter()
{
    return QCoreApplication::translate("HarddiskDialog", "Hard disk images")
        % util::DlgFilter({ "hd?", "nhd", "im?", "vhd", "qcow2", "qcow", "raw" })
        % QCoreApplication::translate("HarddiskDialog", "All files") % util::DlgFilter({ "*" }, true);
}

void
Harddrives::populateBuses(QAbstractItemModel *model)
{
    model->removeRows(0, model->rowCount());

    Models::Batch rows(model);
    rows.add("ST-506/ST-412 (MFM/RLL)", HDD_BUS_MFM);
    rows.add("SASI", HDD_BUS_SASI);
    rows.add("XTA", HDD_BUS_XTA);
    rows.add("ESDI", HDD_BUS_ESDI);
    rows.add("IDE", HDD_BUS_IDE);
    rows.add("ATAPI", HDD_BUS_ATAPI);
    rows.add("SCSI", HDD_BUS_SCSI);
    rows.add("LPT", HDD_BUS_LPT);
}

void
Harddrives::populateCDROMBuses(QAbstractItemModel *model)
{
    model->removeRows(0, model->rowCount());

    Models::Batch rows(model);
    rows.add(QObject::tr("Disabled"), CDROM_BUS_DISABLED);
    rows.add("ATAPI", CDROM_BUS_ATAPI);
    rows.add("LPT", CDROM_BUS_LPT);
    rows.add("SCSI", CDROM_BUS_SCSI);
    rows.add("Hitachi", CDROM_BUS_HITACHI);
    rows.add("Mitsumi", CDROM_BUS_MITSUMI);
    rows.add("Panasonic/MKE", CDROM_BUS_MKE);
    rows.add("Philips CM-100/CM-153", CDROM_BUS_CM100);
    rows.add("Philips/LMS", CDROM_BUS_PHILIPS);
    rows.add("Sony", CDROM_BUS_SONY);
}

void
Harddrives::populateRemovableBuses(QAbstractItemModel *model)
{
    model->removeRows(0, model->rowCount());

    Models::Batch rows(model);
    rows.add(QObject::tr("Disabled"), HDD_BUS_DISABLED);
    rows.add("ATAPI", HDD_BUS_ATAPI);
    rows.add("SCSI", HDD_BUS_SCSI);
    rows.add("LPT", HDD_BUS_LPT);
}

const char *
Harddrives::scsiBusOwnerInternalName(int channel)
{
    if (channel < 0)
        return nullptr;

    bus_owner_t owners[SCSI_BUS_MAX];
    const int   owned   = scsiPlan(owners);
    const int   scsiBus = (channel >> 4) & 0x0f;

    if ((scsiBus < owned) && (owners[scsiBus].device != nullptr))
        return owners[scsiBus].device->internal_name;

    return nullptr;
}

void
Harddrives::populateSpeeds(QAbstractItemModel *model, SettingsCompleter *sc, int bus, int channel)
{
    int         num_preset;
    const char *ctrl = ((bus == HDD_BUS_SCSI) && (channel >= 0)) ? scsiBusOwnerInternalName(channel) : nullptr;
    QList<int>  presets;

    sc->removeRows();

    switch (bus) {
        case HDD_BUS_MFM:
        case HDD_BUS_SASI:
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:
        case HDD_BUS_SCSI:
        case HDD_BUS_LPT:
            num_preset = hdd_preset_get_num();
            break;

        default:
            num_preset = 1;
    }

    for (int i = 0; i < num_preset; i++) {
        if ((bus != HDD_BUS_SCSI) || hdd_preset_allowed_for_scsi_controller(i, ctrl))
            presets.append(i);
    }

    model->removeRows(0, model->rowCount());
    model->insertRows(0, presets.size());

    for (int r = 0; r < presets.size(); r++) {
        const int presetIdx = presets[r];
        model->setData(model->index(r, 0), QObject::tr(hdd_preset_getname(presetIdx)));
        model->setData(model->index(r, 0), presetIdx, Qt::UserRole);

        sc->addDevice(nullptr, QObject::tr(hdd_preset_getname(presetIdx)));
    }
}

QString
Harddrives::lptBridgeName(int bridge)
{
    return QString(hdd_lpt_bridge_get_name(bridge));
}

bool
Harddrives::lptPortEnabled(int port)
{
    return (port >= 0) && (port < PARALLEL_MAX) && lpt_ports[port].enabled;
}

void
Harddrives::populateBusChannels(QAbstractItemModel *model, int bus, SettingsBusTracking *sbt, int lptBridges)
{
    model->removeRows(0, model->rowCount());

    int        busRows         = 0;
    int        shifter         = 1;
    int        orer            = 1;
    int        subChannelWidth = 1;
    QList<int> busesToCheck;
    QList<int> channelsInUse;
    bus_owner_t    owners[(IDE_BUS_MAX > SCSI_BUS_MAX) ? IDE_BUS_MAX : SCSI_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflictCount = 0;
    int            owned         = 0;
    const bool  is_ide  = (bus == HDD_BUS_IDE) || (bus == HDD_BUS_ATAPI);
    const bool  is_scsi = (bus == HDD_BUS_SCSI);
    const bool  is_hdc  = (bus == HDD_BUS_MFM) || (bus == HDD_BUS_XTA) || (bus == HDD_BUS_ESDI);
    switch (bus) {
        case HDD_BUS_MFM:
            owned   = hdcPlan(owners, bus);
            busRows = 2;
            busesToCheck.append(HDD_BUS_MFM);
            break;
        case HDD_BUS_SASI:
            owned   = hdcPlan(owners, bus);
            busRows = 2;
            busesToCheck.append(HDD_BUS_SASI);
            break;
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
            /* The one controller of the bus, to name on its channels. */
            owned   = hdcPlan(owners, bus);
            busRows = 2;
            busesToCheck.append(bus);
            break;
        case HDD_BUS_IDE:
            owned   = idePlan(owners, conflicts, &conflictCount);
            busRows = owned * 2;
            busesToCheck.append(HDD_BUS_ATAPI);
            busesToCheck.append(HDD_BUS_IDE);
            break;
        case HDD_BUS_ATAPI:
            owned   = idePlan(owners, conflicts, &conflictCount);
            busRows = owned * 2;
            busesToCheck.append(HDD_BUS_IDE);
            busesToCheck.append(HDD_BUS_ATAPI);
            break;
        case HDD_BUS_SCSI:
            shifter         = 4;
            orer            = 15;
            /* The buses something has, at least the first. */
            owned           = scsiPlan(owners);
            busRows         = ((owned > 0) ? owned : 1) * SCSI_ID_MAX;
            subChannelWidth = 2;
            busesToCheck.append(HDD_BUS_SCSI);
            break;
        case CDROM_BUS_HITACHI:
            shifter = 2;
            orer    = 3;
            busRows = 4;
            busesToCheck.append(CDROM_BUS_HITACHI);
            break;
        case CDROM_BUS_MKE:
            shifter = 2;
            orer    = 3;
            busRows = 4;
            busesToCheck.append(CDROM_BUS_MKE);
            break;
        case TAPE_BUS_FDC:
            shifter = 2;
            orer    = 3;
            busRows = 8;
            busesToCheck.append(TAPE_BUS_FDC);
            break;
        case TAPE_BUS_LPT:
            shifter = 0;
            orer    = 0;
            busRows = 4;
            busesToCheck.append(TAPE_BUS_LPT);
            break;
        default:
            break;
    }
    if (sbt != nullptr && !busesToCheck.empty()) {
        for (auto const &checkBus : busesToCheck) {
            channelsInUse.append(sbt->busChannelsInUse(checkBus));
        }
    }

    /* A drive left on a board with no controller any more still has its
       channel listed, so that it shows where it is. */
    if (is_ide) {
        for (const int channel : channelsInUse) {
            if ((channel < IDE_DRIVES_MAX) && (channel >= busRows))
                busRows = (channel | 1) + 1;
        }
    } else if (is_scsi) {
        for (const int channel : channelsInUse) {
            if ((channel < (SCSI_BUS_MAX * SCSI_ID_MAX)) && (channel >= busRows))
                busRows = (channel | 15) + 1;
        }
    }

    if ((bus == TAPE_BUS_LPT) && lptBridges) {
        /* Each port once per bridge; the port is in use either way. */
        model->insertRows(0, PARALLEL_MAX * HDD_LPT_BRIDGES);
        for (int i = 0; i < (PARALLEL_MAX * HDD_LPT_BRIDGES); ++i) {
            const int port   = i / HDD_LPT_BRIDGES;
            const int bridge = i % HDD_LPT_BRIDGES;
            auto      idx    = model->index(i, 0);

            model->setData(idx, QString("LPT%1 %2").arg(port + 1).arg(lptBridgeName(bridge)));
            model->setData(idx, port | (bridge << 2), Qt::UserRole);
            auto *channelItem = qobject_cast<QStandardItemModel *>(model)->item(i);
            if (channelItem)
                channelItem->setEnabled(!channelsInUse.contains(port) && lpt_ports[port].enabled &&
                                        ((lptBridges != LptBridgesCdrom) || cdrom_lpt_bridge_valid(bridge)));
        }
        return;
    }

    model->insertRows(0, busRows);
    for (int i = 0; i < busRows; ++i) {
        auto idx = model->index(i, 0);
        if (bus == TAPE_BUS_LPT)
            model->setData(idx, QString("LPT%1").arg(i + 1));
        else if (bus == HDD_BUS_SASI)
            model->setData(idx, QString("Unit %1").arg(i));
        else if (is_ide)
            model->setData(idx, QString("%1:%2 %3").arg(i >> 1).arg(i & 1).arg(ownerName(i >> 1, owners, owned, conflicts, conflictCount)));
        else if (is_scsi)
            model->setData(idx, QString("%1:%2 %3").arg(i >> 4).arg(i & 15, 2, 10, QChar('0')).arg(ownerName(i >> 4, owners, owned)));
        else if (is_hdc)
            model->setData(idx, QString("%1:%2 %3").arg(i >> 1).arg(i & 1).arg(ownerName(i >> 1, owners, owned)));
        else
            model->setData(idx, QString("%1:%2").arg(i >> shifter).arg(i & orer, subChannelWidth, 10, QChar('0')));
        model->setData(idx, ((i >> shifter) << shifter) | (i & orer), Qt::UserRole);
        const auto *channelModel = qobject_cast<QStandardItemModel *>(model);
        auto       *channelItem  = channelModel->item(i);
        if (channelItem) {
            bool enabled = !channelsInUse.contains(i);
            if ((bus == TAPE_BUS_LPT) && (i < PARALLEL_MAX) && !lpt_ports[i].enabled)
                enabled = false;
            if (is_ide && !owners[i >> 1].onboard && (owners[i >> 1].device == nullptr))
                enabled = false;
            if (is_scsi && (((i >> 4) >= owned) || (!owners[i >> 4].onboard && (owners[i >> 4].device == nullptr))))
                enabled = false;
            channelItem->setEnabled(enabled);
        }
    }

    /* Then, not to be picked, each controller left without its channels. */
    if (is_ide) {
        auto *standard = qobject_cast<QStandardItemModel *>(model);

        for (int i = 0; (standard != nullptr) && (i < conflictCount); i++) {
            auto *item = new QStandardItem(conflictText(i, owners, owned, conflicts, conflictCount));

            item->setData(CHANNEL_NONE, Qt::UserRole);
            item->setEnabled(false);
            standard->appendRow(item);
        }
    }
}

QString
Harddrives::BusChannelName(uint8_t bus, uint8_t channel)
{
    QString busName;
    switch (bus) {
        case HDD_BUS_DISABLED:
            busName = QString(QObject::tr("Disabled"));
            break;
        case HDD_BUS_MFM: {
            bus_owner_t owner;
            const int   owned = hdcPlan(&owner, bus);

            busName = QString("MFM/RLL %1:%2 %3").arg(channel >> 1).arg(channel & 1)
                          .arg(ownerName(channel >> 1, &owner, owned));
            break;
        }
        case HDD_BUS_SASI: {
            bus_owner_t owner;
            const int   owned = hdcPlan(&owner, bus);

            busName = QString("SASI %1:%2 %3").arg(channel >> 1).arg(channel & 1)
                          .arg(ownerName(channel >> 1, &owner, owned));
            break;
        }
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI: {
            bus_owner_t owner;
            const int   owned = hdcPlan(&owner, bus);

            busName = QString("%1 %2:%3 %4").arg((bus == HDD_BUS_XTA) ? "XTA" : "ESDI")
                          .arg(channel >> 1).arg(channel & 1)
                          .arg(ownerName(channel >> 1, &owner, owned));
            break;
        }
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI: {
            bus_owner_t owners[IDE_BUS_MAX];
            const int   owned = idePlan(owners);

            busName = QString("%1 %2:%3 %4").arg((bus == HDD_BUS_IDE) ? "IDE" : "ATAPI")
                          .arg(channel >> 1).arg(channel & 1)
                          .arg(ownerName(channel >> 1, owners, owned));
            break;
        }
        case HDD_BUS_SCSI: {
            bus_owner_t owners[SCSI_BUS_MAX];
            const int   owned = scsiPlan(owners);

            busName = QString("SCSI %1:%2 %3").arg(channel >> 4).arg(channel & 15, 2, 10, QChar('0'))
                          .arg(ownerName(channel >> 4, owners, owned));
            break;
        }
        case CDROM_BUS_PHILIPS:
            busName = QString("Philips/LMS");
            break;
        case CDROM_BUS_SONY:
            busName = "Sony";
            break;
        case CDROM_BUS_CM100:
            busName = QString("Philips CM-100/CM-153");
            break;
        case CDROM_BUS_MITSUMI:
            busName = QString("Mitsumi");
            break;
        case CDROM_BUS_HITACHI:
            busName = QString("Hitachi (%1:%2)").arg(channel >> 2).arg(channel & 3);
            break;
        case CDROM_BUS_MKE:
            busName = QString("Panasonic/MKE (%1:%2)").arg(channel >> 2).arg(channel & 3);
            break;
        case TAPE_BUS_FDC:
            busName = QString("FDC (%1:%2)").arg(channel >> 2).arg(channel & 3);
            break;
        case TAPE_BUS_LPT:
            busName = QString("LPT%1").arg(channel + 1);
            break;
    }

    return busName;
}

/* The owner of each IDE board for what the settings hold now: the machine,
   disk controllers and sound cards selected, or those saved for a page not
   opened yet. Returns the number of boards to show. */
int
Harddrives::idePlan(bus_owner_t *owners, ide_conflict_t *conflicts, int *conflictCount)
{
    int mach = machine;
    int hdc[HDC_MAX];
    int snd[SOUND_CARD_MAX];

    for (int i = 0; i < HDC_MAX; i++)
        hdc[i] = hdc_current[i];
    for (int i = 0; i < SOUND_CARD_MAX; i++)
        snd[i] = sound_card_current[i];

    if (Settings::settings != nullptr) {
        mach = Settings::settings->currentMachine();
        for (int i = 0; i < HDC_MAX; i++)
            hdc[i] = Settings::settings->currentHdc(i);
        for (int i = 0; i < SOUND_CARD_MAX; i++)
            snd[i] = Settings::settings->currentSoundCard(i);
    }

    return ide_plan(owners, mach, hdc, snd, conflicts, conflictCount);
}

/* The controller of an MFM/RLL, XTA or ESDI bus for what the settings hold
   now, as for IDE. Returns 1 with one, else 0. */
int
Harddrives::hdcPlan(bus_owner_t *owner, int bus)
{
    int mach = machine;
    int hdc[HDC_MAX];

    for (int i = 0; i < HDC_MAX; i++)
        hdc[i] = hdc_current[i];

    if (Settings::settings != nullptr) {
        mach = Settings::settings->currentMachine();
        for (int i = 0; i < HDC_MAX; i++)
            hdc[i] = Settings::settings->currentHdc(i);
    }

    return hdc_plan(owner, bus, mach, hdc);
}

/* The owner of each SCSI bus for what the settings hold now, as for IDE.
   Returns the number of buses taken. */
int
Harddrives::scsiPlan(bus_owner_t *owners)
{
    int mach = machine;
    int snd[SOUND_CARD_MAX];
    int scsi[SCSI_CARD_MAX];
    int net[NET_CARD_MAX];
    int msd = usb_msd_type;
    int pccard[PCMCIA_SOCKETS];

    for (int i = 0; i < SOUND_CARD_MAX; i++)
        snd[i] = sound_card_current[i];
    for (int i = 0; i < SCSI_CARD_MAX; i++)
        scsi[i] = scsi_card_current[i];
    for (int i = 0; i < NET_CARD_MAX; i++)
        net[i] = net_cards_conf[i].device_num;
    for (int s = 0; s < PCMCIA_SOCKETS; s++)
        pccard[s] = pcmcia_enabled ? pcmcia_card_type[s] : 0;

    if (Settings::settings != nullptr) {
        mach = Settings::settings->currentMachine();
        for (int i = 0; i < SOUND_CARD_MAX; i++)
            snd[i] = Settings::settings->currentSoundCard(i);
        for (int i = 0; i < SCSI_CARD_MAX; i++)
            scsi[i] = Settings::settings->currentScsiCard(i);
        for (int i = 0; i < NET_CARD_MAX; i++)
            net[i] = Settings::settings->currentNetCard(i);
        msd = Settings::settings->currentUsbMsd();
        for (int s = 0; s < PCMCIA_SOCKETS; s++)
            pccard[s] = Settings::settings->currentPcmciaCard(s);
    }

    return scsi_plan(owners, mach, snd, net, scsi, msd, pccard);
}

/* A device's label: its short name, with "(Onboard)" for a chip on the
   machine's board; where there are two or more of a card, among the
   owners and those left without boards, each is numbered by its slot
   order, #1 first. */
static QString
deviceLabel(const device_t *dev, int instance, int onboard, const bus_owner_t *owners, int count,
            const ide_conflict_t *conflicts, int conflictCount)
{
    const QString name = QString::fromUtf8((dev->short_name != nullptr) ? dev->short_name : dev->name);

    if (onboard)
        return QObject::tr("%1 (Onboard)").arg(name);

    QList<int> instances;
    for (int i = 0; i < count; i++) {
        if ((owners[i].device == dev) && !instances.contains(owners[i].instance))
            instances.append(owners[i].instance);
    }
    for (int i = 0; i < conflictCount; i++) {
        if ((conflicts[i].device == dev) && !instances.contains(conflicts[i].instance))
            instances.append(conflicts[i].instance);
    }
    if (instances.size() > 1) {
        std::sort(instances.begin(), instances.end());
        return QString("%1 #%2").arg(name).arg(instances.indexOf(instance) + 1);
    }

    return name;
}

/* The label for an IDE board or SCSI bus, of the count given: the owner's
   label, or "Onboard" for the chipset's own IDE. */
QString
Harddrives::ownerName(int bus, const bus_owner_t *owners, int count, const ide_conflict_t *conflicts, int conflictCount)
{
    if ((bus < 0) || (bus >= count))
        return QObject::tr("(none)");

    const bus_owner_t &owner = owners[bus];

    if (owner.device == nullptr)
        return owner.onboard ? QObject::tr("Onboard") : QObject::tr("(none)");

    return deviceLabel(owner.device, owner.instance, owner.onboard, owners, count, conflicts, conflictCount);
}

/* What a controller left without its IDE channels says: the boards
   another device has, or that no pair was free. */
QString
Harddrives::conflictText(int index, const bus_owner_t *owners, int count, const ide_conflict_t *conflicts, int conflictCount)
{
    const ide_conflict_t &c     = conflicts[index];
    const QString         label = deviceLabel(c.device, c.instance, c.onboard, owners, count, conflicts, conflictCount);

    if (c.lost == 0)
        return QObject::tr("%1: no free channels").arg(label);

    QStringList boards;
    for (int board = 0; board < IDE_BUS_MAX; board++) {
        if (c.lost & (1 << board))
            boards.append(QString::number(board));
    }

    return QObject::tr("%1: channels %2 in use").arg(label, boards.join(", "));
}

/* Name each drive's bus and channel again, from the bus and channel kept
   with it in column 0: who has an IDE channel may have changed. */
void
Harddrives::refreshBusNames(QAbstractItemModel *model)
{
    for (int row = 0; row < model->rowCount(); row++) {
        const auto idx = model->index(row, 0);

        model->setData(idx, BusChannelName(idx.data(Qt::UserRole).toUInt(), idx.data(Qt::UserRole + 1).toUInt()));
    }
}

/* A channel box keeps its width on the page, and its list opens as wide as
   its longest entry: the owners' names are not cut short. */
void
Harddrives::widenPopup(QComboBox *cbox)
{
    auto *view  = cbox->view();
    auto *timer = new QTimer(cbox);

    view->setTextElideMode(Qt::ElideNone);
    timer->setSingleShot(true);
    timer->setInterval(0);
    QObject::connect(timer, &QTimer::timeout, cbox, [cbox]() {
        /* The popup view may have been replaced since the update was queued. */
        auto *view = cbox->view();
        view->setTextElideMode(Qt::ElideNone);
        view->setMinimumWidth(view->sizeHintForColumn(0) + view->verticalScrollBar()->sizeHint().width() + (2 * view->frameWidth()));
    });

    /* Once the list has changed, however many rows went in. */
    const auto *model = cbox->model();
    QObject::connect(model, &QAbstractItemModel::rowsInserted, timer, qOverload<>(&QTimer::start));
    QObject::connect(model, &QAbstractItemModel::dataChanged, timer, qOverload<>(&QTimer::start));
    QObject::connect(model, &QAbstractItemModel::modelReset, timer, qOverload<>(&QTimer::start));
}
