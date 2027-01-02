/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common code to handle all sorts of hard disk images.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2017-2019 Fred N. van Kempen.
 */
#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/ui.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/hdd.h>
#include <86box/lpt.h>
#include <86box/cdrom.h>
#include <86box/scsi_device.h>
#include <86box/scsi_tape.h>
#include <86box/video.h>
#include <86box/hdd_audio.h>
#ifdef PHYSICAL_STORAGE
#    include <86box/storage_physics.h>
#endif
#include "cpu.h"

hard_disk_t hdd[HDD_SLOTS];

int
hdd_init(void)
{
    /* Clear all global data. */
    memset(hdd, 0x00, sizeof(hdd));
    return 0;
}

int
hdd_string_to_bus(char *str, int cdrom)
{
    if (!strcmp(str, "none"))
        return HDD_BUS_DISABLED;

    if (!strcmp(str, "mfm") && !cdrom)
        return HDD_BUS_MFM;

    if (!strcmp(str, "sasi") && !cdrom)
        return HDD_BUS_SASI;

    if (!strcmp(str, "esdi") && !cdrom)
        return HDD_BUS_ESDI;

    if (!strcmp(str, "ide"))
        return HDD_BUS_IDE;

    if (!strcmp(str, "atapi"))
        return HDD_BUS_ATAPI;

    /* Reached through a parallel port bridge. */
    if (!strcmp(str, "lpt"))
        return HDD_BUS_LPT;

    if (!strcmp(str, "xta"))
        return HDD_BUS_XTA;

    if (!strcmp(str, "scsi"))
        return HDD_BUS_SCSI;

    if (!strcmp(str, "mitsumi") && cdrom)
        return CDROM_BUS_MITSUMI;

    if (!strcmp(str, "sony") && cdrom)
        return CDROM_BUS_SONY;

    if (!strcmp(str, "philips") && cdrom)
        return CDROM_BUS_PHILIPS;

    if (!strcmp(str, "philips_cm100") && cdrom)
        return CDROM_BUS_CM100;

    if (!strcmp(str, "hitachi") && cdrom)
        return CDROM_BUS_HITACHI;

    if (!strcmp(str, "mke") && cdrom)
        return CDROM_BUS_MKE;

    /* Removable-mode only: the QIC-117 tape buses. */
    if (!strcmp(str, "lpt") && cdrom)
        return TAPE_BUS_LPT;

    if (!strcmp(str, "fdc") && cdrom)
        return TAPE_BUS_FDC;

    return HDD_BUS_DISABLED;
}

char *
hdd_bus_to_string(int bus, int cdrom)
{
    char *s = "none";

    switch (bus) {
        default:
        case HDD_BUS_DISABLED:
            break;

        case HDD_BUS_MFM:
            if (!cdrom)
                s = "mfm";
            break;

        case HDD_BUS_SASI:
            if (!cdrom)
                s = "sasi";
            break;

        case HDD_BUS_XTA:
            s = "xta";
            break;

        case HDD_BUS_ESDI:
            if (!cdrom)
                s = "esdi";
            break;

        case HDD_BUS_IDE:
            s = "ide";
            break;

        case HDD_BUS_ATAPI:
            s = "atapi";
            break;

        case HDD_BUS_SCSI:
            s = "scsi";
            break;

        case CDROM_BUS_MITSUMI:
            if (cdrom)
                s = "mitsumi";
            break;

        case CDROM_BUS_PHILIPS:
            if (cdrom)
                s = "philips";
            break;

        case CDROM_BUS_SONY:
            if (cdrom)
                s = "sony";
            break;

        case CDROM_BUS_CM100:
            if (cdrom)
                s = "philips_cm100";
            break;

        case CDROM_BUS_HITACHI:
            if (cdrom)
                s = "hitachi";
            break;

        case CDROM_BUS_MKE:
            if (cdrom)
                s = "mke";
            break;

        /* Removable-mode only: the QIC-117 tape buses. */
        case HDD_BUS_LPT:
            s = "lpt";
            break;

        case TAPE_BUS_FDC:
            if (cdrom)
                s = "fdc";
            break;
    }

    return s;
}

