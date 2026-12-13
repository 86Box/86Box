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
#include <86box/fdc_ext.h>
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
#include <QCheckBox>
#include <QScrollBar>
#include <QTimer>
#include <QStandardItemModel>
#include <QCompleter>
#include <QDialog>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QSignalBlocker>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QEvent>

#include "qt_drive_list.hpp"
#include "qt_iconindicators.hpp"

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
    if (port < 0 || port >= PARALLEL_MAX)
        return false;
    if (Settings::settings) {
        if (auto *box = Settings::settings->findChild<QCheckBox *>(QString("checkBoxParallel%1").arg(port + 1)))
            return box->isChecked();
    }
    return lpt_ports[port].enabled;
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
                channelItem->setEnabled(!channelsInUse.contains(port) && lptPortEnabled(port) &&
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
            if ((bus == TAPE_BUS_LPT) && (i < PARALLEL_MAX) && !lptPortEnabled(i))
                enabled = false;
            if (is_ide && ((i >> 1) >= owned || (!owners[i >> 1].onboard && !owners[i >> 1].device)))
                enabled = false;
            if ((is_hdc || bus == HDD_BUS_SASI) && !owned)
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

static QString
driveBusName(int bus)
{
    switch (bus) {
        case HDD_BUS_MFM:        return "MFM/RLL";
        case HDD_BUS_SASI:       return "SASI";
        case HDD_BUS_XTA:        return "XTA";
        case HDD_BUS_ESDI:       return "ESDI";
        case HDD_BUS_IDE:        return "IDE";
        case HDD_BUS_ATAPI:      return "ATAPI";
        case HDD_BUS_SCSI:       return "SCSI";
        case CDROM_BUS_PHILIPS:  return "Philips/LMS";
        case CDROM_BUS_SONY:     return "Sony";
        case CDROM_BUS_CM100:    return "Philips CM-100/CM-153";
        case CDROM_BUS_MITSUMI:  return "Mitsumi";
        case CDROM_BUS_HITACHI:  return "Hitachi";
        case CDROM_BUS_MKE:      return "Panasonic/MKE";
        case TAPE_BUS_FDC:       return "FDC";
        case TAPE_BUS_LPT:       return "LPT";
        case HDD_BUS_DISABLED:   return QObject::tr("Disabled");
        default:                 return {};
    }
}

static QString
driveAddress(int bus, int channel)
{
    const auto name = driveBusName(bus);
    if (channel == CHANNEL_NONE && bus != HDD_BUS_DISABLED)
        return QObject::tr("Unassigned");
    switch (bus) {
        case HDD_BUS_MFM:
        case HDD_BUS_SASI:
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:      return QString("%1 %2:%3").arg(name).arg(channel >> 1).arg(channel & 1);
        case HDD_BUS_SCSI:       return QString("SCSI %1:%2").arg(channel >> 4).arg(channel & 15, 2, 10, QChar('0'));
        case CDROM_BUS_HITACHI:
        case CDROM_BUS_MKE:
        case TAPE_BUS_FDC:       return QString("%1 (%2:%3)").arg(name).arg(channel >> 2).arg(channel & 3);
        case TAPE_BUS_LPT:       return QString("LPT%1").arg((channel & 3) + 1);
        default:
            return name;
    }
}

QString
Harddrives::BusChannelName(uint8_t bus, uint8_t channel)
{
    const auto address = driveAddress(bus, channel);
    if (channel == CHANNEL_NONE)
        return address;
    bus_owner_t owners[(IDE_BUS_MAX > SCSI_BUS_MAX) ? IDE_BUS_MAX : SCSI_BUS_MAX] = {};
    int count;
    switch (bus) {
        case HDD_BUS_MFM:
        case HDD_BUS_SASI:
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
            count = hdcPlan(owners, bus);
            break;
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:
            count = idePlan(owners);
            break;
        case HDD_BUS_SCSI:
            count = scsiPlan(owners);
            break;
        default:
            return address;
    }
    return address + " " + ownerName(channel >> (bus == HDD_BUS_SCSI ? 4 : 1), owners, count);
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

namespace {
using namespace Harddrives;

struct DriveGroup {
    int bus;
    int unit;
    QString title;
    QString icon;
    QList<QModelIndex> rows;
};

class DriveGroups {
public:
    void add(const QModelIndex &index, int device)
    {
        const int bus = device == DEV_FDD ? TAPE_BUS_FDC : index.data(Qt::UserRole).toInt();
        const int channel = device == DEV_FDD ? index.row() : index.data(Qt::UserRole + 1).toInt();
        if (channel == CHANNEL_NONE) {
            missing.rows.append(index);
            return;
        }

        switch (bus) {
            case HDD_BUS_IDE:
            case HDD_BUS_ATAPI:
                if (ideCount < 0)
                    ideCount = idePlan(ide, conflicts, &conflictCount);
                addOwner(index, HDD_BUS_IDE, channel >> 1, ide, ideCount);
                break;
            case HDD_BUS_SCSI:
                if (scsiCount < 0)
                    scsiCount = scsiPlan(scsi);
                addOwner(index, bus, channel >> 4, scsi, scsiCount);
                break;
            case HDD_BUS_MFM:
            case HDD_BUS_SASI:
            case HDD_BUS_XTA:
            case HDD_BUS_ESDI: {
                bus_owner_t owner = {};
                const int count = hdcPlan(&owner, bus);
                addOwner(index, bus, channel >> 1, &owner, count);
                break;
            }
            case TAPE_BUS_LPT: {
                const bool bridge = device == DEV_HDD || device == DEV_CDROM || device == DEV_RDISK;
                const int port = channel & 3;
                if (!lptPortEnabled(port) || (bridge && (channel >> 2) >= HDD_LPT_BRIDGES)) {
                    missing.rows.append(index);
                    break;
                }
                const auto name = bridge ? lptBridgeName(channel >> 2) : QObject::tr("Parallel port");
                append(index, bus, port, name, "parallel_ports");
                break;
            }
            case TAPE_BUS_FDC: {
                auto *settings = Settings::settings;
                auto *box = settings ? settings->findChild<QComboBox *>("comboBoxFD") : nullptr;
                const int mach = settings ? settings->currentMachine() : machine;
                const int card = IS_ARCH(mach, MACHINE_PC98) ? FDC_INTERNAL
                                  : (box && box->currentIndex() >= 0 ? box->currentData().toInt() : fdc_current[0]);
                if (card == FDC_NONE) {
                    missing.rows.append(index);
                    break;
                }
                const auto *dev = card > FDC_INTERNAL ? fdc_card_getdevice(card) : nullptr;
                const QString name = dev ? QString::fromUtf8(dev->short_name ? dev->short_name : dev->name)
                                         : QObject::tr("Floppy disk controller");
                append(index, bus, channel >> 2, QString("%1 (FDC %2)").arg(name).arg(channel >> 2), "floppy_tab");
                break;
            }
            default:
                // Proprietary CD interfaces have no IDE or SCSI bus owner.
                append(index, bus, 0, driveBusName(bus), "cdrom");
                break;
        }
    }

    bool grouped() const { return groups.size() > 1 || !missing.rows.isEmpty(); }
    QList<DriveGroup> groups;
    DriveGroup missing { -1, -1, QObject::tr("No controller"), ":/misc/qt/icons/warning.ico", {} };

private:
    bus_owner_t ide[IDE_BUS_MAX] = {};
    bus_owner_t scsi[SCSI_BUS_MAX] = {};
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX] = {};
    int ideCount = -1;
    int scsiCount = -1;
    int conflictCount = 0;

    void addOwner(const QModelIndex &index, int bus, int unit, const bus_owner_t *owners, int count)
    {
        if (unit >= count || (!owners[unit].device && !owners[unit].onboard)) {
            missing.rows.append(index);
            return;
        }
        // A single card may own several channels. Match by instance, even
        // when two installed adapters have identical display names.
        const auto &owner = owners[unit];
        for (int i = 0; i < unit; ++i) {
            if (owner.device == owners[i].device && owner.instance == owners[i].instance &&
                owner.onboard == owners[i].onboard) {
                unit = i;
                break;
            }
        }
        QString label = ownerName(unit, owners, count, conflicts, bus == HDD_BUS_IDE ? conflictCount : 0);
        if (!owner.device)
            label += " " + driveBusName(bus);
        append(index, bus, unit, label, bus == HDD_BUS_SCSI ? "scsi_controllers" : "storage_controllers");
    }

    void append(const QModelIndex &index, int bus, int unit, const QString &title, const QString &icon)
    {
        for (auto &group : groups) {
            if (group.bus == bus && group.unit == unit) {
                group.rows.append(index);
                return;
            }
        }
        groups.append(DriveGroup { bus, unit, title, ":/settings/qt/icons/" + icon + ".ico", { index } });
    }
};

// The settings pages, channel tracker and manager links use flat drive IDs.
// Only create a tree for a mixed list. Persistent indexes keep the same drive
// selected across controller changes without reordering the emulator arrays.
class ControllerView final : public QObject {
public:
    ControllerView(QTreeView *source, QPushButton *properties, int device)
        : QObject(source), source(source), properties(properties), device(device)
    {
        refresh.setSingleShot(true);
        connect(&refresh, &QTimer::timeout, this, &ControllerView::rebuild);
        auto schedule = [this] { refresh.start(0); };
        auto *model = source->model();
        connect(model, &QAbstractItemModel::dataChanged, this, schedule);
        connect(model, &QAbstractItemModel::rowsInserted, this, schedule);
        connect(model, &QAbstractItemModel::rowsRemoved, this, schedule);
        connect(model, &QAbstractItemModel::modelReset, this, schedule);
        connect(source->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] {
            if (tree && !tree->isHidden())
                selectCurrent();
        });
        source->parentWidget()->installEventFilter(this);
        schedule();
    }

private:
    QTreeView *source;
    QPushButton *properties;
    int device;
    QTimer refresh;
    QTreeView *tree = nullptr;
    QStandardItemModel *items = nullptr;

    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Show)
            refresh.start(0);
        return false;
    }

    void selectCurrent()
    {
        const QSignalBlocker blocker(tree->selectionModel());
        const auto index = source->currentIndex().siblingAtColumn(0);
        const auto matches = items->match(items->index(0, 0), Qt::UserRole,
                                          QVariant::fromValue(QPersistentModelIndex(index)), 1,
                                          Qt::MatchExactly | Qt::MatchRecursive);
        tree->setCurrentIndex(matches.value(0));
    }

    void createTree()
    {
        tree = new QTreeView(source->parentWidget());
        items = new QStandardItemModel(tree);
        tree->setModel(items);
        tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
        tree->setObjectName(source->objectName() + "ByController");
        tree->hide();
        tree->setRootIsDecorated(false);
        tree->setItemsExpandable(false);
        tree->setExpandsOnDoubleClick(false);
        tree->setUniformRowHeights(true);
        tree->setIndentation(source->fontMetrics().height());
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setStretchLastSection(source->header()->stretchLastSection());
        tree->setAlternatingRowColors(true);
        tree->setSelectionBehavior(QAbstractItemView::SelectRows);
        tree->setIconSize(QSize(16, 16));
        QStringList labels;
        for (int i = 0; i < source->model()->columnCount(); ++i)
            labels.append(source->model()->headerData(source->header()->logicalIndex(i), Qt::Horizontal).toString());
        items->setHorizontalHeaderLabels(labels);
        connect(tree->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex &item) {
            const auto idx = item.siblingAtColumn(0).data(Qt::UserRole).value<QPersistentModelIndex>();
            if (idx.isValid() && idx.row() != source->currentIndex().row())
                source->setCurrentIndex(idx);
        });
        connect(tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
            if (index.parent().isValid())
                properties->click();
        });
    }

    void addGroup(const DriveGroup &group)
    {
        if (group.rows.isEmpty())
            return;
        auto *heading = new QStandardItem(group.title);
        items->appendRow(heading);
        tree->setFirstColumnSpanned(heading->row(), {}, true);
        heading->setFlags(Qt::NoItemFlags);
        auto font = tree->font();
        font.setBold(true);
        heading->setFont(font);
        heading->setForeground(tree->palette().text());
        QIcon icon(group.icon);
        icon.addPixmap(icon.pixmap(16), QIcon::Disabled);
        heading->setIcon(icon);

        for (const auto &index : group.rows) {
            const int bus = index.data(Qt::UserRole).toInt();
            const int channel = index.data(Qt::UserRole + 1).toInt();
            QList<QStandardItem *> row;
            for (int i = 0; i < items->columnCount(); ++i) {
                const int column = source->header()->logicalIndex(i);
                const auto cell = index.siblingAtColumn(column);
                auto *item = new QStandardItem(column == 0 && device != DEV_FDD ? driveAddress(bus, channel) : cell.data().toString());
                item->setData(cell.data(Qt::TextAlignmentRole), Qt::TextAlignmentRole);
                const auto tip = cell.data(Qt::ToolTipRole).toString();
                item->setToolTip(tip.isEmpty() ? cell.data().toString() : tip);
                row.append(item);
            }
            row.first()->setData(QVariant::fromValue(QPersistentModelIndex(index)), Qt::UserRole);
            row.first()->setIcon(index.data(Qt::DecorationRole).value<QIcon>());
            heading->appendRow(row);
        }
        tree->expand(heading->index());
    }

    void rebuild()
    {
        auto *page = source->parentWidget();
        if (!page->isVisible())
            return;
        DriveGroups plan;
        auto *model = source->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto idx = model->index(row, 0);
            if (!source->isRowHidden(row, {}) && idx.data(Qt::UserRole).toInt())
                plan.add(idx, device);
        }

        if (plan.grouped() && !tree)
            createTree();
        if (!tree)
            return;
        if (plan.grouped() == tree->isHidden()) {
            QWidget *from = plan.grouped() ? source : tree;
            QWidget *to = plan.grouped() ? tree : source;
            const bool focus = from->hasFocus();
            delete page->layout()->replaceWidget(from, to);
            from->hide();
            source->setFocusProxy(plan.grouped() ? tree : nullptr);
            to->show();
            if (focus)
                to->setFocus();
        }
        const QSignalBlocker selectionBlocker(tree->selectionModel());
        items->removeRows(0, items->rowCount());
        if (!plan.grouped())
            return;
        for (const auto &group : plan.groups)
            addGroup(group);
        addGroup(plan.missing);
        for (int i = 0; i < items->columnCount(); ++i) {
            const int column = source->header()->logicalIndex(i);
            if (source->header()->sectionResizeMode(column) == QHeaderView::Stretch) {
                tree->header()->setSectionResizeMode(i, QHeaderView::Stretch);
            } else if (i + 1 < items->columnCount() || !tree->header()->stretchLastSection()) {
                tree->resizeColumnToContents(i);
                tree->setColumnWidth(i, tree->columnWidth(i) + tree->fontMetrics().horizontalAdvance("M"));
            }
        }
        selectCurrent();
    }
};
} // namespace

