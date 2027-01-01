/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the device handler.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Sarah Walker, <https://pcem-emulator.co.uk/>
 *
 *          Copyright 2017-2019 Fred N. van Kempen.
 *          Copyright 2016-2019 Miran Grca.
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2021      Andreas J. Reichel.
 *          Copyright 2021-2025 Jasmine Iwanek.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free  Software  Foundation; either  version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is  distributed in the hope that it will be useful, but
 * WITHOUT   ANY  WARRANTY;  without  even   the  implied  warranty  of
 * MERCHANTABILITY  or FITNESS  FOR A PARTICULAR  PURPOSE. See  the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the:
 *
 *   Free Software Foundation, Inc.
 *   59 Temple Place - Suite 330
 *   Boston, MA 02111-1307
 *   USA.
 */
#ifndef EMU_DEVICE_H
#define EMU_DEVICE_H

#define CONFIG_END         -1                          /* N/A */

#define CONFIG_SHIFT        4

#define CONFIG_TYPE_INT     (0 << CONFIG_SHIFT)
#define CONFIG_TYPE_STRING  (1 << CONFIG_SHIFT)
#define CONFIG_TYPE_HEX16   (2 << CONFIG_SHIFT)
#define CONFIG_TYPE_HEX20   (3 << CONFIG_SHIFT)
#define CONFIG_TYPE_MAC     (4 << CONFIG_SHIFT)

#define CONFIG_INT          (0 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_BINARY       (1 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_SELECTION    (2 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_MIDI_OUT     (3 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_SPINNER      (4 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_MIDI_IN      (5 | CONFIG_TYPE_INT)      /* config_get_int() */
#define CONFIG_MEMORY       (6 | CONFIG_TYPE_INT)      /* config_get_int() */

#define CONFIG_STRING       (0 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_STRHEX       (1 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_FNAME        (2 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_BIOS         (3 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_SERPORT      (4 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_KEYCARD      (5 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_DIRNAME      (6 | CONFIG_TYPE_STRING)     /* config_get_string() */
#define CONFIG_VARIANT      CONFIG_BIOS

#define CONFIG_HEX16        (0 | CONFIG_TYPE_HEX16)      /* config_get_hex16() */

#define CONFIG_HEX20        (0 | CONFIG_TYPE_HEX20)      /* config_get_hex20() */

#define CONFIG_MAC          (0 | CONFIG_TYPE_MAC)        /* N/A */

#define CONFIG_GROUP        (5 << CONFIG_SHIFT)         /* UI heading for subsequent options. Use an empty name. */
#define CONFIG_ADVANCED     (1 | CONFIG_GROUP)          /* Starts the Advanced page. Use an empty name. */
#define CONFIG_DRIVER_COMPAT (2 | CONFIG_GROUP)         /* Starts the guarded driver compatibility page. Use an empty name. */

#define CONFIG_SUBTYPE_MASK (CONFIG_IS_STRING - 1)

#define CONFIG_DEP          (16 << CONFIG_SHIFT)
#define CONFIG_TYPE_MASK    (CONFIG_DEP - 1)
#define CONFIG_WARN_PERFORMANCE (32 << CONFIG_SHIFT)    /* UI warning on a performance-sensitive checkbox. */

// #define CONFIG_ONBOARD    256      /* only available on the on-board variant */
// #define CONFIG_STANDALONE 257      /* not available on the on-board variant */

enum {
    DEVICE_CASETTE    = 1,          /* requires a Casette Port */
    DEVICE_SIDECAR    = 2,          /* requires an IBM PCjr */
    DEVICE_ISA        = 4,          /* requires the ISA bus */
    DEVICE_XT_KBC     = 8,          /* requires an XT-compatible keyboard controller */
    DEVICE_CBUS       = 0x10,       /* requires the C-BUS bus */
    DEVICE_ISA16      = 0x20,       /* requires an AT-compatible system */
    DEVICE_AT_KBC     = 0x40,       /* requires an AT-compatible keyboard controller */
    DEVICE_MCA        = 0x80,       /* requires the MCA bus */
    DEVICE_MCA32      = 0x100,      /* requires the 32-bit MCA bus */
    DEVICE_PS2_KBC    = 0x200,      /* requires a PS/1 or PS/2 system */
    DEVICE_PCMCIA     = 0x400,      /* requires the PCMCIA bus */
    DEVICE_HIL        = 0x800,      /* requires the HP HIL bus */
    DEVICE_EISA       = 0x1000,     /* requires the EISA bus */
    DEVICE_AT32       = 0x2000,     /* requires the Mylex AT/32 local bus */
    DEVICE_OLB        = 0x4000,     /* requires the OPTi local bus */
    DEVICE_VLB        = 0x8000,     /* requires the VLB bus */
    DEVICE_PCI        = 0x10000,    /* requires the PCI bus */
    DEVICE_CARDBUS    = 0x20000,    /* requires the CardBus bus */
    DEVICE_USB        = 0x40000,    /* requires the USB bus */
    DEVICE_AGP        = 0x80000,    /* requires the AGP bus */
    DEVICE_AC97       = 0x100000,   /* requires the AC'97 bus */
    DEVICE_BUS        = 0x1fffff,   /* requires a machine bus */

