/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implement I/O ports and their operations.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2019 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdatomic.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/device.h>
#include <86box/timer.h>
#include <86box/machine.h>
#include "cpu.h"
#include "x86.h"
#include <86box/m_amstrad.h>
#include <86box/pci.h>
#include <86box/sio.h>

#define NPORTS 65536 /* PC/AT supports 64K ports */

typedef struct _io_ {
    uint8_t (*inb)(uint16_t port, void *priv);
    uint16_t (*inw)(uint16_t port, void *priv);
    uint32_t (*inl)(uint16_t port, void *priv);

    void (*outb)(uint16_t port, uint8_t val, void *priv);
    void (*outw)(uint16_t port, uint16_t val, void *priv);
    void (*outl)(uint16_t port, uint32_t val, void *priv);

    void *priv;

    /* Set when the handler is added and never changed: the handler reads
       bytes and its port is not one of 0200-0207. */
    uint8_t fast_in;

    struct _io_ *prev, *next;
} io_t;

typedef struct io_trap_s {
    uint8_t   enable;
    uint16_t  base;
    uint16_t  size;
    void    (*func)(uint16_t size, uint16_t port, uint8_t write, uint8_t val, void *priv);
    void     *priv;
} io_trap_t;

uint8_t initialized = 0;
io_t   *io[NPORTS];
io_t   *io_last[NPORTS];
uint8_t io_turbo_map[NPORTS >> 3];
int io_turbo_throttle = 0;

/* Chipset claims (io_set_claim). Only a few ports are ever claimed (the
   CS5530's DMA traps are the most, 48), so they live in a small table, and
   a bitmap of claimed ports lets every other port skip the table lookup. */
#define IO_CLAIMS 64

typedef struct io_claim_t {
    uint16_t port;
    int    (*func)(uint16_t port, uint8_t write, uint8_t val, void *priv);
    void    *priv;
} io_claim_t;

static io_claim_t io_claims[IO_CLAIMS];
static uint8_t    io_claimed[NPORTS / 8];

/* The value of machine for which inb_slow() last found a board that takes
   no I/O delay on a served port, or -2. machines[].init never changes for
   an index, so an equal machine needs no second look. */
static int io_fast_machine = -2;

/* Per port, whether a handler there is one a wider access reaches through a
   narrower one: the loops below that call only those skip the list when the
   port has none. Kept by io_narrow_update() wherever a list changes. */
#define IO_NARROW_INB_W   0x01 /* inb, no inw: inw() */
#define IO_NARROW_INB_WL  0x02 /* inb, no inw or inl: inl() */
#define IO_NARROW_INW_L   0x04 /* inw, no inl: inl() */
#define IO_NARROW_OUTB_W  0x10 /* outb, no outw: outw() */
#define IO_NARROW_OUTB_WL 0x20 /* outb, no outw or outl: outl() */
#define IO_NARROW_OUTW_L  0x40 /* outw, no outl: outl() */
static uint8_t io_narrow[NPORTS];

static void
io_narrow_update(uint16_t port)
{
    uint8_t narrow = 0;

    for (const io_t *p = io[port]; p; p = p->next) {
        if (p->inb && !p->inw)
            narrow |= IO_NARROW_INB_W;
        if (p->inb && !p->inw && !p->inl)
            narrow |= IO_NARROW_INB_WL;
        if (p->inw && !p->inl)
            narrow |= IO_NARROW_INW_L;
        if (p->outb && !p->outw)
            narrow |= IO_NARROW_OUTB_W;
        if (p->outb && !p->outw && !p->outl)
            narrow |= IO_NARROW_OUTB_WL;
        if (p->outw && !p->outl)
            narrow |= IO_NARROW_OUTW_L;
    }
    io_narrow[port] = narrow;
}

#ifdef ENABLE_IO_LOG
uint8_t io_do_log = ENABLE_IO_LOG;