static QIcon
driveIcon(int device)
{
    switch (device) {
        case DEV_HDD:   return QIcon(":/settings/qt/icons/hard_disk.ico");
        case DEV_FDD:   return QIcon(":/settings/qt/icons/floppy_35.ico");
        case DEV_CDROM: return QIcon(":/settings/qt/icons/cdrom.ico");
        case DEV_RDISK: return QIcon(":/settings/qt/icons/rdisk.ico");
        case DEV_TAPE:  return QIcon(":/settings/qt/icons/tape.ico");
        case DEV_MD:
        case DEV_MO:    return QIcon(":/settings/qt/icons/mo.ico");
        default:        return {};
    }
}

QLabel *
Harddrives::setupDriveView(QTreeView *view, QWidget *controls, QHBoxLayout *actions, QPushButton *remove,
                Snapshot snapshot, int device, QPushButton *create, QPushButton *existing)
{
    view->setAlternatingRowColors(true);
    view->setUniformRowHeights(true);
    view->setTextElideMode(Qt::ElideMiddle);
    auto *empty = new QLabel(QCoreApplication::translate("DriveList", "No drives"), view->viewport());
    empty->setAlignment(Qt::AlignCenter);
    empty->setEnabled(false);
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *layout = new QVBoxLayout(view->viewport());
    layout->addWidget(empty);
    auto *page = view->parentWidget();
    auto *properties = new QPushButton(QCoreApplication::translate("DriveList", "&Properties…"), page);
    properties->setObjectName("driveProperties");
    properties->setIcon(QIcon(":/settings/qt/icons/settings.ico"));
    const auto icon = driveIcon(device);
    create->setIcon(getIconWithIndicator(icon, create->iconSize(), QIcon::Normal, New));
    if (existing)
        existing->setIcon(getIconWithIndicator(icon, existing->iconSize(), QIcon::Normal, Browse));
    actions->insertWidget(actions->indexOf(remove), properties);
    controls->hide();
    auto edit = [view, page, controls, snapshot] {
        const auto idx = view->currentIndex();
        if (!idx.isValid() || view->isRowHidden(idx.row(), {}))
            return;

        // Editors normally update the pending configuration as each field changes.
        // Keep a transaction for Cancel, including channel reservations and audio.
        auto *model = view->model();
        const auto tracking = *busTrackClass;
        const auto restore = snapshot(idx.row());
        QVector<QMap<int, QVariant>> values;
        for (int i = 0; i < model->columnCount(); ++i)
            values.append(model->itemData(idx.siblingAtColumn(i)));

        QDialog dialog(page);
        dialog.setWindowTitle(QCoreApplication::translate("DriveList", "Drive %1 properties").arg(idx.row() + 1));
        dialog.setWindowIcon(idx.siblingAtColumn(0).data(Qt::DecorationRole).value<QIcon>());
        auto *form = new QVBoxLayout(&dialog);
        form->addWidget(controls);
        controls->show();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        form->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        dialog.resize(qMax(dialog.sizeHint().width(), view->fontMetrics().horizontalAdvance(QLatin1Char('M')) * 38),
                      dialog.sizeHint().height());
        const int result = dialog.exec();
        controls->hide();
        controls->setParent(page);
        if (result != QDialog::Accepted) {
            for (int i = 0; i < values.size(); ++i) {
                const auto cell = idx.siblingAtColumn(i);
                const auto now = model->itemData(cell);
                for (auto it = now.cbegin(); it != now.cend(); ++it)
                    if (!values[i].contains(it.key()))
                        model->setData(cell, QVariant(), it.key());
                model->setItemData(cell, values[i]);
            }
            *busTrackClass = tracking;
            if (restore)
                restore();
        }
        view->setFocus();
    };
    QObject::connect(properties, &QPushButton::clicked, view, edit);
    QObject::connect(view, &QTreeView::doubleClicked, view, edit);
    auto update = [view, remove, properties, icon] {
        const auto idx = view->currentIndex();
        remove->setEnabled(idx.isValid() && !view->isRowHidden(idx.row(), {}));
        properties->setEnabled(remove->isEnabled());
        const auto drive = idx.siblingAtColumn(0).data(Qt::DecorationRole).value<QIcon>();
        remove->setIcon(getIconWithIndicator(drive.isNull() ? icon : drive, remove->iconSize(), QIcon::Normal, Eject));
    };
    QObject::connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, remove, update);
    QObject::connect(view->model(), &QAbstractItemModel::rowsRemoved, remove, update);
    auto updateEmpty = [view, empty] { empty->setVisible(!view->model()->rowCount()); };
    QObject::connect(view->model(), &QAbstractItemModel::rowsInserted, empty, updateEmpty);
    QObject::connect(view->model(), &QAbstractItemModel::rowsRemoved, empty, updateEmpty);
    new ControllerView(view, properties, device);
    updateEmpty();
    update();
    return empty;
}

