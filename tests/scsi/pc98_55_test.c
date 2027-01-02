/* Exercise the real adapter's registered I/O and ROM handlers without
 * redistributing firmware. Synthetic banks have distinct executable bytes. */
#include "../../src/scsi/scsi_pc9801_55.c"
#include <86box/hdd.h>
#include <86box/hdc_ide.h>

double         cpuclock        = 1000000.0;
uint64_t       tsc             = 0;
const device_t lpt_on26_device = { 0 };
const device_t lpt_epat_device = { 0 };
const device_t lpt_epia_device = { 0 };
const device_t lpt_bpck_device = { 0 };
const device_t lpt_frpw_device = { 0 };
const device_t lpt_friq_device = { 0 };
void
hdd_audio_seek(hard_disk_t *hd, uint32_t new_cylinder)
{
    (void) hd;
    (void) new_cylinder;
}

static unsigned checks, failures, irq_mask, target_commands, target_completions, target_stops;
static unsigned irq_assertions, dma_accept, dma_position, dma_drq;
static unsigned dma_limit = 36, dma_verify_mode;
static int      expected_dma;
static uint8_t (*da_f0_read)(uint16_t, void *);
static void (*da_f6_write)(uint16_t, uint8_t, void *);
static int      target_expected_len = 36;
static uint8_t  dma_memory[1024];
static uint8_t  dma_source[1024];
static uint8_t  disk_read_buf[1024];
static uint8_t  disk_write_buf[1024];
static unsigned rom_variants   = 1, next_bus;
static unsigned configured_irq = 5, configured_id = 7;
static const char *configured_bios = "pc9801_55l";
static uint8_t (*io_read)(uint16_t, void *);
static void (*io_write)(uint16_t, uint8_t, void *);
static mem_mapping_t *rom_mapping;
static uint8_t        target_buffer[36];
static ide_tf_t       target_tf;
static scsi_common_t  target_common;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

int
hdd_image_load(int id)
{
    (void) id;
    CHECK(0 && "Synthetic SCSI targets must not load disk images");
    return 0;
}

void(pclog)(const char *fmt, ...) { (void) fmt; }
void(pclog_ex)(const char *fmt, va_list ap)
{
    (void) fmt;
    (void) ap;
}
void
picint_common(uint16_t mask, int level, int set, uint8_t *p)
{
    (void) level;
    (void) p;
    if (set) {
        irq_mask |= mask;
        irq_assertions++;
    } else
        irq_mask &= ~mask;
}
void
dma_set_drq(int ch, int set)
{
    CHECK(ch == expected_dma);
    dma_drq = !!set;
}
int
dma_channel_read(int ch)
{
    CHECK(ch == expected_dma && dma_drq);
    if (dma_verify_mode)
        return DMA_VERIFY;
    if (!dma_accept || dma_position >= dma_limit || dma_position >= sizeof(dma_source))
        return DMA_NODATA;
    const uint8_t val = dma_source[dma_position++];
    return val | (dma_position == dma_limit ? DMA_OVER : 0);
}
int
dma_channel_write(int ch, uint16_t value)
{
    CHECK(ch == expected_dma && dma_drq);
    if (!dma_accept || dma_position >= dma_limit || dma_position >= sizeof(dma_memory))
        return DMA_NODATA;
    dma_memory[dma_position++] = (uint8_t) value;
    return dma_position == dma_limit ? DMA_OVER : 0;
}
/* Timers only expire in run_timers(), which adds up the time they were set for. */
static pc_timer_t *board_timer;
static double      elapsed_us;

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
}
void
timer_on_auto(pc_timer_t *timer, double period)
{
    CHECK(period > 0.0);
    timer->period = period;
    timer->flags |= TIMER_ENABLED;
    board_timer = timer;
}
void
timer_stop(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}
void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}
static void
run_timers(void)
{
    elapsed_us = 0.0;
    for (unsigned n = 0; (n < 100) && board_timer && timer_is_enabled(board_timer); n++) {
        elapsed_us += board_timer->period;
        board_timer->flags &= ~TIMER_ENABLED;
        board_timer->callback(board_timer->priv);
    }
}
double
pc98_dma_byte_us(int channel)
{
    (void) channel;
    return 1.6;
}
double
scsi_bus_get_speed(uint8_t bus)
{
    (void) bus;
    return 5000000.0;
}
int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "base"))
        return 0xcc0;
    if (!strcmp(name, "irq"))
        return configured_irq;
    if (!strcmp(name, "scsi_id"))
        return configured_id;
    return 0;
}
int
device_get_config_hex20(const char *name)
{
    (void) name;
    return 0xdc000;
}
const char *
device_get_config_bios(const char *name)
{
    (void) name;
    return configured_bios;
}
const char *
device_get_bios_file(const device_t *d, const char *name, unsigned int n)
{
    (void) d;
    if (name && !strcmp(name, "pc9801_55u"))
        return n ? PC98_55U_ROM_HIGH : PC98_55U_ROM_LOW;
    return n ? PC98_55L_ROM_HIGH : PC98_55L_ROM_LOW;
}
int
rom_present(const char *path)
{
    if (!strcmp(path, PC98_DA37_ROM_LOW))
        return (rom_variants & 4) != 0;
    if (!strcmp(path, PC98_DA37_ROM_HIGH))
        return (rom_variants & 8) != 0;
    if (strstr(path, "/pc9801_55l/"))
        return (rom_variants & 1) != 0;
    if (strstr(path, "/pc9801_55u/"))
        return (rom_variants & 2) != 0;
    return 0;
}
int
rom_init_interleaved(rom_t *r, const char *low, const char *high,
                     uint32_t addr, int size, int mask, int offset, uint32_t flags)
{
    CHECK(rom_present(low) && rom_present(high));
    CHECK(size == 0x2000 && mask == 0x1fff && offset == 0);
    CHECK(flags == MEM_MAPPING_EXTERNAL);
    r->rom = calloc(1, size);
    if (!r->rom)
        abort();
    /* First bank starts with JMP; the second starts with CALL, as on 55L. */
    memset(r->rom, 0xe9, 0x1000);
    memset(r->rom + 0x1000, 0xe8, 0x1000);
    r->mapping.base = addr;
    r->mapping.size = size;
    r->mapping.exec = r->rom;
    rom_mapping     = &r->mapping;
    return 0;
}
void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t addr, uint32_t size)
{
    m->base = addr;
    m->size = size;
}
void
mem_mapping_set_handler(mem_mapping_t *m,
                        uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                        void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
}
void
mem_mapping_set_p(mem_mapping_t *m, void *p)
{
    m->priv = p;
}
void
mem_mapping_set_exec(mem_mapping_t *m, uint8_t *exec)
{
    m->exec = exec;
}
void
mem_mapping_disable(mem_mapping_t *m)
{
    m->enable = 0;
}
void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
              void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    if (base == 0xf0 || base == 0xf6) {
        CHECK(size == 1);
        if (base == 0xf0)
            da_f0_read = rb;
        else
            da_f6_write = wb;
        return;
    }
    CHECK(base == 0xcc0 && size == 6);
    (void) rw;
    (void) rl;
    (void) ww;
    (void) wl;
    (void) p;
    io_read  = rb;
    io_write = wb;
}
void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
                 void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *p)
{
    if (base == 0xf0 && rb == da_f0_read)
        da_f0_read = NULL;
    if (base == 0xf6 && wb == da_f6_write)
        da_f6_write = NULL;
    (void) size;
    (void) rb;
    (void) rw;
    (void) rl;
    (void) wb;
    (void) ww;
    (void) wl;
    (void) p;
}
uint8_t
scsi_get_bus(void)
{
    return next_bus++;
}
void
scsi_bus_set_speed(uint8_t bus, double speed)
{
    CHECK(bus == 0 && speed == 5000000.0);
}

