/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box physical storage. Private acoustic observer, owned by a single drive.
 */
#ifndef PS_AUDIO_H
#define PS_AUDIO_H

#include "physical_storage.h"
#include "ps_bearing.h"

#define PS_AUDIO_MODES 12

typedef struct ps_audio_mode {
    double x, y;
    double re, im;
    double gain, harmonic, diffuse, spindle, winding;
} ps_audio_mode;

typedef struct ps_audio {
    struct ps_room *room;
    ps_surface *surface;
    float mount_load;
    ps_bearing bearing_model;
    /* Independent deck modes run in parallel. Keep the final pressure
     * sum in mode order for reproducible PCM. */
    struct {
        double x[PS_AUDIO_MODES], y[PS_AUDIO_MODES];
        double re[PS_AUDIO_MODES], im[PS_AUDIO_MODES];
        double gain[PS_AUDIO_MODES], harmonic[PS_AUDIO_MODES], diffuse[PS_AUDIO_MODES];
        double spindle[PS_AUDIO_MODES], winding[PS_AUDIO_MODES];
        double disk[PS_AUDIO_MODES], anchor[PS_AUDIO_MODES], head[PS_AUDIO_MODES];
        double inverse_mass[PS_AUDIO_MODES], base_re[PS_AUDIO_MODES], base_im[PS_AUDIO_MODES];
        double travel, rock;
    } deck;
    ps_audio_mode carriage[6];
    ps_audio_mode rail, bracket, cage, upper[4], shoe_modes[3];
    struct {
        ps_audio_mode mode[6];
        double velocity, load, k, scale;
    } bay;
    ps_audio_mode guide_mount[2], guide_base, carrier, panel;
    const char   *case_name;
    int           muted;
    double        leakage, cover, cover_k, preload, mount_speed, shoe, clamp_loss;
    double        flank, rocking, flexure;
    double        junction, healing, slip_mm, breakaway;
    double        speed_last, guide_load, strike, k_strike;
    ps_audio_mode exposed[3], support[5];
    unsigned support_count;
    double pivot_load, pivot_k, shear, flex, flex_k, frame_path;
    /* Velocity response of the drive supports to radial shaft load. */
    struct { double v, x, k, scale, gain; } mount[4];
    double seat_force, seat_k;
    double outer_force, outer_x, outer_v, outer_h, outer_scale;
    double contact_power, contact_k;
    double force_last, wind_gain, pivot_force[3];
    double        commutation_last, commutation_dc, flux_reaction, mount_reaction;
    double        air_path, air_low, brake_pressure;
    double        step_gap, relaxed, isolated, step_path, pivot_path, pole_load;
    unsigned      count, single_hall, guide_family, silent_frames;
    double        shaft_last, race, race_tail, rub_last;
    double        last_coil, last_load, last_head, winding, torque;
    double        motor_dc, coil_dc, load_dc, guide_mm, guide_level, finish_mm, finish_gain;
    double        airflow, air_dc, bearing, friction, slide;
    double        pickup_velocity, mesh_load, screw_turn, screw_rate;
    ps_audio_mode rail_bend[3];
    double        rail_input[2];
    double        objective_load, shoe_low, shoe_high, shoe_kl, shoe_kh;
    double        liner, head_grain;
    double        body, shock;
    double        k_air, k_rumble, k_hiss, k_body;
    double        radiation_lp, radiation_k;
    double        k_shock, k_motor, k_act, k_load, k_flux;
    double        rate, inv_rate, inv_speed, inv_current, inv_velocity;
    double        stator_pressure;
    ps_audio_mode stator_flex;
    int           slim;
    uint32_t      noise_key, phase_step;
    int           has_custom_voice;
    ps_voice_spec custom_voice;
} ps_audio;

void  ps_audio_init(ps_audio *a, const ps_config *c);
int   ps_audio_default_voice(uint32_t kind, ps_voice_spec *out);
int ps_room_setup(ps_audio *a, const ps_config *c, unsigned enclosure);
unsigned ps_surface_index(const char *name);
unsigned ps_room_index(unsigned case_index);
double ps_room_tick(struct ps_room *room, double direct, double vents);
float ps_audio_tick(ps_audio *a, const ps_config *c, const ps_state *s, double field_sq,
                    double loader_sound, double loader_kick);

#endif
