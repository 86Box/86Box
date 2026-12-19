/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PS_BEARING_H
#define PS_BEARING_H

#include "physical_storage.h"

typedef struct ps_bearing_mode {
    double order, bias, amplitude;
    double re, im, x, y, tonal, diffuse;
    double variation, memory, scatter;
    double radial, passage, load_scale;
    uint32_t fraction;
} ps_bearing_mode;

typedef struct ps_contact_path {
    uint32_t cell;
    double position, cells_per_turn;
    double h, scale, x, velocity, loss;
} ps_contact_path;

typedef struct ps_bearing {
    ps_bearing_mode mode[8];
    uint32_t key, count, race_ratio;
    int slim;
    double inv_rpm, inv_rate, scale, slow, fast;
    double slip, load, k_slip, k_load, traction;
    ps_contact_path contact[2];
    double prev_cage, prev_shaft, cage_ratio, transmitted, fine_share;
    double patch_pressure, shear, roughness, fine_height, direct;
} ps_bearing;

void ps_bearing_init(ps_bearing *b, const ps_config *c);
double ps_bearing_tick(ps_bearing *b, const ps_config *c, const ps_state *s);
double ps_bearing_surface(ps_bearing *b, const ps_config *c, const ps_state *s);

#endif
