/* Exercise the PC-9801-118 with the real ymfm, CS4232 and MPU-401 cores.
 * Host adapters capture only I/O, interrupts, mixing and timer scheduling.
 * No sound BIOS or copyrighted rhythm samples are required. */
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pc98_rom.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/snd_ad1848.h>

static unsigned checks, failures;
#define CHECK(x)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)
int                sound_pos_global;
int                sound_sample_rate = SOUND_FREQ;
uint64_t           tsc, TIMER_USEC = 1ull << 32;
static int config_rom, config_pnp, config_group = 5, config_dma_channels = 1, config_pcm_irq;
static int config_midi_irq = 1, missing_rom, config_fm_code;
static const char *external_rom;
static uint16_t    irq_lines;
static pc_timer_t *active_timers[16];
static unsigned    active_count;
typedef struct port_t {
    uint8_t (*read)(uint16_t, void *);
    void (*write)(uint16_t, uint8_t, void *);
    void *priv;
} port_t;
static port_t ports[65536];

void(pclog)(const char *fmt, ...) { (void) fmt; }
int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "fm_irq")) return config_fm_code;
    if (!strcmp(name, "pcm_irq")) return config_pcm_irq;
    if (!strcmp(name, "midi_irq_enable"))
        return config_midi_irq;
    if (!strcmp(name, "receive_input"))
        return 1;
    if (!strcmp(name, "pnp")) return config_pnp;
    if (!strcmp(name, "host_group")) return config_group;
    if (!strcmp(name, "dma_channels")) return config_dma_channels;
    if (!strcmp(name, "rom"))
        return config_rom;
    return 0;
}
void
picint_common(uint16_t num, int level, int set, uint8_t *state)
{
    (void) level;
    (void) state;
    if (set)
        irq_lines |= num;
    else
        irq_lines &= ~num;
}
typedef struct test_stream_t {
    void (*mix)(int32_t *, uint16_t, void *);
    void *priv;
    int pos;
    double rate;
} test_stream_t;
static test_stream_t streams[2];
void *
sound_source_add_stream(uint8_t stream, void (*fn)(int32_t *, uint16_t, void *), void *priv)
{
    (void) stream;
    for (unsigned i = 0; i < 2; i++)
        if (!streams[i].mix) {
            streams[i] = (test_stream_t) { fn, priv, 0, SOUND_FREQ };
            return &streams[i];
        }
    CHECK(0);
    return NULL;
}
const int *sound_source_get_pos_ptr(void *src) { return src ? &((test_stream_t *) src)->pos : NULL; }
void sound_source_remove(void *src) { memset(src, 0, sizeof(test_stream_t)); }
void sound_source_set_rate(void *src, double rate) { if (src) ((test_stream_t *) src)->rate = rate; }
void sound_source_set_label(void *src, const char *label) { (void) src; (void) label; }
static void (*capture_handler)(int16_t *, int16_t *, int, void *);
static void *capture_priv;
static void (*cd_filter)(int, double *, void *);
static void *cd_priv;
int sound_backend_input_get_rate(void) { return 48000; }
void sound_in_add_split_handler(void (*fn)(int16_t *, int16_t *, int, void *), void *priv) { capture_handler = fn; capture_priv = priv; }
void sound_in_remove_split_handler(void (*fn)(int16_t *, int16_t *, int, void *), void *priv) { CHECK(fn == capture_handler && priv == capture_priv); capture_handler = NULL; capture_priv = NULL; }
void sound_in_start_input(void) { }
void *sound_line_monitor_add(void (*fn)(void *, double *, double *), void *priv) { (void) fn; return priv; }
void sound_line_monitor_remove(void *priv) { (void) priv; }
void sound_set_cd_audio_filter(void (*fn)(int, double *, void *), void *priv) { cd_filter = fn; cd_priv = priv; }
int
pc98_rom_find_quiet(const char *const *paths, char *out, size_t len)
{
    if (config_rom && !strstr(paths[0], "ym2608_adpcm_rom.bin")) {
        snprintf(out, len, "%s", paths[0]);
        return 1;
    }
    return 0;
}
int rom_load_linear(const char *name, uint32_t addr, int size, int offset, uint8_t *data)
{
    (void) name; (void) addr; (void) offset;
    memset(data, 0x12, size);
    return 1;
}
int
rom_init(rom_t *rom, const char *fn, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    (void) fn;
    CHECK(addr == 0xcc000 && sz == 0x4000 && mask == 0x3fff && off == 0);
    CHECK(flags == MEM_MAPPING_EXTERNAL);
    rom->rom = calloc(1, sz);
    return !rom->rom;
}
void
mem_mapping_enable(mem_mapping_t *m)
{
    m->enable = 1;
}
void
mem_mapping_disable(mem_mapping_t *m)
{
    m->enable = 0;
}
void
mem_mapping_set_p(mem_mapping_t *m, void *p)
{
    (void) m;
    (void) p;
}
void
mem_mapping_set_exec(mem_mapping_t *m, uint8_t *p)
{
    (void) m;
    (void) p;
}
void
mem_mapping_set_handler(mem_mapping_t *m,
                        uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                        void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    (void) m;
    (void) rb;
    (void) rw;
    (void) rl;
    (void) wb;
    (void) ww;
    (void) wl;
}
void
io_sethandler(uint16_t base, uint16_t size,
              uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
              void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) rw;
    (void) rl;
    (void) ww;
    (void) wl;
    for (unsigned p = base; p < base + size; p++) {
        CHECK(!ports[p].priv);
        ports[p] = (port_t) { rb, wb, priv };
    }
}
void
io_removehandler(uint16_t base, uint16_t size,
                 uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *),
                 void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) rb;
    (void) rw;
    (void) rl;
    (void) wb;
    (void) ww;
    (void) wl;
    for (unsigned p = base; p < base + size; p++) {
        if (ports[p].priv == priv)
            ports[p] = (port_t) { 0 };
    }
}
uint8_t
inb(uint16_t p)
{
    return ports[p].read ? ports[p].read(p, ports[p].priv) : 0xff;
}
void
outb(uint16_t p, uint8_t v)
{
    if (ports[p].write)
        ports[p].write(p, v, ports[p].priv);
}
void
timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int start)
{
    memset(t, 0, sizeof(*t));
    t->callback = cb;
    t->priv     = p;
    CHECK(!start);
}
void
timer_disable(pc_timer_t *t)
{
    for (unsigned n = 0; n < active_count; n++)
        if (active_timers[n] == t) {
            active_timers[n] = active_timers[--active_count];
            break;
        }
    t->flags &= ~TIMER_ENABLED;
}
void
timer_enable(pc_timer_t *t)
{
    if (t->flags & TIMER_ENABLED)
        return;
    CHECK(active_count < 16);
    active_timers[active_count++] = t;
    t->flags |= TIMER_ENABLED;
}
void
timer_stop(pc_timer_t *t)
{
    timer_disable(t);
}
void
timer_on_auto(pc_timer_t *t, double us)
{
    timer_disable(t);
    timer_set_delay_u64(t, (uint64_t) (us * TIMER_USEC));
}
static void
advance(unsigned us)
{
    uint64_t end = tsc + us;
    for (;;) {
        pc_timer_t *next = NULL;
        for (unsigned n = 0; n < active_count; n++)
            if (active_timers[n]->ts_integer <= end && (!next || active_timers[n]->ts_integer < next->ts_integer))
                next = active_timers[n];
        if (!next)
            break;
        tsc = next->ts_integer;
        timer_disable(next);
        next->callback(next->priv);
    }
    tsc = end;
}
static void
reg(uint16_t base, unsigned bank, uint8_t addr, uint8_t value)
{
    outb(base + bank * 4, addr);
    outb(base + bank * 4 + 2, value);
}
#include "../../src/sound/snd_mpu401.c"
cpu_state_t cpu_state;
int io_delay;
static unsigned output_count;
static uint8_t output[1024];
static int input_attached;
void
midi_reset(void)
{
}
void
midi_clear_buffer(void)
{
}
void
midi_raw_out_byte(uint8_t value)
{
    if (output_count < sizeof(output))
        output[output_count++] = value;
}
/* Transmit immediately to the test sink, without a MIDI wire timer. */
midi_t *midi_in;
void
midi_tx_reset(midi_tx_t *tx)
{
    tx->count = tx->head = 0;
}
void
midi_tx_init(midi_tx_t *tx, uint8_t *fifo, unsigned int size, void (*complete)(void *), void *priv)
{
    tx->fifo = fifo;
    tx->size = size;
    tx->complete = complete;
    tx->priv = priv;
    midi_tx_reset(tx);
}
void
midi_stream_write(UNUSED(midi_t *stream), uint8_t value)
{
    midi_raw_out_byte(value);
}
void
midi_tx_write(midi_tx_t *tx, uint8_t value)
{
    midi_stream_write(&tx->stream, value);
    if (tx->complete)
        tx->complete(tx->priv);
}
void
midi_raw_out_rt_byte(uint8_t value)
{
    midi_raw_out_byte(value);
}
void
midi_raw_out_thru_rt_byte(uint8_t value)
{
    midi_raw_out_byte(value);
}
void
midi_in_handler(int set, void (*msg)(void *, uint8_t *, uint32_t),
                int (*sysex)(void *, uint8_t *, uint32_t, int), int (*remain)(void *), void *p)
{
    (void) msg;
    (void) sysex;
    (void) remain;
    (void) p;
    input_attached = set;
}

