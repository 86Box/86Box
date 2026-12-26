/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of a generic Game Port.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Sarah Walker, <https://pcem-emulator.co.uk/>
 *          RichardG, <richardg867@gmail.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2016-2022 Miran Grca.
 *          Copyright 2008-2018 Sarah Walker.
 *          Copyright 2021      RichardG.
 *          Copyright 2021-2026 Jasmine Iwanek.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <86box/86box.h>
#include <86box/machine.h>
#include "cpu.h"
#include <86box/device.h>
#include <86box/io.h>
#include <86box/timer.h>
#include <86box/isapnp.h>
#include <86box/gameport.h>
#include <86box/plat_unused.h>

device_t game_ports[GAMEPORT_MAX];

typedef struct {
    const device_t *device;
} GAMEPORT;

typedef struct g_axis_t {
    pc_timer_t                  timer;
    int                         axis_nr;
    struct _joystick_instance_ *joystick;
} g_axis_t;

typedef struct _gameport_ {
    uint16_t                    addr;
    uint16_t                    alt_addr;
    uint8_t                     len;
    uint8_t                     alt_len;
    uint8_t                     read_enabled;
    uint8_t                     write_enabled;
    struct _joystick_instance_ *joystick;
    struct _gameport_          *next;
} gameport_t;

typedef struct _tmacm_ {
    struct gameport_t *port1;
    struct gameport_t *port2;
} tmacm_t;

typedef struct _joystick_instance_ {
    uint8_t  state;
    g_axis_t axis[4];

    const joystick_t *intf;
    void             *dat;
} joystick_instance_t;

int joystick_type[GAMEPORT_MAX] = { JS_TYPE_NONE, JS_TYPE_NONE };

static const joystick_t joystick_none = {
    .name          = "None",
    .internal_name = "none",
    .init          = NULL,
    .close         = NULL,
    .read          = NULL,
    .write         = NULL,
    .read_axis     = NULL,
    .a0_over       = NULL,
    .axis_count    = 0,
    .button_count  = 0,
    .pov_count     = 0,
    .max_joysticks = 0,
    .axis_names    = { NULL },
    .button_names  = { NULL },
    .pov_names     = { NULL }
};