static void
target_command(scsi_common_t *sc, const uint8_t *cdb)
{
    (void) sc;
    CHECK(scsi_devices[0][2].buffer_length == -1);
    target_commands++;
    target_tf.status = 0;
    if (cdb[0] == 0x12) {
        CHECK(cdb[4] == sizeof(target_buffer));
        target_common.temp_buffer        = target_buffer;
        scsi_devices[0][2].phase         = SCSI_PHASE_DATA_IN;
        scsi_devices[0][2].buffer_length = sizeof(target_buffer);
    } else if (cdb[0] == 0x28) {
        target_common.temp_buffer        = disk_read_buf;
        scsi_devices[0][2].phase         = SCSI_PHASE_DATA_IN;
        scsi_devices[0][2].buffer_length = target_expected_len;
    } else if (cdb[0] == 0x2a) {
        target_common.temp_buffer        = disk_write_buf;
        scsi_devices[0][2].phase         = SCSI_PHASE_DATA_OUT;
        scsi_devices[0][2].buffer_length = target_expected_len;
    } else {
        CHECK(0);
    }
}

static void
target_command_stop(scsi_common_t *sc)
{
    (void) sc;
    target_stops++;
    target_completions++;
    scsi_devices[0][2].phase = SCSI_PHASE_STATUS;
}

static uint8_t
target_phase_data_out(scsi_common_t *sc)
{
    (void) sc;
    target_completions++;
    scsi_devices[0][2].phase = SCSI_PHASE_STATUS;
    return 0;
}