void
midi_in_mpu_handler(int set, void (*msg)(void *, uint8_t *, uint32_t),
                    int (*sysex)(void *, uint8_t *, uint32_t, int), int (*remain)(void *), void *p)
{
    midi_in_handler(set, msg, sysex, remain, p);
}

void
fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}


static unsigned dma_reads;
int dma_channel_read(int channel) { CHECK(channel == 0 || channel == 1 || channel == 3); dma_reads++; return 0xc0; }
static unsigned recorded_count;
static uint16_t recorded[1024];
static int record_channel;
static int recorded_signal;
int dma_channel_write(int channel, uint16_t val)
{
    record_channel = channel;
    recorded_signal |= val > 0x80;
    if (recorded_count < 1024) recorded[recorded_count++] = val;
    return 0;
}
static const device_t test_gameport = { 0 };
const device_t gameport_200_device = { 0 };
void *gameport_add(const device_t *info) { (void) info; return (void *) &test_gameport; }
void gameport_remap(void *priv, uint16_t addr) { (void) priv; (void) addr; }
#include "../../src/device/isapnp.c"
static void *pnp_host;
int machine;
static int config_pc98 = 1;
int machine_has_bus(int m, uintptr_t bus) { (void) m; return config_pc98 && bus == MACHINE_PC98; }
void *device_get_priv(const device_t *info) { return info == &isapnp_device ? pnp_host : NULL; }
void *device_add(const device_t *info) { CHECK(info == &isapnp_device); return pnp_host = info->init(info); }

FILE *rom_fopen(const char *name, char *mode)
{
    (void) mode;
    CHECK(strstr(name, "118_E316.BIN") != NULL);
    if (missing_rom) return NULL;
    if (external_rom) return fopen(external_rom, mode);
    FILE *fp = tmpfile();
    if (!fp) return NULL;
    /* Self-contained resource fixture matching the observed page layout.
     * For the actual board ROM, pass its path as argv[1]. */
    static const char board_name[18] = "NEC 118 test board";
    static const uint8_t offsets[8] = { 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68 };
    static const uint16_t pages[8] = { 0x4000, 0x5000, 0x8000, 0x9000, 0xc000, 0xd000, 0xe000, 0xf000 };
    static const uint8_t io_payload[4][7] = {
        { 0x01, 0x00, 0x20, 0xf0, 0xff, 0x10, 0x08 },
        { 0x01, 0x00, 0x10, 0xe0, 0x1f, 0x10, 0x10 },
        { 0x01, 0x00, 0x20, 0xf0, 0xff, 0x10, 0x02 },
        { 0x01, 0x00, 0x00, 0xe0, 0x0f, 0x10, 0x10 },
    };
    for (unsigned page = 0; page < 8; page++) {
        uint8_t data[256] = { 0xb8, 0xa3, 0x81, offsets[page], 0xff, 0xff, 0xff, 0xff, 0 };
        unsigned n = 9;
        const uint8_t prefix[] = { 0x0a, 0x10, 0x10, 0x82, 0x12, 0x00 };
        memcpy(data + n, prefix, sizeof(prefix)); n += sizeof(prefix);
        memcpy(data + n, board_name, sizeof(board_name)); n += sizeof(board_name);
        data[n++] = 0x15; memcpy(data + n, data, 5); n += 5;
        #define TEST_IO(k) do { data[n++] = 0x47; memcpy(data + n, io_payload[(k)], 7); n += 7; } while (0)
        TEST_IO(0); TEST_IO(1);
        if (offsets[page] >= 0x63) TEST_IO(0);
        if (offsets[page] >= 0x65) { TEST_IO(2); TEST_IO(2); TEST_IO(2); TEST_IO(2); TEST_IO(3); }
        #undef TEST_IO
        if (offsets[page] == 0x62 || offsets[page] >= 0x63) {
            data[n++] = 0x23; data[n++] = 0x68; data[n++] = 0x34; data[n++] = 0x01;
        }
        if (offsets[page] == 0x64 || offsets[page] == 0x66 || offsets[page] == 0x68) {
            data[n++] = 0x23; data[n++] = 0x68; data[n++] = 0x34; data[n++] = 0x01;
        }
        if (offsets[page] >= 0x65) {
            data[n++] = 0x2a; data[n++] = 0x09; data[n++] = 0x00;
            if (offsets[page] <= 0x66) { data[n++] = 0x2a; data[n++] = 0x09; data[n++] = 0x00; }
        }
        data[n++] = 0x79; data[n++] = 0;
        CHECK(n == (offsets[page] == 0x61 ? 57 : offsets[page] == 0x62 ? 61 : offsets[page] == 0x63 ? 69 : offsets[page] == 0x64 ? 73 : offsets[page] == 0x65 ? 115 : offsets[page] == 0x66 ? 119 : offsets[page] == 0x67 ? 112 : 116));
        fseek(fp, pages[page], SEEK_SET); fwrite(data, 1, sizeof(data), fp);
    }
    rewind(fp);
    return fp;
}
#include "../../src/sound/snd_pc98_118.c"