int
hdd_is_valid(int c)
{
    if (hdd[c].bus_type == HDD_BUS_DISABLED)
        return 0;

    if (strlen(hdd[c].fn) == 0)
        return 0;

    if ((hdd[c].tracks == 0) || (hdd[c].hpc == 0) || (hdd[c].spt == 0))
        return 0;

    return 1;
}

#ifdef PHYSICAL_STORAGE
static unsigned
drive_id_for_timing(const hard_disk_t *drive)
{
    for (unsigned i = 0; i < HDD_NUM; ++i)
        if (drive == &hdd[i]) return i;
    return HDD_NUM;
}
#endif

double
hdd_seek_get_time(hard_disk_t *hdd, uint32_t dst_addr, uint8_t operation, uint8_t continuous, double max_seek_time)
{
    if (!hdd->speed_preset)
        return HDD_OVERHEAD_TIME;

    const hdd_zone_t *zone = NULL;
    if (hdd->num_zones <= 0) {
#ifdef DO_FATAL
        fatal("hdd_seek_get_time(): hdd->num_zones < 0)\n");
        return 0.0;
#else
        return 1000.0;
#endif
    }
    for (uint32_t i = 0; i < hdd->num_zones; i++) {
        zone = &hdd->zones[i];
        if (zone->end_sector >= dst_addr)
            break;
    }

    double continuous_times[2][2] = {
        {hdd->head_switch_usec,   hdd->cyl_switch_usec  },
        { zone->sector_time_usec, zone->sector_time_usec}
    };
    double times[2] = { HDD_OVERHEAD_TIME, hdd->avg_rotation_lat_usec };

    uint32_t new_track     = zone->start_track + ((dst_addr - zone->start_sector) / zone->sectors_per_track);
    uint32_t new_cylinder  = new_track / hdd->phy_heads;
    uint32_t cylinder_diff = abs((int) hdd->cur_cylinder - (int) new_cylinder);

    bool sequential = dst_addr == hdd->cur_addr + 1;
    continuous      = continuous && sequential;

    double seek_time = 0.0;
    if (continuous)
        seek_time = continuous_times[new_track == hdd->cur_track][!!cylinder_diff];
    else {
        if (!cylinder_diff)
            seek_time = times[operation != HDD_OP_SEEK];
        else {
            seek_time = hdd->cyl_switch_usec + (hdd->full_stroke_usec * (double) cylinder_diff / (double) hdd->phy_cyl) + ((operation != HDD_OP_SEEK) * hdd->avg_rotation_lat_usec);
        }
    }

#ifdef PHYSICAL_STORAGE
    /* Issue motion on a physical cache miss, a cylinder crossing or a
     * controller SEEK. Cache hits never arrive here. Keep the existing
     * sector and bus delays, replacing only the radial travel term. */
    if ((!continuous || cylinder_diff) && hdd->phy_cyl > 1) {
        const unsigned id = drive_id_for_timing(hdd);
        if (id < HDD_NUM) {
            const unsigned gate = operation == HDD_OP_SEEK ? 0 : operation == HDD_OP_WRITE ? 2 : 1;
            const double other = continuous ? 0 : times[operation != HDD_OP_SEEK];
            uint32_t spt = (!continuous && gate) ? zone->sectors_per_track : 0;
            uint32_t sector = spt ? (dst_addr-zone->start_sector)%spt : 0;
            const double access = storage_physics_access(id,(double)new_cylinder/(hdd->phy_cyl-1),
                                                          gate,max_seek_time,other,sector,spt);
            if (access >= 0) seek_time = access;
        }
    }
#endif
    if (!max_seek_time || seek_time <= max_seek_time) {
#ifndef PHYSICAL_STORAGE
        if (new_cylinder != hdd->cur_cylinder)
            hdd_audio_seek(hdd, new_cylinder);
#endif

        hdd->cur_addr     = dst_addr;
        hdd->cur_track    = new_track;
        hdd->cur_cylinder = new_cylinder;
    }

    return seek_time;
}