static void
write_reg(void *dev, uint8_t reg, uint8_t value)
{
    io_write(0xcc0, reg, dev);
    io_write(0xcc2, value, dev);
}
static uint8_t
read_reg(void *dev, uint8_t reg)
{
    io_write(0xcc0, reg, dev);
    return io_read(0xcc2, dev);
}
static void
set_count(void *dev, unsigned n)
{
    write_reg(dev, 0x12, (uint8_t) (n >> 16));
    io_write(0xcc2, (uint8_t) (n >> 8), dev);
    io_write(0xcc2, (uint8_t) n, dev);
}
static void
close_adapter(void *dev)
{
    /* The production memory map remains linked until the core tears down;
     * this isolated harness has no linked list, so release its node too. */
    rom_t *bios = ((pc98_55_t *) dev)->bios;
    scsi_pc9801_55_device.close(dev);
    free(bios);
}
static void
test_bank_and_reset(void *dev)
{
    CHECK(rom_mapping->base == 0xdc000 && rom_mapping->size == 0x1000);
    CHECK(rom_mapping->read_b(0xdc000, rom_mapping->priv) == 0xe9);
    /* The firmware's RAM trampoline sets bit 6, then jumps to CS:0000. */
    write_reg(dev, 0x30, 0x40);
    CHECK(read_reg(dev, 0x30) == 0x40);
    CHECK(rom_mapping->read_b(0xdc000, rom_mapping->priv) == 0xe8);
    CHECK(rom_mapping->exec[0] == 0xe8);
    CHECK(rom_mapping->read_w(0xdc010, rom_mapping->priv) == 0xe8e8);
    CHECK(rom_mapping->read_l(0xdc010, rom_mapping->priv) == 0xe8e8e8e8u);
    write_reg(dev, 0x30, 0x41); /* bit 0 does not select the bank */
    CHECK(rom_mapping->exec[0] == 0xe8);
    write_reg(dev, 0x30, 0x01);
    CHECK(rom_mapping->exec[0] == 0xe9);
    write_reg(dev, 0x30, 0x44);
    scsi_pc9801_55_device.reset(dev);
    CHECK(read_reg(dev, 0x30) == 0);
    CHECK(rom_mapping->exec[0] == 0xe9);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, WD_SOURCE_ID, WD_SRC_ER | WD_SRC_ES | 2);
    CHECK(read_reg(dev, WD_SOURCE_ID) == (WD_SRC_ER | WD_SRC_ES | 2));
    write_reg(dev, 0x18, 0x00);
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(irq_mask == (1u << 5));
    CHECK(read_reg(dev, 0x17) == 0);
    CHECK(read_reg(dev, WD_SOURCE_ID) == 0);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    CHECK(read_reg(dev, 0x33) == 0x0f); /* IRQ5, host ID7 */

    /* Pulsing PC98_55_BUS_RESET must not leave a spurious reset IRQ or clobber own_id. */
    write_reg(dev, 0x30, 0x06);
    write_reg(dev, 0x30, 0x04);
    CHECK(irq_mask == 0);
    CHECK(io_read(0xcc0, dev) == 0);
    CHECK(((pc98_55_t *) dev)->wd.own_id == 7);
    scsi_devices[0][0].type = SCSI_FIXED_DISK;
    write_reg(dev, 0x15, 0);
    write_reg(dev, 0x18, 0x07);
    CHECK(read_reg(dev, 0x17) == 0x11);
    CHECK(read_reg(dev, 0x17) == 0x8a);
    CHECK(irq_mask == 0);
    write_reg(dev, 0x18, 0x04); /* DISCONNECT */
    CHECK(((pc98_55_t *) dev)->wd.scsibus.state == STATE_IDLE);
    CHECK(((pc98_55_t *) dev)->wd.scsibus.bus_out == 0);
    scsi_devices[0][0].type = SCSI_NONE;
}

static void
test_vendor_check_register(void *dev)
{
    /* Both the board BIOS (0x55 -> 0xAA) and the NetWare 3.11J PC98SCSI
       driver (0xA5 -> 0x5A) use indirect register 0x32 as a one's
       complement vendor-check scratch byte. */
    CHECK(read_reg(dev, 0x32) == 0x02);
    write_reg(dev, 0x32, 0x55);
    CHECK(read_reg(dev, 0x32) == 0xaa);
    write_reg(dev, 0x32, 0xa5);
    CHECK(read_reg(dev, 0x32) == 0x5a);
    write_reg(dev, 0x32, 0x00);
    CHECK(read_reg(dev, 0x32) == 0xff);
}