static void
io_log(const char *fmt, ...)
{
    va_list ap;

    if (io_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define io_log(fmt, ...)
#endif

void
io_init(void)
{
    io_t *p;
    io_t *q;

    if (!initialized) {
        for (uint32_t c = 0; c < NPORTS; c++)
            io[c] = io_last[c] = NULL;
        initialized = 1;
    }

    memset(io_turbo_map, 0, sizeof(io_turbo_map));

    for (uint32_t c = 0; c < NPORTS; c++) {
        if (io_last[c]) {
            /* Port c has at least one handler. */
            p = io_last[c];
            /* After this loop, p will have the pointer to the first handler. */
            while (p) {
                q = p->prev;
                free(p);
                p = q;
            }
            p = NULL;
        }

        /* io[c] should be NULL. */
        io[c] = io_last[c] = NULL;
    }

    memset(io_claims, 0x00, sizeof(io_claims));
    memset(io_claimed, 0x00, sizeof(io_claimed));
    memset(io_narrow, 0x00, sizeof(io_narrow));

    io_fast_machine = -2;
}

void
io_set_claim(uint16_t port, int (*claim)(uint16_t port, uint8_t write, uint8_t val, void *priv), void *priv)
{
    int i;

    for (i = 0; i < IO_CLAIMS; i++) {
        if ((io_claims[i].func != NULL) && (io_claims[i].port == port))
            break;
    }
    if (i == IO_CLAIMS) {
        if (claim == NULL)
            return;
        for (i = 0; i < IO_CLAIMS; i++) {
            if (io_claims[i].func == NULL)
                break;
        }
        if (i == IO_CLAIMS)
            fatal("io_set_claim(%04X): no free claim slot\n", port);
    }

    io_claims[i].port = port;
    io_claims[i].func = claim;
    io_claims[i].priv = priv;

    if (claim != NULL)
        io_claimed[port >> 3] |= (1 << (port & 7));
    else
        io_claimed[port >> 3] &= ~(1 << (port & 7));
}

/* Returns 1 when the chipset keeps this byte cycle from the port's handlers. */
static int
io_claim_byte(uint16_t port, uint8_t write, uint8_t val)
{
    if (!(io_claimed[port >> 3] & (1 << (port & 7))))
        return 0;

    for (int i = 0; i < IO_CLAIMS; i++) {
        if ((io_claims[i].func != NULL) && (io_claims[i].port == port))
            return io_claims[i].func(port, write, val, io_claims[i].priv);
    }

    return 0;
}

void
io_sethandler_common(uint16_t base, uint16_t size,
                     uint8_t (*inb)(uint16_t port, void *priv),
                     uint16_t (*inw)(uint16_t port, void *priv),
                     uint32_t (*inl)(uint16_t port, void *priv),
                     void (*outb)(uint16_t port, uint8_t val, void *priv),
                     void (*outw)(uint16_t port, uint16_t val, void *priv),
                     void (*outl)(uint16_t port, uint32_t val, void *priv),
                     void *priv, uint8_t step)
{
    io_t *p;
    io_t *q = NULL;

    for (uint32_t c = 0; c < size; c += step) {
        p = io_last[base + c];
        q = (io_t *) calloc(1, sizeof(io_t));

        q->inb = inb;
        q->inw = inw;
        q->inl = inl;

        q->outb = outb;
        q->outw = outw;
        q->outl = outl;

        q->priv = priv;
        q->next = NULL;

        q->fast_in = (inb != NULL) && (((base + c) & 0xfff8) != 0x0200);

        /* Handlers can be added from a device thread while the CPU thread
           reads the port, so the node is filled in before it is linked. */
        atomic_thread_fence(memory_order_release);

        if (p) {
            q->prev = p;
            p->next = q;
        } else {
            q->prev      = NULL;
            io[base + c] = q;
        }

        io_last[base + c] = q;
        io_narrow_update(base + c);

        q = NULL;
    }
}

void
io_removehandler_common(uint16_t base, uint16_t size,
                        uint8_t (*inb)(uint16_t port, void *priv),
                        uint16_t (*inw)(uint16_t port, void *priv),
                        uint32_t (*inl)(uint16_t port, void *priv),
                        void (*outb)(uint16_t port, uint8_t val, void *priv),
                        void (*outw)(uint16_t port, uint16_t val, void *priv),
                        void (*outl)(uint16_t port, uint32_t val, void *priv),
                        void *priv, uint8_t step)
{
    io_t *p;
    io_t *q;

    for (uint32_t c = 0; c < size; c += step) {
        p = io[base + c];
        if (!p)
            continue;
        while (p) {
            q = p->next;
            if ((p->inb == inb) && (p->inw == inw) && (p->inl == inl) && (p->outb == outb) && (p->outw == outw) && (p->outl == outl) && (p->priv == priv)) {
                if (p->prev)
                    p->prev->next = p->next;
                else
                    io[base + c] = p->next;
                if (p->next)
                    p->next->prev = p->prev;
                else
                    io_last[base + c] = p->prev;
                free(p);
                p = NULL;
                io_narrow_update(base + c);
                break;
            }
            p = q;
        }
    }
}

void
io_handler_common(uint8_t set, uint16_t base, uint16_t size,
                  uint8_t (*inb)(uint16_t port, void *priv),
                  uint16_t (*inw)(uint16_t port, void *priv),
                  uint32_t (*inl)(uint16_t port, void *priv),
                  void (*outb)(uint16_t port, uint8_t val, void *priv),
                  void (*outw)(uint16_t port, uint16_t val, void *priv),
                  void (*outl)(uint16_t port, uint32_t val, void *priv),
                  void *priv, uint8_t step)
{
    if (set)
        io_sethandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, step);
    else
        io_removehandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, step);
}

