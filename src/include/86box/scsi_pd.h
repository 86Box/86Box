/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Phase-change Dual (PD) drive rewritable LUN implementation header.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#ifndef EMU_SCSI_PD_H
#define EMU_SCSI_PD_H

#define PD_SECTOR_SIZE   512
#define PD_650MB_SECTORS 1290240 /* 630 MiB = 630 * 64 * 32 * 512 bytes */
#define PD_MAX_SECTORS   2097152 /* 1 GiB max raw PD cartridge image */

/* Also the values of scsi_cdrom_t.active_lun: the LUN the last command went to. */
enum {
    PD_ROLE_CD      = 0,
    PD_ROLE_PD      = 1,
    PD_ROLE_INVALID = 2
};

#ifdef __cplusplus
extern "C" {
#endif

#ifdef EMU_SCSI_CDROM_H
extern void   *scsi_pd_init(scsi_cdrom_t *parent);
extern void    scsi_pd_reset(void *priv);
extern void    scsi_pd_close(void *priv);

extern int     scsi_pd_resolve_role(scsi_cdrom_t *parent, const uint8_t *cdb);
extern void    scsi_pd_command(scsi_cdrom_t *parent, const uint8_t *cdb, int32_t *BufLen);
extern void    scsi_pd_handle_invalid_lun(scsi_cdrom_t *parent, const uint8_t *cdb, int32_t *BufLen);
extern uint8_t scsi_pd_phase_data_out(scsi_cdrom_t *parent);
extern void    scsi_pd_command_stop(scsi_cdrom_t *parent);
extern void    scsi_pd_request_sense_for_scsi(scsi_cdrom_t *parent, uint8_t *buffer, uint8_t alloc_length);
extern void    scsi_pd_bus_master_error(scsi_cdrom_t *parent);

extern int     scsi_pd_is_prevented(void *priv);
extern void    scsi_pd_set_one_lun(scsi_cdrom_t *parent, uint8_t one_lun);
#endif

extern int     scsi_pd_load_drive(cdrom_t *drv, const char *fn);
extern void    scsi_pd_unload_drive(cdrom_t *drv);

#ifdef __cplusplus
}
#endif

#endif /* EMU_SCSI_PD_H */