    DEVICE_COM        = 0x200000,   /* requires a serial port */
    DEVICE_LPT        = 0x400000,   /* requires a parallel port */

    DEVICE_KBC        = 0x800000,   /* is a keyboard controller */
    DEVICE_SOFTRESET  = 0x1000000,  /* requires to be reset on soft reset */
    DEVICE_HOTPLUG_IN = 0x2000000,  /* can be safely added without a hard reset */
    DEVICE_HOTPLUG_OUT= 0x4000000,  /* can be safely closed without a hard reset */
    DEVICE_HOTPLUG    = DEVICE_HOTPLUG_IN | DEVICE_HOTPLUG_OUT,

    DEVICE_BIOS_ALIAS = 0x8000000,  /* use only BIOS names for aliases */

    DEVICE_AUDIO_IN   = 0x10000000,
    DEVICE_VIDEO_IN   = 0x20000000, /* always supports video input */
    DEVICE_ONBOARD    = 0x40000000, /* is on-board */
    DEVICE_PIT        = 0x80000000, /* device is a PIT */

    DEVICE_ALL        = 0xffffffff  /* match all devices */
};

#define BIOS_NORMAL                      0
#define BIOS_INTERLEAVED                 1
#define BIOS_INTERLEAVED_SINGLEFILE      2
#define BIOS_INTERLEAVED_QUAD            3
#define BIOS_INTERLEAVED_QUAD_SINGLEFILE 4
#define BIOS_INTEL_AMI                   5
#define BIOS_INTERLEAVED_INVERT          8
#define BIOS_HIGH_BIT_INVERT             16

#define BIOS_LIMIT_MIN_MEMORY            0x0100000000000000
#define BIOS_LIMIT_MAX_MEMORY            0x0200000000000000
#define BIOS_LIMIT_MIN_MEMORY_2          0x0400000000000000
#define BIOS_LIMIT_MAX_MEMORY_2          0x0800000000000000
#define BIOS_FIXED_MEMORY                0x1000000000000000 /* Only the "memory" option's default. */

typedef struct device_config_selection_t {
    const char *description;
    int         value;
} device_config_selection_t;

typedef struct device_config_spinner_t {
    int min;
    int max;
    int step;
} device_config_spinner_t;

typedef struct device_config_bios_t {
    const char *name;
    const char *internal_name;
    uint8_t     bios_type;
    int8_t      files_no;
    uint32_t    local;
    uint32_t    size;
    uint64_t    flags;
    void       *dev[2];
    const char *files[9];
} device_config_bios_t;

typedef struct _device_config_ {
    const char                      *name;
    const char                      *description;
    int                              type;
    const char                      *default_string;
    int                              default_int;
    const char                      *file_filter;
    const device_config_spinner_t    spinner;
    const device_config_selection_t  selection[64];
    const device_config_bios_t       bios[32];

    /* For an option or a group that depends on the choice in another option before it, a
       list or a CONFIG_BINARY: the name of that, and whether a value of it, as text, has a
       use for this one. That is the number in decimal, or the internal name of a ROM. If
       it has none, or the other option is not shown, neither is this one, and it keeps
       its setting.
       With fits, such a value does not go with every choice in this one. For a CONFIG_BIOS,
       that is the internal name of a ROM, and the list only has those that fit. For a
       CONFIG_FNAME, it is the name of a file. There is a warning if it does not fit, and
       choosing one selects the value if it goes with only one. */
    const char                      *depends_on;
    int                            (*applies)(const char *value);
    int                            (*fits)(const char *value, const char *choice);
} device_config_t;

typedef struct _device_ {
    const char *name;
    const char *internal_name;
    uint32_t    flags; /* system flags */
    uintptr_t   local; /* flags local to device */

    void *(*init)(const struct _device_ *);
    void (*close)(void *priv);
    void (*reset)(void *priv);
    int  (*available)(void);
    void (*speed_changed)(void *priv);
    void (*force_redraw)(void *priv);

    const char *alias;
    const char *machine;
    const device_config_t *config;

    const char *short_name;                           /* Short label, as on an IDE channel; name if NULL. */
    uint32_t  (*ide_boards)(const struct _device_ *); /* The IDE boards the device claims, with its
                                                         configuration as the current context. */
    uint32_t  (*ide_channels)(const struct _device_ *); /* Usable IDE channels mask (bit (board << 1) | dev);
                                                           NULL means both channels on every claimed board. */
    uint32_t  (*scsi_buses)(const struct _device_ *); /* How many SCSI buses it takes, the same way;
                                                         one for a SCSI card without it. */
} device_t;