void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*inb)(uint16_t port, void *priv),
              uint16_t (*inw)(uint16_t port, void *priv),
              uint32_t (*inl)(uint16_t port, void *priv),
              void (*outb)(uint16_t port, uint8_t val, void *priv),
              void (*outw)(uint16_t port, uint16_t val, void *priv),
              void (*outl)(uint16_t port, uint32_t val, void *priv),
              void *priv)
{
    io_sethandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, 1);
}

void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*inb)(uint16_t port, void *priv),
                 uint16_t (*inw)(uint16_t port, void *priv),
                 uint32_t (*inl)(uint16_t port, void *priv),
                 void (*outb)(uint16_t port, uint8_t val, void *priv),
                 void (*outw)(uint16_t port, uint16_t val, void *priv),
                 void (*outl)(uint16_t port, uint32_t val, void *priv),
                 void *priv)
{
    io_removehandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, 1);
}

void
io_set_turbo(uint16_t port, int turbo)
{
    if (turbo)
        io_turbo_map[port >> 3] |= (1 << (port & 7));
    else
        io_turbo_map[port >> 3] &= ~(1 << (port & 7));
}

/* Block forms of word string I/O (io_set_string()): a few ports have them */
#define IO_STRINGS 8
static struct {
    uint16_t   port;
    io_insw_t  insw;
    io_outsw_t outsw;
    void      *priv;
} io_strings[IO_STRINGS];

void
io_set_string(uint16_t port, io_insw_t insw, io_outsw_t outsw, void *priv)
{
    int slot = -1;

    for (int i = 0; i < IO_STRINGS; i++) {
        if ((io_strings[i].insw || io_strings[i].outsw) && (io_strings[i].port == port) && (io_strings[i].priv == priv)) {
            slot = i;
            break;
        }
        if (!io_strings[i].insw && !io_strings[i].outsw && (slot < 0))
            slot = i;
    }
    if ((slot < 0) || (!insw && !outsw && (io_strings[slot].priv != priv)))
        return;
    io_strings[slot].port  = port;
    io_strings[slot].insw  = insw;
    io_strings[slot].outsw = outsw;
    io_strings[slot].priv  = priv;
}