/* Uncached media access. Zero means keep the controller's untimed path.
   The controller owns the transfer handshake; the drive owns head motion. */
double
hdd_timing(int id, uint32_t lba, unsigned sectors, uint8_t operation, uint8_t continuous)
{
    hard_disk_t *hd = &hdd[id];

    if (hd->speed_preset) {
        double usec = hdd_seek_get_time(hd, lba, operation, continuous, 0.0);
        for (unsigned i = 1; i < sectors; i++)
            usec += hdd_seek_get_time(hd, lba + i, operation, 1, 0.0);
        return usec;
    }

    /* Explicit seeks can still move the heads with timing disabled. */
    if (operation == HDD_OP_SEEK) {
        uint32_t cylinder = lba / (hd->hpc * hd->spt);
        hdd_audio_seek(hd, cylinder);
        hd->cur_cylinder = cylinder;
    }
    return 0.0;
}

static void
hdd_readahead_update(hard_disk_t *hdd)
{
    uint64_t elapsed_cycles;
    double   elapsed_us;
    double   seek_time;
    int32_t  max_read_ahead;
    uint32_t space_needed;

    hdd_cache_t *cache = &hdd->cache;
    if (cache->ra_ongoing) {
        hdd_cache_seg_t *segment = &cache->segments[cache->ra_segment];

        if (tsc < cache->ra_start_time) return;
        elapsed_cycles = tsc - cache->ra_start_time;
        elapsed_us     = (double) elapsed_cycles / cpuclock * 1000000.0;
        /* Do not overwrite data not yet read by host */
        max_read_ahead = (segment->host_addr + cache->segment_size) - segment->ra_addr;

        seek_time = 0.0;

        for (int32_t i = 0; i < max_read_ahead; i++) {
            seek_time += hdd_seek_get_time(hdd, segment->ra_addr, HDD_OP_READ, 1, elapsed_us - seek_time);
            if (seek_time > elapsed_us)
                break;

            segment->ra_addr++;
        }

        if (segment->ra_addr > segment->lba_addr + cache->segment_size) {
            space_needed = segment->ra_addr - (segment->lba_addr + cache->segment_size);
            segment->lba_addr += space_needed;
        }
    }
}

static double
hdd_writecache_flush(hard_disk_t *hdd)
{
    double seek_time = 0.0;

    while (hdd->cache.write_pending) {
        seek_time += hdd_seek_get_time(hdd, hdd->cache.write_addr, HDD_OP_WRITE, 1, 0);
        hdd->cache.write_addr++;
        hdd->cache.write_pending--;
    }

    return seek_time;
}

static void
hdd_writecache_update(hard_disk_t *hdd)
{
    uint64_t elapsed_cycles;
    double   elapsed_us;
    double   seek_time;

    if (hdd->cache.write_pending) {
        if (tsc < hdd->cache.write_start_time) return;
        elapsed_cycles = tsc - hdd->cache.write_start_time;
        elapsed_us     = (double) elapsed_cycles / cpuclock * 1000000.0;
        seek_time      = 0.0;

        while (hdd->cache.write_pending) {
            seek_time += hdd_seek_get_time(hdd, hdd->cache.write_addr, HDD_OP_WRITE, 1, elapsed_us - seek_time);
            if (seek_time > elapsed_us)
                break;

            hdd->cache.write_addr++;
            hdd->cache.write_pending--;
        }
    }
}

#ifdef PHYSICAL_STORAGE
static void
physical_disk_event(const hard_disk_t *drive, uint32_t addr, uint32_t len, unsigned gate)
{
    const double sectors = (double) drive->tracks * drive->spt * drive->hpc;
    if (!len || !sectors || drive->speed_preset)
        return;

    /* Some controllers don't populate id. Include only physical HDD slots. */
    for (unsigned i = 0; i < HDD_NUM; ++i) {
        if (&hdd[i] == drive) {
            storage_physics_hdd(i, drive->bus_type == HDD_BUS_MFM, drive->rpm,
                                addr / sectors, gate);
            break;
        }
    }
}
#endif