static void
test_bios_transfer(void *dev, int use_dma, int control_before_select)
{
    const uint8_t inquiry[] = { 0x12, 0, 0, 0, sizeof(target_buffer), 0 };
    target_commands = target_completions = dma_position = 0;
    dma_accept                                          = use_dma;
    write_reg(dev, 0x30, 0x04);
    if (use_dma && control_before_select)
        write_reg(dev, 0x01, 0x88);
    write_reg(dev, 0x15, 2);
    write_reg(dev, 0x18, 0x07);
    CHECK(read_reg(dev, 0x17) == 0x11);
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(irq_mask == (1u << 5));
    CHECK(read_reg(dev, 0x17) == 0x8a);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    set_count(dev, sizeof(inquiry));
    write_reg(dev, 0x18, 0x20);
    run_timers();
    io_write(0xcc0, 0x19, dev);
    for (unsigned n = 0; n < sizeof(inquiry); n++) {
        CHECK(io_read(0xcc0, dev) == 0x21); /* exact 55L polling condition */
        io_write(0xcc2, inquiry[n], dev);
    }
    CHECK(target_commands == 1);
    CHECK(read_reg(dev, 0x17) == 0x19);
    set_count(dev, sizeof(target_buffer));
    if (use_dma) {
        CHECK(io_read(0xcc4, dev) == 0);
        if (!control_before_select)
            write_reg(dev, 0x01, 0x88);
        io_write(0xcc4, 0x01, dev);
        CHECK(io_read(0xcc4, dev) == 0);
    }
    const unsigned before_completion = irq_assertions;
    write_reg(dev, 0x18, 0x20);
    run_timers();
    if (use_dma) {
        CHECK(dma_position == sizeof(target_buffer));
        CHECK(!memcmp(dma_memory, target_buffer, sizeof(target_buffer)));
        CHECK(dma_drq == 0);
        io_write(0xcc4, 0x02, dev);
    } else {
        io_write(0xcc0, 0x19, dev);
        for (unsigned n = 0; n < sizeof(target_buffer); n++) {
            CHECK(io_read(0xcc0, dev) == 0x21);
            CHECK(io_read(0xcc2, dev) == target_buffer[n]);
        }
    }
    CHECK(target_completions == 1);
    CHECK(io_read(0xcc0, dev) == 0x80); /* no stale BSY/DBR */
    CHECK(read_reg(dev, 0x17) == 0x1b);
    CHECK(irq_assertions == before_completion + 1); /* one completion, new phase */
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    /* Consume status and COMMAND COMPLETE using the BIOS's single-byte INFO. */
    write_reg(dev, 0x18, 0xa0);
    CHECK(io_read(0xcc0, dev) == 0x21);
    CHECK(read_reg(dev, 0x19) == 0);
    CHECK(read_reg(dev, 0x17) == 0x1f);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    write_reg(dev, 0x18, 0xa0);
    CHECK(read_reg(dev, 0x19) == 0);
    CHECK(read_reg(dev, 0x17) == 0x20);
    write_reg(dev, 0x18, 0x03);
    CHECK(read_reg(dev, 0x17) == 0x85);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    CHECK(read_reg(dev, 0x13) == 0 && read_reg(dev, 0x14) == 0);
}
static void
test_level2_select_transfer_dma(void *dev, unsigned expected_irq)
{
    const uint8_t inquiry[] = { 0x12, 0, 0, 0, sizeof(target_buffer), 0 };
    target_commands = target_completions = dma_position = 0;
    dma_accept                                          = 1;
    target_common.callback                              = 500.0 + (36.0 * 0.2); /* the bus time included, like a hard disk's */
    memset(dma_memory, 0, sizeof(dma_memory));
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(inquiry); n++)
        io_write(0xcc2, inquiry[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, sizeof(target_buffer));
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09); /* WD_CMD_SELECT_TRANSFER */

    /* Reading the ports must not make the data arrive early. */
    for (unsigned n = 0; n < 100; n++) {
        (void) io_read(0xcc0, dev);
        (void) io_read(0xcc2, dev);
    }
    write_reg(dev, 0x01, 0x88);
    CHECK(dma_position == 0);
    CHECK(irq_mask == 0);

    /* The target's 500 us, then 36 bytes at the DMA channel's 1.6 us. */
    run_timers();
    CHECK(elapsed_us >= 500.0 + (36.0 * 1.6) - 0.01);
    CHECK(elapsed_us <= 500.0 + (36.0 * 1.6) + 10.0);
    target_common.callback = 0.0;
    CHECK(dma_position == sizeof(target_buffer));
    CHECK(!memcmp(dma_memory, target_buffer, sizeof(target_buffer)));
    CHECK(irq_mask == (1u << expected_irq));
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(read_reg(dev, 0x17) == 0x16);
    CHECK(read_reg(dev, 0x0f) == 0);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    io_write(0xcc4, 0x02, dev);
}
/* A short reply must not arrive while the host is still setting up the board. */
static void
test_pace_start(void)
{
    wd33c93_t wd = { 0 };

    wd33c93_pace_init(&wd, 0.1, 50.0, 10.0);
    wd.xfer_count = 8;
    CHECK(wd33c93_pace_start(&wd) == 10.0);
    wd.pace_started   = 0;
    wd.xfer_count     = 10;
    wd.scsibus.period = 502.0; /* 2 us of it is the bus time of 10 bytes */
    CHECK(wd33c93_pace_start(&wd) == 501.0);
    CHECK(wd.scsibus.period == 0.0);
}

static void
test_level2_split_read_dma(void *dev)
{
    const uint8_t read10[] = { 0x28, 0, 0, 0, 0, 1, 0, 0, 1, 0 };
    for (unsigned n = 0; n < 100; n++)
        disk_read_buf[n] = (uint8_t) (0xa0 ^ n);
    memset(dma_memory, 0, sizeof(dma_memory));
    target_expected_len = 100;
    target_commands = target_completions = dma_position = 0;
    dma_accept = 1;
    dma_limit  = 200; /* Oversized 8237 count, as programmed by the BIOS */
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(read10); n++)
        io_write(0xcc2, read10[n], dev);
    write_reg(dev, 0x15, 2);

    /* Chunk 1: 60 bytes */
    set_count(dev, 60);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09); /* WD_CMD_SELECT_TRANSFER */
    run_timers();
    CHECK(target_commands == 1);
    CHECK(target_completions == 0);
    CHECK(dma_position == 60);
    CHECK(!memcmp(dma_memory, disk_read_buf, 60));
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(read_reg(dev, 0x17) == 0x49); /* Unexpected Data-In phase */
    CHECK(read_reg(dev, 0x10) == 0x46); /* WD_PHASE_TRANSFER_COUNT */
    CHECK(read_reg(dev, 0x13) == 0 && read_reg(dev, 0x14) == 0);
    io_write(0xcc4, 0x02, dev);

    /* Chunk 2: 55U writes WD_COMMAND_PHASE = 0x45 and re-issues 0x09 */
    write_reg(dev, 0x10, 0x45);
    set_count(dev, 40);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(target_commands == 1); /* Must NOT re-send CDB */
    CHECK(target_completions == 1);
    CHECK(dma_position == 100);
    CHECK(!memcmp(dma_memory, disk_read_buf, 100));
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(read_reg(dev, 0x17) == 0x16); /* WD_CSR_SELECT_TRANSFER_SUCCESS */
    CHECK(read_reg(dev, 0x0f) == 0);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    io_write(0xcc4, 0x02, dev);
    dma_limit           = 36;
    target_expected_len = 36;
}