static void cfg(uint8_t index, uint8_t value)
{
    outb(0x148e, index);
    outb(0x148f, value);
}
static void opl(unsigned bank, uint8_t index, uint8_t value)
{
    outb(0x1488 + bank * 2, index);
    outb(0x1489 + bank * 2, value);
}
static void codec(uint8_t index, uint8_t value)
{
    outb(0xf44, index);
    outb(0xf45, value);
}
static int peak(const int32_t *buf, unsigned frames)
{
    int result = 0;
    for (unsigned i = 0; i < 2 * frames; i++)
        if (abs(buf[i]) > result)
            result = abs(buf[i]);
    return result;
}
static void test_118(void)
{
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    const uint16_t base = 0x188;
    CHECK(inb(0xa460) == 0x80);
    CHECK(inb(base + 1) == 0xff);
    CHECK(!ports[0x330].read && !ports[0x2a20].write);
    CHECK(input_attached == 1);
    CHECK(inb(0xf43) == 4);
    CHECK(dev->ad1848.type == AD1848_TYPE_CS4232);
    CHECK(dev->ad1848.dma == 0 && dev->ad1848.irq == 12);
    CHECK(streams[0].mix && streams[1].mix);

    /* Windows 98 VOPL118.VXD tests status register 00h bit 1 before
     * initializing the OPL3. A set bit returns CR_DEVICE_NOT_THERE. */
    outb(0x148e, 0);
    CHECK(!(inb(0x148f) & 0x02));

    /* PMD/ONGCHK first mask the extended ports, then read register FFh.
     * The chip must identify as OPNA until NEW (20h bit 1) is enabled.
     * Otherwise their six-channel probe falls back to the OPN driver. */
    outb(0xa460,
         inb(0xa460) & 0xfcu);
    outb(base, 0xff);
    CHECK(inb(base + 2) == 1);
    CHECK(inb(base + 4) == 0xff && inb(base + 6) == 0xff);
    reg(base, 0, 0x20, 2);
    outb(base, 0xff);
    CHECK(inb(base + 2) == 2);
    reg(base, 0, 0x20, 0);
    outb(base, 0xff);
    CHECK(inb(base + 2) == 1);
    pc98_118_device.reset(dev);

    /* Real Linux/INIT118 upload framing: all 3159 payload bytes survive,
     * including AA bytes and a later patch to the same RAM. */
    cfg(5, 0x0c);
    CHECK(inb(0x148f) == 4);
    outb(0x485, 0xaa); outb(0x485, 0xa9); outb(0x485, 0x21);
    for (unsigned i = 0; i < 3159; i++)
        outb(0x485, (uint8_t) i);
    outb(0x486, 0);
    outb(0x485, 0xaa); outb(0x485, 0xa9); outb(0x485, 0x21);
    for (unsigned i = 0; i < 3159; i++)
        CHECK(inb(0x485) == (uint8_t) i);
    outb(0x486, 0);
    outb(0x485, 0xaa); outb(0x485, 0x9e); outb(0x485, 0x2a);
    outb(0x485, 0x70); outb(0x485, 0xf9); outb(0x485, 0x22);
    outb(0x486, 0);
    outb(0x485, 0xaa); outb(0x485, 0x9e); outb(0x485, 0x2a);
    CHECK(inb(0x485) == 0x70 && inb(0x485) == 0xf9 && inb(0x485) == 0x22);
    outb(0x486, 0);
    CHECK(inb(0x485) == 0xff); /* Reads outside a RAM transaction float. */
    outb(0x485, 0xaa); outb(0x485, 0xff); outb(0x485, 0xff);
    outb(0x485, 0x12); outb(0x485, 0x34);
    outb(0x486, 0);
    outb(0x485, 0xaa); outb(0x485, 0xff); outb(0x485, 0xff);
    CHECK(inb(0x485) == 0x12 && inb(0x485) == 0x34); /* 16-bit address wrap. */
    outb(0x486, 0);
    cfg(5, 0); CHECK(inb(0x148f) == 0);

    /* OPN/OPL timers must reach their own engines, and clearing one
     * section must not clear the other section's pending interrupt. */
    reg(base, 0, 0x24, 0xff); reg(base, 0, 0x25, 3);
    reg(base, 0, 0x27, 5);
    advance(100);
    CHECK(inb(base) & 1);
    CHECK(!(inb(0x1488) & 0xe0));
    CHECK(irq_lines & (1u << 12));
    opl(0, 2, 0xff); opl(0, 4, 1);
    advance(150);
    CHECK((inb(0x1488) & 0xc0) == 0xc0);
    reg(base, 0, 0x27, 0x10);
    CHECK(!(inb(base) & 1));
    CHECK(irq_lines & (1u << 12));
    opl(0, 4, 0x80); opl(0, 4, 0);
    CHECK(!(irq_lines & (1u << 12)));

    /* MIDI receive is gated by SW10 and the routed IRQ, not by the 20h
     * setting-change latch. Reset permits changing 21h; both Windows
     * drivers then explicitly lock 20h=00 after selecting their IRQ. */
    uint8_t msg[] = { 0x90, 60, 100 };
    CHECK(dev->midi_change_allowed); /* Separate reset-contract check. */
    cfg(0x20, 4);                   /* Explicitly permit changes to 21h. */
    MPU401_InputMsg(dev->mpu, msg, sizeof(msg));
    CHECK(irq_lines & (1u << 10));
    CHECK(!(irq_lines & (1u << 3)));
    cfg(0x21, 3);
    CHECK(!(irq_lines & (1u << 10)) && (irq_lines & (1u << 3)));
    cfg(0x20, 0);
    CHECK(irq_lines & (1u << 3)); /* Locking must not mask a pending IRQ. */
    cfg(0x21, 1);                 /* Locked: the IRQ change is ignored. */
    CHECK(dev->midi_irq_sel == 3 && dev->midi_irq == 3);
    CHECK(!(irq_lines & (1u << 6)) && (irq_lines & (1u << 3)));
    CHECK(inb(0x148c) == 0x90 && inb(0x148c) == 60 && inb(0x148c) == 100);
    CHECK(!(irq_lines & (1u << 3)));
    MPU401_InputMsg(dev->mpu, msg, sizeof(msg));
    CHECK(irq_lines & (1u << 3)); /* Still routed while 20h is locked. */
    cfg(0x20, 4);                 /* Unlock while an IRQ is pending. */
    cfg(0x21, 2);
    CHECK(dev->midi_irq_sel == 2 && dev->midi_irq == 5);
    CHECK(!(irq_lines & (1u << 3)) && (irq_lines & (1u << 5)));
    CHECK(inb(0x148c) == 0x90 && inb(0x148c) == 60 && inb(0x148c) == 100);
    CHECK(!(irq_lines & (1u << 5)));
    cfg(0x21, 3);
    CHECK(dev->midi_irq_sel == 3 && dev->midi_irq == 3);
    unsigned before = output_count;
    outb(0x148c, 0x90); outb(0x148c, 60); outb(0x148c, 100);
    CHECK(output_count == before + 3);

    /* ADRS IRQ/DMA and dual-channel bit must not corrupt DMA decoding. */
    outb(0xf40, 0x0d);
    CHECK(dev->ad1848.irq == 3 && dev->ad1848.dma == 0 && dev->ad1848.dma2 == 1);
    outb(0xf40, 0x23);
    CHECK(dev->ad1848.irq == 12 && dev->ad1848.dma == 3);
    outb(0xf40, 0x21);

    /* Actual CS4232 DMA playback into its own source; FM must not
     * advance/mix PCM a second time on a different stream clock. */
    codec(0x40 | 8, 0); /* mono unsigned 8-bit, 8 kHz */
    codec(6, 0); codec(7, 0);
    codec(10, 2); /* interrupts enabled */
    codec(14, 0); codec(15, 3);
    codec(9, 1);
    CHECK(dev->ad1848.enable);
    unsigned read_before = dma_reads;
    advance(2000);
    CHECK(dma_reads > read_before);
    CHECK(dev->ad1848.status & 1);
    CHECK(irq_lines & (1u << 12));
    reg(base, 0, 0x24, 0xff); reg(base, 0, 0x25, 3);
    reg(base, 0, 0x27, 5);
    advance(100);
    outb(0xf46, 0); /* Codec ACK must leave the FM request asserted. */
    CHECK(irq_lines & (1u << 12));
    reg(base, 0, 0x27, 0x10);
    CHECK(!(irq_lines & (1u << 12)));
    streams[0].pos = 64;
    streams[1].pos = 64;
    int32_t buf[256] = { 0 };
    streams[1].mix(buf, 64, streams[1].priv);
    CHECK(peak(buf, 64) == 0 && dev->ad1848.pos == 0);
    streams[0].mix(buf, 64, streams[0].priv);
    CHECK(peak(buf, 64) > 1000);
    CHECK(dev->ad1848.pos == 0);
    pc98_118_device.reset(dev);
    streams[0].pos = streams[1].pos = 0;
    CHECK(!dev->ad1848.enable && !irq_lines);

    /* A460h=83h is the Linux driver's initialization, not a mute.
     * Extended FM must enable channels 4-6 in the core as well as ports. */
    for (unsigned ch = 0; ch < 6; ch++) {
        pc98_118_device.reset(dev);
        outb(0xa460, 0x83);
        CHECK(inb(0xa460) == 0x81);
        for (unsigned op = 0; op < 4; op++) {
            unsigned slot = op * 4 + ch % 3;
            reg(base, ch / 3, 0x30 + slot, 1);
            reg(base, ch / 3, 0x40 + slot, 0);
            reg(base, ch / 3, 0x50 + slot, 0x1f);
            reg(base, ch / 3, 0x60 + slot, 0);
            reg(base, ch / 3, 0x70 + slot, 0);
            reg(base, ch / 3, 0x80 + slot, 0x0f);
        }
        reg(base, ch / 3, 0xb0 + ch % 3, 7);
        reg(base, ch / 3, 0xb4 + ch % 3, 0xc0);
        reg(base, ch / 3, 0xa4 + ch % 3, 0x23);
        reg(base, ch / 3, 0xa0 + ch % 3, 0);
        reg(base, 0, 0x28, 0xf0 | (ch % 3) | (ch >= 3 ? 4 : 0));
        memset(buf, 0, sizeof(buf));
        streams[1].mix(buf, 128, dev);
        CHECK(peak(buf, 128) > 100);
    }
    pc98_118_device.reset(dev);
    reg(base, 0, 0, 0x40); reg(base, 0, 1, 0);
    reg(base, 0, 7, 0x3e); reg(base, 0, 8, 15);
    memset(buf, 0, sizeof(buf));
    streams[1].mix(buf, 128, dev);
    CHECK(peak(buf, 128) > 100);
    pc98_118_device.reset(dev);

    /* Real OPL3 tone in the second bank. */
    outb(0xa460, 0x83);
    opl(1, 5, 5); opl(0, 0xf7, 0); opl(1, 0x20, 1); opl(1, 0x23, 1);
    opl(1, 0x40, 0); opl(1, 0x43, 0);
    opl(1, 0x60, 0xf0); opl(1, 0x63, 0xf0);
    opl(1, 0x80, 0x77); opl(1, 0x83, 0x77);
    opl(1, 0xc0, 0x31); opl(1, 0xa0, 0x98); opl(1, 0xb0, 0x31);
    memset(buf, 0, sizeof(buf));
    streams[1].mix(buf, 128, dev);
    CHECK(peak(buf, 128) > 100);
    outb(0x148a, 0x20);
    CHECK(inb(0x148b) == 1); /* Upper bank data is readable. */
    pc98_118_device.reset(dev);
    memset(buf, 0, sizeof(buf));
    streams[1].mix(buf, 128, dev);
    CHECK(peak(buf, 128) == 0);
    /* OPN3-L -> OPL -> OPN changes the output without erasing PSG. */
    reg(base, 0, 0x20, 2);
    reg(base, 0, 0, 0x40); reg(base, 0, 1, 0);
    reg(base, 0, 7, 0x3e); reg(base, 0, 8, 15);
    opl(1, 5, 5); opl(0, 0xf7, 0);
    memset(buf, 0, sizeof(buf));
    streams[1].mix(buf, 128, dev);
    CHECK(peak(buf, 128) == 0);
    reg(base, 0, 0xf7, 0);
    memset(buf, 0, sizeof(buf));
    streams[1].mix(buf, 128, dev);
    CHECK(peak(buf, 128) > 100);
    pc98_118_device.close(dev);
    CHECK(!input_attached && !active_count && !irq_lines);
    CHECK(!streams[0].mix && !streams[1].mix);
    CHECK(!ports[base].priv && !ports[0x1488].priv && !ports[0x485].priv && !ports[0xf44].priv);
}