#ifdef PHYSICAL_STORAGE
/* VERIFY and FORMAT TRACK must traverse the actual medium. Neither is
 * an ordinary cacheable host transfer. Image I/O stays in the controller. */
double
hdd_timing_surface(hard_disk_t *drive, uint32_t addr, uint32_t len, int format)
{
    if (!len) return HDD_OVERHEAD_TIME;
    if (!drive->speed_preset) {
        physical_disk_event(drive,addr,len,format ? 2 : 1);
        return HDD_OVERHEAD_TIME;
    }
    drive->cache.ra_ongoing=0;
    hdd_writecache_update(drive);
    double us=hdd_writecache_flush(drive);
    if (format) {
        for (unsigned i=0;i<drive->cache.num_segments;++i)
            drive->cache.segments[i].valid=0;
    }
    for (uint32_t i=0;i<len;++i)
        us+=hdd_seek_get_time(drive,addr+i,format ? HDD_OP_WRITE : HDD_OP_READ,1,0);
    return us;
}
#endif

double
hdd_timing_write(hard_disk_t *hdd, uint32_t addr, uint32_t len)
{
#ifdef PHYSICAL_STORAGE
    physical_disk_event(hdd, addr, len, 2);
#endif
    double   seek_time = 0.0;
    uint32_t flush_needed;

    if (!hdd->speed_preset)
        return HDD_OVERHEAD_TIME;

    hdd_readahead_update(hdd);
    hdd_writecache_update(hdd);

    hdd->cache.ra_ongoing = 0;

    if (hdd->cache.write_pending && (addr != (hdd->cache.write_addr + hdd->cache.write_pending))) {
        /* New request is not sequential to existing cache, need to flush it */
        seek_time += hdd_writecache_flush(hdd);
    }

    if (!hdd->cache.write_pending) {
        /* Cache is empty */
        hdd->cache.write_addr = addr;
    }

    hdd->cache.write_pending += len;
    if (hdd->cache.write_pending > hdd->cache.write_size) {
        /* If request is bigger than free cache, flush some data first */
        flush_needed = hdd->cache.write_pending - hdd->cache.write_size;
        for (uint32_t i = 0; i < flush_needed; i++) {
            seek_time += hdd_seek_get_time(hdd, hdd->cache.write_addr, HDD_OP_WRITE, 1, 0);
            hdd->cache.write_addr++;
            hdd->cache.write_pending--;
        }
    }

    hdd->cache.write_start_time = tsc + (uint64_t) (seek_time * cpuclock / 1000000.0);

    return seek_time;
}

