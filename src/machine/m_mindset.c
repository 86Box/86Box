/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Mindset Personal Computer emulation.
 *
 *          Mindset Computer is an MS-DOS-compatible machine built around
 *          an 80186: a 32 KB BIOS made of two 16 KB EPROMs on a 16-bit bus,
 *          64 to 512 KB of RAM in 32 KB banks (supported by the Mindset
 *          128K Memory Module 100509-001 / PWA 100466 and the Mindset II
 *          rear 512 KB memory module; BIOS v1.07 probes up to 512 KB) and
 *          32 KB of display RAM driven by a graphics coprocessor. Two 8042s
 *          (system and sound controllers) and an 8749 keyboard scanner share
 *          the board with the CPU, and the CPU reaches them through mailbox
 *          ports rather than chip registers.
 *
 * Authors: WNT50, <wnt2195@gmail.com>
 *
 *          Copyright 2026 WNT50.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/board_led.h>
#include <86box/i8018x.h>
#include <86box/dma.h>
#include <86box/fdc.h>
#include <86box/io.h>
#include <86box/ui.h>
#include <86box/mem.h>
#include <86box/nmi.h>
#include <86box/rom.h>
#include <86box/hdc.h>
#include <86box/hdd.h>
#include <86box/sound.h>
#include <86box/machine.h>
#include <86box/m_mindset.h>
#include <86box/snd_speaker.h>
#include <86box/plat_unused.h>

/* Two 16 KB EPROMs on the 16-bit bus: U60 drives the even (low) byte lane
   and U59 the odd (high) lane, and the CPU sees them interleaved at F8000h. */
#define MIND_BIOS_EVEN       "roms/machines/mindset/U60_1.7_LO.bin"
#define MIND_BIOS_ODD        "roms/machines/mindset/U59_1.7_HI.bin"
#define MIND_SND_ROM         "roms/sound/mindset/U16_253006-001.bin"
#define MIND_KBC_ROM         "roms/kbc/mindset/U17_253002-001.bin"
#define MIND_KBD_ROM         "roms/kbd/mindset/kbd_v3.0.bin"
#define MIND_BIOS_ADDR       0x000f8000
#define MIND_BIOS_SIZE       0x8000

/* Channel 1 of the 80186's own DMA unit moves the floppy's sector bytes from
   the controller's data port into memory. */
#define MIND_FDC_DMA_CH      1

/* Low PC I/O addresses are trapped by the board and emulated by the BIOS NMI
   handler. The hardware traps the A15=0 range 0000h-7FFFh, but its dispatch
   tables only define ports below 0400h; 0400h-7FFFh have no table entry and
   would be ignored by the pump, so only 0000h-03FFh are registered here.
   The event words travel through the DMA channel 1 descriptor. */
#define MIND_TRAP_PORTS           0x0400
#define MIND_TRAP_QUEUE_WORDS     8

#define MIND_LED_COUNT            3
#define MIND_LED_RED              0
#define MIND_LED_YELLOW           1
#define MIND_LED_GREEN            2
#define MIND_LED_COLOR_RED        0xe04040
#define MIND_LED_COLOR_YELLOW     0xe0d040
#define MIND_LED_COLOR_GREEN      0x40e040

/* The keyboard's 8749 scans the matrix and shifts its scan codes to the
   system controller over a single wire: U5 P2.6 to U17 T0. */
static struct i8018x_pcb_t *mind_pcb;

/* Releases the board's floppy-completion latch; the system controller reports
   it as register 2 bit 0 through its T1 pin. */
static void mind_fdc_complete_ack(void);

/* The 8272's interrupt lands on two latches at once. The board's latch
   holds the ICU's INT0 level and is cleared by the ack port read (805Ch);
   the controller keeps its own, reported as register 2 bit 0 over the T1 pin
   and cleared when the BIOS reads that register. The BIOS's reset flow reads
   the ack port before it looks at register 2, so merging the two loses the
   completion before it is seen. */
static int mind_fdc_done;      /* controller latch: register 2 bit 0, on T1 */
static int mind_fdc_latched;   /* board latch: the ICU's INT0 level */
static int mind_fdc_data_cmd;  /* a media command is on the 8272 */

/* The six module sockets answer at 8080h-81FFh, one 40h window each, and
   share INT0 with the floppy. The system controller's P2.6 puts every socket
   into ID mode, where a read returns the module's ID instead of its registers. */