void *
io_string_get(uint16_t port, int write, void **priv)
{
    const io_t *p  = io[port];
    void       *fn = NULL;

    /* As inw()/outw() would go: one handler, with the word access, and no
       other answer for either byte (claims, byte-only handlers), no PCI
       configuration window, no latch or delay of a machine's own, no I/O
       breakpoint (checked by inw()/outw() for each word) */
    if (cpu_dr_io_armed || (p == NULL) || (p->next != NULL) || (write ? (p->outw == NULL) : (p->inw == NULL)))
        return NULL;
    if (((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) ||
        ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)))
        return NULL;
    for (int i = 0; i < 2; i++) {
        const uint16_t b = port + i;

        if ((io_claimed[b >> 3] & (1 << (b & 7))) || (io_narrow[b] & (write ? IO_NARROW_OUTB_W : IO_NARROW_INB_W)))
            return NULL;
    }
    if ((amstrad_latch & 0x80000000) || (port == 0x84) || ((port & 0xfff8) == 0x0200) ||
        (machines[machine].init == machine_xt_ibm5550_init) || (machines[machine].init == machine_xt_ibm5535_init))
        return NULL;

    for (int i = 0; i < IO_STRINGS; i++) {
        if ((io_strings[i].port == port) && (io_strings[i].priv == p->priv)) {
            fn = write ? (void *) io_strings[i].outsw : (void *) io_strings[i].insw;
            break;
        }
    }
    if (fn != NULL) {
        *priv          = p->priv;
        mem_idle_dirty = 1; /* an idle loop does no port access */
        io_port        = port;
        io_cycle_smi   = 0;
        io_size        = 2;
        io_write       = write;
    }
    return fn;
}

void
io_handler(uint8_t set, uint16_t base, uint16_t size,
           uint8_t (*inb)(uint16_t port, void *priv),
           uint16_t (*inw)(uint16_t port, void *priv),
           uint32_t (*inl)(uint16_t port, void *priv),
           void (*outb)(uint16_t port, uint8_t val, void *priv),
           void (*outw)(uint16_t port, uint16_t val, void *priv),
           void (*outl)(uint16_t port, uint32_t val, void *priv),
           void *priv)
{
    io_handler_common(set, base, size, inb, inw, inl, outb, outw, outl, priv, 1);
}

void
io_sethandler_interleaved(uint16_t base, uint16_t size,
                          uint8_t (*inb)(uint16_t port, void *priv),
                          uint16_t (*inw)(uint16_t port, void *priv),
                          uint32_t (*inl)(uint16_t port, void *priv),
                          void (*outb)(uint16_t port, uint8_t val, void *priv),
                          void (*outw)(uint16_t port, uint16_t val, void *priv),
                          void (*outl)(uint16_t port, uint32_t val, void *priv),
                          void *priv)
{
    io_sethandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, 2);
}

void
io_removehandler_interleaved(uint16_t base, uint16_t size,
                             uint8_t (*inb)(uint16_t port, void *priv),
                             uint16_t (*inw)(uint16_t port, void *priv),
                             uint32_t (*inl)(uint16_t port, void *priv),
                             void (*outb)(uint16_t port, uint8_t val, void *priv),
                             void (*outw)(uint16_t port, uint16_t val, void *priv),
                             void (*outl)(uint16_t port, uint32_t val, void *priv),
                             void *priv)
{
    io_removehandler_common(base, size, inb, inw, inl, outb, outw, outl, priv, 2);
}

void
io_handler_interleaved(uint8_t set, uint16_t base, uint16_t size,
                       uint8_t (*inb)(uint16_t port, void *priv),
                       uint16_t (*inw)(uint16_t port, void *priv),
                       uint32_t (*inl)(uint16_t port, void *priv),
                       void (*outb)(uint16_t port, uint8_t val, void *priv),
                       void (*outw)(uint16_t port, uint16_t val, void *priv),
                       void (*outl)(uint16_t port, uint32_t val, void *priv),
                       void *priv)
{
    io_handler_common(set, base, size, inb, inw, inl, outb, outw, outl, priv, 2);
}

extern int trap;
/* Set trap for I/O address breakpoints. */
static void
io_debug_check_addr(uint16_t port)
{
    uint8_t set_trap = 0;

    if (!(cr4 & 0x8))
        return; /* No I/O debug trap. */

    for (uint8_t i = 0; i < 4; i++) {
        uint16_t dr_addr = dr[i] & 0xFFFF;
        uint8_t  breakpoint_enabled = !!(dr[7] & (0x3 << (2 * i)));
        int len_type_pair = ((dr[7] >> 16) & (0xF << (4 * i))) >> (4 * i);
        if (!breakpoint_enabled)
            continue;
        if ((len_type_pair & 3) != 2)
            continue;
        
        switch ((len_type_pair >> 2) & 3) {
            case 0x00:
                if (dr_addr == port) {
                    set_trap = 1;
                    dr[6] |= (1 << i);
                }
                break;
            case 0x01:
                if ((dr_addr & ~1) == port || ((dr_addr & ~1) + 1) == (port + 1)) {
                    set_trap = 1;
                    dr[6] |= (1 << i);
                }
                break;
            case 0x03:
                dr_addr &= ~3;
                if (port >= dr_addr && port < (dr_addr + 4)) {
                    set_trap = 1;
                    dr[6] |= (1 << i);
                }
                break;
        }
    }
    if (set_trap)
        trap |= 4;
}