static void pnp_write(uint8_t reg, uint8_t val)
{
    outb(0x259, reg);
    outb(0xa59, val);
}

static void test_pnp(unsigned group, unsigned channels, unsigned midi_enabled, unsigned fm_code)
{
    static const int fm_irq_by_code[4] = { 12, 13, 10, 3 };
    static const int irq_from_encoding[4] = { 3, 13, 10, 12 };
    static const uint8_t page_modes[8] = { 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68 };
    static const uint8_t io_count[8] = { 2, 2, 3, 3, 8, 8, 8, 8 };
    static const uint8_t irq_count[8] = { 0, 1, 1, 2, 1, 2, 1, 2 };
    static const uint8_t dma_count[8] = { 0, 0, 0, 0, 2, 2, 1, 1 };
    static const uint8_t sizes[8] = { 57, 61, 69, 73, 115, 119, 112, 116 };
    CHECK(group == 1 || group == 3 || group == 5);
    CHECK(channels == 1 || channels == 2);
    CHECK(midi_enabled < 2 && fm_code < 4);
    config_rom = 0;
    config_pnp = 1;
    config_group = group;
    config_dma_channels = channels;
    config_midi_irq = midi_enabled;
    config_fm_code = fm_code;
    config_pcm_irq = 0;
    const unsigned expected_fm = fm_irq_by_code[fm_code & 3];
    const unsigned expected_page = (group == 1 ? 0 : group == 3 ? 2 : channels == 2 ? 4 : 6) + midi_enabled;
    const unsigned mode = page_modes[expected_page];
    const unsigned ios = io_count[expected_page];
    const unsigned irqs = irq_count[expected_page];
    const unsigned dmas = dma_count[expected_page];

    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev && dev->pnp_card && !dev->active);
    if (!dev) return;
    isapnp_card_t *card = dev->pnp_card;
    isapnp_device_t *ld = card->first_ld;
    CHECK(ld && !ld->next && ld->number == 0);
    CHECK(dev->irq == (int) expected_fm && dev->initial_irq == (int) expected_fm);
    CHECK(memcmp(dev->pnp_rom, "\xb8\xa3\x81", 3) == 0 && dev->pnp_rom[3] == mode);
    CHECK(dev->pnp_size == sizes[expected_page] && card->rom_size == sizes[expected_page]);
    CHECK(card->enable);
    CHECK(!ports[0x188].priv && !ports[0x0288].priv && !ports[0x1488].priv && !ports[0xf44].priv);
    CHECK(ports[0x259].write && ports[0xa59].write);
    CHECK(!ports[0x279].write && !ports[0xa79].write);
    CHECK(ld->io_16bit == (uint32_t) ((1u << ios) - 1));
    CHECK(ld->irq_types == (irqs == 0 ? 0 : irqs == 1 ? 0x01 : 0x11));
    CHECK(ld->io_len[0] == 8 && ld->io_len[1] == 16);
    if (ios >= 3) CHECK(ld->io_len[2] == 8);
    if (ios == 8) {
        for (unsigned i = 3; i <= 6; i++) CHECK(ld->io_len[i] == 2);
        CHECK(ld->io_len[7] == 16);
    }
    CHECK(isapnp_read_reg(card, 0, 0x30) == 0);
    CHECK(isapnp_read_reg(card, 0, 0x71) == (irqs >= 1 ? 2 : 0));
    CHECK(isapnp_read_reg(card, 0, 0x73) == (irqs == 2 ? 2 : 0));
    CHECK(isapnp_read_reg(card, 0, 0x74) == 4 && isapnp_read_reg(card, 0, 0x75) == 4);

    /* Select the ROM page through the real ISA PnP isolation protocol. */
    for (unsigned i = 0; i < 32; i++) outb(0x259, isapnp_init_key[i]);
    pnp_write(0, 0x80); pnp_write(3, 0);
    outb(0x259, 1);
    uint8_t header[9] = { 0 };
    for (unsigned bit = 0; bit < 72; bit++) {
        uint8_t lo = inb(0x203), hi = inb(0x203);
        if (lo == 0x55 && hi == 0xaa) header[bit >> 3] |= (uint8_t) (1 << (bit & 7));
        else CHECK(lo == 0xff && hi == 0xff);
    }
    CHECK(!memcmp(header, dev->pnp_rom, 9) && header[3] == mode);
    pnp_write(6, 1);
    outb(0x259, 4);
    uint8_t sum = 0;
    for (unsigned i = 9; i < dev->pnp_size; i++) {
        uint8_t b = inb(0x203);
        CHECK(b == dev->pnp_rom[i]);
        sum += b;
    }
    CHECK(sum == 0);
    pnp_write(7, 0);

    /* Legal, relocated resources following the choices exercised by PNP118. */
    uint16_t io[8] = { 0x0580, 0x1580, 0x0288, 0x0184, 0x0186, 0x2410, 0x2420, 0x0f50 };
    for (unsigned i = 0; i < ios; i++) {
        pnp_write(0x60 + 2 * i, io[i] >> 8);
        pnp_write(0x61 + 2 * i, io[i]);
    }
    unsigned expected_codec_irq = 0;
    if (irqs >= 1) {
        unsigned irq0 = midi_enabled ? 10 : 12;
        pnp_write(0x70, irq0); pnp_write(0x71, 2);
        if (!midi_enabled) expected_codec_irq = irq0;
    }
    if (irqs == 2) {
        pnp_write(0x72, 12); pnp_write(0x73, 2);
        expected_codec_irq = 12;
    }
    const unsigned dma0 = (fm_code & 1) ? 0 : 3;
    const unsigned dma1 = dma0 ? 0 : 3;
    if (dmas >= 1) pnp_write(0x74, dma0);
    if (dmas == 2) pnp_write(0x75, dma1);
    pnp_write(7, 0); /* PNP118 selects LDN 0 before activation. */
    pnp_write(0x30, 1);

    CHECK(dev->active);
    CHECK(dev->irq == (group == 1 ? 0 : (int) expected_fm));
    CHECK(dev->midi_irq == (midi_enabled ? 10 : 0));
    CHECK(dev->midi_irq_sel == 0);
    CHECK(dev->ad1848.irq == (int) expected_codec_irq);
    CHECK(isapnp_read_reg(card, 0, 0x30) == 1);
    CHECK(isapnp_read_reg(card, 0, 0x70) == (midi_enabled ? 10 : (irqs ? 12 : 0)));
    CHECK(isapnp_read_reg(card, 0, 0x74) == (dmas ? dma0 : 4));
    CHECK(isapnp_read_reg(card, 0, 0x75) == (dmas == 2 ? dma1 : 4));
    if (group == 5) {
        ad1848_t *codec = &dev->ad1848;
        CHECK(codec->dma == (int) dma0);
        CHECK(codec->dma2 == (int) (dmas == 2 ? dma1 : dma0));
        CHECK(dev->adrs == pc98_118_adrs_value(expected_codec_irq, dma0));
    }

    /* Window 0/1 carry the relocated firmware/OPL/MIDI/control handlers. */
    CHECK(ports[io[0] + 5].priv && ports[io[0] + 5].write && ports[io[0] + 6].priv);
    CHECK(ports[io[1] + 8].priv && ports[io[1] + 8].write && ports[io[1] + 11].priv);
    CHECK(ports[io[1] + 12].priv && ports[io[1] + 12].write && ports[io[1] + 13].priv);
    CHECK(ports[io[1] + 14].priv && ports[io[1] + 14].write && ports[io[1] + 15].priv);
    CHECK(!ports[0x148e].priv && !ports[0x1488].priv && !ports[0xf44].priv);
    outb(io[1] + 14, 0);
    CHECK(inb(io[1] + 14) == 0 && inb(io[1] + 15) == 0xf1);
    CHECK(!(inb(io[1] + 15) & 2));
    CHECK(!!ports[io[2]].priv == (ios >= 3));
    if (ios >= 3) CHECK(ports[io[2]].write && ports[io[2] + 7].priv);

    /* Full modes have the separate SoundID, WSS and FIFO/mixer windows.
     * The three legacy relocation slots are present in the real ROM but
     * PNP118 documents their old C24h/C2Bh/C2Dh functions as disabled in
     * PnP mode; they must not alias the legacy control of this model. */
    CHECK(!ports[io[4]].priv && !ports[io[5]].priv && !ports[io[6]].priv);
    CHECK(!!ports[io[3]].priv == (ios == 8));
    CHECK(!!ports[io[7]].priv == (ios == 8) && !!ports[io[7] + 4].priv == (ios == 8));
    if (ios == 8) {
        CHECK(ports[io[7]].write && ports[io[7] + 3].priv && ports[io[7] + 4].write);
        CHECK(ports[io[7] + 7].priv && ports[io[7] + 8].priv && ports[io[7] + 8].write);
        CHECK(ports[io[7] + 10].priv && ports[io[7] + 10].write && ports[io[7] + 11].priv);
        CHECK(!ports[0xc24].priv && !ports[0xc2b].priv && !ports[0xc2d].priv);
        CHECK(inb(io[3]) == 0x80);
        outb(io[3], (uint8_t) ((inb(io[3]) & 0xf0) | 1));
        CHECK(inb(io[3]) == 0x81);
    }

    if (ios >= 3) {
        /* PNP118 reads the FM jumper through OPN3 and makes the CS4232
         * interrupt follow it. IRQ13 is not usable by the CS4232 here. */
        outb(io[2], 0x0e);
        unsigned reported = irq_from_encoding[(inb(io[2] + 2) >> 6) & 3];
        CHECK(reported == expected_fm);
        unsigned expected_pcm = reported == 13 ? 12 : reported;
        if (midi_enabled && irqs == 2 && expected_pcm != 12) {
            pnp_write(0x30, 0);
            CHECK(!dev->active);
            pnp_write(0x72, expected_pcm); pnp_write(0x73, 2);
            pnp_write(0x30, 1);
            CHECK(dev->active);
            expected_codec_irq = expected_pcm;
        }
        CHECK(dev->irq == (int) expected_fm);
        CHECK(dev->ad1848.irq == (int) expected_codec_irq);
        CHECK(isapnp_read_reg(card, 0, 0x72) == (midi_enabled && irqs == 2 ? expected_pcm : (irqs == 2 ? 12 : 0)));
        if (group == 5) {
            CHECK(isapnp_read_reg(card, 0, 0x70) == (midi_enabled ? 10 : 12));
            CHECK(dev->adrs == pc98_118_adrs_value(expected_codec_irq, dma0));
            if (irqs == 2) CHECK(dev->ad1848.irq == (midi_enabled ? (int) expected_pcm : 12));
            else CHECK(dev->ad1848.irq == (int) expected_codec_irq);
        }
    } else CHECK(!ports[io[2]].priv);

    /* MIDI has its own assigned IRQ on the MIDI-enabled pages. */
    uint8_t msg[] = { 0x90, 60, 100 };
    MPU401_InputMsg(dev->mpu, msg, sizeof(msg));
    if (midi_enabled) CHECK(irq_lines & (1u << 10));
    else CHECK(!(irq_lines & (1u << 10)));
    CHECK(inb(io[1] + 12) == 0x90 && inb(io[1] + 12) == 60 && inb(io[1] + 12) == 100);
    CHECK(!(irq_lines & (1u << 10)));

    /* Downloaded firmware stays in the relocated RAM window. */
    uint16_t fw = io[0] + 5;
    outb(fw, 0xaa); outb(fw, 0x60); outb(fw, 0x20); outb(fw, 0x42);
    outb(fw + 1, 0);
    outb(fw, 0xaa); outb(fw, 0x60); outb(fw, 0x20);
    CHECK(inb(fw) == 0x42);

    if (ios == 8) {
        /* The moved CS4232 plays, stops on deactivation and resumes. */
        uint16_t adbase = io[7] + 4;
        outb(adbase, 0x48); outb(adbase + 1, 0);
        outb(adbase, 9); outb(adbase + 1, 1);
        unsigned reads = dma_reads;
        advance(2000);
        CHECK(dma_reads > reads && dev->ad1848.enable);
        pnp_write(0x30, 0);
        CHECK(!dev->active && !dev->ad1848.enable);
        reads = dma_reads;
        advance(2000);
        CHECK(dma_reads == reads);
        pnp_write(0x30, 1);
        advance(2000);
        CHECK(dev->active && dma_reads > reads && dev->ad1848.enable);
    }

    pnp_write(0x30, 0);
    CHECK(!dev->active);
    for (unsigned i = 0; i < ios; i++)
        if (io_count[expected_page] == 8 || i != 5)
            CHECK(!ports[io[i]].priv);
    CHECK(!ports[fw].priv && !ports[io[1] + 8].priv && !ports[io[1] + 14].priv);
    if (ios >= 3) CHECK(!ports[io[2]].priv);
    if (ios == 8) CHECK(!ports[io[3]].priv && !ports[io[7] + 4].priv && !ports[io[7] + 8].priv && !ports[io[7] + 10].priv);

    /* Board reset powers up the logical device inactive with clean IRQ lines. */
    pc98_118_device.reset(dev);
    CHECK(!dev->active && !ports[fw].priv && !ports[io[1] + 14].priv);
    CHECK(isapnp_read_reg(card, 0, 0x30) == 0 && isapnp_read_reg(card, 0, 0x70) == 0);
    CHECK(dev->ad1848.irq == 0 && dev->irq == (group == 1 ? 0 : (int) expected_fm));
    if (ios >= 3) {
        pc98_opn_write(dev->opn, 0, 0x0e);
        unsigned after_reset = irq_from_encoding[(pc98_opn_read(dev->opn, 1) >> 6) & 3];
        CHECK(after_reset == expected_fm);
    }
    pc98_118_device.close(dev);
    isapnp_close(pnp_host); pnp_host = NULL;
    CHECK(!ports[0x259].priv && !ports[0xa59].priv && !ports[0x203].priv);
    CHECK(!active_count && !irq_lines);
    for (unsigned p = 0; p < 65536; p++)
        if (ports[p].priv) { CHECK(0); break; }
    config_pnp = 0; config_group = 5; config_fm_code = 0;
    config_midi_irq = 1; config_dma_channels = 1;
}