#define MINDSET_MODULE_SLOTS 6
#define MINDSET_MODULE_BASE  0x8080
#define MINDSET_MODULE_SIZE  0x0040

struct mindset_module {
    const mindset_module_ops_t *ops;
    uint8_t                     irq_on;
    uint8_t                     present;
    void                       *priv;
};

static struct mindset_module mind_modules[MINDSET_MODULE_SLOTS];
static int                   mind_module_id_mode;
static int                   mind_module_irq;

/* INT3 is shared between the U17 system controller and the GCP interrupt
   output; the two sources are ORed into the 80186's line 3. */
static int mind_u17_irq;
static int mind_gcp_irq;

static void
mind_update_int3(void)
{
    if (mind_pcb != NULL)
        i8018x_pcb_icu_int(mind_pcb, 3, mind_u17_irq || mind_gcp_irq);
}

static void
mind_update_int0(void)
{
    if (mind_pcb != NULL)
        i8018x_pcb_icu_int(mind_pcb, 0, mind_fdc_latched || mind_module_irq);
}

static void
mind_slot_update_irq(void)
{
    int any = 0;

    for (int i = 0; i < MINDSET_MODULE_SLOTS; i++) {
        if (mind_modules[i].present && mind_modules[i].irq_on) {
            any = 1;
            break;
        }
    }

    mind_module_irq = any;
    mind_update_int0();
}

mindset_module_t *
mindset_module_register(uint8_t slot, const mindset_module_ops_t *ops, void *priv)
{
    if ((slot >= MINDSET_MODULE_SLOTS) || (ops == NULL) || mind_modules[slot].present)
        return NULL;

    mind_modules[slot].present = 1;
    mind_modules[slot].irq_on  = 0;
    mind_modules[slot].ops     = ops;
    mind_modules[slot].priv    = priv;

    return &mind_modules[slot];
}

void
mindset_module_unregister(mindset_module_t *module)
{
    if (module == NULL)
        return;

    for (int i = 0; i < MINDSET_MODULE_SLOTS; i++) {
        if (&mind_modules[i] != module)
            continue;

        mind_modules[i].present = 0;
        mind_modules[i].ops     = NULL;
        mind_modules[i].priv    = NULL;
        if (mind_modules[i].irq_on) {
            mind_modules[i].irq_on = 0;
            mind_slot_update_irq();
        }
        return;
    }
}

void
mindset_module_set_irq(mindset_module_t *module, int level)
{
    if (module == NULL)
        return;

    for (int i = 0; i < MINDSET_MODULE_SLOTS; i++) {
        if (&mind_modules[i] != module)
            continue;

        level = !!level;
        if (mind_modules[i].irq_on == level)
            return;

        mind_modules[i].irq_on = (uint8_t) level;
        mind_slot_update_irq();
        return;
    }
}

static uint8_t
mind_slot_read(uint16_t port, UNUSED(void *priv))
{
    uint8_t slot   = (uint8_t) ((port - MINDSET_MODULE_BASE) / MINDSET_MODULE_SIZE);
    uint8_t offset = (uint8_t) (port & (MINDSET_MODULE_SIZE - 1));

    if ((slot >= MINDSET_MODULE_SLOTS) || !mind_modules[slot].present)
        return 0xff;

    if (mind_module_id_mode)
        return mind_modules[slot].ops->id;

    if (mind_modules[slot].ops->read != NULL)
        return mind_modules[slot].ops->read(mind_modules[slot].priv, offset);

    return 0xff;
}

static void
mind_slot_write(uint16_t port, uint8_t val, UNUSED(void *priv))
{
    uint8_t slot   = (uint8_t) ((port - MINDSET_MODULE_BASE) / MINDSET_MODULE_SIZE);
    uint8_t offset = (uint8_t) (port & (MINDSET_MODULE_SIZE - 1));

    if ((slot >= MINDSET_MODULE_SLOTS) || !mind_modules[slot].present || mind_module_id_mode)
        return;

    if (mind_modules[slot].ops->write != NULL)
        mind_modules[slot].ops->write(mind_modules[slot].priv, offset, val);
}

#ifdef ENABLE_MINDSET_LOG
int mindset_do_log = ENABLE_MINDSET_LOG;