Harddrives::DriveList::DriveList(QTreeView *view, QWidget *controls, const QString &title, int device,
                                QComboBox *buses, Types types, Apply apply)
    : QObject(view), view(view), controls(controls), title(title), device(device), buses(buses),
      types(types), apply(apply)
{
    auto *page = view->parentWidget();
    auto *actions = new QHBoxLayout;
    create = new QPushButton(QCoreApplication::translate("SettingsHarddisks", "&New…"), page);
    erase = new QPushButton(QCoreApplication::translate("SettingsHarddisks", "&Remove"), page);
    create->setObjectName("new" + view->objectName().mid(8));
    erase->setObjectName("remove" + view->objectName().mid(8));
    actions->addWidget(create);
    actions->addStretch();
    actions->addWidget(erase);
    static_cast<QVBoxLayout *>(page->layout())->addLayout(actions);
    connect(create, &QPushButton::clicked, this, &DriveList::add);
    connect(erase, &QPushButton::clicked, this, &DriveList::remove);
    empty = setupDriveView(view, controls, actions, erase, [this](int row) -> Rollback {
        const auto undo = snapshot ? snapshot(row) : Rollback();
        return [this, undo] {
            if (undo)
                undo();
            const auto idx = this->view->currentIndex();
            this->view->setCurrentIndex({});
            this->view->setCurrentIndex(idx);
            if (changed)
                changed();
        };
    }, device, create);

    auto *model = view->model();
    const int column = model->columnCount();
    model->insertColumn(column);
    model->setHeaderData(column, Qt::Horizontal, tr("Drive"));
    for (int i = 0; i < model->rowCount(); ++i)
        model->setData(model->index(i, column), i + 1);
    view->header()->moveSection(column, 0);
    view->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    if (buses)
        buses->removeItem(buses->findData(0));
    refresh();
}

