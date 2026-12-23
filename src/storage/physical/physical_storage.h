/* SPDX-License-Identifier: GPL-2.0-or-later
 * One owner thread per drive. Time is emulated. ps_state.frame counts
 * output frames even when the internal solver has a different rate.
 * Public ABI has no UI, platform, allocator or 86Box dependencies. */
#ifndef PHYSICAL_STORAGE_H
#define PHYSICAL_STORAGE_H
#include <stdint.h>
#if defined(_WIN32) && defined(PS_BUILD)
# define PS_API __declspec(dllexport)
#elif defined(_WIN32) && !defined(PS_STATIC)
# define PS_API __declspec(dllimport)
#elif defined(__GNUC__)
# define PS_API __attribute__((visibility("default")))
#else
# define PS_API
#endif
#ifdef __cplusplus
extern "C" {
#endif

#define PS_ABI_VERSION 6u
enum ps_kind { PS_FLOPPY_35, PS_FLOPPY_525, PS_HDD, PS_ST506, PS_ZIP, PS_MO, PS_CD, PS_DVD, PS_KIND_COUNT };
enum ps_fidelity { PS_REALTIME, PS_DETAILED };
enum ps_fault { PS_FAULT_BEARING=1, PS_FAULT_RUB=2, PS_FAULT_STALL=4, PS_FAULT_SUPPLY=8, PS_FAULT_TRACKING=16, PS_FAULT_TRK0=32, PS_FAULT_FOCUS=64 };
/* C++ shares the tag namespace with the ps_gate write-field typedef. */
#ifdef __cplusplus
enum ps_gate_mode { PS_IDLE, PS_READ, PS_WRITE };
#else
enum ps_gate { PS_IDLE, PS_READ, PS_WRITE };
#endif
enum ps_read_status { PS_READ_NONE, PS_READ_WAIT, PS_READ_OUT, PS_READ_RETURN,
                      PS_READ_OK, PS_READ_UNCORRECTABLE, PS_READ_TIMEOUT, PS_READ_CANCELLED };
/* Opt-in one-sector test. phase is a fraction of a turn. failures counts
 * unreadable passes before success, UINT32_MAX means a persistent defect.
 * excursion is a distance in tracks, zero requests a pure rotational retry. */
typedef struct ps_read_request {
    double position, phase;
    uint32_t failures, retries, excursion;
    double step_us, timeout_s;
} ps_read_request;
typedef struct ps_drive ps_drive;
/* Mechanical media changes. Empty close is optical-only. The drive
 * starts seated for compatibility with images mounted before power-on. */
enum ps_load_action { PS_EJECT, PS_INSERT, PS_CLOSE_EMPTY, PS_EXCHANGE };
typedef struct ps_load_state {
    double position, velocity, current, clamp, shutter, force;
    uint32_t closed, media, moving, braking, stalled;
} ps_load_state;
PS_API int ps_load_initial(ps_drive *drive,int closed,int media);
PS_API int ps_load_command(ps_drive *drive,unsigned action);
PS_API int ps_get_load(const ps_drive *drive,ps_load_state *state);
PS_API double ps_load_remaining_us(const ps_drive *drive);
typedef struct ps_config {
    uint32_t kind, sample_rate, seed, fidelity;
    double nominal_rpm, inertia, voltage; /* kg m^2, V */
    double mounting, wear, imbalance;     /* 0..1 */
    double max_current, max_velocity;     /* A, mm/s */
    double winding_r, winding_l, torque_constant, supply_r; /* ohm, H, Nm/A, ohm */
    double inner_mm, outer_mm, track_pitch_mm, pole_pairs;
    uint32_t profile; /* 0 is the generic mechanical family */
    double motor_exposure; /* 0..1, direct radiation outside the sealed HDA */
    uint32_t balls; /* zero selects the statistical rolling noise model */
    double ball_ratio, contact_angle; /* diameter / pitch diameter, radians */
    double wind_gain; /* 0..4, airflow radiation only */
} ps_config;
/* Automatic SCSI mechanisms. Start/stop with ps_access as for other HDDs.
 * The ST225N accepts the original boot ROM and marker-7 service track.
 * Supported 18LP drives accept the complete B227 load file with NULL,0
 * as the second image, or the extracted main and auxiliary payloads. */
enum ps_scsi_firmware { PS_SCSI_MODEL, PS_SCSI_8051, PS_SCSI_C166 };
enum ps_scsi_signal {
    PS_SCSI_MOTOR=1, PS_SCSI_POSITION=2, PS_SCSI_DRIVE_READY=4, PS_SCSI_HOST_SEEK=8
};
enum ps_scsi_phase { PS_SCSI_STOPPED, PS_SCSI_SPINUP, PS_SCSI_CALIBRATE, PS_SCSI_READY };
typedef struct ps_scsi_state {
    uint32_t phase, firmware, pc, pulses, overlay, fault;
    uint64_t cycles;
} ps_scsi_state;
PS_API ps_drive *ps_scsi_create(ps_config *config, const char *preset);
PS_API const char *ps_scsi_load_file(const ps_drive *drive, uint32_t *size);
PS_API uint32_t ps_scsi_signals(const ps_drive *drive);
/* B227 host dispatch, high word A030, low word A032. Zero before dispatch. */
PS_API uint32_t ps_scsi_last_seek(const ps_drive *drive);
PS_API int ps_scsi_load(ps_drive *drive, const uint8_t *rom, uint32_t size,
                        const uint8_t *overlay, uint32_t bytes);
PS_API int ps_get_scsi(const ps_drive *drive, ps_scsi_state *state);
typedef struct ps_state {
    double phase, rpm, target_rpm; /* turns [0,1), revolutions/min */
    double current, bus_voltage, duty, torque, load_torque, acceleration;
    double radius, velocity, actuator_current; /* mm, mm/s, A */
    double step_impulse, impact, head_load, read_gate, write_gate, contact, pole_pairs;
    uint64_t frame;
    uint32_t faults, locked;
    double winding_c, radial_error, focus_error, vibration;
    uint64_t revolutions;
    uint32_t steps, track_zero, seek_busy, equipment_check;
    double commutation_torque, breakaway_torque; /* N m, winding exchange and static friction */
    double cage_turn, ball_turn, bearing_force, rolling_drag;
    uint32_t read_status, read_attempts, read_failures;
} ps_state;
/* Optional optical diagnostics. Lens positions are relative to the sled. */
typedef struct ps_optical_state {
    double focus_um, tracking_um, focus_a, tracking_a;
    double focus_signal, tracking_signal, reflected, clock_error;
    double requested_rpm, speed_limit;
    uint32_t speed_stage; /* 0 stopped, 1 lead-in, 2/3 balance checks, 4 transfer */
    uint32_t focus_locked, tracking_locked, focus_sweeps, jumps, recoveries;
} ps_optical_state;
PS_API int ps_get_optical(const ps_drive *drive, ps_optical_state *state);
/* Select a nominal linear transfer multiplier for subsequent ps_access calls. */
PS_API int ps_optical_speed(ps_drive *drive, double multiple);
/* Number of track points in a newly mounted CD's lead-in. */
PS_API int ps_optical_toc(ps_drive *drive, unsigned tracks);
/* Complete lead-in blocks received since the last loss of lock. */
PS_API unsigned ps_optical_leadin_progress(const ps_drive *drive);
typedef struct ps_command {
    double rpm, radius_mm;           /* zero rpm means motor off */
    uint32_t gate, faults;
} ps_command;

PS_API uint32_t ps_version(void);
/* Case 0 is the open bench. Enumerate until NULL. Select by name before
 * rendering. Reset preserves selection and clears stored vibration.
 * The -room variants add interior and listening-space reflections.
 * PS_CASE_MUTED disables the acoustic observer for an individual drive.
 * It is not a selectable enclosure. Mechanical timing is unchanged. */
#define PS_CASE_MUTED "mute"
PS_API const char *ps_case_name(uint32_t index);
PS_API int ps_set_case(ps_drive *drive, const char *name);
PS_API int ps_defaults(ps_config *config, uint32_t kind, uint32_t rate);
/* Enumerate with IDs 1,2,... until NULL. Persist the name, not the index. */
PS_API const char *ps_profile_name(uint32_t id);
PS_API int ps_profile_config(ps_config *config, const char *name, uint32_t rate);
/* Stable values in .voice files. The drive controller is independent
 * of the user-visible voice ID and of the spindle brake circuit. */
enum ps_mfm_controller {
    PS_MFM_GENERIC = 0, PS_MFM_ST412, PS_MFM_ST225, PS_MFM_ST251,
    PS_MFM_M4020, PS_MFM_M8425, PS_MFM_CONTROLLER_COUNT
};

/* Custom acoustic voice parameters. Use ps_profile_voice() to inspect any
 * built-in profile or generic-* family, then ps_set_voice() on a drive. */
typedef struct ps_voice_spec {
    uint32_t kind;
    double rpm;
    double finish_mm, finish_gain;
    double hz[12], weight[12], decay_ms[12];
    double order[6], level[6];
    double motor, surface, step, slide;
    int32_t soft_carriage, index_recal, single_hall;
    int32_t quick_tray, slim_start;
    int32_t self_bias; /* Spindle drivers self-bias from back EMF on power loss. */
    uint32_t mfm_controller; /* enum ps_mfm_controller */
} ps_voice_spec;
PS_API int ps_profile_voice(const char *name, ps_voice_spec *out);
PS_API int ps_set_voice(ps_drive *drive, const ps_voice_spec *spec);
PS_API ps_drive *ps_create(const ps_config *config);
PS_API void ps_destroy(ps_drive *drive);
PS_API int ps_wind_gain(ps_drive *drive, double level);
PS_API void ps_reset(ps_drive *drive);
PS_API int ps_command_set(ps_drive *drive, const ps_command *command);
/* Optional rotary mechanism calibration, before the first frame.
 * The two seek times exclude sector latency and bus transfer. */
PS_API int ps_set_travel(ps_drive *drive, uint32_t cylinders, double adjacent_us, double full_us);
/* Forecast the first tracking lock without changing the live drive.
 * Returns microseconds or -1 on invalid input or failure to lock. */
PS_API double ps_seek_time_us(const ps_drive *drive, double position, uint32_t gate);
/* 18LP nonsequential I/O, including the angular wait and one sector.
 * Returns -1 for other drives or when the mechanism is unavailable. */
PS_API double ps_scsi_sector_us(const ps_drive *drive,double position,uint32_t gate,
                               uint32_t sector,uint32_t sectors_per_track);
PS_API int ps_get_state(const ps_drive *drive, ps_state *state);
/* Nanoseconds since reset, rounded down. ps_advance_ns accepts ST-506
 * family drives. It advances the same timeline as ps_render and discards
 * audio. A fractional 48 kHz tick carries to the next call. */
PS_API uint64_t ps_time_ns(const ps_drive *drive);
PS_API int ps_advance_ns(ps_drive *drive, uint32_t ns);
/* In-process snapshots include firmware, fractional time, audio and the
 * private support. Destroy snapshots with ps_destroy. Restore requires
 * the same drive kind and output rate. External media and shared support
 * objects are owned independently by the caller. */
PS_API ps_drive *ps_drive_clone(const ps_drive *drive);
PS_API int ps_drive_restore(ps_drive *drive, const ps_drive *snapshot);
/* Advance all domains together. mono may be NULL for silent stepping. */
PS_API void ps_render(ps_drive *drive, float *mono, uint32_t frames);
/* Cooling fans share the mechanical audio clock. Set any speed to zero
 * to omit that rotor. All disabled returns NULL. Both outputs are
 * additive, mono and optional. Submit the load before ps_surface_add. */
typedef struct ps_fans ps_fans;
enum ps_fan_role { PS_FAN_CPU, PS_FAN_PSU, PS_FAN_CASE, PS_FAN_COUNT };
/* Static catalog in the DLL. Width is the frame size. Zero blades
 * means the count is unverified. Only AC motors set line_hz. */
typedef struct ps_fan_profile {
    const char *id, *name;
    int rpm, width_mm, blades, line_hz;
} ps_fan_profile;
PS_API const ps_fan_profile *ps_fan_profile_at(unsigned role, unsigned index);
PS_API const ps_fan_profile *ps_fan_profile_find(unsigned role, const char *id);
/* Drawing dimensions in frame coordinates. Blade count includes estimates
 * where the mechanical profile has no verified count. */
enum ps_fan_mount {
    PS_MOUNT_SQUARE, PS_MOUNT_OPEN, PS_MOUNT_CLIP, PS_MOUNT_TAPE, PS_MOUNT_SLOT,
    PS_MOUNT_TWIN, PS_MOUNT_DUAL, PS_MOUNT_SPRITE, PS_MOUNT_COPPER, PS_MOUNT_SINK, PS_MOUNT_OPEN_BLACK
};
typedef struct ps_fan_appearance {
    enum ps_fan_mount mount;
    int blades;
    double hub_radius, screw_pitch;
    uint32_t badge_rgb;
} ps_fan_appearance;
PS_API const ps_fan_appearance *ps_fan_appearance_find(const char *id);
/* Optional IDs in role order select geometry. RPM stays explicit,
 * allowing the same fan to be operated below nominal speed. */
PS_API ps_fans *ps_fans_create_models(uint32_t rate, const char *case_name,
                                      int cpu_rpm, int psu_rpm, int case_rpm,
                                      const char *const ids[PS_FAN_COUNT]);
PS_API ps_fans *ps_fans_create(uint32_t rate, const char *case_name,
                               int cpu_rpm, int psu_rpm, int case_rpm);
/* At an audio block boundary, sample the primary rotor of each assembly
 * and advance the thermal network by elapsed guest time (seconds). */
typedef struct ps_cooling {
    float cpu_c, case_c;
    uint16_t rpm[PS_FAN_COUNT];
    uint8_t duty[PS_FAN_COUNT];
    unsigned enabled;
} ps_cooling;
PS_API void ps_fans_sample(const ps_fans *fans, ps_cooling *out);
/* Average heat sources in watts. The host supplies machine-specific
 * values at the control rate. The standalone API uses a reference PC. */
typedef struct ps_heat {
    float cpu_idle, cpu_active, chipset, graphics, disks;
} ps_heat;
PS_API void ps_fans_control_heat(ps_fans *fans, float seconds, float load, unsigned manual,
                                 const uint8_t duty[PS_FAN_COUNT], const ps_heat *heat);
PS_API void ps_fans_control(ps_fans *fans, float seconds, float load, unsigned manual,
                            const uint8_t duty[PS_FAN_COUNT]);
/* Transfer running motors and heat across a board reset at the same sample rate.
 * The caller still owns both objects and must destroy the previous one. */
PS_API void ps_fans_resume(ps_fans *fans, ps_fans *previous);
PS_API void ps_fans_power_cut(ps_fans *fans);
PS_API void ps_fans_destroy(ps_fans *fans);
PS_API void ps_fans_render(ps_fans *fans, float *mix, float *load, uint32_t frames);

/* Coupled cases. ps_render includes a private support for a single drive.
 * For multiple drives use ps_render_load throughout, sum the signed mount
 * loads at matching sample times and call ps_surface_add once on the mix.
 * Use a zero load during silence. No device or process-global state. */
typedef struct ps_surface ps_surface;
PS_API ps_surface *ps_surface_create(uint32_t rate, const char *case_name);
PS_API void ps_surface_destroy(ps_surface *s);
PS_API void ps_render_load(ps_drive *drive, float *mono, float *load, uint32_t frames);
PS_API void ps_surface_add(ps_surface *s, float *mix, const float *load, uint32_t frames);
/* Select the speaker's acoustic paths once, before rendering.
 * An unknown or NULL profile restores the original mixed path. */
PS_API void ps_surface_speaker_mount(ps_surface *s, const char *profile);
/* Feed the emulated PC speaker before ps_surface_add. Input samples
 * use 86Box mixer units (32768 full scale). NULL input drains the tail.
 * Adds airborne pressure to mix and basket reaction to load. */
PS_API void ps_surface_speaker(ps_surface *s, float *mix, float *load,
                               const int32_t *stereo, uint32_t frames);
PS_API int ps_read_start(ps_drive *drive, const ps_read_request *request);
/* Convenience command for image-backed devices. position = 0..1 from first
 * to last logical address. Optical drives map it to spiral area and CLV. */
PS_API int ps_access(ps_drive *drive, double position, uint32_t gate, int motor_on);
/* Set an initial resting cylinder before power-up of an ST-506. */
PS_API int ps_st506_rest(ps_drive *drive, uint32_t cylinder);
/* MFM firmware is optional. Only known images for this drive are accepted.
 * The controller retains its own copy across ps_reset(). */
enum ps_mfm_source { PS_MFM_MODEL, PS_MFM_PROM, PS_MFM_ROM, PS_MFM_FALLBACK };
typedef struct ps_mfm_state {
    uint32_t source, cylinders, heads, sectors, cylinder, target;
    uint32_t index, ready, seek_complete, host_steps, phase;
    uint32_t pc, status, rom_ready, rom_steps, rom_phase;
    uint64_t cycles;
} ps_mfm_state;
/* Active-high drive outputs, independent of host BUSY and DRQ.
 * Reads never advance the drive. Returns zero for other media. */
enum ps_hdd_signal { PS_HDD_READY = 0x40, PS_HDD_SEEK_COMPLETE = 0x10 };
PS_API uint32_t ps_hdd_lines(const ps_drive *drive);
PS_API const char *ps_mfm_rom_name(const ps_drive *drive);
PS_API int ps_mfm_load(ps_drive *drive, const uint8_t *rom, uint32_t length);
PS_API int ps_mfm_rest(ps_drive *drive, uint32_t cylinder);
PS_API int ps_get_mfm(const ps_drive *drive, ps_mfm_state *out);
PS_API double ps_step_period_us(uint32_t srt, uint32_t kbps);
/* Signed pulse train for a relative SEEK. Positive steps move inward. */
PS_API int ps_floppy_pulses(ps_drive *drive, int32_t count, double period_us);
/* Equivalent bipolar head motor, sampled at the end of the last tick.
 * The legacy actuator_current field reports signed torque current in A. */
typedef struct ps_floppy_state {
    double phase_a, phase_b, rail_a, torque_nm, copper_w, boost_left_s;
} ps_floppy_state;
PS_API int ps_get_floppy(const ps_drive *drive, ps_floppy_state *out);
/* limit=0 seeks to cylinder. A positive limit requests RECALIBRATE and
 * caps the number of outward pulses (77 for a base NEC 765A/B). */
PS_API int ps_floppy_seek(ps_drive *drive, uint32_t cylinder, double period_us, uint32_t limit);
#ifdef __cplusplus
}
#endif
#endif
