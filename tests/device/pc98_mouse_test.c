/* Exercise production PC-98 keyboard, mouse, PIC and printer with host services mocked. */
#include <string.h>
#include "../../src/device/pc98_board.c"
#include "../../src/device/pc98_bx4_xe10.c"
#include <86box/dma.h>
#include <86box/lpt.h>
#include "../../src/device/pc98_mbcfg.c"
#include "../../src/device/pc98_timer.c"
#include "../../src/device/serial_device_pc98.c"
#include "../../src/device/keyboard_pc98x1.c"
#include "../../src/device/mouse_pc98.c"
#include "../../src/pic.c"
#include "../pc98_pic_stubs.h"

#include "../pc98_io.h"
#include "../pc98_pit_stubs.h"

static int da_test_mode = 20;

int
machine_get_config_int(char *name)
{
    return !strcmp(name, "cpu_clock") ? da_test_mode : 0;
}

uint64_t              TIMER_USEC = 1ULL << 32, tsc, timer_target;
double                cpuclock;
CPU                  *cpu_s;
int                   mouse_type = MOUSE_TYPE_INTERNAL, mouse_input_mode, mouse_capture = 1;
int                   video_fullscreen, fullscreen_ui_visible, mouse_automation;
void keyboard_update_states(UNUSED(uint8_t cl), UNUSED(uint8_t nl), UNUSED(uint8_t sl), UNUSED(uint8_t kl)) {}
int                   keyboard_repeat_mode = KEYBOARD_REPEAT_EMULATED;
static int            host_x, host_y, host_buttons, coord_polls;
static unsigned       irqs, irq_withdrawals;
int                   jumpered_internal_ecp_dma = -1;
static unsigned       io_installs, printed;
static uint8_t        printed_bytes[16];
static int            printer_busy;
static const device_t host_printer_device = { .name = "Test Printer" };
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "%s\n", fmt);
    abort();
}

/* Keep the host clock deterministic and independent of the emulated timers. */
uint64_t
plat_get_ns(void)
{
    static uint64_t host_us;
    return ++host_us * 1000;
}

/* This fixture drives host events and device ticks on the same thread. */
int
thread_wait_mutex(UNUSED(mutex_t *mutex))
{
    return 0;
}

int
thread_release_mutex(UNUSED(mutex_t *mutex))
{
    return 0;
}

void
keyboard_repeat_host_start(uint32_t *last_ms)
{
    *last_ms = 0;
}

int
keyboard_repeat_host_due(UNUSED(uint32_t *last_ms), UNUSED(uint32_t interval_us))
{
    return 1;
}

static pc_timer_t *timers[16];

void
timer_enable(pc_timer_t *timer)
{
    timer->flags |= TIMER_ENABLED;
    for (unsigned i = 0; i < 16; i++) {
        if (timers[i] == timer)
            return;
    }
    for (unsigned i = 0; i < 16; i++) {
        if (!timers[i]) {
            timers[i] = timer;
            return;
        }
    }
    abort();
}
void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
    for (unsigned i = 0; i < 16; i++) {
        if (timers[i] == timer)
            timers[i] = NULL;
    }
}

/* Let the 8251s run for us microseconds. */
static void
run_timers(double us)
{
    const uint64_t end = tsc + (uint64_t) ((us * (double) TIMER_USEC) / 4294967296.0);

    for (;;) {
        pc_timer_t *next = NULL;

        for (unsigned i = 0; i < 16; i++) {
            if (timers[i] && (!next || TIMER_LESS_THAN(timers[i], next)))
                next = timers[i];
        }
        if (!next || (next->ts_integer > end))
            break;
        tsc = next->ts_integer;
        timer_disable(next);
        next->callback(next->priv);
    }
    tsc = end;
}
void
timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start ? TIMER_ENABLED : 0;
}
void
timer_stop(pc_timer_t *timer)
{
    timer_disable(timer);
}

/* The configurator's 2nd CCU, of which only the mapping matters here. */
const device_t  ns16550_device = { .name = "Test UART" };
static serial_t ccu2_uart;
static uint16_t ccu2_addr;
static uint8_t  ccu2_irq;

void
serial_setup(serial_t *dev, uint16_t addr, uint8_t irq)
{
    if (dev == &ccu2_uart) {
        ccu2_addr = addr;
        ccu2_irq  = irq;
    }
}

void
serial_set_next_inst(UNUSED(int ni))
{
}

static int fdc_connected = -1;

void
pc98_fdc_set_connected(UNUSED(pc98_fdc_t *fdc), int connected)
{
    fdc_connected = connected;
}

int
device_get_instance(void)
{
    return 1;
}
int
machine_has_bus(int index, uintptr_t bus)
{
    (void) index;
    (void) bus;
    return 0;
}
int machine;
void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *),
              uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
              void (*outb)(uint16_t, uint8_t, void *),
              void (*outw)(uint16_t, uint16_t, void *),
              void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) inl, (void) outl;
    record_io(base, size, inb, inw, outb, outw, priv);
    io_installs++;
}

static int speaker_enabled, speaker_output;

void
speaker_set_pc98_state(int enabled, int output)
{
    speaker_enabled = enabled;
    speaker_output  = output;
}

void *
device_add(const device_t *device)
{
    return test_pit_add(device);
}

void
dma_set_drq(int ch, int state)
{
    (void) ch;
    (void) state;
}
int
dma_channel_read(int ch)
{
    (void) ch;
    return DMA_NODATA;
}
int
dma_channel_write(int ch, uint16_t value)
{
    (void) ch;
    (void) value;
    return DMA_NODATA;
}
const device_t *
char_get_device(const int id)
{
    (void) id;
    return &host_printer_device;
}
static size_t
host_printer_write(uint8_t *buf, size_t length, void *priv)
{
    (void) priv;
    for (size_t i = 0; i < length; i++)
        printed_bytes[printed++] = buf[i];
    return length;
}
static uint32_t
host_printer_status(void *priv)
{
    (void) priv;
    return CHAR_LPT_ERROR | CHAR_LPT_SELECT | CHAR_LPT_ACK | (printer_busy ? CHAR_LPT_BUSY : 0);
}
void *
char_init(char_port_t *port, const device_t *device, int instance)
{
    (void) device;
    (void) instance;
    port->attached       = 1;
    port->chardev.flags  = CHAR_LPT_USESTROBE;
    port->chardev.write  = host_printer_write;
    port->chardev.status = host_printer_status;
    port->chardev.priv   = port;
    return port;
}
void
char_update_status(char_port_t *port)
{
    (void) port;
}
static lpt_t *native_lpt;
void *
device_add_inst(const device_t *device, int instance)
{
    if ((device == &lpt_port_native_device) && (instance == 1))
        return native_lpt = device->init(device);
    if ((device == &ns16550_device) && (instance == 4))
        return &ccu2_uart;
    return NULL;
}
static void
irq_notification(uint16_t mask, int set, void *priv)
{
    (void) priv;
    if (set && (mask & (1u << 13)))
        irqs++;
    if (!set && (mask & (1u << 13)))
        irq_withdrawals++;
}
static void
test_update_pending(void)
{
}
int acpi_rtc_status;
void
smi_raise(void)
{
}
int
mouse_get_buttons_ex(void)
{
    return host_buttons;
}
void
mouse_subtract_coords(int *x, int *y, int *ox, int *oy,
                      int min, int max, int invert, int abs)
{
    (void) ox;
    (void) oy;
    (void) min;
    (void) max;
    (void) invert;
    (void) abs;
    *x     = host_x;
    *y     = host_y;
    host_x = host_y = 0;
    coord_polls++;
}
void
postcard_pc98_diag_write(uint8_t value)
{
    (void) value;
}
int sound_card_current[SOUND_CARD_MAX];
void
cpu_bus_stall(int clocks)
{
    (void) clocks;
}
void
mem_mapping_enable(mem_mapping_t *map)
{
    map->enable = 1;
}
void
mem_mapping_disable(mem_mapping_t *map)
{
    map->enable = 0;
}
void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    map->enable = 1;
    map->base   = base;
    map->size   = size;
}
int
pc9801_video_set_cg_backup(void *priv, int select)
{
    (void) priv;
    (void) select;
    return 0;
}
void
nec_pc98_update_sound_switch(nec_pc98_t *d)
{
    (void) d;
}
void
nec_pc98_reset_board(nec_pc98_t *d)
{
    (void) d;
}
void
nec_pc98_set_da_ram_hole(nec_pc98_t *d, int open)
{
    (void) d;
    (void) open;
}