static void test_capture_mixer(void)
{
    config_pnp = 0; config_group = 5; config_rom = 0;
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(capture_handler && capture_priv == dev);
    codec(0x40 | 8, 0); /* 8 kHz ADC/DAC */
    int16_t host[960], line[960];
    for (unsigned i = 0; i < 960; i++) { host[i] = 6000; line[i] = 12000; }
    codec(0, 0x80); codec(1, 0x80);
    capture_handler(host, line, 480, capture_priv);
    CHECK(dev->ad1848.record_pos_write_mic == 160);
    CHECK(abs(dev->ad1848.record_buffer[158] - 6000) < 3);
    codec(0, 0); codec(1, 0);
    for (unsigned i = 0; i < 80; i++) capture_handler(host, line, 480, capture_priv);
    CHECK(abs(dev->ad1848.record_buffer[(dev->ad1848.record_pos_write_mic - 2) & 0xffff] - 12000) < 3);
    codec(10, 2); codec(14, 0); codec(15, 3);
    codec(9, 2);
    recorded_count = 0;
    recorded_signal = 0;
    for (unsigned i = 0; i < 40; i++) {
        capture_handler(host, line, 480, capture_priv);
        advance(10000);
    }
    CHECK(recorded_count && record_channel == 0);
    CHECK(recorded_signal); /* ADC startup silence must eventually yield actual input. */
    CHECK(irq_lines & (1u << 12));
    pc98_118_device.reset(dev);
    outb(0xf4a, 0x30); outb(0xf4b, 0x80);
    CHECK(pc98_118_mix_gain(dev, 0x30) == 0);
    outb(0xf4b, 15); CHECK(pc98_118_mix_gain(dev, 0x30) > 0 && pc98_118_mix_gain(dev, 0x30) < 1);
    outb(0xf4a, 0x34); outb(0xf4b, 0x80);
    codec(12, 0x40);
    codec(18, 8); codec(19, 8);
    double l, r; pc98_118_line_gain(dev, &l, &r); CHECK(l == 0 && r > 0);
    codec(19, 0x80);
    pc98_118_line_gain(dev, &l, &r); CHECK(l == 0 && r == 0);
    outb(0xf4a, 1); outb(0xf4b, 0xff); CHECK(inb(0xf4b) == 0);
    outb(0xf4a, 0x40); outb(0xf4b, 0x33); CHECK(inb(0xf4b) == 0xff);
    outb(0xf4a, 0x32); outb(0xf4b, 0x80);
    double sample = 1000; cd_filter(0, &sample, cd_priv); CHECK(sample == 0);
    /* A synthetic ADPCM-A ROM proves all six rhythm channels reach the DAC. */
    uint8_t rhythm[0x2000]; memset(rhythm, 0x12, sizeof(rhythm));
    pc98_opn_set_adpcm_rom(dev->opn, rhythm, sizeof(rhythm));
    outb(0xa460, 0x81);
    for (unsigned ch = 0; ch < 6; ch++) {
        pc98_118_device.reset(dev);
        outb(0xa460, 0x81);
        reg(0x188, 0, 0x11, 0x3f);
        reg(0x188, 0, 0x18 + ch, 0xdf);
        reg(0x188, 0, 0x20, 2); /* OPN3-L register readback. */
        outb(0x188, 0x18 + ch); CHECK(inb(0x18a) == 0xdf);
        reg(0x188, 0, 0x10, 1 << ch);
        int32_t buffer[512] = { 0 };
        pc98_118_get_buffer(buffer, 256, dev);
        CHECK(peak(buffer, 256) > 0);
    }
    pc98_118_device.close(dev);
    CHECK(!capture_handler && !active_count && !irq_lines);

    /* Non-PnP soft relocation is removed, and reset restores DIP defaults. */
    dev = pc98_118_device.init(&pc98_118_device);
    outb(0xc24, 0xc0); outb(0xc2b, 0x60); outb(0xc2d, 0x0f);
    outb(0xc24, 0xc1);
    CHECK(ports[0xf64].priv && !ports[0xf44].priv);
    pc98_118_device.reset(dev);
    CHECK(ports[0xf44].priv && !ports[0xf64].priv);
    pc98_118_device.close(dev);

    /* PnP now reads its resource pages from the manufacturer ROM. */
    config_pnp = missing_rom = 1;
    CHECK(pc98_118_device.init(&pc98_118_device) == NULL);
    /* init fails before card registration; pnp_host is NULL and owns nothing. */
    CHECK(pnp_host == NULL);
    CHECK(!capture_handler && !active_count && !irq_lines && !input_attached);
    missing_rom = config_pnp = 0;
}

