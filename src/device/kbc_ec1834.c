/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Emulation of the EC 1834 system board PPI and keyboard interface.
 *
 *          The PPI (KR580WW55A) reads the DIP switches and the scan codes,
 *          both through a single-chip microcontroller (UC 8821) that also
 *          receives the serial data of the K 7673 keyboard. The NMI logic
 *          latches /IOCHCK together with the I/O address that caused it, so
 *          that the BIOS can emulate the 6845 of a CGA in its NMI handler.
 *
 * Authors: Falk Ahlendorf
 *
 *          Copyright 2026 Falk Ahlendorf.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include "cpu.h"
#include <86box/timer.h>
#include <86box/ec1834.h>
#include <86box/fdd.h>
#include <86box/io.h>
#include <86box/keyboard.h>
#include <86box/nmi.h>
#include <86box/pic.h>
#include <86box/pit.h>
#include <86box/plat_unused.h>
#include <86box/ppi.h>
#include <86box/snd_speaker.h>
#include <86box/sound.h>
#include <86box/video.h>

/* Port B. The latches of bits 4 and 5 are held clear while the bit is 1 and
   work while it is 0: the BIOS pulses both to 1 and leaves them at 0. Table
   3.13 of the manual has the two states the other way round. */
#define PB_TIMER2_GATE 0x01
#define PB_SPEAKER     0x02
#define PB_PCK_CLEAR   0x10
#define PB_IOCHCK_CLR  0x20
#define PB_KBCLK       0x40 /* 0 = KBCLK pulled low */
#define PB_KB_CLEAR    0x80 /* 1 = drop IRQ 1, port A shows the switches */

/* Port C. */
#define PC_TIMER2_OUT 0x20
#define PC_IOCHCK     0x40
#define PC_PCK        0x80

/* DIP switch S1 (manual, table 3.13; service booklet 1, section 6). */
#define S1_BOOT_FLOPPY 0x01
#define S1_NPX         0x02
#define S1_RAM_640K    0x08
#define S1_COLOR_80    0x20
#define S1_MONO        0x30
#define S1_DRIVES(n)   (((n) - 1) << 6)

/* High byte of the NMI address register: 0, 0, 0, /IOW, /IOR, /BHE, A9, A8. */
#define NMI_ADDR_BHE_N 0x0400
#define NMI_ADDR_IOR_N 0x0800
#define NMI_ADDR_IOW_N 0x1000

#define KBD_FIFO_SIZE  16
#define KBD_HOST_SIZE  64    /* codes from the host, a power of two */
#define KBD_POLL_US    1000
#define KBD_CODE_BAT   0xaa
#define KBD_SEND_US    1000  /* one scan code: start bit and eight data bits */
#define KBD_DELAY_US   500000
#define KBD_PERIOD_US  91743 /* 10.9 characters per second */

/* The service booklet asks for 20 ms of KBCLK low for a reset. The keyboard
   must react sooner: DR0KBR.DGS of the Robotron diagnostics starts with a
   pulse of 14 ms and takes any code but AAh for a fault, so it would trip
   over the release of the Enter key that started it. */
#define KBD_RESET_US 10000

typedef struct kbc_ec1834_t {
    i8255_t *ppi;

    uint8_t pb;

    /* NMI logic */
    uint8_t  iochck;
    uint8_t  pck;
    uint8_t  nmi_line;
    uint16_t nmi_addr;

    /* Scan code held by the microcontroller, with IRQ 1 up */
    uint8_t irq;
    uint8_t scan_code;

    /* Keyboard */
    uint8_t    fifo[KBD_FIFO_SIZE];
    uint8_t    fifo_pos;
    uint8_t    fifo_count;
    uint8_t    last_make;
    uint8_t    in_reset;
    pc_timer_t poll_timer;
    pc_timer_t send_timer;
    pc_timer_t reset_timer;
} kbc_ec1834_t;

/* The system board, for the adapters. */
static kbc_ec1834_t *board;

/* Codes on their way from the host to the keyboard. keyboard_send() is called
   on the host's UI thread, so it only adds to this queue, and the CPU thread,
   which owns the timers and all the rest, takes them out in kbd_poll(). The
   callers hold a lock, so there is one writer at a time. */
static uint8_t     host_queue[KBD_HOST_SIZE];
static atomic_uint host_head;
static atomic_uint host_tail;