double
hdd_timing_read(hard_disk_t *hdd, uint32_t addr, uint32_t len)
{
#ifdef PHYSICAL_STORAGE
    physical_disk_event(hdd, addr, len, 1);
#endif
    double seek_time = 0.0;

    if (!hdd->speed_preset)
        return HDD_OVERHEAD_TIME;

    hdd_readahead_update(hdd);
    hdd_writecache_update(hdd);

    seek_time += hdd_writecache_flush(hdd);

    hdd_cache_t     *cache      = &hdd->cache;
    hdd_cache_seg_t *active_seg = &cache->segments[0];

    for (uint32_t i = 0; i < cache->num_segments; i++) {
        hdd_cache_seg_t *segment = &cache->segments[i];
        if (!segment->valid) {
            active_seg = segment;
            continue;
        }

        if (segment->lba_addr <= addr && (segment->lba_addr + cache->segment_size) >= addr) {
            /* Cache HIT */
            segment->host_addr = addr;
            active_seg         = segment;
            if (addr + len > segment->ra_addr) {
                uint32_t need_read = (addr + len) - segment->ra_addr;
                for (uint32_t j = 0; j < need_read; j++) {
                    seek_time += hdd_seek_get_time(hdd, segment->ra_addr, HDD_OP_READ, 1, 0.0);
                    segment->ra_addr++;
                }
            }
            if (addr + len > segment->lba_addr + cache->segment_size) {
                /* Need to erase some previously cached data */
                uint32_t space_needed = (addr + len) - (segment->lba_addr + cache->segment_size);
                segment->lba_addr += space_needed;
            }
            goto update_lru;
        } else {
            if (segment->lru > active_seg->lru)
                active_seg = segment;
        }
    }

    /* Cache MISS */
    active_seg->lba_addr  = addr;
    active_seg->valid     = 1;
    active_seg->host_addr = addr;
    active_seg->ra_addr   = addr;

    for (uint32_t i = 0; i < len; i++) {
        seek_time += hdd_seek_get_time(hdd, active_seg->ra_addr, HDD_OP_READ, i != 0, 0.0);
        active_seg->ra_addr++;
    }

update_lru:
    for (uint32_t i = 0; i < cache->num_segments; i++)
        cache->segments[i].lru++;

    active_seg->lru = 0;

    cache->ra_ongoing    = 1;
    cache->ra_segment    = active_seg->id;
    cache->ra_start_time = tsc + (uint64_t) (seek_time * cpuclock / 1000000.0);

    return seek_time;
}

static void
hdd_cache_init(hard_disk_t *hdd)
{
    hdd_cache_t *cache = &hdd->cache;

    cache->ra_segment    = 0;
    cache->ra_ongoing    = 0;
    cache->ra_start_time = 0;

    for (uint32_t i = 0; i < cache->num_segments; i++) {
        cache->segments[i].valid     = 0;
        cache->segments[i].lru       = 0;
        cache->segments[i].id        = i;
        cache->segments[i].ra_addr   = 0;
        cache->segments[i].host_addr = 0;
    }
}

static void
hdd_zones_init(hard_disk_t *hdd)
{
    uint32_t    lba = 0;
    uint32_t    track = 0;
    uint32_t    tracks;
    double      revolution_usec = 60.0 / (double) hdd->rpm * 1000000.0;
    hdd_zone_t *zone;

    for (uint32_t i = 0; i < hdd->num_zones; i++) {
        zone                   = &hdd->zones[i];
        zone->start_sector     = lba;
        zone->start_track      = track;
        zone->sector_time_usec = revolution_usec / (double) zone->sectors_per_track;
        tracks                 = zone->cylinders * hdd->phy_heads;
        lba += tracks * zone->sectors_per_track;
        zone->end_sector = lba - 1;
        track += tracks - 1;
    }
}

int
hdd_preset_get_num(void)
{
    return hdd_speed_presets_num;
}

const hdd_preset_t *
hdd_preset_get(int preset)
{
    if (preset < 0 || preset >= hdd_speed_presets_num)
        return NULL;
    return &hdd_speed_presets[preset];
}

const char *
hdd_preset_getname(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->name : NULL;
}

const char *
hdd_preset_get_internal_name(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->internal_name : NULL;
}

uint32_t
hdd_preset_get_rpm(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->rpm : 0;
}

uint32_t
hdd_preset_get_tracks(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->tracks : 0;
}

uint32_t
hdd_preset_get_hpc(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->hpc : 0;
}

uint32_t
hdd_preset_get_spt(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive ? drive->spt : 0;
}

int
hdd_preset_get_from_internal_name(const char *s)
{
    for (int i = 0; i < hdd_speed_presets_num; i++) {
        if (!strcmp(hdd_speed_presets[i].internal_name, s))
            return i;
    }

    return 0;
}

int
hdd_preset_is_generic(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive && drive->generic;
}

int
hdd_preset_is_nec_scsi1(int preset)
{
    const hdd_preset_t *drive = hdd_preset_get(preset);
    return drive && (drive->scsi_std == 1) && drive->vendor && !strcmp(drive->vendor, "NEC");
}