static void test_host_groups(void)
{
    config_rom = 0;
    config_group = 1;
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(!ports[0x188].priv && !ports[0xf44].priv && ports[0x1488].priv);
    cfg(0xff, 0); CHECK(inb(0x148f) == 3);
    outb(0x148e, 0); CHECK(!(inb(0x148f) & 0x02));
    pc98_118_device.close(dev);

    config_group = 3;
    dev = pc98_118_device.init(&pc98_118_device);
    CHECK(ports[0x188].priv && !ports[0xf44].priv);
    CHECK(inb(0x188) == 0xff && inb(0xa460) == 0xff);
    outb(0xa460, 0x71);
    reg(0x188, 0, 7, 0x3e);
    outb(0x188, 7); CHECK(inb(0x18a) == 0x3e);
    cfg(0xff, 0); CHECK(inb(0x148f) == 5);
    outb(0x148e, 0); CHECK(!(inb(0x148f) & 0x02));
    pc98_118_device.close(dev);
    config_group = 5;

    config_pc98 = 0;
    pnp_host = isapnp_init(&isapnp_device);
    CHECK(ports[0x279].priv && ports[0xa79].priv && !ports[0x259].priv && !ports[0xa59].priv);
    isapnp_close(pnp_host); pnp_host = NULL;
    config_pc98 = 1;
}

