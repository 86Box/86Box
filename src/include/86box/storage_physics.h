/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef EMU_STORAGE_PHYSICS_H
#define EMU_STORAGE_PHYSICS_H
#include <stdint.h>
extern unsigned storage_case;
extern int fan_cpu_rpm, fan_psu_rpm, fan_case_rpm, fan_control;
extern const char *fan_models[3];
enum { FAN_RPM_MAX = 8000 };
enum { FAN_AUTO, FAN_THERMISTOR, FAN_MOTHERBOARD, FAN_FIXED };
const char *storage_case_name(unsigned index);
void storage_case_load(const char *name);
/* Emulation-thread adapter. The clock pointer belongs to sound_source. */
void storage_physics_start(const int *clock);
void storage_physics_sample_cpu(uint32_t address);
void storage_physics_mount_speaker(void *source);
void storage_physics_select(unsigned id, int hard_disk, const char *name);
void storage_physics_scsi_select(unsigned id, const char *preset);
void storage_physics_hdd_motor(unsigned id, int start);
void storage_physics_scsi_motor(unsigned id, int start);
unsigned storage_physics_scsi_sense(unsigned id);
/* Called while the VM is stopped for a hardware configuration change. */
void storage_physics_restart_fans_on_reset(void);
void storage_physics_preserve_motors(void);
int storage_physics_coasting(void);
int storage_cpu_fan_supported(uint32_t package);
const struct ps_fan_profile *storage_cpu_builtin_fan(const char *family);
int storage_fan_rpm(unsigned role);
int sound_coast_tick(void);
void storage_physics_bind_hdd(unsigned id, const char *path, unsigned bus, unsigned preset,
                              unsigned profile, unsigned rpm);
void storage_physics_release_hdds(void);
void storage_physics_close(void);
void storage_physics_mix(int32_t *buffer, uint16_t frames, void *priv);
void storage_physics_pulse(unsigned id, int direction);
void storage_physics_fdd(unsigned id, int large, int max_track, int motor, int rpm, int track, unsigned gate);
struct ps_floppy_flux;
int storage_physics_fdd_flux(unsigned id, struct ps_floppy_flux *out);
/* Mechanical completion times in emulated microseconds. A swap includes
   the remaining eject stroke before insertion can start. */
uint32_t storage_physics_fdd_media(unsigned id, int large, int max_track, int motor, int rpm, int track, int inserted);
double storage_physics_optical_tray(unsigned id, int open, int loaded, int dvd, int max_speed, unsigned tracks);
double storage_physics_optical_tray_remaining(unsigned id);
void storage_physics_hdd(unsigned id, int stepper, unsigned rpm, double position, unsigned gate);
int storage_physics_sectors(unsigned id, unsigned heads, unsigned spt, unsigned tracks,
                            uint32_t first, uint32_t count, uint8_t *data, int write,
                            const char *image, int read_only, int create_86d);
void storage_physics_unmount(unsigned id);
int storage_track_mode(void);
int storage_track_attached(unsigned id);
int storage_track_fault(unsigned id);
void storage_track_controller(unsigned id,int precomp);
double storage_track_delay(unsigned id,uint32_t lba,double after);
void storage_physics_travel(unsigned id, int preset, uint32_t cylinders, double adjacent_us, double full_us);
/* Active-high drive pins. An unavailable mechanism leaves the adapter
 * unchanged. The caller must handle absent units separately. */
enum { STORAGE_DRDY = 0x40, STORAGE_DSC = 0x10, STORAGE_BOTH = STORAGE_DRDY | STORAGE_DSC };
uint8_t storage_physics_hdd_lines(unsigned id);
/* Preserve BUSY, DRQ, ERR and controller-specific status suppression. */
static inline uint8_t storage_physics_hdd_status(unsigned id, uint8_t status)
{
    if (!(status & STORAGE_BOTH))return status;
    uint8_t lines=storage_physics_hdd_lines(id);
    return (status & (~STORAGE_BOTH | lines)) | (lines & 2);
}
double storage_physics_seek(unsigned id, double position, unsigned gate, double budget, double overhead);
double storage_physics_access(unsigned id,double position,unsigned gate,double budget,
                              double overhead,uint32_t sector,uint32_t spt);
struct ide_s;
int storage_physics_atapi_pending(struct ide_s *ide);
int storage_physics_optical_busy(unsigned id);
int storage_physics_optical_read_speed(unsigned id, int requested);
double storage_physics_optical_wait(unsigned id);
void storage_physics_optical(unsigned id, int dvd, uint32_t lba, uint32_t sectors, unsigned gate, int speed);
void storage_physics_eject(unsigned id);
#endif