void
mouse_set_buttons(UNUSED(int buttons))
{
}

void
mouse_set_poll(UNUSED(int (*poll)(void *)), UNUSED(void *priv))
{
}

void *
device_add_params(const device_t *device, void *params)
{
    device_t dev = *device;

    dev.local |= (uintptr_t) params;
    return dev.init(&dev);
}

static pc98_serial_t *
add_serial(pc98_model_t model)
{
    return device_add_params(&serial_pc98_device, (void *) (uintptr_t) model);
}

static void
close_serial(pc98_serial_t *serial)
{
    i8251_device.close(serial->usart);
    serial_pc98_device.close(serial);
}

/* The 36-pin printer port of the later machines, 0140h-014Eh. */
static void
test_ieee1284(void)
{
    static const struct {
        pc98_model_t model;
        int          port;
        int          ecp;
    } expected[] = {
        { PC98_MODEL_VX,   0, 0 },
        { PC98_MODEL_DA,   0, 0 },
        { PC98_MODEL_AP2,  1, 0 },
        { PC98_MODEL_AN,   1, 1 },
        { PC98_MODEL_BX4,  1, 1 },
        { PC98_MODEL_XE10, 1, 1 }
    };

    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        device_t dev = lpt_pc98_device;

        io_bus_reset();
        lpt_set_next_inst(0);
        dev.local       = expected[i].model;
        pc98_lpt_t *lpt = dev.init(&dev);
        lpt_devices_init();
        CHECK((io_slots[0x140].in != NULL) == expected[i].port);
        CHECK((io_slots[0x14e].in != NULL) == expected[i].port);
        if (expected[i].port) {
            /* Only the mode register answers until bit 4 selects the port. */
            CHECK(io_in(0x149) == 0x00 && io_in(0x140) == 0xff && io_in(0x14e) == 0xff);
            io_out(0x149, 0x10);
            CHECK(io_in(0x149) == 0x10 && io_in(0x14e) == 0x01);

            /* A byte goes out on STROBE. */
            const unsigned before = printed;
            io_out(0x142, 0x04);
            io_out(0x140, 'P');
            CHECK(io_in(0x140) == 'P' && printed == before);
            io_out(0x142, 0x05);
            io_out(0x142, 0x04);
            CHECK(printed == before + 1 && printed_bytes[before] == 'P');

            /* Without ECP, selecting it keeps the mode and takes the rest. */
            io_out(0x14e, 0x34);
            CHECK(io_in(0x14e) == 0x35);
            io_out(0x14e, 0x70);
            CHECK(io_in(0x14e) == (expected[i].ecp ? 0x71 : 0x31));
            io_out(0x14e, 0xc0);
            CHECK(io_in(0x14e) == 0xc1);

            lpt_pc98_device.reset(lpt);
            CHECK(io_in(0x149) == 0x00 && io_in(0x140) == 0xff);
        }
        lpt_devices_close(0);
        lpt_pc98_device.close(lpt);
        lpt_port_native_device.close(native_lpt);
    }
}

/* A line on COM1 that notes what is sent and when, and offers line_left bytes,
 * the next one line_gap us after the last was taken. */
static struct {
    uint8_t  sent[64];
    unsigned count;
    uint64_t last;
    unsigned left;
    uint64_t ready;
    double   gap;
    uint8_t  next;
} line;

static void
line_write(UNUSED(void *priv), uint8_t val)
{
    if (line.count < sizeof(line.sent))
        line.sent[line.count] = val;
    line.count++;
    line.last = tsc;
}

static int
line_read(UNUSED(void *priv))
{
    if (!line.left || (tsc < line.ready))
        return -1;
    line.left--;
    line.ready = tsc + (uint64_t) line.gap;
    return line.next++;
}

static uint32_t line_modem;

static uint32_t
line_status(UNUSED(void *priv))
{
    return line_modem;
}

static serial_backend_t line_backend = { .read_byte = line_read, .write_byte = line_write };

/* Both directions run at the line's speed: ten bit times a character at 8N1. */
static void
test_serial_speed(void)
{
    static const int bauds[] = { 1200, 9600, 19200, 38400 };

    memset(timers, 0, sizeof(timers));
    io_bus_reset();
    pc98_serial_t *serial = add_serial(PC98_MODEL_BX4);

    i8251_endpoint(serial->usart)->be = &line_backend;
    for (unsigned i = 0; i < sizeof(bauds) / sizeof(bauds[0]); i++) {
        const double byte_us = 10000000.0 / bauds[i];

        i8251_device.reset(serial->usart);
        i8251_set_clock(serial->usart, bauds[i] * 16.0);
        io_out(0x32, 0x4e);
        io_out(0x32, 0x27);

        /* Written whenever TxRDY allows, 50 bytes take 49 characters from the
         * first start bit to the last, in order. */
        memset(&line, 0, sizeof(line));
        uint64_t first = 0;
        for (unsigned n = 0; n < 50; n++) {
            while (!(io_in(0x32) & I8251_ST_TXRDY))
                run_timers(1.0);
            if (n == 1)
                first = line.last;
            io_out(0x30, (uint8_t) n);
        }
        while (!(io_in(0x32) & I8251_ST_TXEMPTY))
            run_timers(1.0);
        double per_byte = (double) (line.last - first) / 49.0;
        CHECK(line.count == 50 && line.sent[0] == 0 && line.sent[1] == 1 && line.sent[49] == 49);
        CHECK(per_byte > (byte_us * 0.98) && per_byte < (byte_us * 1.02));

        /* Received from a source that always has a byte, and from one that is
         * itself paced to the line. */
        for (int paced = 0; paced < 2; paced++) {
            memset(&line, 0, sizeof(line));
            line.left            = 50;
            line.gap             = paced ? byte_us : 0.0;
            const uint64_t start = tsc;
            for (unsigned n = 0; n < 50; n++) {
                while (!(io_in(0x32) & I8251_ST_RXRDY) && ((tsc - start) < 5000000))
                    run_timers(1.0);
                CHECK(io_in(0x30) == n);
            }
            per_byte = (double) (tsc - start) / 50.0;
            CHECK(per_byte > (byte_us * 0.95) && per_byte < (byte_us * 1.15));
        }
    }
    close_serial(serial);
}