static void test_board_control(void)
{
    config_rom = config_pnp = 0;
    config_group = 5;
    config_dma_channels = 1;
    config_midi_irq = 1;
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    /* 148Eh is the index/window latch, 148Fh the selected data port.
     * The old handler ignored port, so even reading 148Eh returned F1h. */
    outb(0x148e, 0x00);
    CHECK(inb(0x148e) == 0x00);
    CHECK(inb(0x148f) == 0xf1);
    outb(0x148e, 0x33);
    CHECK(inb(0x148e) == 0x33 && inb(0x148f) == 0xff);
    outb(0x148f, 0xa5);
    CHECK(inb(0x148e) == 0x33); /* Data writes do not change the index. */

    /* The documented handshake values; undefined control states and
     * undocumented/unsupported reads return FFh as in NP2/NP21W. */
    outb(0x148e, 0x05); CHECK(inb(0x148f) == 0x00);
    cfg(0x05, 0x04); CHECK(inb(0x148f) == 0x04);
    cfg(0x05, 0x0c); CHECK(inb(0x148f) == 0x04);
    cfg(0x05, 0x08); CHECK(inb(0x148f) == 0xff);
    cfg(0x05, 0xff); CHECK(inb(0x148f) == 0xff);
    cfg(0x05, 0x00); CHECK(inb(0x148f) == 0x00);
    cfg(0x20, 0x04);
    outb(0x148e, 0x04); CHECK(inb(0x148f) == 0x00);
    outb(0x148e, 0x20); CHECK(inb(0x148f) == 0xff);
    outb(0x148e, 0xff); CHECK(inb(0x148f) == 0x09);

    /* Reset starts unlocked, so INIT118/Linux may select the IRQ before
     * writing 20h=00. Once locked, only 20h=04 permits another change. */
    outb(0x148e, 0x21); CHECK(inb(0x148f) == 0x00);
    cfg(0x21, 0x02);
    CHECK(dev->midi_irq_sel == 2 && dev->midi_irq == 5);
    cfg(0x20, 0x00);
    cfg(0x21, 0x01);
    CHECK(dev->midi_irq_sel == 2 && dev->midi_irq == 5);
    outb(0x148e, 0x21); CHECK(inb(0x148f) == 0x02);
    cfg(0x20, 0x04);
    cfg(0x21, 0x03);
    CHECK(dev->midi_irq_sel == 3 && dev->midi_irq == 3);
    cfg(0x20, 0x00);
    CHECK(!dev->midi_change_allowed);
    pc98_118_device.reset(dev);
    CHECK(dev->midi_change_allowed);
    CHECK(dev->midi_irq_sel == 0 && dev->midi_irq == 10);
    cfg(0x21, 0x01);
    CHECK(dev->midi_irq_sel == 1 && dev->midi_irq == 6);
    pc98_118_device.close(dev);

    /* SW10 on: the MIDI IRQ jumper is absent. Neither the setting latch
     * nor a pending MPU byte may drive the selected line. */
    config_midi_irq = 0;
    dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev != NULL);
    if (dev) {
        cfg(0x20, 0x04);
        outb(0x148e, 0xff); CHECK(inb(0x148f) == 0x08);
        uint8_t msg[] = { 0xf8 };
        MPU401_InputMsg(dev->mpu, msg, sizeof(msg));
        CHECK(!(irq_lines & (1u << 10)));
        CHECK(inb(0x148c) == 0xf8);
        pc98_118_device.close(dev);
    }
    config_midi_irq = 1;
}