static void
test_disconnect_partial_write(void *dev)
{
    const uint8_t write10[] = { 0x2a, 0, 0, 0, 0, 2, 0, 0, 1, 0 };
    const unsigned stops = target_stops;

    memset(disk_write_buf, 0, sizeof(disk_write_buf));
    memset(dma_source, 0x5a, 64);
    target_expected_len = 100;
    target_commands = target_completions = dma_position = 0;
    dma_accept = 1;
    dma_limit  = 64;
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(write10); n++)
        io_write(0xcc2, write10[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, 64);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(target_commands == 1);
    CHECK(dma_position == 64);
    CHECK(target_completions == 0);
    CHECK(read_reg(dev, 0x17) == 0x48);

    write_reg(dev, 0x18, WD_CMD_DISCONNECT);
    CHECK(target_stops == stops + 1);
    CHECK(target_completions == 1);
    CHECK(disk_write_buf[64] == 0);
    CHECK(((pc98_55_t *) dev)->wd.scsibus.state == STATE_IDLE);
    CHECK(((pc98_55_t *) dev)->wd.scsibus.bus_out == 0);
    io_write(0xcc4, 0x02, dev);
    dma_limit           = 36;
    target_expected_len = 36;
}

static void
test_level2_split_write_dma(void *dev, int write_phase_45)
{
    const uint8_t write10[] = { 0x2a, 0, 0, 0, 0, 2, 0, 0, 1, 0 };
    for (unsigned n = 0; n < 100; n++)
        dma_source[n] = (uint8_t) (0x33 + n);
    memset(disk_write_buf, 0, sizeof(disk_write_buf));
    target_expected_len = 100;
    target_commands = target_completions = dma_position = 0;
    dma_accept = 1;
    dma_limit  = 200;
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(write10); n++)
        io_write(0xcc2, write10[n], dev);
    write_reg(dev, 0x15, 2);

    /* Chunk 1: 64 bytes */
    set_count(dev, 64);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(target_commands == 1);
    CHECK(target_completions == 0);
    CHECK(dma_position == 64);
    CHECK(io_read(0xcc0, dev) == 0x80);
    CHECK(read_reg(dev, 0x17) == 0x48); /* Unexpected Data-Out phase */
    CHECK(read_reg(dev, 0x10) == 0x46); /* WD_PHASE_TRANSFER_COUNT */
    io_write(0xcc4, 0x02, dev);

    /* Chunk 2: 55U writes 0x45; 55L leaves 0x46 */
    if (write_phase_45)
        write_reg(dev, 0x10, 0x45);
    set_count(dev, 36);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(target_commands == 1);
    CHECK(target_completions == 1);
    CHECK(dma_position == 100);
    CHECK(!memcmp(disk_write_buf, dma_source, 100));
    CHECK(read_reg(dev, 0x17) == 0x16);
    CHECK(read_reg(dev, 0x0f) == 0);
    CHECK(io_read(0xcc0, dev) == 0 && irq_mask == 0);
    io_write(0xcc4, 0x02, dev);
    dma_limit           = 36;
    target_expected_len = 36;
}

static void
test_short_target_write_and_fifo_clean(void *dev)
{
    const uint8_t write10[] = { 0x2a, 0, 0, 0, 0, 3, 0, 0, 1, 0 };
    for (unsigned n = 0; n < 36; n++)
        dma_source[n] = (uint8_t) (0x70 + n);
    memset(disk_write_buf, 0, sizeof(disk_write_buf));
    target_expected_len = 20;
    target_commands = target_completions = dma_position = 0;
    dma_accept = 1;
    dma_limit  = 36;
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(write10); n++)
        io_write(0xcc2, write10[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, 36);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(target_completions == 1);
    CHECK(dma_position == 20); /* No 12-byte FIFO over-prefetch */
    CHECK(!memcmp(disk_write_buf, dma_source, 20));
    CHECK(read_reg(dev, 0x17) == 0x16);
    CHECK(read_reg(dev, 0x14) == 16); /* Residual TC = 36 - 20 */
    CHECK(((pc98_55_t *) dev)->wd.fifo_cnt == 0);
    io_write(0xcc4, 0x02, dev);

    /* Second WRITE(10) must not inherit any stale bytes */
    for (unsigned n = 0; n < 20; n++)
        dma_source[n] = (uint8_t) (0x10 + n);
    memset(disk_write_buf, 0, sizeof(disk_write_buf));
    dma_position = 0;
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(write10); n++)
        io_write(0xcc2, write10[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, 20);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(dma_position == 20);
    CHECK(!memcmp(disk_write_buf, dma_source, 20));
    CHECK(read_reg(dev, 0x17) == 0x16);
    io_write(0xcc4, 0x02, dev);
    target_expected_len = 36;
}