#ifdef ENABLE_KBC_EC1834_LOG
int kbc_ec1834_do_log = ENABLE_KBC_EC1834_LOG;

static void
kbc_ec1834_log(const char *fmt, ...)
{
    va_list ap;

    if (kbc_ec1834_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define kbc_ec1834_log(fmt, ...)
#endif

/*
 * NMI logic
 */

static void
nmi_update(kbc_ec1834_t *dev)
{
    const uint8_t line = nmi_mask && (dev->iochck || dev->pck);

    if (line && !dev->nmi_line)
        nmi_raise();

    dev->nmi_line = line;
}

static void
nmi_mask_write(UNUSED(uint16_t port), uint8_t val, void *priv)
{
    nmi_mask = val & 0x80;
    nmi_update((kbc_ec1834_t *) priv);
}

static uint8_t
nmi_addr_read(uint16_t port, void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    return (port & 1) ? (dev->nmi_addr >> 8) : (dev->nmi_addr & 0xff);
}

/* An adapter pulls /IOCHCK low during an I/O cycle. */
static void
iochck_access(kbc_ec1834_t *dev, uint16_t port, uint16_t strobes)
{
    dev->nmi_addr = (port & 0x03ff) | strobes;
    kbc_ec1834_log("EC1834: /IOCHCK, NMI address %04X\n", dev->nmi_addr);

    if (!(dev->pb & PB_IOCHCK_CLR)) {
        dev->iochck = 1;
        nmi_update(dev);
    }
}

/* /BHE is active for a word and for the byte at an odd address. */
static uint8_t
iochck_readb(uint16_t port, void *priv)
{
    iochck_access((kbc_ec1834_t *) priv, port,
                  NMI_ADDR_IOW_N | ((port & 1) ? 0 : NMI_ADDR_BHE_N));

    return 0xff;
}

static uint16_t
iochck_readw(uint16_t port, void *priv)
{
    iochck_access((kbc_ec1834_t *) priv, port, NMI_ADDR_IOW_N);

    return 0xffff;
}

static void
iochck_writeb(uint16_t port, UNUSED(uint8_t val), void *priv)
{
    iochck_access((kbc_ec1834_t *) priv, port,
                  NMI_ADDR_IOR_N | ((port & 1) ? 0 : NMI_ADDR_BHE_N));
}

static void
iochck_writew(uint16_t port, UNUSED(uint16_t val), void *priv)
{
    iochck_access((kbc_ec1834_t *) priv, port, NMI_ADDR_IOR_N);
}

int
ec1834_iochck_range(uint16_t base, uint16_t size)
{
    if (board == NULL)
        return 0;

    if (size)
        io_sethandler(base, size, iochck_readb, iochck_readw, NULL,
                      iochck_writeb, iochck_writew, NULL, board);

    return 1;
}

/*
 * Keyboard and its microcontroller on the system board
 */

/* The keyboard sends while KBCLK and KBDATA are both high. The board pulls
   KBDATA low from the reception of a code until PB7 clears IRQ 1. */
static void
kbd_try_send(kbc_ec1834_t *dev)
{
    if ((dev->pb & PB_KBCLK) && !(dev->pb & PB_KB_CLEAR) && !dev->irq && dev->fifo_count) {
        if (!timer_is_enabled(&dev->send_timer))
            timer_set_delay_u64(&dev->send_timer, KBD_SEND_US * TIMER_USEC);
    } else
        timer_disable(&dev->send_timer);
}

static void
kbd_sent(void *priv)
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    if (!dev->fifo_count)
        return;

    dev->scan_code = dev->fifo[dev->fifo_pos];
    dev->fifo_pos  = (dev->fifo_pos + 1) % KBD_FIFO_SIZE;
    dev->fifo_count--;
    dev->irq = 1;
    kbc_ec1834_log("EC1834: scan code %02X\n", dev->scan_code);
    picint(1 << 1);
}

static void
kbd_queue(kbc_ec1834_t *dev, uint8_t val)
{
    if (dev->fifo_count < KBD_FIFO_SIZE)
        dev->fifo[(dev->fifo_pos + dev->fifo_count++) % KBD_FIFO_SIZE] = val;
}

static void
kbd_flush(kbc_ec1834_t *dev)
{
    dev->fifo_pos   = 0;
    dev->fifo_count = 0;
    dev->last_make  = 0;
}

/* KBCLK has been low long enough for a reset. The keyboard reports the end
   of its self test as soon as it may send again. */
static void
kbd_software_reset(void *priv)
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    kbd_flush(dev);
    kbd_queue(dev, KBD_CODE_BAT);
    dev->in_reset = 1;
}

