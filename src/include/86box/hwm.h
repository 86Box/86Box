/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for hardware monitoring chips.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#ifndef EMU_HWM_H
#define EMU_HWM_H
#include <stdint.h>

#define RESISTOR_DIVIDER(v, r1, r2) (((v) * (r2)) / ((r1) + (r2)))

typedef struct hwm_values_t {
    uint16_t fans[4];
    uint8_t  temperatures[4];
    uint16_t voltages[13];
} hwm_values_t;

typedef struct lm75_t {
    uint32_t      local;
    hwm_values_t *values;
    void         *as99127f;

    uint8_t regs[16];
    uint8_t addr_register;
    uint8_t i2c_addr : 7;
    uint8_t i2c_state : 2;
    uint8_t i2c_enabled : 1;
} lm75_t;

/* hwm.c */
extern uint16_t hwm_get_vcore(void);

/* hwm_lm75.c */
extern void    lm75_remap(lm75_t *dev, uint8_t addr);
extern uint8_t lm75_read(lm75_t *dev, uint8_t reg);
extern uint8_t lm75_write(lm75_t *dev, uint8_t reg, uint8_t val);

enum { HWM_FAN_CPU, HWM_FAN_PSU, HWM_FAN_CASE, HWM_FAN_NONE };
typedef unsigned (*hwm_fan_control_t)(void *priv, unsigned enabled, uint8_t duty[3]);
extern void hwm_fan_attach(void *priv, unsigned cpu_sensor, unsigned fan1, unsigned fan2, unsigned fan3,
                           unsigned outputs, hwm_fan_control_t control);
extern void hwm_fan_detach(void *priv);
extern unsigned hwm_fan_capabilities(void);
extern int hwm_fan_live(void *priv, unsigned pin);
/* Emulation thread only. Input and return masks use 1 << HWM_FAN_*.
 * Only returned duty entries are valid. A zero mask restores defaults. */
extern unsigned hwm_fan_update(unsigned enabled, uint8_t cpu_c, const uint16_t rpm[3], uint8_t duty[3]);
extern void gl518sm_fan_wiring(void *priv, unsigned fan1, unsigned fan2);

/* hwm_lm78.c */
extern void lm78_fan_wiring(void *priv, unsigned cpu_sensor, unsigned fan1, unsigned fan2, unsigned fan3);
extern uint8_t lm78_isa_read(uint16_t port, void *priv);
extern uint8_t lm78_as99127f_read(void *priv, uint8_t reg);
extern uint8_t lm78_as99127f_write(void *priv, uint8_t reg, uint8_t val);
extern void    lm78_isa_write(uint16_t port, uint8_t val, void *priv);
extern void    sis5595_dam_set_dxp(void *priv, uint8_t dxp);

/* hwm_vt82c686.c */
extern void vt82c686_hwm_write(uint8_t addr, uint8_t val, void *priv);

/* Refer to specific hardware monitor implementations for the meaning of hwm_values. */
extern hwm_values_t hwm_values;

extern const device_t lm75_1_4a_device;
extern const device_t lm75_w83781d_device;
extern const device_t lm77_0_48_device;

extern const device_t lm78_device;
extern const device_t lm78_al440lx_device;
extern const device_t sis5595_dam_device;
extern const device_t w83781d_device;
extern const device_t w83781d_p5a_device;
extern const device_t as99127f_device;
extern const device_t as99127f_rev2_device;
extern const device_t w83782d_device;

extern const device_t gl518sm_2c_device;
extern const device_t gl518sm_2d_device;
extern const device_t gl520sm_2c_device;
extern const device_t gl520sm_2d_device;

extern const device_t via_vt82c686_hwm_device;

#endif /*EMU_HWM_H*/