static const device_config_t *
find_config(const char *name)
{
    for (const device_config_t *entry = pc98_118_config; entry->type != CONFIG_END; ++entry)
        if (!strcmp(entry->name, name)) return entry;
    return NULL;
}

static void
test_configuration_defaults(void)
{
    const device_config_t *receive = find_config("receive_input");
    const device_config_t *midi = find_config("midi_irq_enable");
    CHECK(receive && receive->type == CONFIG_BINARY && receive->default_int == 1);
    CHECK(receive && receive->description && !strcmp(receive->description, "Receive MIDI input"));
    CHECK(find_config("shared86") == NULL);
    /* Receiving host MIDI is independent of the MIDI IRQ output enable. */
    CHECK(midi && midi->type == CONFIG_BINARY && midi->default_int == 1);
}

static void
test_legacy_settings_still_apply(void)
{
    /* Non-PnP mode must still honour the FM/PCM/ROM jumpers. */
    config_pnp = 0;
    config_group = 5;
    config_dma_channels = 1;
    config_midi_irq = 1;
    config_fm_code = 0;
    config_rom = 1;
    config_pcm_irq = 3;
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev != NULL);
    if (dev) {
        CHECK(dev->pcm_irq == 3);
        CHECK(dev->ad1848.irq == 3);
        CHECK(dev->opn_base == 0x0188u && dev->id_port == 0xa460u);
        CHECK(inb(0xa460) == 0x80);
        CHECK(ports[0x0188].priv && ports[0xa460].priv && ports[0xf40].priv);
        CHECK(!ports[0x0288].priv && !ports[0xb460].priv);
        CHECK(dev->has_rom && dev->bios && dev->bios->rom != NULL);
        pc98_118_device.close(dev);
    }
    config_rom = config_pcm_irq = 0;
}

static void
test_pnp_ignores_legacy_settings(void)
{
    /* The legacy choices differ from the PnP configuration below. */
    config_pnp = 1;
    config_group = 5;
    config_dma_channels = 2;
    config_midi_irq = 1;
    config_fm_code = 0;
    config_rom = 1;
    config_pcm_irq = 1; /* Legacy INT1 / IRQ 5. */

    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev && dev->pnp_card && !dev->active);
    if (dev) {
        /* Before activation PnP has not assigned the codec interrupt. */
        CHECK(dev->pcm_irq == 0 && dev->ad1848.irq == 0);
        CHECK(dev->opn_base == 0x0188u && dev->id_port == 0xa460u);
        CHECK(dev->irq == 12 && dev->initial_irq == 12);
        CHECK(!dev->has_rom && dev->bios == NULL);
        CHECK(!ports[0x0188].priv && !ports[0x0288].priv);
        CHECK(!ports[0xa460].priv && !ports[0xb460].priv);
        CHECK(!ports[0x1488].priv && !ports[0xf40].priv && !ports[0xf44].priv);
        CHECK(!ports[0x0485].priv && !ports[0x0186].priv);

        for (unsigned i = 0; i < 32; i++) outb(0x259, isapnp_init_key[i]);
        pnp_write(0, 0x80); pnp_write(3, 0);
        outb(0x259, 1);
        uint8_t header[9] = { 0 };
        for (unsigned bit = 0; bit < 72; bit++) {
            uint8_t lo = inb(0x203), hi = inb(0x203);
            if (lo == 0x55 && hi == 0xaa) header[bit >> 3] |= (uint8_t) (1 << (bit & 7));
            else CHECK(lo == 0xff && hi == 0xff);
        }
        CHECK(!memcmp(header, dev->pnp_rom, 9) && header[3] == 0x66);
        pnp_write(6, 1);
        outb(0x259, 4);
        uint8_t sum = 0;
        for (unsigned i = 9; i < dev->pnp_size; i++) sum += inb(0x203);
        CHECK(sum == 0);
        pnp_write(7, 0);

        uint16_t io[8] = { 0x0580, 0x1580, 0x0288, 0x0184, 0x0186, 0x2410, 0x2420, 0x0f50 };
        for (unsigned i = 0; i < 8; i++) {
            pnp_write(0x60 + 2 * i, io[i] >> 8);
            pnp_write(0x61 + 2 * i, io[i]);
        }
        pnp_write(0x70, 10); pnp_write(0x71, 2); /* MIDI interrupt. */
        pnp_write(0x72, 12); pnp_write(0x73, 2); /* Codec interrupt. */
        pnp_write(0x74, 0); pnp_write(0x75, 3);
        pnp_write(7, 0);
        pnp_write(0x30, 1);

        CHECK(dev->active);
        CHECK(dev->pcm_irq == 0);
        CHECK(dev->dma_channels == 2);
        CHECK(dev->ad1848.irq == 12 && dev->ad1848.dma == 0 && dev->ad1848.dma2 == 3);
        CHECK(dev->midi_irq == 10 && dev->midi_irq_enabled);
        CHECK(dev->irq == 12 && dev->initial_irq == 12);
        CHECK(dev->adrs == pc98_118_adrs_value(12, 0));
        CHECK(dev->opn_base == 0x0288u && dev->id_port == 0x0184u);
        CHECK(!dev->has_rom && dev->bios == NULL);
        CHECK(ports[0x0288].priv && ports[0x0184].priv && ports[0x0188].priv == 0);
        CHECK(ports[0x0f54].priv && !ports[0x0f44].priv);
        CHECK(!ports[0x0188].priv && !ports[0x0f40].priv && !ports[0x0485].priv);
        CHECK(!ports[0xa460].priv && !ports[0xb460].priv && !ports[0x1488].priv);

        pnp_write(0x30, 0);
        CHECK(!dev->active && !dev->ad1848.enable);
        pc98_118_device.reset(dev);
        CHECK(!dev->active && dev->pcm_irq == 0 && dev->ad1848.irq == 0);
        CHECK(!ports[0x0288].priv && !ports[0x0f54].priv && !ports[0x0f44].priv);
        pc98_118_device.close(dev);
        isapnp_close(pnp_host); pnp_host = NULL;
        CHECK(!input_attached && !active_count && !irq_lines);
    }
    config_pnp = config_rom = config_pcm_irq = 0;
    config_group = 5; config_dma_channels = 1; config_midi_irq = 1; config_fm_code = 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) external_rom = argv[1];
    test_118();
    test_configuration_defaults();
    for (unsigned group = 1; group <= 5; group += 2)
        for (unsigned channels = 1; channels <= 2; channels++)
            for (unsigned midi = 0; midi < 2; midi++)
                test_pnp(group, channels, midi, (group + channels + 3 * midi) & 3);
    test_pnp_ignores_legacy_settings();
    test_legacy_settings_still_apply();
    test_capture_mixer();
    test_host_groups();
    test_board_control();
    config_group = 5;
    pc98_118_t *dev = pc98_118_device.init(&pc98_118_device);
    CHECK(ports[0x485].priv);
    cfg(0, 0); CHECK(!(inb(0x148f) & 8));
    pc98_118_device.close(dev);
    config_rom = 1;
    dev = pc98_118_device.init(&pc98_118_device);
    CHECK(dev->has_rom && dev->bios->rom);
    pc98_118_device.close(dev);
    CHECK(!active_count && !irq_lines);
    printf("PC-9801-118: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