static const struct {
    const joystick_t *joystick;
} joysticks[] = {
    { &joystick_none                                    },
    { &joystick_generic_paddle                          },
    { &joystick_2axis_1button                           },
    { &joystick_2axis_2button                           },
    { &joystick_2axis_3button                           },
    { &joystick_2axis_4button                           },
    { &joystick_2axis_6button                           },
    { &joystick_2axis_8button                           },
    { &joystick_3axis_2button                           },
    { &joystick_3axis_3button                           },
    { &joystick_3axis_4button                           },
    { &joystick_4axis_2button                           },
    { &joystick_4axis_3button                           },
    { &joystick_4axis_4button                           },
    { &joystick_2button_gamepad                         },
    { &joystick_3button_gamepad                         },
    { &joystick_4button_gamepad                         },
    { &joystick_6button_gamepad                         },
    { &joystick_usb_gamepad                             },
    { &joystick_usb_gamepad_6axis                       },
    { &joystick_usb_gamepad_2axis_8button               },
    { &joystick_usb_gamepad_3axis_8button               },
    { &joystick_usb_gamepad_4axis_8button               },
    { &joystick_usb_joystick_2axis_8button              },
    { &joystick_usb_joystick_3axis_8button              },
    { &joystick_usb_joystick_4axis_8button              },
    { &joystick_gravis_gamepad                          },
    { &joystick_2button_flight_yoke                     },
    { &joystick_3button_flight_yoke                     },
    { &joystick_4button_flight_yoke                     },
    { &joystick_2button_yoke_throttle                   },
    { &joystick_3button_yoke_throttle                   },
    { &joystick_4button_yoke_throttle                   },
    { &joystick_steering_wheel_2_button                 },
    { &joystick_steering_wheel_3_button                 },
    { &joystick_steering_wheel_4_button                 },
    { &joystick_ch_flightstick                          },
    { &joystick_ch_flightstick_ch_pedals                },
    { &joystick_ch_flightstick_ch_pedals_pro            },
    { &joystick_ch_flightstick_pro                      },
    { &joystick_ch_flightstick_pro_ch_pedals            },
    { &joystick_ch_flightstick_pro_ch_pedals_pro        },
    { &joystick_ch_virtual_pilot                        },
    { &joystick_ch_virtual_pilot_ch_pedals              },
    { &joystick_ch_virtual_pilot_ch_pedals_pro          },
    { &joystick_ch_virtual_pilot_pro                    },
    { &joystick_ch_virtual_pilot_pro_ch_pedals          },
    { &joystick_ch_virtual_pilot_pro_ch_pedals_pro      },
    { &joystick_sw_pad                                  },
    { &joystick_logitech_wingman                        },
    { &joystick_logitech_wingman_extreme_3d             },
#if 0
    { &joystick_logitech_wingman_gamepad                },
#endif
    { &joystick_logitech_wingman_gamepad_extreme        },
#if 0
    { &joystick_logitech_thunderpad                     },
    { &joystick_logitech_sidecar                        },
    { &joystick_logitech_cyberman_2                     },
    { &joystick_logitech_wingman_interceptor            },
    { &joystick_logitech_wingman_formula                },
#endif
    { &joystick_tm_fcs                                  },
    { &joystick_tm_fcs_rcs                              },
    { &joystick_tm_formula_t1t2                         },
    { &joystick_tm_formula_t1t2wa                       },
    { &joystick_creative_gamepad                        },
    { &joystick_creative_cobra                          },
    { &joystick_creative_cobra2_usb                     },
    { &joystick_sidewinder_pad_usb                      },
    { &joystick_sidewinder_precision_pro_usb            },
    { &joystick_sidewinder_freestyle_pro_usb            },
    { &joystick_tm_rage3d_usb                           },
    { &joystick_tm_top_gun_usb                          },
    { &joystick_tm_top_gun_rev2_usb                     },
    { &joystick_nec_pk_gp201_usb                        },
    { &joystick_nec_pk_gp301_usb                        },
    { &joystick_logitech_wingman_extreme_usb            },
    { &joystick_logitech_wingman_extreme_throttle_usb   },
    { &joystick_genius_joystick_usb                     },
    { &joystick_genius_gamepad_usb                      },
    { &joystick_guillemot_jet_leader_usb                },
    { &joystick_logitech_wingman_formula_yellow_usb     },
    { &joystick_logitech_wingman_extreme_digital_3d_usb },
    { &joystick_logitech_wingman_gamepad_extreme_usb    },
    { &joystick_logitech_wingman_gamepad_usb            },
    { &joystick_gravis_gamepad_pro                      },
#if 0
    { &joystick_gravis_gamepad_pro_rudder               },
#endif
    { &joystick_gravis_blackhawk_digital                },
#if 0
    { &joystick_gravis_xterminator_digital              },
    { &joystick_gravis_xterminator_dualcontrol          },
    { &joystick_gravis_eliminator_precision_pro         },
#endif
    { NULL                                              }
};

static joystick_instance_t *joystick_instance[GAMEPORT_MAX] = { NULL, NULL };

static uint8_t gameport_pnp_rom[] = {
    /* BOX0002, serial 0, dummy checksum (filled in by isapnp_add_card) */
    0x09, 0xf8, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
    /* PnP version 1.0, vendor version 1.0 */
    0x0a, 0x10, 0x10,
    /* ANSI identifier */
    0x82, 0x09, 0x00, 'G', 'a', 'm', 'e', ' ', 'P', 'o', 'r', 't',

    /* Logical device BOX0002, can participate in boot */
    0x15, 0x09, 0xf8, 0x00, 0x02, 0x01,
    /* Compatible device PNPB02F */
    0x1c, 0x41, 0xd0, 0xb0, 0x2f,
    /* Start dependent functions, preferred */
    0x31, 0x00,
    /* I/O 0x200, decodes 16-bit, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x00, 0x02, 0x00, 0x02, 0x08, 0x08,
    /* Start dependent functions, acceptable */
    0x30,
    /* I/O 0x208, decodes 16-bit, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x08, 0x02, 0x08, 0x02, 0x08, 0x08,
    /* Start dependent functions, sub-optimal */
    0x31, 0x02,
    /* I/O 0x100-0xFFF8, decodes 16-bit, 8-byte alignment, 8 addresses */
    0x47, 0x01, 0x00, 0x01, 0xf8, 0xff, 0x08, 0x08,
    /* End dependent functions */
    0x38,

    /* End tag, dummy checksum (filled in by isapnp_add_card) */
    0x79, 0x00
};