/* Not inlined, so that inb() saves no register on its short path. */
static __attribute__((noinline)) uint8_t
inb_slow(uint16_t port)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    uint8_t ret = 0xff;
    io_t   *p;
    io_t   *q;
    uint8_t found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t qfound = 0;
#endif
    int     m;
    int     delay;

    cpu_pc98_io_wait(port, 1);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 1;
    io_write = 0;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        ret = pci_read(port, NULL);
        found = 1;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        ret = pci_read(port, NULL);
        found = 1;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if (io_claim_byte(port, 0, 0)) {
        found = 1;
    } else {
        p = io[port];
        while (p) {
            q = p->next;
            if (p->inb) {
                ret &= p->inb(port, p->priv);
                found |= 1;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }
    }

    if (amstrad_latch & 0x80000000) {
        if (port & 0x80)
            amstrad_latch = AMSTRAD_NOLATCH | 0x80000000;
        else if (port & 0x4000)
            amstrad_latch = AMSTRAD_SW10 | 0x80000000;
        else
            amstrad_latch = AMSTRAD_SW9 | 0x80000000;
    }

    m     = machine;
    delay = (machines[m].init == machine_xt_ibm5550_init) ||
            (machines[m].init == machine_xt_ibm5535_init);
    io_fast_machine = delay ? -2 : m;
    if (!cpu_pc98_vx_bus_active() && (!found || delay))
        cycles -= io_delay;

    /* TriGem 486-BIOS MHz output. */
#if 0
    if (port == 0x1ed)
        ret = 0xfe;
#endif

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) in b(%04X) = %02X\n", CS, cpu_state.pc, in_smm, found, qfound, port, ret);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);

    return ret;
}

uint8_t
inb(uint16_t port)
{
#ifndef ENABLE_IO_LOG
    uint8_t ret;
    io_t   *p;
#endif

    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 1;
    io_write = 0;

#ifndef ENABLE_IO_LOG
    /* One handler and nothing else to do for this read: no I/O breakpoint
       armed, no PCI configuration window open, no Amstrad latch, a board
       without the I/O delay on served ports, no chipset claim on the port,
       and fast_in (reads bytes, not 0200-0207). Every other read takes
       inb_slow(). The three tests that inb_slow() makes after the handler
       are made before it here, so no byte read handler may write
       amstrad_latch or machine. */
    if (!(cpu_dr_io_armed | (pci_flags & (FLAG_CONFIG_IO_ON | FLAG_CONFIG_DEV0_IO_ON)) | (amstrad_latch & 0x80000000) | (machine ^ io_fast_machine) | (io_claimed[port >> 3] & (1 << (port & 7))))) {
        p = io[port];
        if (p && p->fast_in && !p->next) {
            mem_idle_dirty = 1; /* an idle loop does no port access */
            ret      = p->inb(port, p->priv);
            io_cycle = 0;
            return ret;
        }
    }
#endif

    return inb_slow(port);
}

void
outb(uint16_t port, uint8_t val)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    io_t   *p;
    io_t   *q;
    uint8_t found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t qfound = 0;
#endif

    cpu_pc98_io_wait(port, 1);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 1;
    io_write = 1;
    io_val  = val;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        pci_write(port, val, NULL);
        found = 1;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        pci_write(port, val, NULL);
        found = 1;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if (io_claim_byte(port, 1, val)) {
        found = 1;
    } else {
        p = io[port];
        while (p) {
            q = p->next;
            if (p->outb) {
                p->outb(port, val, p->priv);
                found |= 1;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }
    }

    if (!cpu_pc98_vx_bus_active() && (!found || (port == 0x84))) {
        cycles -= io_delay;
#ifdef USE_DYNAREC
        if (cpu_use_dynarec && ((port == 0x84) || (port == 0xeb) || (port == 0xed)))
            update_tsc();
#endif
    }

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) outb(%04X, %02X)\n", CS, cpu_state.pc, in_smm, found, qfound, port, val);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);
}