int
hdd_preset_default_nec_scsi1(void)
{
    for (int i = 0; i < hdd_preset_get_num(); i++) {
        if (hdd_preset_is_nec_scsi1(i))
            return i;
    }

    return 0;
}

/* The BIOSes of these cards hang if the vendor of a hard disk is not "NEC". */
int
hdd_scsi_controller_requires_nec_scsi1(const char *controller_internal_name)
{
    return (controller_internal_name != NULL) &&
           (!strcmp(controller_internal_name, "pc9801_55_scsi") || !strcmp(controller_internal_name, "pc9801da_37_scsi"));
}

/* The PC-9801-92 takes any drive. Its BIOS uses the geometry of the drive if
   mode pages 1, 3 and 4 are at the offsets that it expects, which only the NEC
   models do here. Otherwise it uses 8 heads and 32 sectors. */
int
hdd_scsi_controller_prefers_nec_scsi1(const char *controller_internal_name)
{
    return hdd_scsi_controller_requires_nec_scsi1(controller_internal_name) ||
           ((controller_internal_name != NULL) && !strcmp(controller_internal_name, "pc9801_92_scsi"));
}

int
hdd_preset_allowed_for_scsi_controller(int preset, const char *controller_internal_name)
{
    if (hdd_scsi_controller_requires_nec_scsi1(controller_internal_name))
        return hdd_preset_is_nec_scsi1(preset);

    return (preset >= 0) && (preset < hdd_preset_get_num());
}

int
hdd_preset_resolve_for_scsi_controller(int preset, const char *controller_internal_name)
{
    if (hdd_preset_allowed_for_scsi_controller(preset, controller_internal_name))
        return preset;

    return hdd_scsi_controller_requires_nec_scsi1(controller_internal_name) ? hdd_preset_default_nec_scsi1() : 0;
}

void
hdd_preset_apply(int hdd_id)
{
    hard_disk_t *hd = &hdd[hdd_id];
    double       revolution_usec;
    double       zone_percent;
    uint32_t     disk_sectors;
    uint32_t     sectors_per_surface;
    uint32_t     cylinders;
    uint32_t     cylinders_per_zone;
    uint32_t     total_sectors = 0;
    uint32_t     spt;
    uint32_t     zone_sectors;

    if (hd->speed_preset >= (uint32_t) hdd_preset_get_num())
        hd->speed_preset = 0;

    const hdd_preset_t *preset = &hdd_speed_presets[hd->speed_preset];

    hd->cache.num_segments = preset->rcache_num_seg;
    hd->cache.segment_size = preset->rcache_seg_size;
    hd->max_multiple_block = preset->max_multiple;
    hd->vendor  = preset->vendor;
    hd->model   = preset->model;
    hd->version = preset->version;
    if (hdd_preset_is_generic(hd->speed_preset)) {
        if (hd->custom_vendor[0])
            hd->vendor = hd->custom_vendor;
        if (hd->custom_model[0])
            hd->model = hd->custom_model;
        if (hd->custom_version[0])
            hd->version = hd->custom_version;
    }

    if (!hd->speed_preset)
        return;

    hd->phy_heads = preset->heads;
    hd->rpm       = preset->rpm;

    revolution_usec           = 60.0 / (double) hd->rpm * 1000000.0;
    hd->avg_rotation_lat_usec = revolution_usec / 2;
    hd->full_stroke_usec      = preset->full_stroke_ms * 1000;
    hd->head_switch_usec      = preset->track_seek_ms * 1000;
    hd->cyl_switch_usec       = preset->track_seek_ms * 1000;

    hd->cache.write_size = 64;

    disk_sectors        = hd->tracks * hd->hpc * hd->spt;
    sectors_per_surface = (uint32_t) ceil((double) disk_sectors / (double) hd->phy_heads);
    cylinders           = (uint32_t) ceil((double) sectors_per_surface / (double) preset->avg_spt);
    if (cylinders == 0)
        cylinders = 1;
    hd->phy_cyl         = cylinders;
    uint32_t num_zones  = (cylinders < preset->zones) ? cylinders : preset->zones;
    hd->num_zones       = num_zones;
    cylinders_per_zone  = cylinders / num_zones;

    for (uint32_t i = 0; i < num_zones; i++) {
        zone_percent = i * 100 / (double) num_zones;

        if (i < num_zones - 1) {
            /* Function for realistic zone sector density */
            double spt_percent = -0.00341684 * pow(zone_percent, 2) - 0.175811 * zone_percent + 118.48;
            spt                = (uint32_t) ceil((double) preset->avg_spt * spt_percent / 100);
        } else {
            uint32_t rem_sectors = (disk_sectors > total_sectors) ? (disk_sectors - total_sectors) : 1;
            spt                  = (uint32_t) ceil((double) rem_sectors / (double) (cylinders_per_zone * preset->heads));
        }

        zone_sectors = spt * cylinders_per_zone * preset->heads;
        total_sectors += zone_sectors;

        hd->zones[i].cylinders         = cylinders_per_zone;
        hd->zones[i].sectors_per_track = spt;
    }

    hdd_zones_init(hd);
    hdd_cache_init(hd);
}