static void
test_zero_count_and_transfer_pad_and_verify(void *dev)
{
    const uint8_t read10[]  = { 0x28, 0, 0, 0, 0, 4, 0, 0, 1, 0 };
    const uint8_t write10[] = { 0x2a, 0, 0, 0, 0, 5, 0, 0, 1, 0 };

    /* 1. Zero transfer count on Level-2 Data In moves 0 bytes and pauses at 0x46/0x49 */
    target_expected_len = 8;
    target_commands = target_completions = dma_position = 0;
    dma_accept = 1;
    dma_limit  = 36;
    write_reg(dev, 0x30, 0x04);
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(read10); n++)
        io_write(0xcc2, read10[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, 0);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(dma_position == 0);
    CHECK(read_reg(dev, 0x17) == 0x49);
    CHECK(read_reg(dev, 0x10) == 0x46);
    io_write(0xcc4, 0x02, dev);

    /* 2. WD_CMD_TRANSFER_PAD (0x21) drains Data In without touching DMA */
    set_count(dev, 8);
    write_reg(dev, 0x18, 0x21);
    CHECK(dma_position == 0);
    CHECK(target_completions == 1);
    CHECK(read_reg(dev, 0x17) == 0x16);

    /* 3. WD_CMD_TRANSFER_PAD (0x21) pads Data Out with WD_DATA without touching DMA */
    memset(disk_write_buf, 0, sizeof(disk_write_buf));
    target_expected_len = 6;
    target_commands = target_completions = dma_position = 0;
    write_reg(dev, 0x01, 0x00);
    write_reg(dev, 0x15, 2);
    write_reg(dev, 0x18, 0x07);
    CHECK(read_reg(dev, 0x17) == 0x11);
    CHECK(read_reg(dev, 0x17) == 0x8a);
    set_count(dev, sizeof(write10));
    write_reg(dev, 0x18, 0x20);
    run_timers();
    io_write(0xcc0, 0x19, dev);
    for (unsigned n = 0; n < sizeof(write10); n++) {
        CHECK(io_read(0xcc0, dev) == 0x21);
        io_write(0xcc2, write10[n], dev);
    }
    CHECK(read_reg(dev, 0x17) == 0x18); /* Data Out phase */
    write_reg(dev, 0x19, 0xa5);
    set_count(dev, 6);
    write_reg(dev, 0x18, 0x21);
    CHECK(dma_position == 0);
    CHECK(target_completions == 1);
    CHECK(read_reg(dev, 0x17) == 0x1b);
    for (unsigned n = 0; n < 6; n++)
        CHECK(disk_write_buf[n] == 0xa5);
    write_reg(dev, 0x18, 0x04); /* DISCONNECT */

    /* 4. DMA_VERIFY must not feed 0x00 bytes onto the SCSI bus */
    target_expected_len = 4;
    memset(disk_write_buf, 0xff, 4);
    dma_verify_mode = 1;
    dma_position    = 0;
    write_reg(dev, 0x01, 0x88);
    io_write(0xcc0, 0x03, dev);
    for (unsigned n = 0; n < sizeof(write10); n++)
        io_write(0xcc2, write10[n], dev);
    write_reg(dev, 0x15, 2);
    set_count(dev, 4);
    io_write(0xcc4, 0x01, dev);
    write_reg(dev, 0x18, 0x09);
    run_timers();
    CHECK(((pc98_55_t *) dev)->wd.state == WD_STATE_TRANSFER);
    CHECK(disk_write_buf[0] == 0xff);
    io_write(0xcc4, 0x02, dev);
    write_reg(dev, 0x18, 0x01); /* ABORT */
    CHECK(read_reg(dev, 0x17) == 0x28);
    write_reg(dev, 0x18, 0x04);
    dma_verify_mode     = 0;
    target_expected_len = 36;
}

static void
test_irq_jumper_readback(void)
{
    const unsigned jumpers[] = { 3, 5, 6, 9, 12, 13 };
    configured_id            = 0;
    /* A target with the host's own ID must never be selected. */
    scsi_devices[0][0].type = SCSI_FIXED_DISK;
    for (unsigned n = 0; n < sizeof(jumpers) / sizeof(jumpers[0]); n++) {
        configured_irq = jumpers[n];
        next_bus       = 0;
        void *dev      = scsi_pc9801_55_device.init(&scsi_pc9801_55_device);
        CHECK(dev != NULL);
        if (!dev)
            continue;
        /* Firmware uses bits 3-5 to select its vector and PIC mask table. */
        CHECK(read_reg(dev, 0x33) == n * 8);
        write_reg(dev, 0x30, 0x04);
        write_reg(dev, 0x18, 0x00);
        CHECK(irq_mask == (1u << configured_irq));
        CHECK(read_reg(dev, 0x17) == 0 && irq_mask == 0);
        write_reg(dev, 0x15, 0);
        write_reg(dev, 0x18, 0x07);
        CHECK(read_reg(dev, 0x17) == 0x42 && irq_mask == 0);
        CHECK(((pc98_55_t *) dev)->wd.scsibus.state == STATE_IDLE);
        close_adapter(dev);
    }
    scsi_devices[0][0].type = SCSI_NONE;
    configured_irq          = 5;
    configured_id           = 7;
}

static void
test_preset_identity(void)
{
    CHECK(hdd_preset_get(-1) == NULL);
    CHECK(hdd_preset_get_internal_name(hdd_preset_get_num()) == NULL);
    CHECK(hdd_preset_get_rpm(-1) == 0);
    CHECK(!hdd_preset_is_generic(-1));
    CHECK(!hdd_preset_is_generic(hdd_preset_get_num()));
    CHECK(!hdd_preset_is_nec_scsi1(-1));
    CHECK(!hdd_preset_is_nec_scsi1(hdd_preset_get_num()));

    const int nec = hdd_preset_get_from_internal_name("D3835");
    CHECK(nec > 0);
    if (!nec)
        return;

    /* Exchanging the display labels must not affect controller compatibility. */
    const hdd_preset_t saved = hdd_speed_presets[nec];
    const char        *label = hdd_speed_presets[0].name;
    hdd_speed_presets[nec].name = label;
    hdd_speed_presets[0].name   = saved.name;
    CHECK(hdd_preset_is_generic(0));
    CHECK(!hdd_preset_is_generic(nec));
    CHECK(hdd_preset_is_nec_scsi1(nec));
    CHECK(!hdd_preset_is_nec_scsi1(0));
    hdd_speed_presets[0].name = label;

    hdd_speed_presets[nec].name     = saved.name;
    hdd_speed_presets[nec].scsi_std = 2;
    CHECK(!hdd_preset_is_nec_scsi1(nec));
    hdd_speed_presets[nec].scsi_std = 1;
    hdd_speed_presets[nec].vendor   = NULL;
    CHECK(!hdd_preset_is_nec_scsi1(nec));
    hdd_speed_presets[nec] = saved;
    const int seagate = hdd_preset_get_from_internal_name("ST225N");
    CHECK(seagate > 0 && hdd_preset_get(seagate)->scsi_std == 1);
    CHECK(!hdd_preset_is_nec_scsi1(seagate));
}