static void
mindset_log(const char *fmt, ...)
{
    va_list ap;

    if (mindset_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define mindset_log(fmt, ...)
#endif

/* Machine-side connections of the U17 system controller. */
static int
mind_sys_kbd_t0(void)
{
    return kbd_mindset_t0();
}

static void
mind_sys_kbd_advance(uint32_t count)
{
    kbd_mindset_advance(count);
}

static void
mind_sys_kbd_poll(void)
{
    kbd_mindset_keyboard_poll();
}

static int
mind_sys_fdc_done(void)
{
    return mind_fdc_done;
}

static void
mind_sys_fdc_ack(void)
{
    mind_fdc_done = 0;
    mind_fdc_complete_ack();
}

static void
mind_sys_irq_out(int level)
{
    mind_u17_irq = !!level;
    mind_update_int3();
}

/* The GCP and the system controller share INT3; the controller sees the
   GCP's half of the line on its P1.7 input so the BIOS can tell the two
   sources apart. */
static int
mind_sys_gcp_irq(void)
{
    return mind_gcp_irq;
}

static void
mind_sys_module_window(int on)
{
    mind_module_id_mode = !!on;
}

static void
mind_sys_display_bw(int bw)
{
    mindset_video_set_bw(bw);
}

static void
mind_sys_front_leds(int red, int yellow, int green)
{
    board_led_set(MIND_LED_RED, red);
    board_led_set(MIND_LED_YELLOW, yellow);
    board_led_set(MIND_LED_GREEN, green);
}

static void
mind_sys_beeper(int on)
{
    speaker_set_mindset_state(on);
}

static const kbc_mindset_hooks_t mind_sys_hooks = {
    .kbd_t0           = mind_sys_kbd_t0,
    .kbd_advance      = mind_sys_kbd_advance,
    .kbd_poll         = mind_sys_kbd_poll,
    .fdc_done         = mind_sys_fdc_done,
    .fdc_ack          = mind_sys_fdc_ack,
    .gcp_irq          = mind_sys_gcp_irq,
    .irq_out          = mind_sys_irq_out,
    .display_bw       = mind_sys_display_bw,
    .module_window_id = mind_sys_module_window,
    .front_leds       = mind_sys_front_leds,
    .beeper           = mind_sys_beeper
};

/* The display leaves two separate lines: INT1 is vertical blank, held as a
   level, and INT2 the scan-line compare, a short pulse. Merging them makes
   the BIOS read back the control word at the wrong moment and its display
   self-test fails. Line 3 is the GCP interrupt, which shares INT3 with
   the system controller. */
static void
mind_display_irq(UNUSED(void *priv), int line, int level)
{
    if (line == 3) {
        mind_gcp_irq = !!level;
        mind_update_int3();
        return;
    }

    if (mind_pcb != NULL)
        i8018x_pcb_icu_int(mind_pcb, line, level);
}

/* The 8272A hangs off the board's own ports: the CPU moves every byte through
   8054h and channel 1 of the 80186's DMA unit does the memory side. The host
   side keeps a queue between the two and the terminal count the BIOS arms. */
#define MIND_FIFO_SIZE 0x8000

typedef struct {
    uint8_t  buf[MIND_FIFO_SIZE];
    int      head;
    int      tail;
    int      count;
    uint32_t left; /* bytes the terminal count still covers */
} mind_fifo_t;

static fdc_t      *mind_fdc;
static mind_fifo_t mind_datafifo;
static pc_timer_t  mind_fdc_timer;
static int         mind_fdc_sched;   /* interrupt pending, waiting out its delay */

static void
mind_fifo_reset(mind_fifo_t *q)
{
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    q->left = 0;
}

static void
mind_fifo_push(mind_fifo_t *q, uint8_t val)
{
    if (q->count >= MIND_FIFO_SIZE)
        return;

    q->buf[q->tail] = val;
    q->tail = (q->tail + 1) % MIND_FIFO_SIZE;
    q->count++;
}

static int
mind_fifo_pop(mind_fifo_t *q)
{
    int val;

    if (q->count == 0)
        return -1;

    val = q->buf[q->head];
    q->head = (q->head + 1) % MIND_FIFO_SIZE;
    q->count--;

    return val;
}

/* One byte of the channel's traffic. The controller's DMA descriptor names
   the memory side, so the board hands the byte to the 80186 unit, which
   deposits or fetches it and reports the terminal count back. */
static int
mind_fdc_dma_read(UNUSED(void *priv))
{
    return dma_channel_read(MIND_FDC_DMA_CH);
}

static int
mind_fdc_dma_write(UNUSED(void *priv), uint8_t val)
{
    return dma_channel_write(MIND_FDC_DMA_CH, val);
}

static void
mind_fdc_drq(UNUSED(void *priv), UNUSED(int set))
{
}

/* The BIOS's floppy interrupt handler asks the system MCU about register 2 and
   reads bit 0 as "the controller finished". Only a media command ends with
   one: the interrupts that end a reset, seek or recalibrate read back as
   zero, and the handler flags those in the BDA for the command's wait loop.
   A media command also takes the diskette-interrupt flag in the BDA (0x3E
   bit 7, the PC convention) - on the board the handler's success path gets
   there through the event pump, which this build does not model - and the
   INT13 flow waits on that bit before it reads the result, so the board
   sets it as the interrupt is raised. The ICU latch waits out the 200 us,
   which keeps the reset-time interrupt from mixing with a command
   completion on the line. */
static void
mind_fdc_irq(UNUSED(void *priv), int set)
{
    extern uint8_t *ram;

    if (set) {
        mind_fdc_sched = 1;

        if (mind_fdc_data_cmd) {
            mind_fdc_data_cmd = 0;
            mind_fdc_done     = 1;
            ram[0x43e] |= 0x80;
        }

        timer_set_delay_u64(&mind_fdc_timer, 200 * TIMER_USEC);
    }
}

static const fdc_host_t mind_fdc_host = {
    .dma_read  = mind_fdc_dma_read,
    .dma_write = mind_fdc_dma_write,
    .drq       = mind_fdc_drq,
    .irq       = mind_fdc_irq
};

static void
mind_fdc_raise(UNUSED(void *priv))
{
    if (!mind_fdc_sched)
        return;

    mind_fdc_sched   = 0;
    mind_fdc_latched = 1;
    mind_update_int0();
}

/* 8050h: drive select, motor and the reset pulse, in the board's own layout.
   The 8272A has no DOR: the command byte names the drive, and 8050h only
   picks which unit the select line reaches (bit 0), turns the motor on
   (bit 1) and pulses the reset (bit 2). Map them onto the PC-side DOR the
   hosted controller listens to, keeping the select and the motor on the same
   unit; the fdc takes its drive number from this DOR, so it has to agree with
   the unit the command byte names. */
static void
mind_fdc_ctrl_write(UNUSED(uint16_t port), uint8_t val, UNUSED(void *priv))
{
    uint8_t dor = 0x0c; /* enabled, out of reset */

    if (val & 0x01) {   /* the select line reaches drive 1 */
        dor |= 0x01;    /* DOR: drive 1 selected */
        dor |= 0x20;    /* its motor */
    } else
        dor |= 0x10;    /* drive 0's motor */

    /* The board's bit 2 is a reset pulse, the opposite sense of the PC's DOR
       bit. A reset starts the controller over, and its own interrupt is what
       the BIOS waits for: the 8272 raises INT as it comes out of reset, and
       the BIOS polls the MCU's completion bit within a few instructions of
       the pulse - sooner than the controller model's reset timer delivers
       the interrupt callback - so the completion latch sets here. */
    if (val & 0x04) {
        mind_fdc_sched   = 0;
        mind_fdc_latched = 0;
        mind_fdc_done    = 0;
        mind_fdc_data_cmd  = 0;

        mind_update_int0();

        fdc_write(0x03f2, (uint8_t) (dor & ~0x04), mind_fdc);
    }

    fdc_write(0x03f2, dor, mind_fdc);
}

static uint8_t
mind_fdc_msr_read(UNUSED(uint16_t port), UNUSED(void *priv))
{
    return fdc_read(0x03f4, mind_fdc);
}

static uint8_t
mind_fdc_data_read(UNUSED(uint16_t port), UNUSED(void *priv))
{
    return fdc_read(0x03f5, mind_fdc);
}

static void
mind_fdc_data_write(UNUSED(uint16_t port), uint8_t val, UNUSED(void *priv))
{
    /* The first byte written while the command phase is idle names the
       command. Only the media commands end with a data result, so only they
       set the controller's completion bit: the interrupt that ends a reset,
       seek or recalibrate reads back as zero, which is how the BIOS's
       interrupt handler tells those apart. */
    if (!(fdc_read(0x03f4, mind_fdc) & 0x10)) {
        switch (val & 0x1f) {
            case 0x02: case 0x05: case 0x06: case 0x09: case 0x0a:
            case 0x0c: case 0x0d: case 0x11: case 0x16: case 0x19:
            case 0x1d:
                mind_fdc_data_cmd = 1;
                break;

            default:
                mind_fdc_data_cmd = 0;
                break;
        }
    }

    fdc_write(0x03f5, val, mind_fdc);
}

static uint8_t
mind_fdc_dma_read_port(UNUSED(uint16_t port), UNUSED(void *priv))
{
    int val = mind_fifo_pop(&mind_datafifo);

    if ((val < 0) && (mind_datafifo.left != 0))
        val = 0xff;

    return (uint8_t) ((val < 0) ? 0xff : val);
}

static void
mind_fdc_dma_write_port(UNUSED(uint16_t port), uint8_t val, UNUSED(void *priv))
{
    mind_fifo_push(&mind_datafifo, val);
}

static void
mind_fdc_count_write(UNUSED(uint16_t port), uint16_t val, UNUSED(void *priv))
{
    mind_datafifo.left = val;
}

/* The BIOS has taken the completion: drop the latch and with it the ICU line.
   Reading the ack port (805Ch) and reading register 2 both end the operation,
   and the latch only reports once so the next interrupt is a real one. */
static void
mind_fdc_complete_ack(void)
{
    if (!mind_fdc_latched)
        return;

    mind_fdc_latched = 0;
    mind_update_int0();
}

static uint8_t
mind_fdc_ack_read(UNUSED(uint16_t port), UNUSED(void *priv))
{
    mind_fdc_complete_ack();

    return 0x00;
}

/* The board traps 0000h-7FFFh and lets the BIOS NMI handler emulate the IBM
   ports; only the table-defined ports below 0400h are registered. The handler
   expects its events in the video-RAM queue that the BIOS arms on DMA channel 1. */
static uint8_t
mind_trap_read(uint16_t port, UNUSED(void *priv))
{
    uint16_t words[MIND_TRAP_QUEUE_WORDS] = { 0 };

    words[0] = (uint16_t) (port | 0x8000);

    for (int i = 0; i < MIND_TRAP_QUEUE_WORDS; i++)
        (void) dma_channel_write(MIND_FDC_DMA_CH, words[i]);

    nmi = 1;

    return 0xff;
}

static void
mind_trap_write(uint16_t port, uint8_t val, UNUSED(void *priv))
{
    uint16_t words[MIND_TRAP_QUEUE_WORDS] = { 0 };

    words[0] = port;
    words[1] = (port & 0x0001) ? (uint16_t) (val << 8) : (uint16_t) val;

    for (int i = 0; i < MIND_TRAP_QUEUE_WORDS; i++)
        (void) dma_channel_write(MIND_FDC_DMA_CH, words[i]);

    nmi = 1;
}

static int
mind_roms_present(void)
{
    static const char *const files[] = {
        MIND_BIOS_EVEN, MIND_BIOS_ODD, MIND_KBC_ROM, MIND_KBD_ROM, MIND_SND_ROM
    };
    int ok = 1;

    for (size_t i = 0; i < (sizeof(files) / sizeof(files[0])); i++) {
        if (!rom_present(files[i])) {
            mindset_log("[MIND] missing ROM: %s\n", files[i]);
            ok = 0;
        }
    }

    return ok;
}

/* The hard disk module is present whenever a SASI disk is attached;
   its BIOS cartridge is loaded through the cartridge slots. */
static void
mind_add_hard_disk(void)
{
    if (hdc_current[0] != HDC_INTERNAL)
        return;

    for (int i = 0; i < HDD_NUM; i++) {
        if (hdd[i].bus_type != HDD_BUS_SASI)
            continue;

        device_add_inst(&mindset_sasi_device, 1);
        return;
    }
}

int
machine_mindset_init(const machine_t *model)
{
    kbc_mindset_t *mind_sys;
    int            ret;

    if (!mind_roms_present())
        return 0;

    ret = bios_load_interleaved(MIND_BIOS_EVEN, MIND_BIOS_ODD,
                                MIND_BIOS_ADDR, MIND_BIOS_SIZE, 0);

    if (bios_only || !ret)
        return ret;

    /* Sets up the DMA core the 80186 unit registers itself with below;
       the board has no separate ISA 8237 DMA controller or 8253 PIT. */
    machine_common_init_ex(model, MACHINE_NONSTANDARD_DMA | MACHINE_NONSTANDARD_PIT);

    /* Three front LEDs: red power, yellow attention, green activity. */
    device_add_params(&board_led_device, (void *) MIND_LED_COUNT);
    board_led_set_color(MIND_LED_RED, MIND_LED_COLOR_RED);
    board_led_set_color(MIND_LED_YELLOW, MIND_LED_COLOR_YELLOW);
    board_led_set_color(MIND_LED_GREEN, MIND_LED_COLOR_GREEN);

    /* The display owns the 32 KB of display RAM and the GCP's ports. */
    device_add(&mindset_video_device);

    /* 80186 on-chip peripherals: the ICU answers the board's interrupt lines
       and the DMA unit owns channel 1 for the floppy. */
    mind_pcb = device_add(&i8018x_pcb_device);
    if (mind_pcb != NULL) {
        i8018x_pcb_set_dma_channels(mind_pcb, -1, MIND_FDC_DMA_CH);
        mindset_video_set_irq(mind_display_irq, NULL);
    }

    /* The keyboard's own 8749 scans the matrix and shifts its scan codes to
       the system controller's T0 pin. */
    if (device_add(&keyboard_mindset_device) == NULL)
        return 0;

    /* The system controller runs its firmware as a device of its own, with
       the board's wiring handed over once the instance exists. */
    mind_sys = device_add(&kbc_mindset_device);
    if (mind_sys == NULL)
        return 0;

    kbc_mindset_sys_set_hooks(mind_sys, &mind_sys_hooks);

    kbd_mindset_keyboard_init();

    /* The module sockets share one window decoder; clear the slots before the
       optional modules register themselves. */
    memset(mind_modules, 0x00, sizeof(mind_modules));
    mind_module_id_mode = 0;
    io_sethandler(MINDSET_MODULE_BASE, MINDSET_MODULE_SLOTS * MINDSET_MODULE_SIZE,
                  mind_slot_read, NULL, NULL,
                  mind_slot_write, NULL, NULL, NULL);

    /* The sound processor is a device of its own: its firmware owns the
       mailbox at 82A0h/82A2h and the D/A converter behind it. */
    if (device_add(&mindset_sound_device) == NULL)
        return 0;

    /* The 8272A runs as a hosted controller: its PC-side port model is where
       the commands and results live, while the board's own ports below carry
       the bytes and the reset pulse. */
    mind_fifo_reset(&mind_datafifo);
    mind_fdc_sched    = 0;
    mind_fdc_done     = 0;
    mind_fdc_latched  = 0;
    mind_fdc_data_cmd = 0;
    mind_module_irq   = 0;
    mind_u17_irq      = 0;
    mind_gcp_irq      = 0;
    nmi_mask          = 1;
    timer_add(&mind_fdc_timer, mind_fdc_raise, NULL, 0);

    mind_fdc = (fdc_t *) device_add(&fdc_hosted_nec_device);
    if (mind_fdc != NULL) {
        /* The board's drives run at 250 kbit/s, double density; the hosted
           controller's default is high density and then cannot find a sector. */
        mind_fdc->rate = 2;
        fdc_set_host(mind_fdc, &mind_fdc_host, NULL);
    }

    io_sethandler(0x0000, MIND_TRAP_PORTS,
                  mind_trap_read, NULL, NULL,
                  mind_trap_write, NULL, NULL, NULL);
    io_sethandler(0x8050, 0x0001,
                  NULL, NULL, NULL,
                  mind_fdc_ctrl_write, NULL, NULL, NULL);
    io_sethandler(0x8054, 0x0001,
                  mind_fdc_dma_read_port, NULL, NULL,
                  mind_fdc_dma_write_port, NULL, NULL, NULL);
    io_sethandler(0x8058, 0x0001,
                  NULL, NULL, NULL,
                  NULL, mind_fdc_count_write, NULL, NULL);
    io_sethandler(0x805c, 0x0001,
                  mind_fdc_ack_read, NULL, NULL,
                  NULL, NULL, NULL, NULL);
    io_sethandler(0x8060, 0x0001,
                  mind_fdc_msr_read, NULL, NULL,
                  NULL, NULL, NULL, NULL);
    io_sethandler(0x8062, 0x0001,
                  mind_fdc_data_read, NULL, NULL,
                  mind_fdc_data_write, NULL, NULL, NULL);

    mind_add_hard_disk();

    mindset_log("[MIND] init: %d KB RAM, BIOS 32 KB at %05X, 80186 PCB %s\n",
          mem_size, MIND_BIOS_ADDR, (mind_pcb != NULL) ? "up" : "missing");

    return ret;
}

int
machine_is_mindset(int m)
{
    return machines[m].init == machine_mindset_init;
}