uint16_t
inw(uint16_t port)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    io_t    *p;
    io_t    *q;
    uint16_t ret    = 0xffff;
    uint8_t  found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t  qfound = 0;
#endif
    uint8_t  ret8[2];

    cpu_pc98_io_wait(port, 2);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 2;
    io_write = 0;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        ret = pci_readw(port, NULL);
        found = 2;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        ret = pci_readw(port, NULL);
        found = 2;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else {
        p = io[port];
        while (p) {
            q = p->next;
            if (p->inw) {
                ret &= p->inw(port, p->priv);
                found |= 2;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }

        ret8[0] = ret & 0xff;
        ret8[1] = (ret >> 8) & 0xff;
        for (uint8_t i = 0; i < 2; i++) {
            if (io_claim_byte(port + i, 0, 0)) {
                found |= 1;
                continue;
            }
            p = (io_narrow[(port + i) & 0xffff] & IO_NARROW_INB_W) ? io[(port + i) & 0xffff] : NULL;
            while (p) {
                q = p->next;
                if (p->inb && !p->inw) {
                    ret8[i] &= p->inb(port + i, p->priv);
                    found |= 1;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }
        ret = (ret8[1] << 8) | ret8[0];
    }

    if (amstrad_latch & 0x80000000) {
        if (port & 0x80)
            amstrad_latch = AMSTRAD_NOLATCH | 0x80000000;
        else if (port & 0x4000)
            amstrad_latch = AMSTRAD_SW10 | 0x80000000;
        else
            amstrad_latch = AMSTRAD_SW9 | 0x80000000;
    }

    if (!cpu_pc98_vx_bus_active() && (!found || (port == 0x84) ||
        (machines[machine].init == machine_xt_ibm5550_init) ||
        (machines[machine].init == machine_xt_ibm5535_init))) {
        cycles -= (io_delay * (io_delay_multi ? 2 : 1));
#ifdef USE_DYNAREC
        if (cpu_use_dynarec && (port == 0x84))
            update_tsc();
#endif
    }

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) in w(%04X) = %04X\n", CS, cpu_state.pc, in_smm, found, qfound, port, ret);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);

    return ret;
}

void
outw(uint16_t port, uint16_t val)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    io_t   *p;
    io_t   *q;
    uint8_t found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t qfound = 0;
#endif

    cpu_pc98_io_wait(port, 2);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 2;
    io_write = 1;
    io_val  = val;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        pci_writew(port, val, NULL);
        found = 2;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        pci_writew(port, val, NULL);
        found = 2;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else {
        p = io[port];
        while (p) {
            q = p->next;
            if (p->outw) {
                p->outw(port, val, p->priv);
                found |= 2;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }

        for (uint8_t i = 0; i < 2; i++) {
            if (io_claim_byte(port + i, 1, val >> (i << 3))) {
                found |= 1;
                continue;
            }
            p = (io_narrow[(port + i) & 0xffff] & IO_NARROW_OUTB_W) ? io[(port + i) & 0xffff] : NULL;
            while (p) {
                q = p->next;
                if (p->outb && !p->outw) {
                    p->outb(port + i, val >> (i << 3), p->priv);
                    found |= 1;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }
    }

    if (!cpu_pc98_vx_bus_active() && !found) {
        cycles -= (io_delay * (io_delay_multi ? 2 : 1));
#ifdef USE_DYNAREC
        if (cpu_use_dynarec && ((port == 0xeb) || (port == 0xed)))
            update_tsc();
#endif
    }

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) outw(%04X, %04X)\n", CS, cpu_state.pc, in_smm, found, qfound, port, val);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);
}

uint32_t
inl(uint16_t port)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    io_t    *p;
    io_t    *q;
    uint32_t ret = 0xffffffff;
    uint16_t ret16[2];
    uint8_t  ret8[4];
    uint8_t  found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t  qfound = 0;
#endif

    cpu_pc98_io_wait(port, 4);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 4;
    io_write = 0;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        ret = pci_readl(port, NULL);
        found = 4;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        ret = pci_readl(port, NULL);
        found = 4;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else {
        p = io[port];
        while (p) {
            q = p->next;
            if (p->inl) {
                ret &= p->inl(port, p->priv);
                found |= 4;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }

        ret16[0] = ret & 0xffff;
        ret16[1] = (ret >> 16) & 0xffff;
        p        = (io_narrow[port & 0xffff] & IO_NARROW_INW_L) ? io[port & 0xffff] : NULL;
        while (p) {
            q = p->next;
            if (p->inw && !p->inl) {
                ret16[0] &= p->inw(port, p->priv);
                found |= 2;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }

        p = (io_narrow[(port + 2) & 0xffff] & IO_NARROW_INW_L) ? io[(port + 2) & 0xffff] : NULL;
        while (p) {
            q = p->next;
            if (p->inw && !p->inl) {
                ret16[1] &= p->inw(port + 2, p->priv);
                found |= 2;
#ifdef ENABLE_IO_LOG
                qfound++;
#endif
            }
            p = q;
        }
        ret = (ret16[1] << 16) | ret16[0];

        ret8[0] = ret & 0xff;
        ret8[1] = (ret >> 8) & 0xff;
        ret8[2] = (ret >> 16) & 0xff;
        ret8[3] = (ret >> 24) & 0xff;
        for (uint8_t i = 0; i < 4; i++) {
            if (io_claim_byte(port + i, 0, 0)) {
                found |= 1;
                continue;
            }
            p = (io_narrow[(port + i) & 0xffff] & IO_NARROW_INB_WL) ? io[(port + i) & 0xffff] : NULL;
            while (p) {
                q = p->next;
                if (p->inb && !p->inw && !p->inl) {
                    ret8[i] &= p->inb(port + i, p->priv);
                    found |= 1;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }
        ret = (ret8[3] << 24) | (ret8[2] << 16) | (ret8[1] << 8) | ret8[0];
    }

    if (amstrad_latch & 0x80000000) {
        if (port & 0x80)
            amstrad_latch = AMSTRAD_NOLATCH | 0x80000000;
        else if (port & 0x4000)
            amstrad_latch = AMSTRAD_SW10 | 0x80000000;
        else
            amstrad_latch = AMSTRAD_SW9 | 0x80000000;
    }

    if (!cpu_pc98_vx_bus_active() && (!found ||
        (machines[machine].init == machine_xt_ibm5550_init) ||
        (machines[machine].init == machine_xt_ibm5535_init)))
        cycles -= (io_delay * (io_delay_multi ? 4 : 1));

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) in l(%04X) = %08X\n", CS, cpu_state.pc, in_smm, found, qfound, port, ret);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);

    return ret;
}

void
outl(uint16_t port, uint32_t val)
{
    mem_idle_dirty = 1; /* an idle loop does no port access */

    io_t   *p;
    io_t   *q;
    uint8_t found  = 0;
#ifdef ENABLE_IO_LOG
    uint8_t qfound = 0;
#endif

    cpu_pc98_io_wait(port, 4);
    io_port = port;
    io_cycle = 1;
    io_cycle_smi = 0;
    io_size = 4;
    io_write = 1;
    io_val  = val;

    if (cpu_dr_io_armed)
        io_debug_check_addr(port);

    if ((pci_flags & FLAG_CONFIG_IO_ON) && (port >= pci_base) && (port < (pci_base + pci_size))) {
        pci_writel(port, val, NULL);
        found = 4;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else if ((pci_flags & FLAG_CONFIG_DEV0_IO_ON) && (port >= 0xc000) && (port < 0xc100)) {
        pci_writel(port, val, NULL);
        found = 4;
#ifdef ENABLE_IO_LOG
        qfound = 1;
#endif
    } else {
        p = io[port];
        if (p) {
            while (p) {
                q = p->next;
                if (p->outl) {
                    p->outl(port, val, p->priv);
                    found |= 4;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }

        for (uint8_t i = 0; i < 4; i += 2) {
            p = (io_narrow[(port + i) & 0xffff] & IO_NARROW_OUTW_L) ? io[(port + i) & 0xffff] : NULL;
            while (p) {
                q = p->next;
                if (p->outw && !p->outl) {
                    p->outw(port + i, val >> (i << 3), p->priv);
                    found |= 2;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }

        for (uint8_t i = 0; i < 4; i++) {
            if (io_claim_byte(port + i, 1, val >> (i << 3))) {
                found |= 1;
                continue;
            }
            p = (io_narrow[(port + i) & 0xffff] & IO_NARROW_OUTB_WL) ? io[(port + i) & 0xffff] : NULL;
            while (p) {
                q = p->next;
                if (p->outb && !p->outw && !p->outl) {
                    p->outb(port + i, val >> (i << 3), p->priv);
                    found |= 1;
#ifdef ENABLE_IO_LOG
                    qfound++;
#endif
                }
                p = q;
            }
        }
    }

    if (!cpu_pc98_vx_bus_active() && !found) {
        cycles -= (io_delay * (io_delay_multi ? 4 : 1));
#ifdef USE_DYNAREC
        if (cpu_use_dynarec && ((port == 0xeb) || (port == 0xed)))
            update_tsc();
#endif
    }

    io_cycle = 0;
    io_log("[%04X:%08X] (%i, %i, %04i) outl(%04X, %08X)\n", CS, cpu_state.pc, in_smm, found, qfound, port, val);

    if ((port & 0xfff8) == 0x0200)
        fdc37mx0x_watchdog_reset_ext(0);
}

static uint8_t
io_trap_readb(uint16_t port, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(1, port, 0, 0, trap->priv);
    return 0xff;
}

static uint16_t
io_trap_readw(uint16_t port, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(2, port, 0, 0, trap->priv);
    return 0xffff;
}

static uint32_t
io_trap_readl(uint16_t port, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(4, port, 0, 0, trap->priv);
    return 0xffffffff;
}

static void
io_trap_writeb(uint16_t port, uint8_t val, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(1, port, 1, val, trap->priv);
}

static void
io_trap_writew(uint16_t port, uint16_t val, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(2, port, 1, val, trap->priv);
}

static void
io_trap_writel(uint16_t port, uint32_t val, void *priv)
{
    io_trap_t *trap = (io_trap_t *) priv;
    trap->func(4, port, 1, val, trap->priv);
}

void *
io_trap_add(void (*func)(uint16_t size, uint16_t port, uint8_t write, uint8_t val, void *priv),
            void *priv)
{
    /* Instantiate new I/O trap. */
    io_trap_t *trap = (io_trap_t *) calloc(1, sizeof(io_trap_t));
    trap->enable    = 0;
    trap->base = trap->size = 0;
    trap->func              = func;
    trap->priv              = priv;

    return trap;
}

void
io_trap_remap(void *handle, uint8_t enable, uint16_t port, uint16_t size)
{
    io_trap_t *trap = (io_trap_t *) handle;
    if (!trap)
        return;

    /* Nothing to do if the mapping is unchanged; chipsets recalculate their
       traps on every power management register write. */
    if ((trap->enable == !!enable) && (!enable || ((trap->base == port) && (trap->size == size))))
        return;

    io_log("I/O: Remapping trap from %04X-%04X (enable %d) to %04X-%04X (enable %d)\n",
           trap->base, trap->base + trap->size - 1, trap->enable, port, port + size - 1, enable);

    /* Remove old I/O mapping. */
    if (trap->enable && trap->size) {
        io_removehandler(trap->base, trap->size,
                         io_trap_readb, io_trap_readw, io_trap_readl,
                         io_trap_writeb, io_trap_writew, io_trap_writel,
                         trap);
    }

    /* Set trap enable flag, base address and size. */
    trap->enable = !!enable;
    trap->base   = port;
    trap->size   = size;

    /* Add new I/O mapping. */
    if (trap->enable && trap->size) {
        io_sethandler(trap->base, trap->size,
                      io_trap_readb, io_trap_readw, io_trap_readl,
                      io_trap_writeb, io_trap_writew, io_trap_writel,
                      trap);
    }
}

void
io_trap_remove(void *handle)
{
    io_trap_t *trap = (io_trap_t *) handle;
    if (!trap)
        return;

    /* Unmap I/O trap before freeing it. */
    io_trap_remap(trap, 0, 0, 0);

    free(trap);
}
