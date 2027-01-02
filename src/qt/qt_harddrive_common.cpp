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
#include <cstdio>
#include <cstring>

#include "qt_settings_completer.hpp"
#include "qt_models_common.hpp"
#include "qt_harddrive_common.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/hdd.h>
#include <86box/pc98_sasi.h>
#include <86box/device.h>
#include <86box/scsi.h>
#include <86box/pcmcia.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/lpt.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/fdc_ext.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/sound.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/usb.h>
#include <86box/thread.h>
#include <86box/network.h>
}

#include "qt_settings.hpp"
#include "qt_harddiskdialog.hpp"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QComboBox>
#include <QCoreApplication>
#include <QScrollBar>
#include <QStringBuilder>
#include <QTimer>
#include <QStandardItemModel>
#include <QIcon>
#include <QMessageBox>

#ifdef USE_PC9801_27
/* Only replace the selection once the user has approved the copy and its
   header has been read. An unchanged path keeps the original geometry. */
bool
Harddrives::prepareSasiImage(QWidget *parent, QString &path, hdd_image_info_t &info)
{
    const int selectedMachine = Settings::settings ? Settings::settings->currentMachine() : machine;
    if (!IS_ARCH(selectedMachine, MACHINE_PC98))
        return true;

    char output[MAX_IMAGE_PATH_LEN];
    char error[256];
    const int prep = pc98_sasi_prepare_attachment(path.toUtf8().constData(), output, sizeof(output),
                                                  error, sizeof(error));
    if (prep == 0)
        return true;
    if (prep == PC98_SASI_IMPORT_CANCELLED)
        return false;
    if (prep < 0) {
        QMessageBox::critical(parent, HarddiskDialog::tr("Unsupported disk image"), QString::fromUtf8(error));
        return false;
    }

    hdd_image_info_t copy = {};
    if (hdd_image_probe(output, &copy) != HDD_IMAGE_OK || copy.sector_size != 256 || copy.spt != 33) {
        QMessageBox::critical(parent, HarddiskDialog::tr("Unable to read file"), HarddiskDialog::tr("Failed to read the disk image."));
        return false;
    }
    path = QString::fromUtf8(output);
    info = copy;
    return true;
}
#else
bool
Harddrives::prepareSasiImage(QWidget *, QString &, hdd_image_info_t &)
{
    return true;
}
#endif

#include "qt_util.hpp"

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
        % util::DlgFilter({ "hd?", "nhd", "thd", "slh", "im?", "vhd", "qcow2", "qcow", "raw", "86h" })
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

        QString presetCHS = QString();
        if (!hdd_preset_is_generic(presetIdx)) {
            const int presetTracks = hdd_preset_get_tracks(presetIdx);
            const int presetHpc = hdd_preset_get_hpc(presetIdx);
            const int presetSpt = hdd_preset_get_spt(presetIdx);
            presetCHS = QObject::tr(" (%1 MB, CHS: %2, %3, %4)").arg((int64_t) (presetTracks * presetHpc * presetSpt) >> 11LL).arg(presetTracks).arg(presetHpc).arg(presetSpt);
        }
        model->setData(model->index(r, 0), QObject::tr(hdd_preset_getname(presetIdx)).append(presetCHS));
        model->setData(model->index(r, 0), presetIdx, Qt::UserRole);

        sc->addDevice(nullptr, QObject::tr(hdd_preset_getname(presetIdx)).append(presetCHS));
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
    if ((port < 0) || (port >= PARALLEL_MAX))
        return false;

    /* As the Ports page has it now, before it is saved. */
    if (Settings::settings != nullptr)
        return Settings::settings->currentLptEnabled(port);

    return lpt_ports[port].enabled > 0;
}

/**
 * @brief Formats a channel's number on its bus.
 *
 * @return "0:1" on IDE, MFM/RLL, SASI, XTA and ESDI, "0:01" on SCSI, and
 *         "0:3" on the Hitachi, Panasonic/MKE and FDC buses.
 */