/* The 16-byte FIFOs at 0130h-0138h. */
static void
test_serial_fifo(void)
{
    static const struct {
        pc98_model_t model;
        int          fifo;
        int          extras; /* 0034h, 013Ah, 0434h */
    } expected[] = {
        { PC98_MODEL_VX,   0, 0 },
        { PC98_MODEL_DA,   0, 0 },
        { PC98_MODEL_AP2,  0, 0 },
        { PC98_MODEL_AN,   1, 0 },
        { PC98_MODEL_BX4,  1, 1 },
        { PC98_MODEL_XE10, 1, 1 }
    };
    static const uint8_t triggers[4] = { 1, 4, 8, 14 };
    serial_backend_t     be          = line_backend;

    memset(timers, 0, sizeof(timers));
    for (unsigned i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        io_bus_reset();
        pc98_serial_t *serial = add_serial(expected[i].model);
        CHECK(io_slots[0x30].in != NULL);
        for (uint16_t p = 0x130; p <= 0x138; p += 2)
            CHECK((io_slots[p].in != NULL) == expected[i].fifo);
        CHECK((io_slots[0x34].in != NULL) == expected[i].extras);
        CHECK((io_slots[0x13a].in != NULL) == expected[i].extras);
        CHECK((io_slots[0x434].in != NULL) == expected[i].extras);
        close_serial(serial);
    }

    io_bus_reset();
    pc98_serial_t *serial = add_serial(PC98_MODEL_AN);
    memset(&line, 0, sizeof(line));
    line_modem = CHAR_COM_CTS | CHAR_COM_DSR;
    be.status  = line_status;
    i8251_endpoint(serial->usart)->be = &be;
    serial_pc98_device.reset(serial);
    i8251_device.reset(serial->usart);
    i8251_set_clock(serial->usart, 9600.0 * 16.0);
    io_out(0x32, 0x4e);
    io_out(0x32, 0x27);
    pic.irr = 0;

    /* Off, as after the ITF's 00h and 06h: no status and no data here. */
    io_out(0x138, 0x00);
    io_out(0x138, 0x06);
    CHECK(io_in(0x138) == 0x00 && io_in(0x132) == 0xff && io_in(0x130) == 0xff);
    io_out(0x130, 'x');
    run_timers(3000.0);
    CHECK(line.count == 0);

    /* The reset bits do not stick; the rest reads back. */
    io_out(0x138, 0xdf);
    CHECK(io_in(0x138) == 0xd9);
    io_out(0x138, 0x07);
    CHECK(io_in(0x138) == 0x01 && io_in(0x132) == 0x03);

    /* Sixteen bytes written at once, as ser8251f.vxd does, all go out. */
    pc98_serial_set_irq_mask(serial, 4);
    CHECK((pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x02);
    for (unsigned n = 0; n < 16; n++)
        io_out(0x130, (uint8_t) (0x40 + n));
    CHECK(!(io_in(0x132) & 0x03) && !(io_in(0x32) & 0x05));
    CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
    run_timers(5000.0);
    CHECK(line.count > 3 && line.count < 7 && !(pic.irr & (1u << 4)));
    run_timers(14000.0);
    CHECK(line.count == 16 && (io_in(0x132) & 0x03) == 0x03 && (pic.irr & (1u << 4)));
    for (unsigned n = 0; n < 16; n++)
        CHECK(line.sent[n] == 0x40 + n);

    /* Refilled on each interrupt, 100 us late, the line never goes idle: 160
     * bytes at 38400 bps take 159 characters from the first to the last. */
    i8251_set_clock(serial->usart, 38400.0 * 16.0);
    memset(&line, 0, sizeof(line));
    uint64_t first = 0;
    for (unsigned n = 0; n < 160; n++) {
        if (!(n & 15)) {
            while (!(pic.irr & (1u << 4)))
                run_timers(1.0);
            run_timers(100.0);
        }
        io_out(0x130, (uint8_t) n);
        if (!n) {
            run_timers(30.0);
            first = line.last;
        }
    }
    run_timers(10000.0);
    CHECK(line.count == 160);
    CHECK((line.last - first) > 40500 && (line.last - first) < 42300);
    i8251_set_clock(serial->usart, 9600.0 * 16.0);

    /* Turning the FIFOs off does not lose what was still waiting. */
    memset(&line, 0, sizeof(line));
    for (unsigned n = 0; n < 8; n++)
        io_out(0x130, (uint8_t) n);
    io_out(0x138, 0x00);
    CHECK(!(io_in(0x32) & 0x05));
    run_timers(12000.0);
    CHECK(line.count == 8 && line.sent[7] == 7 && (io_in(0x32) & 0x05) == 0x05);

    /* The receive interrupt waits for the trigger level, and for a line gone
     * quiet below it reports a timeout. */
    pc98_serial_set_irq_mask(serial, 1);
    for (unsigned i = 0; i < 4; i++) {
        io_out(0x138, (uint8_t) ((i << 6) | 0x07));
        memset(&line, 0, sizeof(line));
        line.left = triggers[i];
        if (i) {
            run_timers(((triggers[i] - 1) * 1041.7) - 100.0);
            CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
            CHECK(io_in(0x132) & 0x04);
        }
        run_timers(1500.0);
        CHECK((pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x04);
        CHECK(io_in(0x130) == 0);
        if (i) {
            CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
            run_timers(4500.0);
            CHECK((pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x0c);
        }
        for (unsigned n = 1; n < triggers[i]; n++)
            CHECK(io_in(0x130) == n);
        CHECK(!(pic.irr & (1u << 4)) && !(io_in(0x132) & 0x04));
        run_timers(6000.0);
        CHECK(!(pic.irr & (1u << 4)));
    }

    /* A guest that does not read holds the line back, and loses nothing. */
    memset(&line, 0, sizeof(line));
    line.left = 40;
    run_timers(60000.0);
    CHECK(line.left == 23 && !(io_in(0x132) & 0x10)); /* 16, and one in the 8251 */
    for (unsigned n = 0; n < 40; n++) {
        CHECK(io_in(0x130) == n);
        run_timers(1100.0);
    }
    CHECK(line.left == 0 && !(io_in(0x132) & 0x04));

    /* CTS dropping interrupts only with bit 4 set, until 0134h is read. */
    pc98_serial_set_irq_mask(serial, 0);
    (void) io_in(0x134);
    line_modem = CHAR_COM_DSR;
    run_timers(2500.0);
    CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
    io_out(0x138, 0x11);
    CHECK((pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x00);
    CHECK(io_in(0x134) == 0x21);
    CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
    line_modem = CHAR_COM_CTS | CHAR_COM_DSR;
    run_timers(2500.0);
    CHECK((pic.irr & (1u << 4)) && io_in(0x134) == 0x31);

    /* A reset empties everything and turns the FIFOs off. */
    io_out(0x130, 'y');
    io_out(0x130, 'z');
    serial_pc98_device.reset(serial);
    CHECK(!(pic.irr & (1u << 4)) && io_in(0x138) == 0x00 && io_in(0x132) == 0xff);
    CHECK(!fifo_get_count(serial->tx_fifo) && !fifo_get_count(serial->rx_fifo));
    close_serial(serial);
}

/* Port 35h bit 0 enables the receive interrupt, bit 1 the one on TxEMPTY and
 * bit 2 the one on TxRDY.  Just after the first byte has moved to the shift
 * register, the 8251 is ready for another but not empty. */
static void
test_serial_irq_enables(void)
{
    memset(timers, 0, sizeof(timers)); /* earlier tests' devices are gone */
    io_bus_reset();
    pc98_serial_t *serial = add_serial(PC98_MODEL_BX4);

    io_out(0x32, 0x4e); /* 8N1, x16 */
    io_out(0x32, 0x27); /* RTS, RxE, DTR, TxEN */
    CHECK((io_in(0x32) & 0x05) == 0x05);
    io_out(0x30, 'A');
    CHECK(!(io_in(0x32) & 0x05));
    pc98_serial_set_irq_mask(serial, 6);
    CHECK(!(pic.irr & (1u << 4)));
    run_timers(200.0); /* a bit takes 104 us */
    CHECK((io_in(0x32) & 0x05) == 0x01);
    pc98_serial_set_irq_mask(serial, 2);
    CHECK(!(pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x01);
    pc98_serial_set_irq_mask(serial, 4);
    CHECK((pic.irr & (1u << 4)) && (io_in(0x136) & 0x0f) == 0x02);
    pc98_serial_set_irq_mask(serial, 2);
    CHECK(!(pic.irr & (1u << 4)));
    run_timers(1000.0);
    CHECK((io_in(0x32) & 0x05) == 0x05 && (pic.irr & (1u << 4)));
    pc98_serial_set_irq_mask(serial, 0);
    CHECK(!(pic.irr & (1u << 4)));
    close_serial(serial);
}

static pc98_mouse_t *
add_mouse(pc98_model_t model)
{
    device_t dev = mouse_pc98_device;

    dev.local = model;
    return dev.init(&dev);
}

static void
test_da_panel_mode(void)
{
    const int modes[] = { 20, 16, 8 };
    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        da_test_mode       = modes[i];
        pc98_mouse_t *da   = add_mouse(PC98_MODEL_DA);
        const uint8_t mode = modes[i] == 8 ? 0x04 : 0;

        CHECK(pc98_pit_clock(PC98_MODEL_DA) == (modes[i] == 20 ? 2457600u : 1996800u));
        pc98_mouse_set_switches(da, 0, 0);
        CHECK(io_in(0x7fdb) == 0xbf);
        CHECK(io_in(0x7fdd) == mode);
        pc98_mouse_set_switches(da, 0, 0x20);
        CHECK(io_in(0x7fdb) == 0xff);
        CHECK(io_in(0x7fdd) == mode);
        mouse_pc98_device.reset(da);
        CHECK(io_in(0x7fdd) == mode);
        CHECK(io_in(0x7fdb) == 0xff);
        mouse_pc98_device.close(da);
        io_bus_reset();

        /* Same PIT divisor and 8251 mode in all three positions. */
        pc98_serial_t *serial = add_serial(PC98_MODEL_DA);
        i8251_write_ctl(serial->usart, 1, 0x4e); /* 8N1, x16 */
        pc98_serial_set_pit_count(serial, 16);
        const int baud = (int) (10000000.0 / i8251_get_char_period(serial->usart) + 0.5);
        CHECK(baud == (modes[i] == 20 ? 9600 : 7800));
        close_serial(serial);
        io_bus_reset();
    }
    da_test_mode = 20;
}

static uint8_t
read_nibble(uint8_t select)
{
    io_out(0x7fdd, select);
    return io_in(0x7fd9);
}

static void
check_keyboard_byte(pc98_kbd_t *board, uint8_t expected)
{
    CHECK(pc98_kbd_in(0x43, board) & I8251_ST_RXRDY);
    CHECK(pc98_kbd_in(0x41, board) == expected);
    CHECK(!(pc98_kbd_in(0x43, board) & I8251_ST_RXRDY));
}

static void
advance_keyboard(pc98_kbd_t *board, unsigned ticks)
{
    for (unsigned i = 0; i < ticks; i++)
        pc98_kbd_tick(board);
}

static void
test_keyboard(void)
{
    const unsigned first_repeat = PC98_KBD_TICKS(500u);
    const unsigned repeat_rate  = PC98_KBD_TICKS(60u);
    pc98_kbd_t     board        = { 0 };

    device_t uart = i8251_device;
    uart.local = 0xff;
    board.usart_kbd = uart.init(&uart);
    i8251_set_status_callbacks(board.usart_kbd, &board, pc98_kbd_rxrdy, NULL, NULL);
    const serial_device_t keyboard = {
        .control_callback = pc98_kbd_control,
        .dev_write = pc98_kbd_dev_write,
        .priv = &board
    };
    serial_endpoint_attach_device(i8251_endpoint(board.usart_kbd), &keyboard);
    pc98_kbd_clear(&board);
    pc98_kbd_out(0x43, 0x5e, &board);
    pc98_kbd_out(0x43, 0x16, &board);

    /* #9763: leave the make unread while the game masks IRQ1. The release
     * is still in the keyboard FIFO when the keyboard is reset. */
    pc98_keyboard_host(0x01, 1, &board); /* Esc is PC-98 code 00h. */
    advance_keyboard(&board, 1);
    pc98_keyboard_host(0x01, 0, &board);
    advance_keyboard(&board, 10);
    CHECK((pic.irr & 2) && board.kbd_count == 1);
    pc98_kbd_out(0x43, 0x3a, &board); /* VX BIOS keyboard reset sequence. */
    pc98_kbd_out(0x43, 0x32, &board);
    pc98_kbd_out(0x43, 0x16, &board);
    advance_keyboard(&board, 2);
    CHECK(!(pic.irr & 2));
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    /* A key still held through reset must be reported exactly once. */
    pc98_keyboard_host(0x1c, 1, &board);
    advance_keyboard(&board, 1);
    pc98_kbd_dev_write(NULL, &board, 0xff);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1c);
    pc98_keyboard_host(0x1c, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9c);
    advance_keyboard(&board, 1);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    /* The device's own reset withdraws IRQ1 and turns the LEDs off. */
    board.kbd_leds = 0x04;
    picint(1u << 1);
    keyboard_pc98_device.reset(&board);
    CHECK(!(pic.irr & 2) && !board.kbd_leds && !board.kbd_count);

    pc98_keyboard_host(0x14b, 1, &board);
    pc98_keyboard_host(0x14b, 1, &board); /* Host repeat must not toggle the VX BIOS bitmap. */
    advance_keyboard(&board, 1);
    CHECK(pic.irr & 2);
    check_keyboard_byte(&board, 0x3b);
    CHECK(!(pic.irr & 2));
    advance_keyboard(&board, first_repeat - 2);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, repeat_rate - 1);
    check_keyboard_byte(&board, 0xbb);
    pc98_keyboard_host(0x14b, 0, &board); /* Release during a queued repeat. */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);
    advance_keyboard(&board, first_repeat);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    pc98_keyboard_host(0x14b, 1, &board);
    pc98_keyboard_host(0x14d, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3c);
    pc98_keyboard_host(0x14d, 0, &board);
    advance_keyboard(&board, first_repeat);
    check_keyboard_byte(&board, 0xbc); /* The preceding Left key never resumes repeating. */
    advance_keyboard(&board, repeat_rate);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    pc98_keyboard_host(0x14b, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);

    board.host_keyboard_layout = PC98_HOST_KEYS_US_PC98;
    pc98_kbd_out(0x43, 0x12, &board); /* Receiver disabled. */
    pc98_keyboard_host(0x1c, 1, &board);
    pc98_keyboard_host(0x11c, 1, &board); /* Keypad and main Enter share one code. */
    pc98_keyboard_host(0x11c, 0, &board);
    advance_keyboard(&board, first_repeat * 2);
    CHECK(board.kbd_count == 1); /* Pausing RX does not accumulate repeats. */
    pc98_kbd_out(0x43, 0x16, &board);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1c);
    pc98_keyboard_host(0x1c, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9c);

    /* A US-layout symbol can move to another guest scan code when the
     * physical Shift key changes while the symbol is held. */
    pc98_keyboard_host(0x03, 1, &board); /* 2 */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x02);
    pc98_keyboard_host(0x2a, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    advance_keyboard(&board, first_repeat - 2);
    check_keyboard_byte(&board, 0x82);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1a); /* @ */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    pc98_keyboard_host(0x03, 0, &board);
    pc98_keyboard_host(0x2a, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9a);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    /* PC-9801-119 keys: VF5 always; right Shift apart and the Windows and
     * Application keys only on a 486 board after command 95h mode 3. */
    board.host_keyboard_layout = PC98_HOST_KEYS_NATIVE;
    pc98_keyboard_host(0x5d, 1, &board); /* F13 / VF5 */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x56);
    pc98_keyboard_host(0x5d, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xd6);
    pc98_kbd_dev_write(NULL, &board, 0x95); /* VX: no 9xh commands at all */
    advance_keyboard(&board, 1);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    pc98_keyboard_host(0x15b, 1, &board);
    pc98_keyboard_host(0x15b, 0, &board);
    pc98_keyboard_host(0x036, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70); /* Windows key dropped, right Shift is Shift */
    pc98_keyboard_host(0x036, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    board.is_486 = 1;
    board.is_119 = 1;
    pc98_kbd_dev_write(NULL, &board, 0x95);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_kbd_dev_write(NULL, &board, 0x03);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_keyboard_host(0x15b, 1, &board);
    pc98_keyboard_host(0x15c, 1, &board);
    pc98_keyboard_host(0x15d, 1, &board);
    pc98_keyboard_host(0x036, 1, &board);
    pc98_keyboard_host(0x02a, 1, &board);
    static const uint8_t mode3[] = { 0x77, 0x78, 0x79, 0x7d, 0x70, 0xf7, 0xf8, 0xf9, 0xfd, 0xf0 };
    for (size_t i = 0; i < sizeof(mode3); i++) {
        if (i == 5) {
            pc98_keyboard_host(0x15b, 0, &board);
            pc98_keyboard_host(0x15c, 0, &board);
            pc98_keyboard_host(0x15d, 0, &board);
            pc98_keyboard_host(0x036, 0, &board);
            pc98_keyboard_host(0x02a, 0, &board);
        }
        advance_keyboard(&board, 1);
        check_keyboard_byte(&board, mode3[i]);
    }
    advance_keyboard(&board, first_repeat); /* None of them repeats. */
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    pc98_kbd_dev_write(NULL, &board, 0x95); /* Mode 1, the Windows 95 default */
    pc98_kbd_dev_write(NULL, &board, 0x01);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_keyboard_host(0x15d, 1, &board);
    pc98_keyboard_host(0x15d, 0, &board);
    pc98_keyboard_host(0x036, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    pc98_keyboard_host(0x036, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    /* A keyboard reset returns to mode 0. */
    pc98_kbd_dev_write(NULL, &board, 0x95);
    pc98_kbd_dev_write(NULL, &board, 0x03);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_kbd_dev_write(NULL, &board, 0xff);
    pc98_keyboard_host(0x15c, 1, &board);
    pc98_keyboard_host(0x15c, 0, &board);
    advance_keyboard(&board, 2);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    uart.close(board.usart_kbd);
    free(board.kbd_fifo);
}

static void
test_soft_keyboard(void)
{
    pc98_kbd_t board;
    memset(&board, 0, sizeof(board));
    memset(board.host_code, 0xff, sizeof(board.host_code));
    memset(board.soft_code, 0xff, sizeof(board.soft_code));
    board.kbd_repeat_scan     = 0xffff;
    board.kbd_repeat_delay_ms = 500;
    board.kbd_repeat_rate_ms  = 60;
    board.kbd_generation      = 42;
    board.host_keyboard_layout = PC98_HOST_KEYS_US_PC98;

    device_t uart = i8251_device;
    uart.local    = 0xff;
    board.usart_kbd = uart.init(&uart);
    i8251_set_status_callbacks(board.usart_kbd, &board, pc98_kbd_rxrdy, NULL, NULL);
    const serial_device_t kbd_sd = {
        .control_callback = pc98_kbd_control,
        .dev_write        = pc98_kbd_dev_write,
        .priv             = &board
    };
    serial_endpoint_attach_device(i8251_endpoint(board.usart_kbd), &kbd_sd);
    /* Enable 8251 receiver */
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x40, &board);
    pc98_kbd_out(0x43, 0x5e, &board);
    pc98_kbd_out(0x43, 0x15, &board);

    /* Direct PC-98 scancodes bypass host US ANSI translation. */
    pc98_kbd_soft_key_board(&board, 0x1a, 1); /* @ */
    pc98_kbd_soft_key_board(&board, 0x1a, 0);
    pc98_kbd_soft_key_board(&board, 0x0c, 1); /* ^ */
    pc98_kbd_soft_key_board(&board, 0x0c, 0);
    CHECK(board.kbd_count == 4);
    CHECK(board.kbd_fifo[0] == 0x1a && board.kbd_fifo[1] == 0x9a);
    CHECK(board.kbd_fifo[2] == 0x0c && board.kbd_fifo[3] == 0x8c);
    board.kbd_rp = board.kbd_count = 0;

    /* Refcount coexistence with host keyboard: 1 make, 1 break. */
    pc98_keyboard_host(0x1e, 1, &board); /* host A -> 0x1d */
    pc98_kbd_soft_key_board(&board, 0x1d, 1);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0x1d);
    pc98_keyboard_host(0x1e, 0, &board);
    CHECK(board.kbd_count == 1); /* still held by soft key */
    pc98_kbd_state_t st;
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.active == 1 && st.is_486 == 0 && st.generation == 42);
    CHECK(st.down[0x1d] == 1 && st.host_down[0x1d] == 0);
    pc98_kbd_soft_key_board(&board, 0x1d, 0);
    CHECK(board.kbd_count == 2 && board.kbd_fifo[1] == 0x9d);
    board.kbd_rp = board.kbd_count = 0;

    /* Classic VX: Right Shift maps to 0x70; Win95 keys (0x77..0x79) are ignored. */
    pc98_kbd_soft_key_board(&board, 0x7d, 1);
    pc98_kbd_soft_key_board(&board, 0x77, 1);
    pc98_kbd_soft_key_board(&board, 0x78, 1);
    pc98_kbd_soft_key_board(&board, 0x79, 1);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0x70);
    pc98_kbd_soft_release_all_board(&board);
    CHECK(board.kbd_count == 2 && board.kbd_fifo[1] == 0xf0);
    board.kbd_rp = board.kbd_count = 0;

    /* 486 BX4 in mode 3 (95h 03h): separate RShift (0x7d) & Win/App even with US layout. */
    board.is_486   = 1;
    board.is_119   = 1;
    board.kbd_leds = 0x0c; /* CAPS + KANA */
    pc98_kbd_command(&board, 0x95);
    pc98_kbd_command(&board, 0x03);
    board.kbd_rp = board.kbd_count = 0;
    pc98_kbd_soft_key_board(&board, 0x7d, 1);
    pc98_kbd_soft_key_board(&board, 0x77, 1);
    pc98_kbd_soft_key_board(&board, 0x79, 1);
    CHECK(board.kbd_count == 3);
    CHECK(board.kbd_fifo[0] == 0x7d && board.kbd_fifo[1] == 0x77 && board.kbd_fifo[2] == 0x79);
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.is_486 == 1 && st.leds == 0x0c && st.ext_mode == 3);
    CHECK(st.down[0x7d] == 1 && st.down[0x77] == 1 && st.down[0x79] == 1);

    /* Keyboard reset returns to mode 0; releasing 0x7d still breaks 0x7d cleanly. */
    pc98_kbd_clear(&board);
    board.kbd_rp = board.kbd_count = 0;
    pc98_kbd_soft_key_board(&board, 0x7d, 0);
    CHECK(board.kbd_code_users[0x7d] == 0);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0xfd);
    pc98_kbd_soft_release_all_board(&board);
    board.kbd_rp = board.kbd_count = 0;

    /* Soft-key repeat works even when keyboard_repeat_mode == KEYBOARD_REPEAT_HOST. */
    int saved_repeat_mode = keyboard_repeat_mode;
    keyboard_repeat_mode  = KEYBOARD_REPEAT_HOST;
    pc98_kbd_soft_key_board(&board, 0x10, 1); /* Q */
    CHECK(board.kbd_repeat_scan == (PC98_KBD_REPEAT_SOFT | 0x10u));
    CHECK(board.kbd_repeat_ticks > 0);
    board.kbd_rp = board.kbd_count = 0;
    board.kbd_repeat_ticks         = 1;
    board.kbd_repeat_wait_us       = 0;
    pc98_kbd_tick(&board);
    /* First byte (break 0x90) is immediately drained into the 8251; make 0x10 remains queued. */
    CHECK(pc98_kbd_in(0x41, &board) == 0x90);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[board.kbd_rp] == 0x10);
    pc98_kbd_soft_key_board(&board, 0x10, 0);
    keyboard_repeat_mode = saved_repeat_mode;

    /* Release-all does not disturb host-held keys. */
    board.kbd_rp = board.kbd_count = 0;
    pc98_keyboard_host(0x1f, 1, &board); /* host S -> 0x1e */
    pc98_kbd_soft_key_board(&board, 0x20, 1); /* soft F */
    pc98_kbd_soft_release_all_board(&board);
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.host_down[0x1e] == 1 && st.down[0x1e] == 1 && st.down[0x20] == 0);
    pc98_keyboard_host(0x1f, 0, &board);

    uart.close(board.usart_kbd);
    free(board.kbd_fifo);
}