/* The K 7673 sends the codes of a 102-key keyboard in the XT protocol: E0
   prefixes, F11 = 57h, F12 = 58h, SYS = 54h (service booklet 1, keyboard,
   section 5). It does not wrap the E0 codes in shift codes. */
static void
kbd_receive(kbc_ec1834_t *dev, uint8_t val)
{
    if (val < 0x80) {
        /* Typematic never overflows the FIFO: once it is half full, the
           keyboard leaves out repeated codes, along with their prefix. */
        if ((dev->fifo_count >= (KBD_FIFO_SIZE / 2)) && (val == dev->last_make)) {
            if (dev->fifo[(dev->fifo_pos + dev->fifo_count - 1) % KBD_FIFO_SIZE] == 0xe0)
                dev->fifo_count--;
            return;
        }
        dev->last_make = val;
    } else if (val < 0xe0)
        dev->last_make = 0;

    kbd_queue(dev, val);
}

static void
kbd_poll(void *priv)
{
    kbc_ec1834_t  *dev  = (kbc_ec1834_t *) priv;
    const unsigned head = atomic_load_explicit(&host_head, memory_order_acquire);
    unsigned       tail = atomic_load_explicit(&host_tail, memory_order_relaxed);

    timer_advance_u64(&dev->poll_timer, KBD_POLL_US * TIMER_USEC);
    if (tail == head)
        return;

    while (tail != head) {
        if (!dev->in_reset)
            kbd_receive(dev, host_queue[tail % KBD_HOST_SIZE]);
        tail++;
    }
    atomic_store_explicit(&host_tail, tail, memory_order_release);
    kbd_try_send(dev);
}

static void
kbd_send(uint16_t val)
{
    const unsigned head = atomic_load_explicit(&host_head, memory_order_relaxed);

    if ((val > 0xff) || ((head - atomic_load_explicit(&host_tail, memory_order_acquire)) >= KBD_HOST_SIZE))
        return;

    host_queue[head % KBD_HOST_SIZE] = val;
    atomic_store_explicit(&host_head, head + 1, memory_order_release);
}

/*
 * PPI
 */

static uint8_t
ppi_read_switches(void)
{
    uint8_t ret  = 0x00;
    int     fdds = 0;

    for (int i = 0; i < FDD_NUM; i++) {
        if (fdd_get_flags(&drives[i]))
            fdds++;
    }

    if (fdds)
        ret |= S1_BOOT_FLOPPY | S1_DRIVES(MIN(fdds, 4));

    if (hasfpu)
        ret |= S1_NPX;

    if (mem_size > 256)
        ret |= S1_RAM_640K;

    if ((gfxcard[0] == VID_INTERNAL) || video_is_cga())
        ret |= S1_COLOR_80;
    else if (video_is_mda())
        ret |= S1_MONO;

    return ret;
}

static uint8_t
ppi_read_a(void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    if (dev->pb & PB_KB_CLEAR)
        return ppi_read_switches();

    return dev->scan_code;
}

static uint8_t
ppi_read_c(void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    return (ppispeakon ? PC_TIMER2_OUT : 0) | (dev->iochck ? PC_IOCHCK : 0) | (dev->pck ? PC_PCK : 0);
}

static void
ppi_write_b(uint8_t val, void *priv)
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;
    const uint8_t old = dev->pb;

    dev->pb = val;
    ppi.pb  = val;

    timer_process();
    speaker_set_input(val & PB_TIMER2_GATE, val & PB_SPEAKER);
    pit_devs[0].set_gate(pit_devs[0].data, 2, val & PB_TIMER2_GATE);

    if (val & PB_PCK_CLEAR)
        dev->pck = 0;
    if (val & PB_IOCHCK_CLR)
        dev->iochck = 0;
    nmi_update(dev);

    if (val & PB_KB_CLEAR) {
        dev->irq       = 0;
        dev->scan_code = 0x00;
        picintc(1 << 1);
    }

    if ((old & PB_KBCLK) && !(val & PB_KBCLK))
        timer_set_delay_u64(&dev->reset_timer, KBD_RESET_US * TIMER_USEC);
    else if (!(old & PB_KBCLK) && (val & PB_KBCLK)) {
        timer_disable(&dev->reset_timer);
        dev->in_reset = 0;
    }
    kbd_try_send(dev);
}