/* Who has a bus (an IDE board, a SCSI bus): the device and its instance,
   and whether it is on the machine's board (with device NULL, the
   chipset's own). */
typedef struct bus_owner_t {
    const device_t *device;
    int             instance;
    int             onboard;
} bus_owner_t;

typedef struct device_context_t {
    const device_t *dev;
    char            name[2048];
    int             instance;
} device_context_t;

#ifdef __cplusplus
extern "C" {
#endif

extern void  device_init(void);
extern void  device_video_config_migrate(const device_t *device, const char *old_internal_name, int inst);
extern void  device_set_context(device_context_t *ctx, const device_t *dev, int inst);
extern void  device_context(const device_t *dev);
extern void  device_context_inst(const device_t *dev, int inst);
extern void  device_context_restore(void);
extern void *device_add(const device_t *dev);
extern void *device_add_linked(const device_t *dev, void *priv);
extern void *device_add_params(const device_t *dev, void *params);
extern void  device_add_ex(const device_t *dev, void *priv);
extern void  device_add_ex_params(const device_t *dev, void *priv, void *params);
extern void *device_add_inst(const device_t *dev, int inst);
extern void *device_add_inst_params(const device_t *dev, int inst, void *params);
extern void  device_add_inst_ex(const device_t *dev, void *priv, int inst);
extern void  device_add_inst_ex_params(const device_t *dev, void *priv, int inst, void *params);
extern void *device_get_common_priv(void);
extern const char *device_get_name_from_priv(void *priv);
extern void  device_close_inst_params(const device_t *device, int inst, void *params);
extern void  device_close(const device_t *device);
extern void  device_close_all(void);
extern void  device_close_by_flags(uint32_t match_flags);
extern void  device_close_by_flags_inst(uint32_t match_flags, int inst);
extern void  device_reset_all(uint32_t match_flags);
extern void *device_find_first_priv(uint32_t match_flags);
extern void *device_get_priv(const device_t *dev);
extern void *device_get_priv_inst(const device_t *dev, int inst);
extern int   device_available(const device_t *dev);
extern void  device_speed_changed(void);
extern void  device_force_redraw(void);
extern const char *device_get_bus_name(const device_t *dev);
extern void  device_get_name(const device_t *dev, int bus, char *name);
extern int   device_has_config(const device_t *dev);

extern const char *device_get_bios_name(const device_t *dev, const char *internal_name);
extern uint8_t     device_get_bios_type(const device_t *dev, const char *internal_name);
extern uint8_t     device_get_bios_num_files(const device_t *dev, const char *internal_name);
extern uint32_t    device_get_bios_local(const device_t *dev, const char *internal_name);
extern uint32_t    device_get_bios_file_size(const device_t *dev, const char *internal_name);
extern uint64_t    device_get_bios_flags(const device_t *dev, const char *internal_name);
extern const char *device_get_bios_file(const device_t *dev, const char *internal_name, unsigned int file_no);

extern int device_is_valid(const device_t *, int mch);

extern const device_t* device_context_get_device(void);

extern int         device_get_config_int(const char *name);
extern int         device_get_config_int_ex(const char *str, int def);
extern int         device_get_config_hex16(const char *name);
extern int         device_get_config_hex20(const char *name);
extern int         device_get_config_mac(const char *name, int def);
extern void        device_set_config_int(const char *str, int val);
extern void        device_set_config_hex16(const char *str, int val);
extern void        device_set_config_hex20(const char *str, int val);
extern void        device_set_config_mac(const char *str, int val);
extern const char *device_get_config_bios(const char *name);
extern void        device_migrate_config_bios(const void *priv, const char *name);
extern const char *device_get_config_string(const char *name);
extern void        device_set_config_string(const char *str, const char *val);
extern int         device_get_instance(void);
extern const device_t *device_get_current(void);

extern const char *device_get_internal_name(const device_t *dev);

extern const char *device_get_alias(const device_t *dev);
extern const char *device_get_machine(const device_t *dev);

extern int         machine_get_config_int(char *str);
extern const char *machine_get_config_string(char *str);

extern int         machine_device_available(const device_t *dev);

extern const device_t device_none;
extern const device_t device_internal;
extern const device_t device_external;

#ifdef __cplusplus
}
#endif

#endif /*EMU_DEVICE_H*/