static QString
channelNumber(int bus, int channel)
{
    switch (bus) {
        case HDD_BUS_SCSI:
            return QString("%1:%2").arg(channel >> 4).arg(channel & 15, 2, 10, QChar('0'));
        case CDROM_BUS_HITACHI:
        case CDROM_BUS_MKE:
        case TAPE_BUS_FDC:
            return QString("%1:%2").arg(channel >> 2).arg(channel & 3);
        default:
            return QString("%1:%2").arg(channel >> 1).arg(channel & 1);
    }
}

/** @brief The IDE board or SCSI bus a channel is on, as ownerName() takes it. */
static int
channelBoard(int bus, int channel)
{
    return (bus == HDD_BUS_SCSI) ? (channel >> 4) : (channel >> 1);
}

void
Harddrives::populateBusChannels(QAbstractItemModel *model, int bus, SettingsBusTracking *sbt, int lptBridges)
{
    model->removeRows(0, model->rowCount());

    int        busRows         = 0;
    int        shifter         = 1;
    int        orer            = 1;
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

            model->setData(idx, lptChannelName(port | (bridge << 2)));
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
            model->setData(idx, channelName(bus, i));
        else if (bus == HDD_BUS_SASI)
            model->setData(idx, QString("Unit %1").arg(i));
        else if (is_ide || is_scsi || is_hdc)
            model->setData(idx, QString("%1 (%2)").arg(channelNumber(bus, i),
                                                       ownerName(channelBoard(bus, i), owners, owned,
                                                                 is_ide ? conflicts : nullptr, is_ide ? conflictCount : 0)));
        else
            model->setData(idx, channelNumber(bus, i));
        model->setData(idx, ((i >> shifter) << shifter) | (i & orer), Qt::UserRole);
        const auto *channelModel = qobject_cast<QStandardItemModel *>(model);
        auto       *channelItem  = channelModel->item(i);
        if (channelItem) {
            bool enabled = !channelsInUse.contains(i);
            if ((bus == TAPE_BUS_LPT) && !lptPortEnabled(i))
                enabled = false;
            if (is_ide && !ide_channel_usable(owners, owned, i))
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

/**
 * @brief Names the owner of a channel's board or bus, without brackets.
 *
 * @return The owner's name, or an empty string on a bus without owners or
 *         for CHANNEL_NONE.
 */
static QString
channelOwnerName(int bus, int channel)
{
    bus_owner_t owners[(IDE_BUS_MAX > SCSI_BUS_MAX) ? IDE_BUS_MAX : SCSI_BUS_MAX];
    int         owned;

    if (channel == CHANNEL_NONE)
        return QString();

    switch (bus) {
        case HDD_BUS_MFM:
        case HDD_BUS_SASI:
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
            owned = Harddrives::hdcPlan(owners, bus);
            break;
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:
            owned = Harddrives::idePlan(owners);
            break;
        case HDD_BUS_SCSI:
            owned = Harddrives::scsiPlan(owners);
            break;
        default:
            return QString();
    }

    return Harddrives::ownerName(channelBoard(bus, channel), owners, owned);
}

/** @brief The name of a bus, without a channel. */
static QString
busName(int bus)
{
    switch (bus) {
        case HDD_BUS_DISABLED:
            return QObject::tr("Disabled");
        case HDD_BUS_MFM:
            return QString("MFM/RLL");
        case HDD_BUS_SASI:
            return QString("SASI");
        case HDD_BUS_XTA:
            return QString("XTA");
        case HDD_BUS_ESDI:
            return QString("ESDI");
        case HDD_BUS_IDE:
            return QString("IDE");
        case HDD_BUS_ATAPI:
            return QString("ATAPI");
        case HDD_BUS_SCSI:
            return QString("SCSI");
        case HDD_BUS_LPT:
            return QString("LPT");
        case CDROM_BUS_PHILIPS:
            return QString("Philips/LMS");
        case CDROM_BUS_SONY:
            return QString("Sony");
        case CDROM_BUS_CM100:
            return QString("Philips CM-100/CM-153");
        case CDROM_BUS_MITSUMI:
            return QString("Mitsumi");
        case CDROM_BUS_HITACHI:
            return QString("Hitachi");
        case CDROM_BUS_MKE:
            return QString("Panasonic/MKE");
        case TAPE_BUS_FDC:
            return QString("FDC");
        default:
            return QString();
    }
}

QString
Harddrives::channelName(uint8_t bus, uint8_t channel)
{
    /* A drive that found no free channel on its bus has none yet. */
    if (channel == CHANNEL_NONE)
        return busName(bus);

    switch (bus) {
        case HDD_BUS_MFM:
        case HDD_BUS_SASI:
        case HDD_BUS_XTA:
        case HDD_BUS_ESDI:
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:
        case HDD_BUS_SCSI:
        case TAPE_BUS_FDC:
            return QString("%1 %2").arg(busName(bus), channelNumber(bus, channel));
        case HDD_BUS_LPT:
            return QString("LPT%1").arg((channel & 3) + 1);
        case CDROM_BUS_HITACHI:
        case CDROM_BUS_MKE:
            return QString("%1 (%2)").arg(busName(bus), channelNumber(bus, channel));
        default:
            return busName(bus);
    }
}

QString
Harddrives::BusChannelName(uint8_t bus, uint8_t channel)
{
    const QString name  = channelName(bus, channel);
    const QString owner = channelOwnerName(bus, channel);

    return owner.isEmpty() ? name : QString("%1 (%2)").arg(name, owner);
}

QString
Harddrives::lptChannelName(uint8_t channel)
{
    return QString("LPT%1 (%2)").arg((channel & 3) + 1).arg(lptBridgeName(channel >> 2));
}

/**
 * @brief Finds the owner of each IDE board for what the settings hold now.
 *
 * Uses the machine, disk controllers and sound cards selected, or those
 * saved for a page not opened yet.
 *
 * @return The number of boards to show.
 */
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

/**
 * @brief Finds the controller of an MFM/RLL, SASI, XTA or ESDI bus, as
 *        idePlan() does for IDE.
 *
 * @return 1 with a controller, else 0.
 */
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

/**
 * @brief Finds the owner of each SCSI bus, as idePlan() does for IDE.
 *
 * @return The number of buses taken.
 */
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
        pccard[s] = (s < pcmcia_controller_sockets(pcmcia_controller_type)) ? pcmcia_card_type[s] : 0;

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

int
Harddrives::pc98Bus256(int bus)
{
    bus_owner_t owners[SCSI_BUS_MAX];
    const bool  hasSasi = hdcPlan(owners, HDD_BUS_SASI);
    const int   count   = scsiPlan(owners);
    bool        hasNec  = false;

    for (int i = 0; i < count; i++)
        hasNec |= (owners[i].device != nullptr) && hdd_scsi_controller_prefers_nec_scsi1(owners[i].device->internal_name);

    if (hasNec && ((bus == HDD_BUS_SCSI) || !hasSasi))
        return HDD_BUS_SCSI;

    return hasSasi ? HDD_BUS_SASI : bus;
}

/**
 * @brief A device's label: its short name, with "(Onboard)" for a chip on
 *        the machine's board.
 *
 * With two or more of a card, among the owners and those left without
 * boards, each is numbered in slot order, #1 first.
 */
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

/**
 * @brief Names the owner of an IDE board, a SCSI bus or the MFM/RLL, SASI,
 *        XTA or ESDI bus, without brackets.
 *
 * @param bus           Board or bus number.
 * @param owners        Owners from idePlan(), scsiPlan() or hdcPlan().
 * @param count         Number of entries in owners.
 * @param conflicts     IDE controllers left without their boards, or nullptr.
 * @param conflictCount Number of entries in conflicts.
 * @return The owner's label, "Onboard CMD-640" for a chip on the machine's
 *         board, "Onboard" for the machine's own controller, or "None".
 */
QString
Harddrives::ownerName(int bus, const bus_owner_t *owners, int count, const ide_conflict_t *conflicts, int conflictCount)
{
    if ((bus < 0) || (bus >= count))
        return QObject::tr("None");

    const bus_owner_t &owner = owners[bus];

    if (owner.device == nullptr)
        return owner.onboard ? QObject::tr("Onboard") : QObject::tr("None");

    if (owner.onboard)
        return QObject::tr("Onboard %1").arg(QString::fromUtf8((owner.device->short_name != nullptr) ? owner.device->short_name : owner.device->name));

    return deviceLabel(owner.device, owner.instance, 0, owners, count, conflicts, conflictCount);
}

/**
 * @brief What a controller left without its IDE channels says: the boards
 *        another device has, or that no pair was free.
 */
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

/**
 * @brief Kinds of bus a group can hold, in the order of the bus list.
 *
 * ATAPI drives are on the IDE boards. The proprietary CD-ROM interfaces
 * come after the floppy disk controller.
 */
enum { KindMfm, KindSasi, KindXta, KindEsdi, KindIde, KindScsi, KindLpt, KindFdc, KindInterface, KindNone };

static int
busKind(int bus)
{
    switch (bus) {
        case HDD_BUS_MFM:
            return KindMfm;
        case HDD_BUS_SASI:
            return KindSasi;
        case HDD_BUS_XTA:
            return KindXta;
        case HDD_BUS_ESDI:
            return KindEsdi;
        case HDD_BUS_IDE:
        case HDD_BUS_ATAPI:
            return KindIde;
        case HDD_BUS_SCSI:
            return KindScsi;
        case HDD_BUS_LPT:
            return KindLpt;
        case TAPE_BUS_FDC:
            return KindFdc;
        case CDROM_BUS_MKE:
        case CDROM_BUS_MITSUMI:
        case CDROM_BUS_HITACHI:
        case CDROM_BUS_PHILIPS:
        case CDROM_BUS_CM100:
        case CDROM_BUS_SONY:
            return KindInterface;
        default:
            return KindNone;
    }
}

/**
 * @brief Unit of a group: the bus kind in bits 8 and up, the board, bus or
 *        port below.
 */
static int
busUnit(int bus, int channel)
{
    const int kind = busKind(bus);

    switch (kind) {
        case KindIde:
        case KindMfm:
        case KindSasi:
        case KindXta:
        case KindEsdi:
            return (kind << 8) | (channel >> 1);
        case KindScsi:
            return (kind << 8) | (channel >> 4);
        case KindLpt:
            return (kind << 8) | (channel & 3);
        case KindFdc:
            return (kind << 8) | (channel >> 2);
        case KindInterface:
            return (kind << 8) | bus;
        default:
            return -1;
    }
}

/**
 * @brief Formats the units of a group, as in "IDE 0/1, SCSI 2".
 *
 * Two consecutive numbers are joined with a slash, longer runs as a range.
 */
static QString
unitsText(const QList<int> &units)
{
    static const char *kindNames[] = { "MFM/RLL", "SASI", "XTA", "ESDI", "IDE", "SCSI", "LPT" };
    QStringList        parts;

    for (int i = 0; i < units.size();) {
        const int  kind = units[i] >> 8;
        QList<int> numbers;

        for (; (i < units.size()) && ((units[i] >> 8) == kind); i++)
            numbers.append(units[i] & 0xff);

        if (kind <= KindEsdi) {
            /* Only one such bus: no number. */
            parts.append(kindNames[kind]);
        } else if (kind == KindLpt) {
            for (const int port : numbers)
                parts.append(QString("LPT%1").arg(port + 1));
        } else if (kind == KindFdc) {
            for (const int fdc : numbers)
                parts.append(QObject::tr("FDC %1").arg(fdc));
        } else if (kind == KindInterface) {
            /* Proprietary CD-ROM interfaces owned by a sound card all
               share one synthetic unit; the group title identifies the
               particular card and interface variant. */
            parts.append(QObject::tr("CD-ROM"));
        } else {
            QStringList runs;

            for (int j = 0; j < numbers.size();) {
                int k = j;
                while (((k + 1) < numbers.size()) && (numbers[k + 1] == (numbers[k] + 1)))
                    k++;
                if (k == j)
                    runs.append(QString::number(numbers[j]));
                else if (k == (j + 1))
                    runs.append(QString("%1/%2").arg(numbers[j]).arg(numbers[k]));
                else
                    runs.append(QString("%1%2%3").arg(numbers[j]).arg(QChar(0x2013)).arg(numbers[k]));
                j = k + 1;
            }
            parts.append(QString("%1 %2").arg(kindNames[kind], runs.join(", ")));
        }
    }

    return parts.join(", ");
}

/* The sound-card CD interfaces whose setting lives in a static board
   profile and can therefore be previewed before devices are restarted. */
enum {
    SoundCDUncontrolled = 0,
    SoundCDChoice,
    SoundCDFlag,
    SoundCDJazzMKE
};

static bool
soundCDInterfaceDraft(const device_t *dev, int instance, int *bus)
{
    if ((dev == nullptr) || (dev->internal_name == nullptr))
        return false;

    const char *key      = nullptr;
    int         fallback = 0;
    int         kind     = SoundCDUncontrolled;

    if (!strcmp(dev->internal_name, "sbprov2")) {
        key = "cdrom_if"; fallback = 1; kind = SoundCDChoice;
    } else if (!strcmp(dev->internal_name, "sb16") ||
               !strcmp(dev->internal_name, "sbawe32")) {
        key = "cdrom_if"; fallback = 0; kind = SoundCDChoice;
    } else if (!strcmp(dev->internal_name, "jazz16")) {
        key = "cdrom_if"; fallback = 1; kind = SoundCDJazzMKE;
    } else if (!strcmp(dev->internal_name, "sbprov1") ||
               !strcmp(dev->internal_name, "sb16_ct2720")) {
        key = "cdrom"; fallback = 1; kind = SoundCDFlag;
    }

    if (kind == SoundCDUncontrolled)
        return false;

    /* This is the same section name DeviceConfig edits.  Do not call
       device_set_context here: it performs migrations as a side effect. */
    char section[2048];
    if (instance > 0)
        snprintf(section, sizeof(section), "%s #%i", dev->name, instance);
    else
        snprintf(section, sizeof(section), "%s", dev->name);

    const int value = config_get_int(section, key, fallback);
    int       draft = CDROM_BUS_DISABLED;

    if (kind == SoundCDFlag) {
        if (value != 0)
            draft = CDROM_BUS_MKE;
    } else if (kind == SoundCDJazzMKE) {
        if (value == 1)
            draft = CDROM_BUS_MKE;
    } else {
        switch (value) {
            case 1: draft = CDROM_BUS_MKE; break;
            case 2: draft = CDROM_BUS_SONY; break;
            case 3: draft = CDROM_BUS_MITSUMI; break;
            /* No AWE32 had the Philips/LMSI interface; a stale value
               from old configs must preview as disabled, just as the
               runtime ignores it. */
            case 4: draft = strcmp(dev->internal_name, "sbawe32") ? CDROM_BUS_PHILIPS : CDROM_BUS_DISABLED; break;
            default: break;
        }
    }

    *bus = draft;
    return true;
}

Harddrives::ControllerGroups::ControllerGroups()
{
    bus_owner_t    owners[(IDE_BUS_MAX > SCSI_BUS_MAX) ? IDE_BUS_MAX : SCSI_BUS_MAX];
    ide_conflict_t conflicts[IDE_CONFLICTS_MAX];
    int            conflictCount = 0;
    int            owned;
    static const int hdcBuses[] = { HDD_BUS_MFM, HDD_BUS_SASI, HDD_BUS_XTA, HDD_BUS_ESDI };

    for (const int bus : hdcBuses) {
        bus_owner_t owner = {};

        if (hdcPlan(&owner, bus))
            addOwner(owner, busUnit(bus, 0));
    }

    owned = idePlan(owners, conflicts, &conflictCount);
    for (int board = 0; board < owned; board++)
        addOwner(owners[board], busUnit(HDD_BUS_IDE, board << 1));
    /* Those left without boards count for the numbering of a card. */
    for (int i = 0; i < conflictCount; i++) {
        if (conflicts[i].device != nullptr)
            addInstance(conflicts[i].device, conflicts[i].instance);
    }

    owned = scsiPlan(owners);
    for (int scsiBus = 0; scsiBus < owned; scsiBus++)
        addOwner(owners[scsiBus], busUnit(HDD_BUS_SCSI, scsiBus << 4));

    /* With the dialog open, static sound-card interfaces follow the draft
       selections and board profiles.  Other cards keep their runtime owner. */
    if (Settings::settings != nullptr) {
        for (int i = 0; i < SOUND_CARD_MAX; i++) {
            const int       card = Settings::settings->currentSoundCard(i);
            const device_t *dev  = sound_card_getdevice(card);
            int             bus;

            if (soundCDInterfaceDraft(dev, i + 1, &bus) && (bus != CDROM_BUS_DISABLED)) {
                bus_owner_t owner = {};
                owner.device     = dev;
                owner.instance   = i + 1;
                owner.onboard    = 0;
                addOwner(owner, busUnit(bus, 0));
            }
        }
    }

    /* Private CD-ROM interfaces register their actual owner while initializing. */
    for (int i = 0; i < CDROM_NUM; i++) {
        if (cdrom[i].interface_owner == nullptr)
            continue;

        if (Settings::settings != nullptr) {
            int  unused;
            const bool controlled = soundCDInterfaceDraft(cdrom[i].interface_owner,
                                                          cdrom[i].interface_owner_instance, &unused);
            if (controlled)
                continue; /* the draft above replaces the saved/runtime setting */

            /* A card without a static profile (Mozart) still owns its interface,
               but only while that same card is selected in its slot. */
            const int slot = cdrom[i].interface_owner_instance - 1;
            if ((slot < 0) || (slot >= SOUND_CARD_MAX) ||
                (sound_card_getdevice(Settings::settings->currentSoundCard(slot)) != cdrom[i].interface_owner))
                continue;
        }

        bus_owner_t owner = {};
        owner.device     = cdrom[i].interface_owner;
        owner.instance   = cdrom[i].interface_owner_instance;
        owner.onboard    = 0;
        addOwner(owner, busUnit(cdrom[i].bus_type, 0));
    }
}

/**
 * @brief Adds a unit to the group of its owner, adding the group if needed.
 *
 * Units without an owner are skipped.
 */
void
Harddrives::ControllerGroups::addOwner(const bus_owner_t &owner, int unit)
{
    if ((owner.device == nullptr) && !owner.onboard)
        return;

    if (owner.device != nullptr)
        addInstance(owner.device, owner.instance);

    for (auto &group : groups) {
        if ((group.type == GroupOwner) && (group.device == owner.device) &&
            (group.instance == owner.instance) && (group.onboard == owner.onboard)) {
            if (!group.units.contains(unit)) {
                group.units.append(unit);
                std::sort(group.units.begin(), group.units.end());
            }
            return;
        }
    }

    Group group;
    group.device   = owner.device;
    group.instance = owner.instance;
    group.onboard  = owner.onboard;
    group.units.append(unit);
    groups.append(group);
}

void
Harddrives::ControllerGroups::addInstance(const device_t *device, int instance)
{
    for (const auto &known : instances) {
        if ((known.device == device) && (known.instance == instance))
            return;
    }
    instances.append({ device, instance });
}

/**
 * @brief Adds a group of a type other than GroupOwner with one unit.
 *
 * @return Index of the group.
 */
int
Harddrives::ControllerGroups::addGroup(int type, int unit, int bus)
{
    Group group;
    group.type = type;
    group.bus  = bus;
    if (unit >= 0)
        group.units.append(unit);
    groups.append(group);

    return groups.size() - 1;
}

/** @brief The group of the drives that nothing owns, added if needed. */
int
Harddrives::ControllerGroups::noneGroup()
{
    for (int i = 0; i < groups.size(); i++) {
        if (groups[i].type == GroupNone)
            return i;
    }

    return addGroup(GroupNone, -1);
}

int
Harddrives::ControllerGroups::groupOf(int bus, int channel, int device, int slot)
{
    const int kind = busKind(bus);
    const int unit = (channel != CHANNEL_NONE) ? busUnit(bus, channel) : -1;

    if (unit < 0)
        return noneGroup();

    switch (kind) {
        case KindLpt:
            /* On an enabled parallel port, the bridge is the controller; a
               tape drive needs none. */
            if (!lptPortEnabled(channel & 3))
                return noneGroup();
            for (int i = 0; i < groups.size(); i++) {
                if ((device == DEV_TAPE) ? ((groups[i].type == GroupPort) && groups[i].units.contains(unit))
                                         : ((groups[i].type == GroupBridge) && (groups[i].bridge == (channel >> 2)) &&
                                            groups[i].units.contains(unit)))
                    return i;
            }
            if (device == DEV_TAPE)
                return addGroup(GroupPort, unit);
            groups[addGroup(GroupBridge, unit)].bridge = channel >> 2;
            return groups.size() - 1;

        case KindFdc: {
            /* The floppy disk controller chosen, or the machine's own. */
            int card = fdc_current[0];
            int mach = machine;
            if (Settings::settings != nullptr) {
                card = Settings::settings->currentFdc();
                mach = Settings::settings->currentMachine();
            }
            if (IS_ARCH(mach, MACHINE_PC98))
                card = FDC_INTERNAL;
            if (card == FDC_NONE)
                return noneGroup();

            const device_t *dev = (card > FDC_INTERNAL) ? fdc_card_getdevice(card) : nullptr;
            /* Each controller takes four drive lines in the order it is
               created; only the Monster FDC can add a second one. */
            if (((channel >> 2) > 0) &&
                ((dev != &fdc_monster_device) || !config_get_int(dev->name, "sec_enabled", 0)))
                return noneGroup();
            for (int i = 0; i < groups.size(); i++) {
                if ((groups[i].type == GroupFdc) && groups[i].units.contains(unit))
                    return i;
            }
            const int group        = addGroup(GroupFdc, unit);
            groups[group].device   = dev;
            groups[group].onboard  = (dev == nullptr);
            return group;
        }

        case KindInterface:
            if (Settings::settings != nullptr) {
                /* The constructor added the owners predicted from the draft
                   profile(s), plus live owners for cards without one. */
                for (int i = 0; i < groups.size(); i++) {
                    if ((groups[i].type == GroupOwner) && groups[i].units.contains(unit))
                        return i;
                }
                /* A runtime sound-card owner is not the draft owner any more
                   (or its interface no longer matches this drive's bus). */
                if ((slot >= 0) && (slot < CDROM_NUM) && (cdrom[slot].interface_owner != nullptr))
                    return noneGroup();
            } else if ((slot >= 0) && (slot < CDROM_NUM) && (cdrom[slot].interface_owner != nullptr)) {
                for (int i = 0; i < groups.size(); i++) {
                    if ((groups[i].type == GroupOwner) &&
                        (groups[i].device == cdrom[slot].interface_owner) &&
                        (groups[i].instance == cdrom[slot].interface_owner_instance) &&
                        groups[i].units.contains(unit))
                        return i;
                }
            }
            /* No interface controller actually attached this drive.  This is
               different from a standalone ISA interface card that a drive
               has been attached to: those set cdrom.priv in the backend. */
            if ((slot >= 0) && (slot < CDROM_NUM) && (cdrom[slot].priv == nullptr))
                return noneGroup();
            if (Settings::settings == nullptr) {
                for (int i = 0; i < groups.size(); i++) {
                    if ((groups[i].type == GroupOwner) && groups[i].units.contains(unit))
                        return i;
                }
            }
            for (int i = 0; i < groups.size(); i++) {
                if ((groups[i].type == GroupInterface) && (groups[i].bus == bus))
                    return i;
            }
            return addGroup(GroupInterface, unit, bus);

        default:
            for (int i = 0; i < groups.size(); i++) {
                if ((groups[i].type == GroupOwner) && groups[i].units.contains(unit))
                    return i;
            }
            return noneGroup();
    }
}

/**
 * @brief The full name of a group's device.
 *
 * With two or more of a card, each is numbered in slot order, #1 first, as
 * in deviceLabel().
 */
QString
Harddrives::ControllerGroups::deviceName(const Group &group) const
{
    if (group.device == nullptr)
        return QObject::tr("Onboard controller");

    const QString name = QString::fromUtf8(group.device->name);

    QList<int> numbers;
    for (const auto &known : instances) {
        if (known.device == group.device)
            numbers.append(known.instance);
    }
    if (!group.onboard && (numbers.size() > 1)) {
        std::sort(numbers.begin(), numbers.end());
        return QString("%1 #%2").arg(name).arg(numbers.indexOf(group.instance) + 1);
    }

    return name;
}

QString
Harddrives::ControllerGroups::title(int group) const
{
    const Group &g = groups[group];

    switch (g.type) {
        case GroupBridge:
            return QString("%1 (%2)").arg(lptBridgeName(g.bridge), unitsText(g.units));
        case GroupPort:
            return QString("%1 (%2)").arg(QObject::tr("Parallel port"), unitsText(g.units));
        case GroupInterface:
            return busName(g.bus);
        case GroupNone:
            return QObject::tr("No controller");
        case GroupFdc:
            return QString("%1 (%2)").arg(deviceName(g), unitsText(g.units));
        default:
            if (g.onboard && (g.device != nullptr))
                return QString("%1 (%2)").arg(deviceName(g), QObject::tr("Onboard %1").arg(unitsText(g.units)));
            return QString("%1 (%2)").arg(deviceName(g), unitsText(g.units));
    }
}

int
Harddrives::ControllerGroups::order(int group) const
{
    const Group &g = groups[group];

    if ((g.type == GroupNone) || g.units.isEmpty())
        return (KindNone + 1) << 8;

    return g.units.first();
}

int
Harddrives::ControllerGroups::channelOrder(int bus, int channel)
{
    int number = channel;

    /* On bus LPT, sort by port before bridge. */
    if (bus == HDD_BUS_LPT)
        number = ((channel & 3) << 4) | (channel >> 2);

    return (busKind(bus) << 16) | (number << 1) | (bus == HDD_BUS_ATAPI);
}

QIcon
Harddrives::controllerIcon(int bus, bool unowned)
{
    if (unowned)
        return QIcon(":/misc/qt/icons/warning.ico");

    switch (busKind(bus)) {
        case KindScsi:
            return QIcon(":/settings/qt/icons/scsi_controllers.ico");
        case KindFdc:
            return QIcon(":/settings/qt/icons/floppy_tab.ico");
        case KindLpt:
            return QIcon(":/settings/qt/icons/parallel_ports.ico");
        case KindInterface:
            return QIcon(":/settings/qt/icons/cdrom.ico");
        default:
            return QIcon(":/settings/qt/icons/storage_controllers.ico");
    }
}

/**
 * @brief Names each drive's bus and channel again, from the bus and channel
 *        kept with it in column 0.
 *
 * Who has an IDE channel may have changed.
 */
void
Harddrives::refreshBusNames(QAbstractItemModel *model)
{
    for (int row = 0; row < model->rowCount(); row++) {
        const auto idx = model->index(row, 0);

        model->setData(idx, BusChannelName(idx.data(Qt::UserRole).toUInt(), idx.data(Qt::UserRole + 1).toUInt()));
    }
}

/**
 * @brief Opens a channel box's list as wide as its longest entry.
 *
 * The box keeps its width on the page; the owners' names in the list are
 * not cut short.
 */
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