int
hdd_image_load_with_preset(int id)
{
    if (!hdd_image_load(id))
        return 0;

    /* Image metadata can override the configured geometry. */
    hdd_preset_apply(id);
    return 1;
}

void
hdd_preset_apply_for_scsi_controller(int hdd_id, const char *controller_internal_name)
{
    hard_disk_t *hd = &hdd[hdd_id];

    hd->speed_preset = (uint32_t) hdd_preset_resolve_for_scsi_controller((int) hd->speed_preset,
                                                                         controller_internal_name);
    hdd_preset_apply(hdd_id);
}

/* The bridges a hard disk on bus LPT can sit behind, by HDD_LPT_*. */
static const struct {
    const char     *internal_name;
    const char     *name;
    const device_t *device;
} hdd_lpt_bridges[HDD_LPT_BRIDGES] = {
    { "on26", "OnSpec 90c26", &lpt_on26_device },
    { "epat", "Shuttle EPAT", &lpt_epat_device },
    { "epia", "Shuttle EPIA", &lpt_epia_device },
    { "bpck", "MicroSolutions BackPack", &lpt_bpck_device },
    { "frpw", "Freecom Power", &lpt_frpw_device },
    { "friq", "Freecom IQ", &lpt_friq_device }
};

/* Whether a CD-ROM drive on bus LPT can sit behind the bridge: the EPAT
   model drives a removable disk of its own instead. */
int
cdrom_lpt_bridge_valid(int bridge)
{
    return (bridge >= 0) && (bridge < HDD_LPT_BRIDGES) && (bridge != HDD_LPT_EPAT);
}

static int
hdd_lpt_bridge_valid(int bridge)
{
    return ((bridge >= 0) && (bridge < HDD_LPT_BRIDGES)) ? bridge : HDD_LPT_ON26;
}

const device_t *
hdd_lpt_bridge_device(int bridge)
{
    return hdd_lpt_bridges[hdd_lpt_bridge_valid(bridge)].device;
}

const char *
hdd_lpt_bridge_get_internal_name(int bridge)
{
    return hdd_lpt_bridges[hdd_lpt_bridge_valid(bridge)].internal_name;
}

const char *
hdd_lpt_bridge_get_name(int bridge)
{
    return hdd_lpt_bridges[hdd_lpt_bridge_valid(bridge)].name;
}

int
hdd_lpt_bridge_get_from_internal_name(const char *s)
{
    for (int i = 0; i < HDD_LPT_BRIDGES; i++) {
        if (!strcmp(hdd_lpt_bridges[i].internal_name, s))
            return i;
    }

    return HDD_LPT_ON26;
}
