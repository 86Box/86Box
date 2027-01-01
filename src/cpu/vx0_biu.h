/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          808x BIU emulation header.
 *
 * Authors: Andrew Jenner, <https://www.reenigne.org>
 *          Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2015-2020 Andrew Jenner.
 *          Copyright 2016-2020 Miran Grca.
 */
#ifndef EMU_808X_BIU_H
#define EMU_808X_BIU_H

#define DEBUG_SEG 0x0d7a
// #define DEBUG_SEG 0xf000
// #define DEBUG_SEG 0x0f3c
// #define DEBUG_SEG 0x1e1f
// #define DEBUG_SEG 0xf000
// #define DEBUG_SEG 0xc800
// #define DEBUG_SEG 0x0070
// #define DEBUG_SEG 0x0291
// #define DEBUG_SEG 0xefff
// #define DEBUG_SEG 0x15a2

// #define DEBUG_OFF_L 0x2c3b
// #define DEBUG_OFF_L 0xe182
// #define DEBUG_OFF_L 0xf000
// #define DEBUG_OFF_H 0xefff
#define DEBUG_OFF_L 0x0000
#define DEBUG_OFF_H 0xffff
// #define DEBUG_OFF_L 0xf300
// #define DEBUG_OFF_H 0xf3ff

#define BUS_OUT         1
#define BUS_HIGH        2
#define BUS_WIDE        4
#define BUS_CODE        8
#define BUS_IO          16
#define BUS_MEM         32
#define BUS_PIC         64
#define BUS_ACCESS_TYPE (BUS_CODE | BUS_IO | BUS_MEM | BUS_PIC)

#undef readmemb
#undef readmemw
#undef readmeml
#undef readmemq

enum {
    BUS_T1 = 0,
    BUS_T2,
    BUS_T3,
    BUS_T4
};

enum {
    BIU_STATE_IDLE,
    BIU_STATE_SUSP,
    BIU_STATE_DELAY,
    BIU_STATE_RESUME,
    BIU_STATE_WAIT,
    BIU_STATE_PF,
    BIU_STATE_EU
};

enum {
    DMA_STATE_IDLE,
    DMA_STATE_TIMER,
    DMA_STATE_DREQ,
    DMA_STATE_HRQ,
    DMA_STATE_HLDA,
    DMA_STATE_OPERATING
};


extern void        execx86_instruction(void);

extern void        biu_pfq_set_pos_cpu(x86_cpu_t *cpu, int pos);
extern void        biu_pfq_set_ip_cpu(x86_cpu_t *cpu, uint16_t ip);
extern void        biu_pfq_set_prefetching_cpu(x86_cpu_t *cpu, int p);
extern int         biu_pfq_get_pos_cpu(x86_cpu_t *cpu);
extern uint16_t    biu_pfq_get_ip_cpu(x86_cpu_t *cpu);
extern int         biu_pfq_get_prefetching_cpu(x86_cpu_t *cpu);
extern int         biu_pfq_get_size_cpu(x86_cpu_t *cpu);
extern void        wait_vx0_cpu(x86_cpu_t *cpu, int c, int bus);

extern void        biu_pfq_set_pos(int pos);
extern void        biu_pfq_set_ip(uint16_t ip);
extern void        biu_pfq_set_prefetching(int p);
extern int         biu_pfq_get_pos(void);
extern uint16_t    biu_pfq_get_ip(void);
extern int         biu_pfq_get_prefetching(void);
extern int         biu_pfq_get_size(void);

extern void        biu_resume_on_queue_read(void);
extern void        wait_vx0(int c, int bus);
extern void        biu_reset(void);
extern void        cpu_io_vx0(int bits, int out, uint16_t port);
extern void        biu_state_set_eu(void);
extern uint8_t     readmemb_vx0(uint32_t s, uint16_t a);
extern uint16_t    readmemw_vx0(uint32_t s, uint16_t a);
extern uint16_t    readmem_vx0(uint32_t s);
extern uint32_t    readmeml_vx0(uint32_t s, uint16_t a);
extern uint64_t    readmemq_vx0(uint32_t s, uint16_t a);
extern void        writememb_vx0(uint32_t s, uint32_t a, uint8_t v);
extern void        writememw_vx0(uint32_t s, uint32_t a, uint16_t v);
extern void        writemem_vx0(uint32_t s, uint16_t v);
extern void        writememl_vx0(uint32_t s, uint32_t a, uint32_t v);
extern void        writememq_vx0(uint32_t s, uint32_t a, uint64_t v);
extern int         biu_pfq_peek(uint8_t *buf, int max);
extern uint8_t     biu_pfq_read(void);
extern uint8_t     biu_pfq_fetchb_common(void);
extern uint8_t     biu_pfq_fetchb(void);
extern uint16_t    biu_pfq_fetchw(void);
extern uint16_t    biu_pfq_fetch(void);
extern void        biu_update_pc(void);
extern void        biu_queue_flush(void);
extern void        biu_suspend_fetch(void);
extern void        biu_begin_eu(void);
extern void        biu_wait_for_read_finish(void);

#define biu_preload_byte   (cpu_cur->_vx0.biu_preload_byte)
#define bus_request_type   (cpu_cur->_vx0.bus_request_type)
#define pic_data           (cpu_cur->_vx0.pic_data)
#define biu_queue_preload  (cpu_cur->_vx0.biu_queue_preload)

#define nx                 (cpu_cur->_vx0.nx)
#define oldc               (cpu_cur->_x808x.oldc)
#define cpu_alu_op         (cpu_cur->_x808x.cpu_alu_op)
#define completed          (cpu_cur->_x808x.completed)
#define in_rep             (cpu_cur->_x808x.in_rep)
#define repeating          (cpu_cur->_x808x.repeating)
#define rep_c_flag         (cpu_cur->_x808x.rep_c_flag)
#define noint              (cpu_cur->_x808x.noint)
#define tempc_fpu          (cpu_cur->_x808x.tempc_fpu)
#define clear_lock         (cpu_cur->_x808x.clear_lock)
#define is_new_biu         (cpu_cur->_x808x.is_new_biu)

#define cpu_src            (cpu_cur->_x808x.cpu_src)
#define cpu_dest           (cpu_cur->_x808x.cpu_dest)
#define cpu_data           (cpu_cur->_x808x.cpu_data)
#define ovr_seg            (cpu_cur->_x808x.ovr_seg)
#define opseg              (cpu_cur->_x808x.opseg)
#define _opseg             (cpu_cur->_x808x._opseg)

#endif /*EMU_808X_BIU_H*/