int
main(void)
{
    /* Actual edge-PIC IRR logic, with scheduling alone replaced. Keep the
     * slave masked as during POST: a source may latch before BIOS unmasks it. */
    update_pending = test_update_pending;
    pic.icw3       = 0x80; /* PC-98 slave cascade on master IR7. */
    pic2.icw1      = 0x11;
    pic2.imr       = 0xff;
    pic_set_irq_callback(irq_notification, NULL);

    /* A timer callback can reprogram the PIT with OUT still high. */
    pc98_pit_irq(1, 0, NULL);
    CHECK(pic.irr & 1);
    pic.interrupt = 0;
    pic_acknowledge(&pic);
    pic_action(&pic, 0, 1, 0);
    pc98_pit_irq(1, 1, NULL);
    CHECK(!(pic.irr & 1));
    pc98_pit_irq(0, 1, NULL);
    pc98_pit_irq(1, 0, NULL);
    CHECK(pic.irr & 1);
    pc98_pit_irq(0, 1, NULL);

    test_keyboard();
    test_soft_keyboard();

    test_da_panel_mode();

    pc98_mb_t board;
    memset(&board, 0, sizeof(board));
    pc98_ppi_init(&board);
    da_test_mode = 16;
    pc98_mouse_t *other = add_mouse(PC98_MODEL_VX);
    da_test_mode = 20;
    CHECK(io_in(0x7fdb) == 0x00);
    io_bus_reset();
    pc98_mouse_t *mouse = add_mouse(PC98_MODEL_VX);
    mouse_pc98_device.close(other);
    CHECK(io_slots[0x98d7].in == NULL && io_slots[0x98d7].out == NULL);
    /* VX power-on DIP setting: internal RAM connected. */
    pc98_mouse_set_switches(mouse, 0, 0x7c);
    CHECK(io_in(0x7fd9) == 0xe0);
    CHECK(io_in(0x7fdb) == 0x40);
    CHECK(io_in(0x7fdd) == 0x08);
    /* SW1-5/6 and CPU mode pins must still be readable beside mouse control. */
    pc98_mouse_set_switches(mouse, PC98_SW1_5 | PC98_SW1_6, 0x7c);
    CHECK(io_in(0x7fdd) == 0x0b);
    pc98_mouse_set_switches(mouse, PC98_SW1_5 | PC98_SW1_6, 0x80);
    CHECK(io_in(0x7fdd) == 0x0f);
    pc98_mouse_set_switches(mouse, PC98_SW1_5 | PC98_SW1_6, 0);

    io_out(0x7fdd, 0); /* input direction cannot enable IRQ */
    pc98_mouse_tick(mouse);
    CHECK(irqs == 0);
    io_out(0x7fdf, 0x93); /* A/B input, C upper output */
    CHECK(io_in(0x7fdf) == 0x93);

    /* Firmware inhibits IRQs, then the Windows 95 bus mouse driver
     * reconfigures the PPI. Mode set clears the output latch and enables IRQs. */
    io_out(0x7fdf, 0x09);
    io_out(0x7fdd, 0xff);
    CHECK(mouse->counter.control & LOGIBUS_IRQ_OFF);
    io_out(0x7fdf, 0x91);
    io_out(0x7fdb, 0xa5);
    io_out(0x7fdf, 0x11);
    CHECK(!(mouse->counter.control & LOGIBUS_IRQ_OFF));
    io_out(0x7fdf, 0x93);

    host_x = 0x3c;
    host_y = -37;
    pc98_mouse_poll(mouse);
    io_out(0x7fdd, 0x90); /* latch & clear; IRQ inhibited */
    CHECK(mouse->counter.x == 0 && mouse->counter.y == 0);
    CHECK(read_nibble(0x90) == 0xec);
    CHECK(read_nibble(0xb0) == 0xe3);
    CHECK(read_nibble(0xd0) == 0xeb);
    CHECK(read_nibble(0xf0) == 0xed);
    CHECK(read_nibble(0xf0) == 0xed); /* reads don't destroy snapshot */
    host_x       = 9;
    host_y       = 7;
    host_buttons = 1;
    pc98_mouse_poll(mouse);
    CHECK(read_nibble(0x90) == 0x6c);        /* left button active low, old X */
    CHECK(mouse->counter.x == 9 && mouse->counter.y == 7); /* still accumulating */
    CHECK(read_nibble(0x10) == 0x69);        /* live counter */
    io_out(0x7fdf, 0x0f);             /* BSR: PC7 rising edge */
    CHECK(io_in(0x7fd9) == 0x69);
    CHECK(mouse->counter.x == 0 && mouse->counter.y == 0);
    io_out(0x7fdf, 0x0d); /* BSR: PC6 select Y */
    CHECK(io_in(0x7fd9) == 0x67);
    host_buttons = 2;
    pc98_mouse_poll(mouse);
    CHECK(io_in(0x7fd9) == 0xc7);
    host_buttons = 3;
    pc98_mouse_poll(mouse);
    CHECK(io_in(0x7fd9) == 0x47);
    host_buttons = 4;
    pc98_mouse_poll(mouse); /* two-button guest */
    CHECK(io_in(0x7fd9) == 0xe7);

    io_out(0x7fdf, 0x0e); /* release hold */
    host_x = 250;
    pc98_mouse_poll(mouse);
    host_x = 12;
    pc98_mouse_poll(mouse);
    CHECK(mouse->counter.x == 6); /* physical eight-bit wrap */

    /* A disabled mouse cannot cancel a peer card's pending IRQ13. Neither a
     * PPI write nor a disabled clock tick may clear the PIC's latched edge. */
    picint(1u << 13); /* Stand in for a SCSI card asserting the physical input. */
    CHECK(pic2.irr & 0x20);
    io_out(0x7fdf, 0x09);
    CHECK(pic2.irr & 0x20);
    io_out(0x7fdd, 0x10);
    CHECK(pic2.irr & 0x20);
    unsigned previous_irqs = irqs;
    pc98_mouse_tick(mouse);
    CHECK(irqs == previous_irqs && (pic2.irr & 0x20));
    pic2.interrupt = 5;
    pic_acknowledge(&pic2); /* Only actual PIC acknowledgement consumes it. */
    CHECK(!(pic2.irr & 0x20));
    pic2.isr = 0;

    /* Stationary mouse must still generate interrupts. Inhibit stops future
     * pulses while preserving the current edge and any unrelated slave IRQ. */
    irqs = 0;
    pc98_mouse_tick(mouse);
    CHECK(irqs == 0);
    io_out(0x7fdf, 0x08); /* BSR: clear IRQ inhibit */
    pc98_mouse_tick(mouse);
    pc98_mouse_tick(mouse);
    CHECK(irqs == 2 && (pic2.irr & 0x20));
    picint(1u << 12);
    CHECK(pic2.irr == 0x30);
    unsigned previous_withdrawals = irq_withdrawals;
    pc98_mouse_tick(mouse);
    CHECK(irqs == 3 && pic2.irr == 0x30);
    CHECK(irq_withdrawals == previous_withdrawals);
    io_out(0x7fdf, 0x09);
    CHECK(pic2.irr == 0x30);
    pc98_mouse_tick(mouse);
    CHECK(irqs == 3 && pic2.irr == 0x30);
    for (unsigned divider = 0; divider < 4; divider++) {
        tsc = 0;
        io_out(0xbfdb, (uint8_t) (0xfc | divider));
        uint64_t period = (mouse->timer.ts_integer << 32) | mouse->timer.ts_frac;
        CHECK(mouse->divider == divider);
        CHECK(period == (uint64_t) ((1000000.0 / (120u >> divider)) * TIMER_USEC));
    }

    mouse_capture = 0;
    host_x        = 4;
    int polls     = coord_polls;
    pc98_mouse_tick(mouse);
    CHECK(coord_polls == polls && host_x == 4);
    video_fullscreen = 1;
    pc98_mouse_tick(mouse);
    CHECK(host_x == 0);
    mouse_type = MOUSE_TYPE_NONE;
    host_x     = 5;
    pc98_mouse_tick(mouse);
    CHECK(host_x == 5);

    picint(1u << 13);
    mouse_pc98_device.reset(mouse);
    CHECK(!(pic2.irr & 0x20) && mouse->divider == 0);
    CHECK(io_in(0x7fdf) == 0x9b); /* every port an input again */
    CHECK(mouse->counter.control == LOGIBUS_IRQ_OFF);
    CHECK(mouse->counter.x == 0 && mouse->counter.latched_x == 0);
    CHECK(logibus_counter_data(&mouse->counter) == 0xe0);

    mouse_pc98_device.close(mouse);

    /* Native printer owns the PPI ports and uses the real common LPT/char
     * strobe pipeline. The host endpoint alone is mocked, just like a file. */
    lpt_ports[0].enabled = 1;
    lpt_ports[0].device  = 1;
    io_installs = 0;
    lpt_set_next_inst(0);
    device_t printer_device = lpt_pc98_device;
    printer_device.local    = PC98_MODEL_VX;
    board.lpt               = printer_device.init(&printer_device);
    CHECK(native_lpt != NULL && native_lpt->addr == 0xffff);
    CHECK(io_installs == 4 && native_lpt->irq == 0xff); /* 40h-46h only */
    CHECK(io_slots[0x149].in == NULL);
    lpt_devices_init();
    com_ports[0].enabled = 1;
    board.serial         = add_serial(PC98_MODEL_VX);
    CHECK(io_slots[0x34].in == NULL && io_slots[0x434].in == NULL);

    /* The classic PIT on a VX: its eight ports, IRQ 0, the buzzer and the
     * RS-232C clock hooked up, all three gates open. */
    cpuclock  = PC98_PIT_CLOCK_8M;
    pit_mode  = 0;
    board.pit = device_add_params(&pc98_pit_device, (void *) (uintptr_t) PC98_MODEL_VX);
    CHECK(!board.pit->fast && board.pit->pit == &test_pit && test_pit.dev_priv == board.pit);
    CHECK(pit_devs[0].data == &test_pit && pc98_baud_pit == board.pit);
    CHECK(pit_resets == 1 && pit_gates == 7 && pit_out_funcs == 3 && pit_load_funcs == 4);
    CHECK(pit_const_set == 4294967296.0);
    for (unsigned i = 0; i < 4; i++)
        CHECK(io_in(0x71 + (i << 1)) == (0xa0 | i) && io_in(0x3fd9 + (i << 1)) == (0xa0 | i));
    pc98_pit_device.close(board.pit);
    CHECK(pc98_baud_pit == NULL);
    for (unsigned p = 0; p < 8; p += 2)
        io_slots[0x71 + p] = io_slots[0x3fd9 + p] = (io_slot_t) { 0 };

    /* The fast one, which the rest of this test uses. */
    pit_mode  = 1;
    board.pit = device_add_params(&pc98_pit_device, (void *) (uintptr_t) PC98_MODEL_VX);
    CHECK(board.pit->fast && board.pit->pit == &test_pitf && test_pitf.dev_priv == board.pit);
    pc98_system_ppi_install_io(&board);

    /* A reset takes back IRQ 0, opens the three gates and silences the buzzer. */
    pit_out1   = 1;
    pit_resets = pit_gates = 0;
    pit_const_set          = 0.0;
    board.pit->buzzer_on   = 1;
    picint(1u << 0);
    pc98_pit_device.reset(board.pit);
    CHECK(!(pic.irr & (1u << 0)) && pit_resets == 1 && pit_gates == 7);
    CHECK(pit_const_set == 4294967296.0);
    CHECK(!speaker_enabled && speaker_output == 1);
    /* Port C bit 3 is active low and gates channel 1's output. */
    io_out(0x37, 6);
    CHECK(speaker_enabled && speaker_output == 1);
    pc98_pitf_speaker(0, 1, &test_pitf);
    CHECK(speaker_enabled && speaker_output == 0);
    io_out(0x37, 7);
    CHECK(!speaker_enabled);
    /* Channel 2 clocks the RS-232C port. */
    pc98_pit_set_serial(board.pit, board.serial);
    pc98_rs_baud_load(0, 13);
    CHECK(board.serial->pit_count == 13);

    io_out(0x37, 13); /* Set system PC6 to inhibit the printer strobe. */
    /* The firmware leaves port C an input, so its pins float high: the RS-232C
     * interrupt mask must come from the output latch. */
    CHECK(io_in(0x37) == 0x9b && board.serial->irq_mask == 0);
    CHECK(!(pic.irr & (1u << 4)));
    io_out(0x37, 5); /* TxRDY, true of an idle 8251 */
    CHECK(board.serial->irq_mask == 4 && (pic.irr & (1u << 4)));
    io_out(0x37, 4);
    CHECK(board.serial->irq_mask == 0 && !(pic.irr & (1u << 4)));
    /* With nothing attached CS and CD float on (low) and CI is off. */
    CHECK((pc98_serial_modem_in(board.serial) & 0xe0) == 0x80);
    io_out(0x40, 'X'); /* reset PPI directions are inputs */
    CHECK(printed == 0 && native_lpt->dat == 0);
    io_out(0x46, 0x82); /* printer A/C output, B input */
    io_out(0x46, 15);   /* PC7 high: idle */
    io_out(0x37, 12);
    io_out(0x40, 'A');
    CHECK(printed == 0);
    io_out(0x46, 14);
    CHECK(printed == 0);
    io_out(0x46, 15);
    CHECK(printed == 1 && printed_bytes[0] == 'A');
    io_out(0x46, 15);
    CHECK(printed == 1);
    io_out(0x40, 'B');
    io_out(0x44, 0x00);
    io_out(0x44, 0x80);
    CHECK(printed == 2 && printed_bytes[1] == 'B');
    /* PSTBM must suppress the raw strobe even when the printer PPI toggles. */
    io_out(0x37, 13);
    io_out(0x40, 'C');
    io_out(0x46, 14);
    io_out(0x46, 15);
    CHECK(printed == 2);
    io_out(0x37, 12);
    printer_busy     = 0;
    uint8_t identity = io_in(0x42);
    CHECK(identity & 4);
    printer_busy = 1;
    CHECK(io_in(0x42) == (identity & ~4u));
    /* SW1-3 and SW1-8 read back beside BUSY, and a reset lifts the mask. */
    CHECK(!(identity & 0x18));
    pc98_lpt_set_switches(board.lpt, PC98_SW1_3 | PC98_SW1_8);
    CHECK((io_in(0x42) & 0x18) == 0x18);
    io_out(0x37, 13);
    lpt_pc98_device.reset(board.lpt);
    io_out(0x46, 0x82);
    io_out(0x46, 15);
    const unsigned before = printed;
    io_out(0x40, 'D');
    io_out(0x46, 14);
    io_out(0x46, 15);
    CHECK(printed == before + 1 && printed_bytes[before] == 'D');
    pc98_pit_device.close(board.pit);
    lpt_pc98_device.close(board.lpt);
    close_serial(board.serial);
    lpt_devices_close(0);
    lpt_port_native_device.close(native_lpt);

    test_ieee1284();
    test_serial_irq_enables();
    test_serial_speed();
    test_serial_fifo();

    /* BX4 98D7h mouse IRQ select & enable, plus extended RS-232C (0034h, 0130h-013Ah, 0434h). */
    pc98_mb_t bx4 = { 0 };
    bx4.model             = PC98_MODEL_BX4;
    pic2.irr              = 0;
    io_bus_reset();
    mouse = add_mouse(PC98_MODEL_BX4);
    CHECK(io_in(0x98d7) == 0x0d); /* INT6, enabled */
    io_out(0x7fdf, 0x93);
    io_out(0x7fdf, 0x08);   /* clear IRQ inhibit */
    io_out(0x98d7, 0x09u); /* vec 4 -> IRQ 10 (pic2 bit 2), enabled */
    pc98_mouse_tick(mouse);
    CHECK(pic2.irr & (1u << 2));
    pic2.irr = 0;
    io_out(0x98d7, 0x08u); /* disabled */
    pc98_mouse_tick(mouse);
    CHECK(!(pic2.irr & (1u << 2)));
    mouse_pc98_device.reset(mouse);
    CHECK(io_in(0x98d7) == 0x0d);
    mouse_pc98_device.close(mouse);

    bx4.serial = add_serial(PC98_MODEL_BX4);
    CHECK(io_in(0x0032) != 0xffu);
    io_out(0x013a, 0xffu);
    CHECK(io_in(0x013a) == 0x8fu);
    const uint8_t iir1 = io_in(0x0136);
    const uint8_t iir2 = io_in(0x0136);
    CHECK(((iir1 ^ iir2) & 0x40u) == 0x40u);
    io_out(0x0138, 0x01u);
    CHECK(io_in(0x0138) == 0x01u);
    io_out(0x0034, 0xb8u);
    CHECK((io_in(0x0034) & 0xb8u) == 0xb8u);
    io_out(0x0434, 0x01u);
    CHECK(io_in(0x0032) == 0xffu && !(pic.irr & (1u << 4)));
    io_out(0x0434, 0x00u);
    CHECK(io_in(0x0032) != 0xffu);
    device_t mbcfg_device = pc98_mbcfg_device;
    mbcfg_device.local    = PC98_MODEL_BX4;
    pc98_mbcfg_t *mbcfg   = mbcfg_device.init(&mbcfg_device);
    pc98_mbcfg_attach(mbcfg, NULL, bx4.serial, NULL);
    CHECK(mbcfg->ccu2 == NULL);
    io_out(0x0411, 0x81u);
    CHECK(io_in(0x0413) == 0x01u);
    io_out(0x0413, 0x00u);
    CHECK(io_in(0x0032) == 0xffu && !(pic.irr & (1u << 4)));
    CHECK(io_in(0x0034) == 0xffu && io_in(0x0138) == 0xffu);
    io_out(0x0434, 0x40u);
    /* A reset connects it again and clears the extended registers. */
    picint(1u << 4);
    serial_pc98_device.reset(bx4.serial);
    CHECK(!(pic.irr & (1u << 4)));
    CHECK(io_in(0x0032) != 0xffu && io_in(0x0434) == 0xbeu);
    CHECK(io_in(0x0138) == 0x00u && io_in(0x013a) == 0x00u && !(io_in(0x0034) & 0xb8u));
    close_serial(bx4.serial);
    io_out(0x0411, 0x21u);
    io_out(0x0413, 0x00u);
    CHECK(fdc_connected == 0);
    pc98_mbcfg_device.reset(mbcfg);
    CHECK(io_in(0x0411) == 0x00u);
    io_out(0x0411, 0x21u);
    CHECK(io_in(0x0413) == 0x01u);
    pc98_mbcfg_device.close(mbcfg);

    /* The Xe10 with COM4 enabled has the 2nd CCU at 238h on IRQ 5, which 91h
     * bit 0 switches and a reset brings back; bit 3 reads back as 0. */
    io_bus_reset();
    com_ports[3].enabled = 1;
    mbcfg_device.local   = PC98_MODEL_XE10;
    mbcfg                = mbcfg_device.init(&mbcfg_device);
    CHECK(ccu2_addr == 0x238 && ccu2_irq == 5);
    io_out(0x0411, 0x91u);
    CHECK(io_in(0x0413) == 0x01u);
    io_out(0x0413, 0x08u);
    CHECK(io_in(0x0413) == 0x00u && ccu2_addr == 0 && ccu2_irq == 0xff);
    pc98_mbcfg_device.reset(mbcfg);
    CHECK(ccu2_addr == 0x238 && ccu2_irq == 5);
    pc98_mbcfg_device.close(mbcfg);
    io_bus_reset();
    com_ports[3].enabled = 0;
    ccu2_addr            = 0;
    mbcfg                = mbcfg_device.init(&mbcfg_device);
    CHECK(mbcfg->ccu2 == NULL && ccu2_addr == 0);
    pc98_mbcfg_device.close(mbcfg);

    /* Without COM1 only the 0434h latch is left. */
    com_ports[0].enabled = 0;
    io_bus_reset();
    bx4.serial = add_serial(PC98_MODEL_BX4);
    CHECK(io_slots[0x30].in == NULL && io_slots[0x34].in == NULL && io_slots[0x130].in == NULL);
    io_out(0x0434, 0xffu);
    CHECK(io_in(0x0434) == 0xffu);
    CHECK((pc98_serial_modem_in(bx4.serial) & 0xe0u) == 0xe0u);
    pc98_serial_set_irq_mask(bx4.serial, 7);
    CHECK(!(pic.irr & (1u << 4)));
    close_serial(bx4.serial);

    printf("PC98 keyboard/mouse/printer: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}

const machine_t machines[] = { { .bus_flags = MACHINE_PC98 } };

int
machine_at_tandy_vis_init(const machine_t *model)
{
    (void) model;
    abort();
}