void
Harddrives::DriveList::refresh(bool editable)
{
    auto *model = view->model();
    int count = 0;
    QModelIndex first;
    for (int i = 0; i < model->rowCount(); ++i) {
        const auto idx = model->index(i, 0);
        const bool active = idx.data(Qt::UserRole).toInt() != 0;
        view->setRowHidden(i, {}, !active);
        if (active) {
            if (!first.isValid())
                first = idx;
            ++count;
        }
    }
    const auto current = view->currentIndex();
    if (!current.isValid() || view->isRowHidden(current.row(), {}))
        view->setCurrentIndex(first);
    empty->setVisible(!count);
    create->setVisible(editable);
    erase->setVisible(editable);
    create->setEnabled(count < model->rowCount());
    erase->setEnabled(count > 0);
    for (int i = 0; i < model->columnCount() - 2; ++i) {
        view->resizeColumnToContents(i);
        view->setColumnWidth(i, view->columnWidth(i) + view->fontMetrics().horizontalAdvance("MM"));
    }
}

void
Harddrives::DriveList::track(const QModelIndex &idx, bool active)
{
    const int bus = buses ? idx.data(Qt::UserRole).toInt() : TAPE_BUS_FDC;
    int channel = buses ? idx.data(Qt::UserRole + 1).toInt() : idx.row();
    if (bus == HDD_BUS_LPT)
        channel &= 3;
    busTrackClass->device_track(active, device, bus, channel);
}