static void
test_nec_scsi1_presets_and_restrictions(void)
{
    static const char *const nec_models[] = {
        "D3835", "D3841", "D3855", "D3856", "D3861", "D3872",
        "D3881", "D5852", "D5862", "D5882", "D5892"
    };
    const int total     = hdd_preset_get_num();
    int       nec_count = 0;

    for (int i = 0; i < total; i++) {
        if (hdd_preset_is_nec_scsi1(i))
            nec_count++;
    }
    CHECK(nec_count == (int) (sizeof(nec_models) / sizeof(nec_models[0])));

    const int def_nec = hdd_preset_default_nec_scsi1();
    CHECK(hdd_preset_is_nec_scsi1(def_nec));
    CHECK(!strcmp(hdd_preset_get_internal_name(def_nec), "D3835"));

    for (size_t i = 0; i < sizeof(nec_models) / sizeof(nec_models[0]); i++) {
        const int idx = hdd_preset_get_from_internal_name(nec_models[i]);
        CHECK(idx > 0);
        CHECK(hdd_preset_is_nec_scsi1(idx));
        CHECK(hdd_preset_allowed_for_scsi_controller(idx, scsi_pc9801_55_device.internal_name));
        CHECK(hdd_preset_resolve_for_scsi_controller(idx, scsi_pc9801_55_device.internal_name) == idx);
    }

    const int ibm_scsi2 = hdd_preset_get_from_internal_name("DPES30540");
    CHECK(ibm_scsi2 > 0);
    CHECK(!hdd_preset_is_nec_scsi1(ibm_scsi2));
    CHECK(!hdd_preset_allowed_for_scsi_controller(0, scsi_pc9801_55_device.internal_name));
    CHECK(hdd_preset_resolve_for_scsi_controller(0, scsi_pc9801_55_device.internal_name) == def_nec);
    CHECK(!hdd_preset_allowed_for_scsi_controller(ibm_scsi2, scsi_pc9801_55_device.internal_name));
    CHECK(hdd_preset_resolve_for_scsi_controller(ibm_scsi2, scsi_pc9801_55_device.internal_name) == def_nec);

    CHECK(hdd_preset_allowed_for_scsi_controller(def_nec, scsi_pc9801da_37_device.internal_name));
    CHECK(hdd_preset_resolve_for_scsi_controller(ibm_scsi2, scsi_pc9801da_37_device.internal_name) == def_nec);
    CHECK(hdd_preset_resolve_for_scsi_controller(0, "pc9801_92_scsi") == 0);
    CHECK(hdd_preset_resolve_for_scsi_controller(def_nec, "pc9801_92_scsi") == def_nec);
    CHECK(hdd_preset_resolve_for_scsi_controller(ibm_scsi2, "pc9801_92_scsi") == ibm_scsi2);
    CHECK(hdd_scsi_controller_prefers_nec_scsi1("pc9801_92_scsi"));
    CHECK(hdd_scsi_controller_prefers_nec_scsi1(scsi_pc9801_55_device.internal_name));
    CHECK(!hdd_scsi_controller_prefers_nec_scsi1("aha154xa"));
    CHECK(!hdd_scsi_controller_prefers_nec_scsi1(NULL));
    CHECK(hdd_preset_allowed_for_scsi_controller(0, NULL));
    CHECK(hdd_preset_allowed_for_scsi_controller(ibm_scsi2, "aha154xa"));
    CHECK(hdd_preset_resolve_for_scsi_controller(0, "aha154xa") == 0);
    CHECK(hdd_preset_resolve_for_scsi_controller(ibm_scsi2, "aha154xa") == ibm_scsi2);

    hdd_init();
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 4;
    hdd[0].spt          = 17;
    hdd[0].speed_preset = 0;
    strcpy(hdd[0].custom_vendor, "OTHER");
    hdd_preset_apply_for_scsi_controller(0, scsi_pc9801_55_device.internal_name);
    CHECK(hdd[0].speed_preset == (uint32_t) def_nec);
    CHECK(hdd[0].vendor != NULL && !strcmp(hdd[0].vendor, "NEC"));

    hdd_init();
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 4;
    hdd[0].spt          = 17;
    hdd[0].speed_preset = (uint32_t) ibm_scsi2;
    hdd_preset_apply_for_scsi_controller(0, scsi_pc9801_55_device.internal_name);
    CHECK(hdd[0].speed_preset == (uint32_t) def_nec);
    CHECK(hdd[0].vendor != NULL && !strcmp(hdd[0].vendor, "NEC"));
    CHECK(hdd[0].model != NULL && !strcmp(hdd[0].model, "D3835"));

    hdd_init();
    const int d5892     = hdd_preset_get_from_internal_name("D5892");
    hdd[0].tracks       = 306;
    hdd[0].hpc          = 4;
    hdd[0].spt          = 17;
    hdd[0].speed_preset = (uint32_t) d5892;
    hdd_preset_apply(0);
    CHECK(hdd[0].vendor != NULL && !strcmp(hdd[0].vendor, "NEC"));
    CHECK(hdd[0].model != NULL && !strcmp(hdd[0].model, "D5892"));
    CHECK(hdd[0].num_zones >= 1);
}
static void
test_da37(void)
{
    const device_t *board = &scsi_pc9801da_37_device;

    rom_variants = 1 | 2 | 4;
    CHECK(!board->available());
    CHECK(board->init(board) == NULL); /* No fallback to a C-Bus ROM. */
    rom_variants = 4 | 8;
    next_bus     = 0;
    CHECK(!scsi_pc9801_55_device.available());
    CHECK(board->available());
    void *dev = board->init(board);
    CHECK(dev && da_f0_read && da_f6_write);
    if (!dev || !da_f0_read || !da_f6_write)
        return;

    CHECK((0xe9 & da_f0_read(0xf0, dev)) == 0xa9);
    CHECK(rom_mapping->base == 0xdc000 && rom_mapping->size == 0x1000);
    CHECK(read_reg(dev, 0x33) == 0x1f); /* INT3 (IRQ 9), host ID 7 */
    dma_limit = sizeof(target_buffer);
    da_f6_write(0xf6, 0x44, dev);
    da_f6_write(0xf6, 0x02, dev); /* A20 must not change the routing. */
    CHECK(io_read(0xcc4, dev) == 0);
    expected_dma = 1;
    test_level2_select_transfer_dma(dev, 9);
    da_f6_write(0xf6, 0x04, dev);
    expected_dma = 0;
    test_level2_select_transfer_dma(dev, 9);
    close_adapter(dev);
    CHECK(!da_f0_read && !da_f6_write);
}