/* Until the BIOS turns port A into the scan code input, it is an output on
   which the power-on test shows its progress. */
static void
ppi_write_a(uint8_t val, void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    if (!(dev->ppi->control & 0x10))
        kbc_ec1834_log("EC1834: POST code %02X\n", val);
}

static uint8_t
ppi_read(uint16_t port, void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    return i8255_read(dev->ppi, port & 3);
}

static void
ppi_write(uint16_t port, uint8_t val, void *priv)
{
    const kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    i8255_write(dev->ppi, port & 3, val);
}

static void
kbc_ec1834_reset(void *priv)
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    /* RESET disables the NMI. */
    nmi_mask      = 0;
    dev->iochck   = 0;
    dev->pck      = 0;
    dev->nmi_line = 0;
    dev->nmi_addr = NMI_ADDR_IOW_N | NMI_ADDR_IOR_N | NMI_ADDR_BHE_N;

    timer_disable(&dev->send_timer);
    timer_disable(&dev->reset_timer);
    dev->in_reset = 0;
    keyboard_scan = 1;
    kbd_flush(dev);
    kbd_queue(dev, KBD_CODE_BAT);

    /* All ports become inputs; the lines of port B float high. */
    i8255_reset(dev->ppi);
}

static void *
kbc_ec1834_init(UNUSED(const device_t *info))
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) calloc(1, sizeof(kbc_ec1834_t));

    timer_add(&dev->poll_timer, kbd_poll, dev, 1);
    timer_add(&dev->send_timer, kbd_sent, dev, 0);
    timer_add(&dev->reset_timer, kbd_software_reset, dev, 0);

    dev->ppi = device_add(&i8255_device);
    i8255_set_priv(dev->ppi, dev);
    i8255_set_in(dev->ppi, I8255_PORT_A, ppi_read_a);
    i8255_set_in(dev->ppi, I8255_PORT_C, ppi_read_c);
    i8255_set_out(dev->ppi, I8255_PORT_A, ppi_write_a);
    i8255_set_out(dev->ppi, I8255_PORT_B, ppi_write_b);

    io_sethandler(0x0060, 4, ppi_read, NULL, NULL, ppi_write, NULL, NULL, dev);

    /* The writes to 81h go to the DMA page registers. */
    io_sethandler(0x0080, 2, nmi_addr_read, NULL, NULL, NULL, NULL, NULL, dev);
    io_sethandler(0x00a0, 1, NULL, NULL, NULL, nmi_mask_write, NULL, NULL, dev);

    board = dev;

    /* The mask of the 8259 takes effect at once. The default for XT boards
       lets an interrupt wait after it is unmasked. */
    pic_set_force_xt_imr_timing(1);

    /* COL: the 6845 of a CGA */
    if (gfxcard[0] == VID_INTERNAL)
        ec1834_iochck_range(0x03d4, 4);

    keyboard_send = kbd_send;
    keyboard_set_table(scancode_set1);
    keyboard_set_soft_layout(KBD_SOFT_ISO_102);
    keyboard_set_repeat(KBD_DELAY_US, KBD_PERIOD_US);

    kbc_ec1834_reset(dev);

    return dev;
}

static void
kbc_ec1834_close(void *priv)
{
    kbc_ec1834_t *dev = (kbc_ec1834_t *) priv;

    timer_disable(&dev->poll_timer);
    timer_disable(&dev->send_timer);
    timer_disable(&dev->reset_timer);

    keyboard_scan = 0;
    keyboard_send = NULL;
    board         = NULL;
    pic_set_force_xt_imr_timing(0);

    free(dev);
}

/* The machine's only keyboard, shown in the settings. */
const device_t keyboard_k7673_device = {
    .name          = "Robotron K 7673 Keyboard",
    .internal_name = "keyboard_k7673",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t kbc_ec1834_device = {
    .name          = "EC 1834 Keyboard Controller",
    .internal_name = "kbc_ec1834",
    .flags         = 0,
    .local         = 0,
    .init          = kbc_ec1834_init,
    .close         = kbc_ec1834_close,
    .reset         = kbc_ec1834_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