void
Harddrives::DriveList::remove()
{
    auto idx = view->currentIndex().siblingAtColumn(0);
    if (!idx.isValid() || !idx.data(Qt::UserRole).toInt())
        return;
    track(idx, false);
    apply(idx, 0, 0, 0);
    if (changed)
        changed();
    refresh();
    view->setFocus();
}

static bool
singleDeviceBus(int bus)
{
    return bus == CDROM_BUS_PHILIPS || bus == CDROM_BUS_MITSUMI ||
           bus == CDROM_BUS_SONY || bus == CDROM_BUS_CM100;
}

bool
Harddrives::selectFreeChannel(QComboBox *channels, int bus)
{
    if (singleDeviceBus(bus))
        return busTrackClass->busChannelsInUse(bus).isEmpty();
    for (int i = 0; i < channels->count(); ++i) {
        if (channels->model()->index(i, 0).flags().testFlag(Qt::ItemIsEnabled)) {
            channels->setCurrentIndex(i);
            return true;
        }
    }
    channels->setCurrentIndex(-1);
    return false;
}

void
Harddrives::DriveList::add()
{
    auto *model = view->model();
    int row = 0;
    while (row < model->rowCount() && model->index(row, 0).data(Qt::UserRole).toInt())
        ++row;
    if (row == model->rowCount())
        return;

    QDialog dialog(view);
    dialog.setWindowTitle(title);
    dialog.setWindowIcon(driveIcon(device));
    auto *form = new QFormLayout(&dialog);
    auto *bus = new QComboBox(&dialog);
    auto *channel = new QComboBox(&dialog);
    auto *type = new QComboBox(&dialog);
    if (buses) {
        for (int i = 0; i < buses->count(); ++i)
            bus->addItem(buses->itemText(i), buses->itemData(i));
        form->addRow(tr("&Bus:"), bus);
    } else {
        bus->hide();
        bus->addItem("FDC", TAPE_BUS_FDC);
    }
    form->addRow(buses ? tr("&Channel:") : tr("&Drive:"), channel);
    form->addRow(tr("&Type:"), type);
    for (auto *box : {channel, type}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(32);
        widenPopup(box);
    }
    type->setEditable(true);
    type->setInsertPolicy(QComboBox::NoInsert);
    type->completer()->setFilterMode(Qt::MatchContains);
    type->completer()->setCompletionMode(QCompleter::PopupCompletion);
    type->lineEdit()->setClearButtonEnabled(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("&Add"));
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    const int bridges = device == DEV_CDROM ? LptBridgesCdrom : device == DEV_RDISK ? LptBridgesHdd : LptBridgesNone;
    auto refreshChannels = [&] {
        if (!restrictChannels || bus->currentData().toInt() != HDD_BUS_LPT || type->currentIndex() < 0)
            return;
        const int port = channel->currentData().toInt();
        populateBusChannels(channel->model(), HDD_BUS_LPT, busTrackClass, bridges);
        const int previous = channel->findData(port);
        if (previous >= 0 && channel->model()->index(previous, 0).flags().testFlag(Qt::ItemIsEnabled))
            channel->setCurrentIndex(previous);
        else
            selectFreeChannel(channel, HDD_BUS_LPT);
        if (channel->currentIndex() >= 0)
            restrictChannels(channel, HDD_BUS_LPT, type->currentData().toInt());
    };
    auto validate = [&] {
        const int match = type->findText(type->currentText(), Qt::MatchFixedString);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(channel->currentData().isValid() && match >= 0);
    };
    auto update = [&] {
        const int id = bus->currentData().toInt();
        const bool single = singleDeviceBus(id);
        const QSignalBlocker populating(type);
        type->clear();
        types(*type, id);
        populateBusChannels(channel->model(), id, busTrackClass, bridges);
        if (!buses)
            for (int i = 0; i < channel->count(); ++i)
                channel->setItemText(i, QString::number(i + 1));
        const bool available = selectFreeChannel(channel, id);
        if (available)
            refreshChannels();
        if (single || !available) {
            channel->clear();
            channel->addItem(available ? tr("Default") : tr("No free channels"), available ? QVariant(0) : QVariant());
        }
        channel->setEnabled(available && !single);
        type->setEnabled(available && type->count() > 1);
        validate();
    };
    connect(bus, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, update);
    connect(type, &QComboBox::editTextChanged, &dialog, validate);
    connect(type, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, refreshChannels);
    connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, validate);
    update();
    // Start with a usable bus even when the first controller is missing or full.
    for (int i = 1; i < bus->count() && !buttons->button(QDialogButtonBox::Ok)->isEnabled(); ++i)
        bus->setCurrentIndex(i);
    if (dialog.exec() != QDialog::Accepted)
        return;

    if (!buses)
        row = channel->currentData().toInt();
    const auto idx = model->index(row, 0);
    if (!idx.isValid() || idx.data(Qt::UserRole).toInt())
        return;
    const int match = type->findText(type->currentText(), Qt::MatchFixedString);
    if (match < 0 || !channel->currentData().isValid())
        return;
    apply(idx, bus->currentData().toInt(), channel->currentData().toInt(), type->itemData(match).toInt());
    track(idx, true);
    if (changed)
        changed();
    refresh();
    view->setCurrentIndex(idx);
    view->scrollTo(idx);
    view->setFocus();
}