static const isapnp_device_config_t gameport_pnp_defaults[] = {
    {
        .activate = 1,
        .io       = {
            { .base = 0x200 },
        }
    }
};

const device_t *standalone_gameport_type;
int             gameport_instance_id = 0;
/* Linked list of active game ports. Only the top port responds to reads
   or writes, and ports at the standard 200h location are prioritized. */
static gameport_t *active_gameports = NULL;

const char *
joystick_get_name(int js)
{
    if (!joysticks[js].joystick)
        return NULL;
    return joysticks[js].joystick->name;
}

const char *
joystick_get_internal_name(int js)
{
    if (joysticks[js].joystick == NULL)
        return "";

    return joysticks[js].joystick->internal_name;
}

int
joystick_get_from_internal_name(char *s)
{
    int c = 0;

    while (joysticks[c].joystick != NULL) {
        if (!strcmp(joysticks[c].joystick->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

int
joystick_get_max_joysticks(int js)
{
    return joysticks[js].joystick->max_joysticks;
}

int
joystick_get_axis_count(int js)
{
    return joysticks[js].joystick->axis_count;
}

int
joystick_get_button_count(int js)
{
    return joysticks[js].joystick->button_count;
}

int
joystick_get_pov_count(int js)
{
    return joysticks[js].joystick->pov_count;
}

/* What an axis reads with no host pad behind it: the center, or for an axis
   that rests at its minimum (see axis_rest_min) the low end, which is also what
   a present host trigger at rest maps to. */
int
joystick_get_axis_rest(int js, int axis)
{
    return (joysticks[js].joystick->axis_rest_min & (1u << axis)) ? -32768 : 0;
}

/* How far past its center a host axis presses a button mapped to it, the same
   distance the backends ask of an axis mapped to a hat direction. A trigger
   rests at -32768, so this is three quarters of its pull. It has to be past
   the center: with SDL and Raw Input a trigger can read 0 until its first
   input, and a stick, offered too on a pad whose backend cannot tell the
   triggers apart, rests near 0. */
#define JOY_AXIS_PRESSED 16384

/* Whether button mapping `mapping` is pressed on host pad `host`: nonzero when
   it is. A mapping can be JOY_MAP_NONE, or name a button or axis the pad does
   not have (a joystick type with more buttons than the pad, or a configuration
   made with another pad); both read released. */
int
joystick_get_host_button(const plat_joystick_state_t *host, int mapping)
{
    if ((mapping >= JOY_MAP_BUTTON_AXIS) && (mapping < (JOY_MAP_BUTTON_AXIS + host->nr_axes)))
        return host->a[host->axis[mapping - JOY_MAP_BUTTON_AXIS].id] > JOY_AXIS_PRESSED;

    if ((mapping < 0) || (mapping >= host->nr_buttons))
        return 0;

    return host->b[mapping];
}

/* The two triggers of host pad `host` as one axis, for JOY_MAP_TRIGGERS: the
   center with neither or both pulled, the maximum with the left one fully
   pulled and the minimum with the right one. Windows gives an Xbox pad's
   triggers to programs that do not use XInput this way, as the Z axis. On a
   guest's Y axis the right trigger is then up, which driving games take as the
   accelerator, and the left one is down, the brake.

   Returns 0, and leaves `value` alone, when the backend does not report which
   axes are the pad's two triggers. */
int
joystick_get_host_triggers(const plat_joystick_state_t *host, int *value)
{
    int left  = -1;
    int right = -1;

    for (int d = 0; d < host->nr_axes; d++) {
        if (host->axis[d].role == JOY_AXIS_ROLE_LEFT_TRIGGER)
            left = host->axis[d].id;
        else if (host->axis[d].role == JOY_AXIS_ROLE_RIGHT_TRIGGER)
            right = host->axis[d].id;
    }
    if ((left < 0) || (right < 0))
        return 0;

    /* Each trigger spans the whole axis range, so half their difference
       spans it once. */
    *value = (host->a[left] - host->a[right]) / 2;
    return 1;
}

/* The host axis each guest axis of joystick type `type` takes by default
   on host pad `plat_nr` (1-based). A guest axis with a role takes the host
   axis the backend reports with that role, so a pad whose backend lists its
   axes in another order (for example SDL's XInput backend, which gives LX,
   LY, LT, RX, RY, RT) still lands on the right guest axes. Every other guest
   axis n keeps host axis n when no guest axis has taken it; otherwise it
   takes the first host axis that has no role and is not taken, so that a
   pad whose backend names only some of its axes never puts two guest axes
   on one host axis. With nothing left it keeps host axis n. A joystick type
   with no roles (every game port type) keeps host axis n for each axis, as
   it did before roles existed. */
static void
joystick_default_axes(int type, int plat_nr, int map[MAX_JOY_AXES])
{
    const joystick_t            *intf = joysticks[type].joystick;
    const plat_joystick_state_t *host = &plat_joystick_state[plat_nr - 1];
    int                          nr_axes = MIN(host->nr_axes, MAX_JOY_AXES);
    uint8_t                      taken[MAX_JOY_AXES] = { 0 };
    int                          has_roles = 0;

    for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++) {
        map[axis_nr] = axis_nr;
        if (intf->axis_roles[axis_nr] != JOY_AXIS_ROLE_NONE)
            has_roles = 1;
    }
    if (!has_roles)
        return;

    for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++) {
        map[axis_nr] = -1;
        if (intf->axis_roles[axis_nr] == JOY_AXIS_ROLE_NONE)
            continue;
        for (int d = 0; d < nr_axes; d++) {
            if (!taken[d] && (host->axis[d].role == intf->axis_roles[axis_nr])) {
                map[axis_nr] = d;
                taken[d]     = 1;
                break;
            }
        }
    }

    for (int axis_nr = 0; axis_nr < MAX_JOY_AXES; axis_nr++) {
        if (map[axis_nr] >= 0)
            continue;
        if ((axis_nr < nr_axes) && !taken[axis_nr])
            map[axis_nr] = axis_nr;
        else {
            map[axis_nr] = axis_nr;
            for (int d = 0; d < nr_axes; d++) {
                if (!taken[d] && (host->axis[d].role == JOY_AXIS_ROLE_NONE)) {
                    map[axis_nr] = d;
                    break;
                }
            }
        }
        if (map[axis_nr] < nr_axes)
            taken[map[axis_nr]] = 1;
    }
}

/* The default host axis for guest axis `axis_nr` of joystick type `type` on
   host pad `plat_nr` (1-based); host axis axis_nr when that pad is not
   present. Used for a mapping the configuration does not have, and by the
   settings dialog when a slot is given a different host pad. */
int
joystick_default_axis(int type, int plat_nr, int axis_nr)
{
    int map[MAX_JOY_AXES];

    if ((plat_nr < 1) || (plat_nr > joysticks_present) || (axis_nr < 0) || (axis_nr >= MAX_JOY_AXES))
        return axis_nr;

    joystick_default_axes(type, plat_nr, map);
    return map[axis_nr];
}

/* Fill in the axis mappings the configuration did not have, once the host
   pads are open. Mappings that were in the configuration are never changed.
   A slot whose host pad is not present keeps its unset marks, so its
   mappings stay out of the configuration and are picked when it is. */
void
joystick_apply_default_axis_mapping(void)
{
    for (int gp = 0; gp < GAMEPORT_MAX; gp++) {
        const joystick_t *intf = joysticks[joystick_type[gp]].joystick;

        for (int js = 0; js < intf->max_joysticks; js++) {
            joystick_state_t *state = &joystick_state[gp][js];
            int               nr    = state->plat_joystick_nr;

            if (!nr || (nr > joysticks_present))
                continue;

            for (int axis_nr = 0; axis_nr < intf->axis_count; axis_nr++) {
                if (state->axis_mapping_unset & (1u << axis_nr))
                    state->axis_mapping[axis_nr] = joystick_default_axis(joystick_type[gp], nr, axis_nr);
            }

            /* From here on the mapping is the one in use, and is saved. */
            state->axis_mapping_unset = 0;
        }
    }
}

const char *
joystick_get_axis_name(int js, int id)
{
    return joysticks[js].joystick->axis_names[id];
}

const char *
joystick_get_button_name(int js, int id)
{
    return joysticks[js].joystick->button_names[id];
}

const char *
joystick_get_pov_name(int js, int id)
{
    return joysticks[js].joystick->pov_names[id];
}

const device_t *
joystick_get_usb_device(int js)
{
    if ((js >= 0) && (js < (int) (sizeof(joysticks) / sizeof(joysticks[0]))))
        return joysticks[js].joystick->usb_device[0];
    return NULL;
}

static void
gameport_time(joystick_instance_t *joystick, int nr, int axis)
{
    if (axis == AXIS_NOT_PRESENT) {
#if !defined(_WIN32) && !defined(__APPLE__)
        joystick->state &= ~(1 << nr);
#endif
        timer_disable(&joystick->axis[nr].timer);
    } else {
        /* Convert axis value to 555 timing. */
        axis += 32768;
        axis = (axis * 100) / 65; /* axis now in ohms */
        axis = (axis * 11) / 1000;
        timer_set_delay_u64(&joystick->axis[nr].timer, TIMER_USEC * (axis + 24)); /* max = 11.115 ms */
    }
}

static void
gameport_write(UNUSED(uint16_t addr), UNUSED(uint8_t val), void *priv)
{
    gameport_t          *dev      = (gameport_t *) priv;
    joystick_instance_t *joystick = dev->joystick;

    /* Respond only if a joystick is present and this port is at the top of the active ports list. */
    if (!joystick || (active_gameports != dev))
        return;

    /* Read all axes. */
    joystick->state |= 0x0f;

    for (uint8_t i = 0; i < 4; i++)
        gameport_time(joystick, i, joystick->intf->read_axis(joystick->dat, i));

    /* Notify the interface. */
    joystick->intf->write(joystick->dat);

    cycles -= ISA_CYCLES((8 << (is_pcjr || machine_is_pcjx(machine))));
}

static uint8_t
gameport_read(UNUSED(uint16_t addr), void *priv)
{
    gameport_t          *dev      = (gameport_t *) priv;
    joystick_instance_t *joystick = dev->joystick;

    /* Respond only if a joystick is present and this port is at the top of the active ports list. */
    if (!joystick || (active_gameports != dev))
        return 0xff;

    /* Merge axis state with button state. */
#if defined(_WIN32) || defined(__APPLE__)
    uint8_t ret = joystick->state | joystick->intf->read(joystick->dat);
#else
    uint8_t       buttons = joystick->intf->read(joystick->dat);

    /* Keep button lines stable while axis timers are still discharging,
       except on devices whose button lines carry a serial protocol. */
    if ((joystick->state & 0x0f) && !joystick->intf->digital)
        buttons = 0xf0;

    const uint8_t ret     = joystick->state | buttons;
#endif

    cycles -= ISA_CYCLES((8 << (is_pcjr || machine_is_pcjx(machine))));

    return ret;
}

static void
timer_over(void *priv)
{
    g_axis_t *axis = (g_axis_t *) priv;

    axis->joystick->state &= ~(1 << axis->axis_nr);

    /* Notify the joystick when the first axis' period is finished. */
    if (axis == &axis->joystick->axis[0])
        axis->joystick->intf->a0_over(axis->joystick->dat);
}

void
gameport_update_joystick_type(uint8_t gp)
{
    const joystick_t *intf = joysticks[joystick_type[gp]].joystick;

    /* Add a standalone game port if a joystick is enabled but no other game ports exist.
       A USB pad needs no port, only a device for each pad that is mapped. */
    if (intf->usb_device[0] != NULL) {
        for (int js = 0; js < intf->max_joysticks; js++)
            if (JOYSTICK_PRESENT(gp, js))
                device_add(intf->usb_device[js]);
    } else if (standalone_gameport_type)
        gameport_add(standalone_gameport_type);

    /* Reset the joystick interface. */
    if (joystick_instance[gp]) {
        joystick_instance[gp]->intf->close(joystick_instance[gp]->dat);
        joystick_instance[gp]->intf = joysticks[joystick_type[gp]].joystick;
        joystick_instance[gp]->dat  = joystick_instance[gp]->intf->init(0); // TODO: gameport instance ID
    }
}

static void
gameport_handler(gameport_t *dev, int set)
{
    if (!dev->read_enabled && !dev->write_enabled)
        return;

    if (dev->addr)
        io_handler(set, dev->addr, dev->len,
                   dev->read_enabled ? gameport_read : NULL, NULL, NULL,
                   dev->write_enabled ? gameport_write : NULL, NULL, NULL, dev);
    if (dev->alt_addr)
        io_handler(set, dev->alt_addr, dev->alt_len,
                   dev->read_enabled ? gameport_read : NULL, NULL, NULL,
                   dev->write_enabled ? gameport_write : NULL, NULL, NULL, dev);
}

void
gameport_set_decode(void *priv, int read_enabled, int write_enabled)
{
    gameport_t *dev = (gameport_t *) priv;

    if (!dev)
        return;
    read_enabled  = !!read_enabled;
    write_enabled = !!write_enabled;
    if ((dev->read_enabled == read_enabled) && (dev->write_enabled == write_enabled))
        return;

    gameport_handler(dev, 0);
    dev->read_enabled  = read_enabled;
    dev->write_enabled = write_enabled;
    gameport_handler(dev, 1);
}

static void
gameport_remap_common(gameport_t *dev, uint16_t address, uint16_t alt_address, uint8_t alt_len)
{
    gameport_t *other_dev;

    if (dev->addr || dev->alt_addr) {
        /* Remove this port from the active ports list. */
        if (active_gameports == dev) {
            active_gameports = dev->next;
            dev->next        = NULL;
        } else {
            other_dev = active_gameports;
            while (other_dev) {
                if (other_dev->next == dev) {
                    other_dev->next = dev->next;
                    dev->next       = NULL;
                    break;
                }
                other_dev = other_dev->next;
            }
        }

        gameport_handler(dev, 0);
    }

    dev->addr     = address;
    dev->alt_addr = alt_address;
    dev->alt_len  = alt_len;

    if (dev->addr || dev->alt_addr) {
        /* Add this port to the active ports list. */
        if (!active_gameports || ((dev->addr & 0xfff8) == 0x200) || ((dev->alt_addr & 0xfff8) == 0x200)) {
            /* No ports have been added yet, or port within 200-207h: add to top. */
            dev->next        = active_gameports;
            active_gameports = dev;
        } else {
            /* Port at other addresses: add to bottom. */
            other_dev = active_gameports;
            while (other_dev->next)
                other_dev = other_dev->next;
            other_dev->next = dev;
        }

        gameport_handler(dev, 1);
    }
}

void
gameport_remap(void *priv, uint16_t address)
{
    gameport_t *dev = (gameport_t *) priv;

    if (dev == NULL)
        return;

    gameport_remap_common(dev, address, dev->alt_addr, dev->alt_len);
}

/* Map the same port at a second address, for chips that decode it at both a
   fixed legacy address and a relocatable one (such as a PCI BAR). */
void
gameport_remap_alt(void *priv, uint16_t address, uint8_t len)
{
    gameport_t *dev = (gameport_t *) priv;

    if (dev == NULL)
        return;

    gameport_remap_common(dev, dev->addr, address, len);
}

static void
gameport_pnp_config_changed(uint8_t ld, isapnp_device_config_t *config, void *priv)
{
    if (ld > 0)
        return;

    gameport_t *dev = (gameport_t *) priv;

    /* Remap the game port to the specified address, or disable it. */
    gameport_remap(dev, (config->activate && (config->io[0].base != ISAPNP_IO_DISABLED)) ? config->io[0].base : 0);
}

void *
gameport_add(const device_t *gameport_type)
{
    /* Prevent a standalone game port from being added later on, unless this
       is an unused Super I/O game port (no MACHINE_GAMEPORT machine flag). */
    if (!(gameport_type->local & GAMEPORT_SIO) || machine_has_flags(machine, MACHINE_GAMEPORT))
        standalone_gameport_type = NULL;

    /* Add game port device. */
    return device_add_inst(gameport_type, gameport_instance_id++);
}

static void *
gameport_init(const device_t *info)
{
    gameport_t *dev = calloc(1, sizeof(gameport_t));

    // TODO: Later we'll actually support more than one gameport
    uint8_t joy_insn = 0;

    /* Allocate global instance. */
    if (!joystick_instance[joy_insn] && joystick_type[joy_insn]) {
        joystick_instance[joy_insn] = calloc(1, sizeof(joystick_instance_t));

        // For each analog joystick axis
        for (uint8_t i = 0; i < 4; i++) {
            joystick_instance[joy_insn]->axis[i].joystick = joystick_instance[joy_insn];

            joystick_instance[joy_insn]->axis[i].axis_nr = i;

            timer_add(&joystick_instance[joy_insn]->axis[i].timer, timer_over, &joystick_instance[joy_insn]->axis[i], 0);
        }

        joystick_instance[joy_insn]->intf = joysticks[joystick_type[joy_insn]].joystick;
        joystick_instance[joy_insn]->dat  = joystick_instance[joy_insn]->intf->init(0); // TODO: gameport instance ID
    }

    dev->joystick = joystick_instance[joy_insn];
    dev->read_enabled  = 1;
    dev->write_enabled = 1;

    /* Map game port to the default address. Not applicable on PnP-only ports. */
    dev->len = (info->local >> 16) & 0xff;
    gameport_remap(dev, info->local & 0xffff);

    /* Register ISAPnP if this is a PNP game port card. */
    if (info->local & GAMEPORT_PNPROM)
        isapnp_set_device_defaults(isapnp_add_card(gameport_pnp_rom, sizeof(gameport_pnp_rom), gameport_pnp_config_changed, NULL, NULL, NULL, dev), 0, gameport_pnp_defaults);

    return dev;
}

static void *
tmacm_init(UNUSED(const device_t *info))
{
    uint16_t  port = 0x0000;
    tmacm_t  *dev  = NULL;

    dev = calloc(1, sizeof(tmacm_t));

    port = (uint16_t) device_get_config_hex16("port1_addr");
    switch (port) {
        case 0x201:
            dev->port1 = gameport_add(&gameport_201_device);
            break;
        case 0x203:
            dev->port1 = gameport_add(&gameport_203_device);
            break;
        case 0x205:
            dev->port1 = gameport_add(&gameport_205_device);
            break;
        case 0x207:
            dev->port1 = gameport_add(&gameport_207_device);
            break;
        default:
            break;
    }

    port = (uint16_t) device_get_config_hex16("port2_addr");
    switch (port) {
        case 0x209:
            dev->port2 = gameport_add(&gameport_209_device);
            break;
        case 0x20b:
            dev->port2 = gameport_add(&gameport_20b_device);
            break;
        case 0x20d:
            dev->port2 = gameport_add(&gameport_20d_device);
            break;
        case 0x20f:
            dev->port2 = gameport_add(&gameport_20f_device);
            break;
        default:
            break;
    }

    return dev;
}

static void
tmacm_close(void *priv)
{
    free(priv);
}

static void
gameport_close(void *priv)
{
    gameport_t *dev = (gameport_t *) priv;

    // TODO: Later we'll actually support more than one gameport
    uint8_t joy_insn = 0;

    /* If this port was active, remove it from the active ports list. */
    gameport_remap_common(dev, 0, 0, 0);

    /* Free the global instance here, if it wasn't already freed. */
    if (joystick_instance[joy_insn]) {
        joystick_instance[joy_insn]->intf->close(joystick_instance[joy_insn]->dat);

        free(joystick_instance[joy_insn]);
        joystick_instance[joy_insn] = NULL;
    }

    free(dev);
}

const device_t gameport_device = {
    .name          = "86Box PNP Game port",
    .internal_name = "gameport",
    .flags         = 0,
    .local         = GAMEPORT_PNPROM | GAMEPORT_8ADDR | 0x0200,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_200_device = {
    .name          = "Game port (Port 200h-207h)",
    .internal_name = "gameport_200",
    .flags         = 0,
    .local         = GAMEPORT_8ADDR | 0x0200,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_201_device = {
    .name          = "Game port (Port 201h only)",
    .internal_name = "gameport_201",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x0201,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_203_device = {
    .name          = "Game port (Port 203h only)",
    .internal_name = "gameport_203",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x0203,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_205_device = {
    .name          = "Game port (Port 205h only)",
    .internal_name = "gameport_205",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x0205,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_207_device = {
    .name          = "Game port (Port 207h only)",
    .internal_name = "gameport_207",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x0207,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_208_device = {
    .name          = "Game port (Port 208h-20fh)",
    .internal_name = "gameport_208",
    .flags         = 0,
    .local         = GAMEPORT_8ADDR | 0x0208,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_209_device = {
    .name          = "Game port (Port 209h only)",
    .internal_name = "gameport_209",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x0209,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_20b_device = {
    .name          = "Game port (Port 20Bh only)",
    .internal_name = "gameport_20b",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x020B,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_20d_device = {
    .name          = "Game port (Port 20Dh only)",
    .internal_name = "gameport_20d",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x020D,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_20f_device = {
    .name          = "Game port (Port 20Fh only)",
    .internal_name = "gameport_20f",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR | 0x020F,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_config_t tmacm_config[] = {
  // clang-format off
    {
        .name           = "port1_addr",
        .description    = "Port 1 Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x0201,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "201h",     .value = 0x0201 },
            { .description = "203h",     .value = 0x0203 },
            { .description = "205h",     .value = 0x0205 },
            { .description = "207h",     .value = 0x0207 },
            { .description = "Disabled", .value = 0x0000 },
            { .description = ""                          }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "port2_addr",
        .description    = "Port 2 Address",
        .type           = CONFIG_HEX16,
        .default_string = NULL,
        .default_int    = 0x0209,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "209h",     .value = 0x0209 },
            { .description = "20Bh",     .value = 0x020B },
            { .description = "20Dh",     .value = 0x020D },
            { .description = "20Fh",     .value = 0x020F },
            { .description = "Disabled", .value = 0x0000 },
            { .description = ""                          }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
  // clang-format on
};

const device_t gameport_tm_acm_device = {
    .name          = "Game port (ThrustMaster ACM)",
    .internal_name = "gameport_tmacm",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = tmacm_init,
    .close         = tmacm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tmacm_config
};

const device_t gameport_pnp_device = {
    .name          = "Game port (Plug and Play only)",
    .internal_name = "gameport_pnp",
    .flags         = 0,
    .local         = GAMEPORT_8ADDR,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_pnp_1io_device = {
    .name          = "Game port (Plug and Play only, 1 I/O port)",
    .internal_name = "gameport_pnp_1io",
    .flags         = 0,
    .local         = GAMEPORT_1ADDR,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_pnp_6io_device = {
    .name          = "Game port (Plug and Play only, 6 I/O ports)",
    .internal_name = "gameport_pnp_6io",
    .flags         = 0,
    .local         = GAMEPORT_6ADDR,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_sio_device = {
    .name          = "Game port (Super I/O)",
    .internal_name = "gameport_sio",
    .flags         = 0,
    .local         = GAMEPORT_SIO | GAMEPORT_8ADDR,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t gameport_sio_1io_device = {
    .name          = "Game port (Super I/O, 1 I/O port)",
    .internal_name = "gameport_sio_1io",
    .flags         = 0,
    .local         = GAMEPORT_SIO | GAMEPORT_1ADDR,
    .init          = gameport_init,
    .close         = gameport_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const GAMEPORT gameports[] = {
    { &device_none            },
    { &device_internal        },
    { &gameport_200_device    },
    { &gameport_device        },
    { &gameport_208_device    },
    { &gameport_pnp_device    },
    { &gameport_tm_acm_device },
    { NULL                    }
    // clang-format on
};

/* UI */
int
gameport_available(int port)
{
    if (gameports[port].device)
        return (device_available(gameports[port].device));

    return 1;
}

/* UI */
const device_t *
gameport_get_device(int port)
{
    return (gameports[port].device);
}

/* UI */
int
gameport_has_config(int port)
{
    if (!gameports[port].device)
        return 0;

    return (device_has_config(gameports[port].device) ? 1 : 0);
}

/* UI */
const char *
gameport_get_internal_name(int port)
{
    return device_get_internal_name(gameports[port].device);
}

/* UI */
int
gameport_get_from_internal_name(const char *str)
{
    int c = 0;

    while (gameports[c].device != NULL) {
        if (!strcmp(gameports[c].device->internal_name, str))
            return c;
        c++;
    }

    return 0;
}