int
main(void)
{
    for (unsigned b = 0; b < SCSI_BUS_MAX; b++)
        for (unsigned id = 0; id < SCSI_ID_MAX; id++)
            scsi_devices[b][id].type = SCSI_NONE;
    for (unsigned n = 0; n < sizeof(target_buffer); n++)
        target_buffer[n] = (uint8_t) (n ^ 0x5a);
    target_common.temp_buffer        = target_buffer;
    target_common.tf                 = &target_tf;
    scsi_devices[0][2].type          = SCSI_FIXED_DISK;
    scsi_devices[0][2].sc            = &target_common;
    scsi_devices[0][2].command       = target_command;
    scsi_devices[0][2].command_stop  = target_command_stop;
    scsi_devices[0][2].phase_data_out = target_phase_data_out;
    CHECK(scsi_pc9801_55_device.available());
    void *dev = scsi_pc9801_55_device.init(&scsi_pc9801_55_device);
    CHECK(dev != NULL);
    if (dev) {
        test_pace_start();
        test_bank_and_reset(dev);
        test_vendor_check_register(dev);
        test_bios_transfer(dev, 0, 0);
        scsi_pc9801_55_device.reset(dev);
        test_bios_transfer(dev, 1, 0);
        scsi_pc9801_55_device.reset(dev);
        test_bios_transfer(dev, 1, 1);
        scsi_pc9801_55_device.reset(dev);
        test_level2_select_transfer_dma(dev, 5);
        scsi_pc9801_55_device.reset(dev);
        test_level2_split_read_dma(dev);
        scsi_pc9801_55_device.reset(dev);
        test_level2_split_write_dma(dev, 1);
        scsi_pc9801_55_device.reset(dev);
        test_level2_split_write_dma(dev, 0);
        scsi_pc9801_55_device.reset(dev);
        test_disconnect_partial_write(dev);
        scsi_pc9801_55_device.reset(dev);
        test_short_target_write_and_fifo_clean(dev);
        scsi_pc9801_55_device.reset(dev);
        test_zero_count_and_transfer_pad_and_verify(dev);
        close_adapter(dev);
    }
    CHECK(!da_f0_read && !da_f6_write);
    test_irq_jumper_readback();
    rom_variants = 0;
    CHECK(!scsi_pc9801_55_device.available());
    CHECK(scsi_pc9801_55_device.init(&scsi_pc9801_55_device) == NULL);
    CHECK(strstr(PC98_55U_ROM_LOW, "jnc2b_00.bin") != NULL);
    CHECK(strstr(PC98_55U_ROM_HIGH, "jnc3b_00.bin") != NULL);
    rom_variants    = 2;
    configured_bios = "pc9801_55u";
    next_bus        = 0;
    CHECK(scsi_pc9801_55_device.available());
    dev = scsi_pc9801_55_device.init(&scsi_pc9801_55_device);
    CHECK(dev != NULL);
    if (dev)
        close_adapter(dev);
    configured_bios = "pc9801_55l";
    next_bus        = 0;
    dev             = scsi_pc9801_55_device.init(&scsi_pc9801_55_device);
    CHECK(dev != NULL); /* saved missing 55L selection falls back to 55U */
    if (dev)
        close_adapter(dev);
    test_preset_identity();
    test_nec_scsi1_presets_and_restrictions();
    test_da37();
    printf("PC-9801-55: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
