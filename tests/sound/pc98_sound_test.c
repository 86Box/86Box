/* Exercise production PC-98 sound board ports and the real ymfm cores.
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
#include <86box/keyboard.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/pc98_rom.h>
#include <86box/rom.h>
#include <86box/sound.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include "cpu.h"
#include <86box/snd_ad1848.h>
#include <86box/snd_pc98_wsn.h>
#include <86box/filters.h>

static unsigned checks, failures;
#define CHECK(x)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(x)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); \
            failures++;                                             \
        }                                                           \
    } while (0)
int                machine;
int                sound_card_current[SOUND_CARD_MAX];
int                sound_pos_global;
int                sound_sample_rate = SOUND_FREQ;
uint64_t           tsc, TIMER_USEC = 1ull << 32;
joystick_state_t   joystick_state[GAMEPORT_MAX][MAX_JOYSTICKS];
int                joystick_type[GAMEPORT_MAX];
enum { TEST_DUAL_JOYSTICK = 100, TEST_PADDLE };
static int         config_base = 1, config_irq = 3;
static int         config_switches = 8, config_music_rom, config_cd_line_in;
static void (*cd_filter)(int, double *, void *);
static void *cd_priv;
static void (*first_mix)(int32_t *, uint16_t, void *); /* An -86's OPNA stream. */
static rom_t      *mapped_music_rom;
static uint16_t    irq_lines;
static pc_timer_t *active_timers[16];
static unsigned    active_count;
static void (*mix)(int32_t *, uint16_t, void *);
static void *mix_priv;
typedef struct port_t {
    uint8_t (*read)(uint16_t, void *);
    void (*write)(uint16_t, uint8_t, void *);
    void *priv;
} port_t;
static port_t ports[65536];

void(pclog)(const char *fmt, ...) { (void) fmt; }

const device_t *
machine_get_snd_device(int m)
{
    (void) m;
    return &pc98_pcm_internal_device;
}

int
device_get_config_int(const char *name)
{
    if (!strcmp(name, "base"))
        return config_base;
    if (!strcmp(name, "irq"))
        return config_irq;
    if (!strcmp(name, "switches"))
        return config_switches;
    if (!strcmp(name, "cd_line_in"))
        return config_cd_line_in;
    if (!strcmp(name, "foot16") || !strcmp(name, "center_left") || !strcmp(name, "center_right"))
        return 100;
    if (!strncmp(name, "foot", 4) || !strcmp(name, "mono") || !strcmp(name, "adpcm_ram") || !strcmp(name, "rom"))
        return 0;
    return 4; /* Sound BIOS disabled. */
}
int
device_get_config_hex20(const char *name)
{
    CHECK(!strcmp(name, "rom_addr"));
    return config_music_rom;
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
void *
sound_source_add_stream(uint8_t stream, void (*fn)(int32_t *, uint16_t, void *), void *priv)
{
    (void) stream;
    if (!mix)
        first_mix = fn;
    mix      = fn;
    mix_priv = priv;
    return priv;
}
const int *sound_source_get_pos_ptr(void *src) { return src ? &sound_pos_global : NULL; }
void
sound_source_remove(void *src)
{
    if (src == mix_priv) {
        mix = NULL;
        mix_priv = NULL;
    }
}
void       sound_set_cd_audio_filter(void (*fn)(int, double *, void *), void *priv) { cd_filter = fn; cd_priv = priv; }
void       sound_source_set_rate(void *src, double rate) { (void) src; (void) rate; }
void       sound_source_set_label(void *src, const char *label) { (void) src; (void) label; }
int        joystick_get_pov_count(int type) { return type == JS_TYPE_THRUSTMASTER_FCS; }
int        joystick_get_max_joysticks(int type) { return type == TEST_DUAL_JOYSTICK ? 2 : type != JS_TYPE_NONE; }
int        joystick_get_axis_count(int type) { return type == TEST_PADDLE ? 1 : 2; }
int        joystick_get_button_count(int type) { return type == TEST_PADDLE ? 1 : 2; }
int
pc98_rom_find_quiet(const char *const *paths, char *out, size_t len)
{
    if (config_music_rom && (strstr(paths[0], "vfz01_00.bin") || strstr(paths[0], "vfz02_00.bin"))) {
        snprintf(out, len, "%s", paths[0]);
        return 1;
    }
    return 0;
}
int
pc98_rom_has_size(const char *path, size_t len)
{
    return strstr(path, "vfz") && len == 0x2000;
}
int
rom_load_linear(const char *fn, uint32_t addr, int sz, int off, uint8_t *ptr)
{
    (void) fn;
    (void) addr;
    (void) sz;
    (void) off;
    (void) ptr;
    return 0;
}
int
rom_init(rom_t *rom, const char *fn, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    (void) rom;
    (void) fn;
    (void) addr;
    (void) sz;
    (void) mask;
    (void) off;
    (void) flags;
    return 1;
}
int
rom_init_interleaved(rom_t *rom, const char *fn1, const char *fn2, uint32_t addr, int sz, int mask, int off, uint32_t flags)
{
    if (config_music_rom) {
        CHECK(strstr(fn1, "vfz02_00.bin") && strstr(fn2, "vfz01_00.bin"));
        CHECK(addr == (uint32_t) config_music_rom && sz == 0x4000 && mask == 0x3fff);
        CHECK(off == 0 && flags == MEM_MAPPING_EXTERNAL);
        mapped_music_rom = rom;
        return 0;
    }
    return rom_init(rom, fn1, addr, sz, mask, off, flags);
}
int
rom_init_data(rom_t *rom, const uint8_t *data, uint32_t addr, int sz, int mask, uint32_t flags)
{
    (void) data;
    return rom_init(rom, NULL, addr, sz, mask, 0, flags);
}
/* The built-in PCM's CS4231 is 86Box's ad1848 core; record only what the
 * board's port decoder hands it. */
double     low_fir_ad1848_coef[SB16_NCoef];
static int codec_irq = -1, codec_dma = -1;
void       ad1848_init(ad1848_t *ad1848, uint8_t type) { (void) ad1848; (void) type; }
void       ad1848_setirq(ad1848_t *ad1848, int irq) { (void) ad1848; codec_irq = irq; }
void       ad1848_setdma(ad1848_t *ad1848, int dma) { (void) ad1848; codec_dma = dma; }
uint8_t    ad1848_read(uint16_t addr, void *priv) { (void) priv; return (uint8_t) (0xc0u | addr); }
void       ad1848_write(uint16_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void       ad1848_update(ad1848_t *ad1848) { (void) ad1848; }
void       ad1848_speed_changed(ad1848_t *ad1848) { (void) ad1848; }
void       ad1848_set_source(ad1848_t *ad1848, void *src) { (void) ad1848; (void) src; }
const uint8_t *
pc98_da_cbus_rom(void)
{
    return NULL;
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
        CHECK(ports[p].priv == priv);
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

/* Stand-ins for what the fast PIT takes from the rest of the emulator. One
   tick of the test clock is a microsecond. */
double      cpuclock = 1000000.0;
uint64_t    PITCONST;
int         isa_cycles;
pit_intf_t  pit_devs[2];
void       *pit_ps2_watchdog;
cpu_state_t cpu_state;
void        timer_process(void) {}
void        io_handler(uint8_t set, uint16_t base, uint16_t size, uint8_t (*rb)(uint16_t, void *), uint16_t (*rw)(uint16_t, void *), uint32_t (*rl)(uint16_t, void *), void (*wb)(uint16_t, uint8_t, void *), void (*ww)(uint16_t, uint16_t, void *), void (*wl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) set; (void) base; (void) size; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) priv;
}
void *
device_add_inst(const device_t *dev, int inst)
{
    (void) inst;
    return dev->init(dev);
}
void
timer_on_auto(pc_timer_t *t, double us)
{
    timer_disable(t);
    timer_set_delay_u64(t, (uint64_t) (us * TIMER_USEC));
}
/*
 * When track_sound is set, advance() also moves sound_pos_global with
 * emulated time and retires each full buffer through the mixer, as
 * sound_poll() does, so chip generation runs inside timer callbacks.
 */
#define TRACK_MAX_FRAMES (48000u / 2u)
static bool     track_sound;
static uint64_t track_buf_start;
static int32_t  track_out[TRACK_MAX_FRAMES * 2];
static unsigned track_frames;
static void
track_sound_start(void)
{
    track_sound      = true;
    track_buf_start  = tsc;
    track_frames     = 0;
    sound_pos_global = 0;
}
static void
track_sound_stop(void)
{
    track_sound      = false;
    sound_pos_global = 0;
}
static void
track_sound_sync(void)
{
    if (!track_sound || !mix)
        return;
    for (;;) {
        const uint64_t frames = (tsc - track_buf_start) * 48000u / 1000000u;
        if (frames < SOUNDBUFLEN) {
            sound_pos_global = (int) frames;
            return;
        }
        int32_t buffer[SOUNDBUFLEN * 2];
        memset(buffer, 0, sizeof(buffer));
        sound_pos_global = SOUNDBUFLEN;
        mix(buffer, SOUNDBUFLEN, mix_priv);
        sound_pos_global = 0;
        track_buf_start += SOUNDBUFLEN * 1000000u / 48000u;
        for (unsigned i = 0; i < SOUNDBUFLEN && track_frames < TRACK_MAX_FRAMES; i++, track_frames++) {
            track_out[track_frames * 2]     = buffer[i * 2];
            track_out[track_frames * 2 + 1] = buffer[i * 2 + 1];
        }
    }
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
        track_sound_sync();
        timer_disable(next);
        next->callback(next->priv);
    }
    tsc = end;
    track_sound_sync();
}
static void
reg(uint16_t base, unsigned bank, uint8_t addr, uint8_t value)
{
    outb(base + bank * 4, addr);
    outb(base + bank * 4 + 2, value);
}
static uint8_t
read_reg(uint16_t base, unsigned bank, uint8_t addr)
{
    outb(base + bank * 4, addr);
    return inb(base + bank * 4 + 2);
}

static void
test_adpcm_end(uint16_t base)
{
    /* Metal Force probes the last 32 bytes of 256 KiB of sample RAM. */
    reg(base, 1, 0x10, 0); /* Unmask the end-of-sample status bit. */
    reg(base, 1, 1, 0x02);
    reg(base, 1, 2, 0xff);
    reg(base, 1, 3, 0x1f);
    reg(base, 1, 4, 0xff);
    reg(base, 1, 5, 0x1f);
    reg(base, 1, 0x0c, 0xff);
    reg(base, 1, 0x0d, 0x1f);
    reg(base, 1, 0, 0x60);
    for (unsigned n = 0; n < 32; n++) {
        reg(base, 1, 8, 0x30 + n);
        CHECK(!!(inb(base + 4) & 0x04) == (n == 31));
    }
    reg(base, 1, 8, 0xee); /* A write after EOS must not overwrite data. */
    reg(base, 1, 0, 0x20);
    reg(base, 1, 0x10, 0x80); /* Acknowledge EOS before reading back. */
    (void) read_reg(base, 1, 8);
    (void) read_reg(base, 1, 8);
    for (unsigned n = 0; n < 32; n++) {
        CHECK(read_reg(base, 1, 8) == 0x30 + n);
        CHECK(!!(inb(base + 4) & 0x04) == (n == 31));
    }
    CHECK(read_reg(base, 1, 8) == 0x31); /* Next read wraps to address 0. */
    reg(base, 1, 0, 0x01);
    reg(base, 1, 0x10, 0x1c);
}

static void
test_speak(unsigned base_setting, unsigned irq_setting)
{
    config_base         = base_setting;
    config_irq          = irq_setting;
    const uint16_t base = base_setting ? 0x188 : 0x88;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    CHECK(inb(0xa460) == 0xff && inb(base + 0x400) == 0xff);
    CHECK(inb(base + 1) == 0xff && inb(base + 7) == 0xff);
    reg(base, 0, 0, 0x55);
    outb(base + 1, 7);
    outb(base + 3, 0x22);
    CHECK(read_reg(base, 0, 0) == 0x55); /* Odd addresses did not change PSG. */
    reg(base, 0, 7, 0x80);               /* Port A input, Port B output. */
    reg(base, 0, 15, 0);
    memset(joystick_state, 0, sizeof(joystick_state));
    joystick_type[0] = TEST_DUAL_JOYSTICK;
    CHECK(read_reg(base, 0, 14) == (0x3f | (irq_setting << 6)));
    joystick_state[0][0].plat_joystick_nr = 1;
    joystick_state[0][0].axis[1]          = -32768;
    joystick_state[0][0].button[0]        = 1;
    CHECK(read_reg(base, 0, 14) == (0x2e | (irq_setting << 6)));
    reg(base, 0, 15, 0x40);
    CHECK(read_reg(base, 0, 14) == (0x3f | (irq_setting << 6)));
    /* RAM transfers exercise extended ports immediately after reset. */
    reg(base, 1, 1, 0x02); /* Eight-bit DRAM. */
    reg(base, 1, 4, 0xff);
    reg(base, 1, 5, 0xff);
    /* Separate patterns every 64 KiB catch missing RAM or undersized RAM
     * aliased across the board's 256 KiB sample address space. */
    for (unsigned bank = 0; bank < 4; bank++) {
        reg(base, 1, 2, 0);
        reg(base, 1, 3, bank * 8);
        reg(base, 1, 0, 0x60); /* CPU write to external RAM. */
        for (unsigned n = 0; n < 32; n++)
            reg(base, 1, 8, 0x31 + bank * 32 + n);
    }
    pc98_speakboard_device.reset(dev); /* Reset preserves external sample RAM. */
    reg(base, 1, 1, 0x02);
    reg(base, 1, 4, 0xff);
    reg(base, 1, 5, 0xff);
    for (unsigned bank = 0; bank < 4; bank++) {
        reg(base, 1, 2, 0);
        reg(base, 1, 3, bank * 8);
        reg(base, 1, 0, 0x20); /* CPU read; two dummy reads. */
        (void) read_reg(base, 1, 8);
        (void) read_reg(base, 1, 8);
        for (unsigned n = 0; n < 32; n++)
            CHECK(read_reg(base, 1, 8) == 0x31 + bank * 32 + n);
    }
    test_adpcm_end(base);
    /* Channel 4 belongs to the second FM register bank. It must be audible
     * without any PC-9801-86 A460h enable sequence. */
    for (unsigned op = 0; op < 4; op++) {
        reg(base, 1, 0x30 + op * 4, 1);
        reg(base, 1, 0x40 + op * 4, 0);
        reg(base, 1, 0x50 + op * 4, 0x1f);
        reg(base, 1, 0x80 + op * 4, 0x0f);
    }
    reg(base, 1, 0xb0, 7);
    reg(base, 1, 0xb4, 0xc0);
    reg(base, 1, 0xa4, 0x22);
    reg(base, 1, 0xa0, 0x69);
    reg(base, 0, 0x28, 0xf4);
    int32_t buffer[1024] = { 0 };
    mix(buffer, 512, mix_priv);
    int peak = 0;
    for (unsigned n = 0; n < 1024; n++)
        if (abs(buffer[n]) > peak)
            peak = abs(buffer[n]);
    CHECK(peak > 100);
    reg(base, 0, 0x24, 0xff);
    reg(base, 0, 0x25, 3);
    reg(base, 0, 0x27, 5); /* Start Timer A + enable Timer A IRQ. */
    advance(200);
    static const unsigned irqs[4] = { 3, 13, 10, 12 };
    CHECK(irq_lines == (1u << irqs[irq_setting]));
    CHECK(inb(base) & 1u);
    CHECK((inb(base) & 0x1f) == (inb(base + 4) & 0x1f));
    pc98_speakboard_device.reset(dev);
    CHECK(irq_lines == 0);
    CHECK(!(inb(base) & 1u));
    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[base].priv);
}
static void
test_spark(void)
{
    config_base = 1;
    config_irq  = 3;
    void *dev   = pc98_sparkboard_device.init(&pc98_sparkboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    CHECK(ports[0x588].priv == dev);
    CHECK(inb(0x589) == 0xff);
    /* The YM3438 DAC proves the second core reaches the stereo mixer and
     * catches accidental accesses to a nonexistent third (SSG) output. */
    reg(0x588, 1, 0xb6, 0xc0); /* DAC channel left + right. */
    reg(0x588, 0, 0x2a, 0xe0);
    reg(0x588, 0, 0x2b, 0x80);
    int32_t buffer[512 * 2] = { 0 };
    mix(buffer, 512, mix_priv);
    int peak = 0;
    for (unsigned n = 0; n < 1024; n++)
        if (abs(buffer[n]) > peak)
            peak = abs(buffer[n]);
    CHECK(peak > 100);
    CHECK(buffer[800] > 100); /* E0h is above the centre: not inverted. */
    CHECK(inb(0xa460) == 0xff);
    pc98_sparkboard_device.reset(dev);
    memset(buffer, 0, sizeof(buffer));
    mix(buffer, 512, mix_priv);
    peak = 0;
    for (unsigned n = 0; n < 1024; n++)
        if (abs(buffer[n]) > peak)
            peak = abs(buffer[n]);
    CHECK(peak == 0);
    pc98_sparkboard_device.close(dev);
    CHECK(!ports[0x188].priv && !ports[0x588].priv);
    CHECK(active_count == 0);
}
static void
test_26k(void)
{
    config_base = 1;
    config_irq  = 3;
    void *dev   = pc98_26k_device.init(&pc98_26k_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    memset(joystick_state, 0, sizeof(joystick_state));
    joystick_type[0] = TEST_DUAL_JOYSTICK;
    reg(0x188, 0, 7, 0x80);
    reg(0x188, 0, 15, 0x80);
    CHECK(read_reg(0x188, 0, 14) == 0xff);
    joystick_state[0][0].plat_joystick_nr = 1;
    joystick_state[0][0].axis[0]          = 32767;
    joystick_state[0][0].button[1]        = 1;
    joystick_state[0][1].plat_joystick_nr = 2;
    joystick_state[0][1].axis[1]          = -32768;
    joystick_state[0][1].button[0]        = 1;
    CHECK(read_reg(0x188, 0, 14) == 0xd7);
    reg(0x188, 0, 15, 0xc0);
    CHECK(read_reg(0x188, 0, 14) == 0xee);
    joystick_type[0] = JS_TYPE_THRUSTMASTER_FCS;
    CHECK(read_reg(0x188, 0, 14) == 0xff); /* This type has no second slot. */
    joystick_type[0] = TEST_DUAL_JOYSTICK;
    reg(0x188, 0, 15, 0x80);
    CHECK(read_reg(0x188, 0, 14) == 0xd7);
    reg(0x188, 0, 15, 0x00);
    CHECK(read_reg(0x188, 0, 14) == 0xff);
    reg(0x188, 0, 15, 0xc0);
    joystick_state[0][1].plat_joystick_nr = 0;
    CHECK(read_reg(0x188, 0, 14) == 0xff);
    CHECK(!ports[0x18c].priv);
    pc98_26k_device.close(dev);
    CHECK(active_count == 0 && !ports[0x188].priv);
}

static void
test_86_pcm_clock(void)
{
    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    /* A 384-divider frame takes about 242 us. The second half of a frame
     * reads high even with the FIFO stopped. */
    outb(0xa468, 0x07);
    CHECK(inb(0xa466) == 0x40);
    advance(119);
    CHECK(inb(0xa466) == 0x40);
    advance(4);
    CHECK(inb(0xa466) == 0x41);
    advance(120);
    CHECK(inb(0xa466) == 0x40);

    /* Playback still takes one byte per full frame in 8-bit mono mode. */
    outb(0xa46a, 0x60);
    outb(0xa46c, 0x7f);
    outb(0xa468, 0x87);
    CHECK(inb(0xa466) == 0x00);
    advance(121);
    CHECK(inb(0xa466) == 0x01);
    advance(117);
    CHECK(inb(0xa466) == 0x01);
    advance(5);
    CHECK(inb(0xa466) == 0x40);

    pc98_86_device.close(dev);
    CHECK(active_count == 0);
}

static void
test_86_pcm_irq(void)
{
    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    outb(0xa46a, 0x60); /* 8-bit mono */
    outb(0xa468, 0x27); /* IRQ enable, slowest rate */
    outb(0xa46a, 0x00); /* threshold: 128 bytes */

    /* Starting below 127 bytes does not latch an interrupt. A write
     * reaching 127 (threshold - 1) during playback does. */
    for (int i = 0; i < 126; i++)
        outb(0xa46c, 0x80);
    outb(0xa468, 0xa7);
    CHECK(irq_lines == 0);
    CHECK(!(inb(0xa468) & 0x10));
    outb(0xa46c, 0x80);
    CHECK(irq_lines == (1u << 12));
    CHECK(inb(0xa468) & 0x10);

    /* Acknowledge, then drain one byte (one frame takes about 242 us).
     * Moving from 127 to 126 must not retrigger the interrupt. */
    outb(0xa468, 0xa7);
    CHECK(irq_lines == 0);
    advance(250);
    CHECK(irq_lines == 0);
    CHECK(!(inb(0xa468) & 0x10));

    /* Refill to 127 bytes for another interrupt. */
    outb(0xa46c, 0x80);
    CHECK(irq_lines == (1u << 12));

    /* OS/2 Warp's handler acknowledges by turning the interrupt off and on
     * with bit 4 high. The flag still reads set, but the line must stay
     * low until the next FIFO event. */
    outb(0xa468, 0x97);
    CHECK(irq_lines == 0);
    outb(0xa468, 0xb7);
    CHECK(irq_lines == 0);
    CHECK(inb(0xa468) & 0x10);

    /* Fill to 129 bytes. Draining to 128 must leave the line low,
     * then draining to 127 must raise it again. */
    outb(0xa46c, 0x80);
    outb(0xa46c, 0x80);
    CHECK(irq_lines == 0);
    advance(250);
    CHECK(irq_lines == 0);
    CHECK(inb(0xa468) & 0x10);
    advance(250);
    CHECK(irq_lines == (1u << 12));

    pc98_86_device.close(dev);
    CHECK(active_count == 0);
}

static void
test_86_pcm_reset_hold(void)
{
    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    outb(0xa46a, 0x60); /* 8-bit mono */
    for (int i = 0; i < 16; i++)
        outb(0xa46c, 0x7f);
    outb(0xa468, 0x87);
    CHECK(!(inb(0xa466) & 0x40));

    /* Reset held high with the playback bit set: the FIFO empties and
     * stays empty instead of wrapping and replaying the RAM. */
    outb(0xa468, 0x8f);
    CHECK(inb(0xa466) & 0x40);
    advance(2500);
    CHECK(inb(0xa466) & 0x40);

    /* Released, an empty FIFO drains: the count wraps and the flag drops. */
    outb(0xa468, 0x87);
    advance(250);
    CHECK(!(inb(0xa466) & 0x40));

    pc98_86_device.close(dev);
    CHECK(active_count == 0);
}

static void
test_86_internal(void)
{
    /* The add-in card's DIP settings do not move the onboard hardware. */
    config_base = 1;
    config_irq  = 3;
    void *dev   = pc98_86_internal_device.init(&pc98_86_internal_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    CHECK(inb(0xa460) == 0x40);
    CHECK(ports[0x188].priv == dev && ports[0x18e].priv == dev);
    CHECK(!ports[0x288].priv);

    reg(0x188, 0, 0x24, 0xff);
    reg(0x188, 0, 0x25, 0x03);
    reg(0x188, 0, 0x27, 0x05);
    advance(1000);
    CHECK(irq_lines == (1u << 12));
    reg(0x188, 0, 0x27, 0x10);
    CHECK(irq_lines == 0);

    pc98_86_internal_device.close(dev);
    CHECK(!ports[0x188].priv && !ports[0xa460].priv);
    CHECK(active_count == 0);
}

/* A CD drive cabled to the line-in follows A466h select 010 and no other. */
static void
test_86_cd_line_in(const device_t *board)
{
    config_base       = 0;
    config_irq        = 0;
    config_cd_line_in = 0;
    void *dev         = board->init(board);
    CHECK(dev != NULL && cd_filter == NULL);
    board->close(dev);

    config_cd_line_in = 1;
    dev               = board->init(board);
    CHECK(dev != NULL && cd_filter != NULL && cd_priv == dev);
    if (cd_filter) {
        double full = 10000.0;
        double half = 10000.0;
        double low  = -10000.0;

        for (unsigned sel = 0; sel < 8; sel++)
            if (sel != 2)
                outb(0xa466, (uint8_t) (sel << 5 | 0x0f));
        cd_filter(0, &full, cd_priv);
        CHECK(full == 10000.0);

        outb(0xa466, 0x45);
        cd_filter(1, &half, cd_priv);
        CHECK(half > 4270.0 && half < 4285.0); /* -7.376 dB */

        outb(0xa466, 0x4f);
        cd_filter(0, &low, cd_priv);
        CHECK(low <= 0.0 && low > -1.0);

        board->reset(dev);
        full = 10000.0;
        cd_filter(0, &full, cd_priv);
        CHECK(full == 10000.0);
    }
    board->close(dev);
    CHECK(cd_filter == NULL);
    config_cd_line_in = 0;
}

static void
test_86_joystick(unsigned base_setting, uint16_t port)
{
    config_base = base_setting;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    memset(joystick_state, 0, sizeof(joystick_state));
    joystick_type[0] = JS_TYPE_NONE;
    reg(port, 0, 7, 0x80);
    reg(port, 0, 15, 0x80);
    CHECK(read_reg(port, 0, 14) == 0xff);
    joystick_state[0][0].plat_joystick_nr = 1;
    joystick_state[0][0].axis[0]          = -32768;
    joystick_state[0][0].button[1]        = 1;
    joystick_state[0][0].pov[0]           = -1;
    CHECK(read_reg(port, 0, 14) == 0xff); /* A cached mapping cannot drive a disabled port. */
    joystick_type[0] = TEST_PADDLE;
    joystick_state[0][0].axis[1] = -32768;
    CHECK(read_reg(port, 0, 14) == 0xfb); /* The paddle has no Y axis or second button. */
    joystick_state[0][0].axis[1] = 0;
    joystick_type[0] = JS_TYPE_THRUSTMASTER_FCS;
    CHECK(read_reg(port, 0, 14) == 0xdb);
    joystick_state[0][0].pov[0] = 90;
    CHECK(read_reg(port, 0, 14) == 0xdf); /* Hat and analog stick oppose each other. */
    joystick_state[0][0].pov[0] = 0;
    joystick_state[0][0].button[0] = 1;
    CHECK(read_reg(port, 0, 14) == 0xca); /* Up-left with both buttons. */
    reg(port, 0, 15, 0xc0);
    CHECK(read_reg(port, 0, 14) == 0xff); /* Connector deselected. */
    pc98_86_device.close(dev);
    CHECK(active_count == 0 && !ports[port].priv);
}

static void
program_music_keys(uint16_t port, const uint8_t keys[8], bool sync)
{
    outb(port, 0x80);
    for (unsigned ch = 0; ch < 8; ++ch) {
        outb(port, 0x80 | keys[ch]);
        outb(port, 0xc0 | keys[ch]);
        outb(port, 0x80 | keys[ch]);
    }
    if (sync) {
        outb(port, 0xc0);
        outb(port, 0x80);
    }
    outb(port, 0);
}

static int32_t
stereo_peak(const int32_t *buffer, unsigned start, unsigned end, unsigned channel)
{
    int32_t peak = 0;
    for (unsigned i = start; i < end; ++i) {
        int32_t magnitude = abs(buffer[2 * i + channel]);
        if (magnitude > peak)
            peak = magnitude;
    }
    return peak;
}

static void
test_music_generator(uint8_t switches, unsigned irq_select)
{
    static const unsigned lines[] = { 3, 10, 12, 13 };
    const uint16_t base = (uint16_t) (((switches & 0xf0) << 6) | ((switches & 0x0f) << 4) | 8);
    const uint16_t ppi_c = base + 4;
    const uint16_t mask = base + 0x100;
    const uint16_t count = base + 0x104;
    const uint16_t control = base + 0x106;
    const uint8_t keys[8] = { 0, 0x01, 0x2a, 0, 0, 0x2a, 0, 0 };
    int32_t pcm[512 * 2] = { 0 };

    config_switches = switches;
    config_irq = (int) irq_select;
    config_music_rom = irq_select == 3 ? 0xcc000 : 0;
    void *dev = pc98_14_device.init(&pc98_14_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    CHECK(!config_music_rom || mapped_music_rom != NULL);
    CHECK(inb(0x008e) == switches && inb(0x808e) == switches);
    CHECK(inb(control | 0x4000) == irq_select << 6);
    CHECK(inb(ppi_c + 1) == 0xff && inb(mask + 1) == 0xff);
    CHECK(inb(mask) == 0xff);

    outb(base + 6, 0x80);
    outb(base + 6, 0x0f); /* 8255 bit set/reset can drive CE. */
    CHECK(inb(ppi_c) == 0x80);
    outb(base + 6, 0x0e);
    outb(base, 0xff);
    outb(base + 2, 0xff);
    outb(mask + 2, 0x24);
    CHECK(inb(mask) == 0xdb && inb(mask | 0xc000) == 0xdb);
    program_music_keys(ppi_c, keys, false);
    mix(pcm, 512, mix_priv);
    CHECK(stereo_peak(pcm, 0, 512, 0) == 0 && stereo_peak(pcm, 0, 512, 1) == 0);

    program_music_keys(ppi_c, keys, true);
    outb(base, 0x80); /* Right DAC at half gain. */
    mix(pcm, 512, mix_priv);
    CHECK(stereo_peak(pcm, 0, 512, 0) == 1500);
    CHECK(stereo_peak(pcm, 0, 512, 1) == 752);

    memset(pcm, 0, sizeof(pcm));
    sound_pos_global = 256;
    outb(base + 2, 0);
    mix(pcm, 512, mix_priv);
    sound_pos_global = 0;
    CHECK(stereo_peak(pcm, 0, 256, 0) == 1500 && stereo_peak(pcm, 256, 512, 0) == 0);
    CHECK(stereo_peak(pcm, 256, 512, 1) == 752);

    memset(pcm, 0, sizeof(pcm));
    outb(base, 0);
    outb(mask, 2); /* CH2 bypasses both envelope DACs. */
    mix(pcm, 512, mix_priv);
    CHECK(stereo_peak(pcm, 0, 512, 0) == 1500 && stereo_peak(pcm, 0, 512, 1) == 1500);

    /* Boot ROM initializes this timer to mode 3, divisor 0x0267. */
    outb(control, 0xb6);
    outb(count, 0x67);
    outb(count, 0x02);
    const unsigned irq = 1u << lines[irq_select];
    CHECK(irq_lines == irq);
    advance(600);
    CHECK(irq_lines == irq);
    outb(control, 0x80); /* Counter 2 latch holds both halves during reads. */
    const uint8_t lo = inb(count);
    advance(800);
    CHECK(irq_lines == 0);
    CHECK((lo | (inb(count) << 8)) >= 300);
    advance(1300);
    CHECK(irq_lines == irq);

    pc98_14_device.reset(dev);
    CHECK(irq_lines == 0 && active_count == 0);
    CHECK(inb(mask) == 0xff);
    pc98_14_device.close(dev);
    CHECK(!ports[base].priv && !ports[mask | 0xc000].priv && !ports[0x008e].priv && !mix);
    mapped_music_rom = NULL;
    config_music_rom = 0;
}

static void
test_pcm_internal_86_id(void)
{
    /* PC-9801BX4/PC-9821Xe10 built-in sound with a PC-9801-86 board fitted.
     * Measured on an Xe10: A460h reads 73h with the sound on and the -86
     * board's ID with it off.  The harness holds one handler per port, so
     * the -86 board's A460h handler is called directly. */
    config_base = 0; /* 188h: ID 4xh. */
    config_irq  = 3;
    void *b86   = pc98_86_device.init(&pc98_86_device);
    CHECK(b86 != NULL);
    if (!b86)
        return;
    const port_t id86 = ports[0xa460];
    CHECK(id86.priv == b86);
    ports[0xa460] = (port_t) { 0 };

    void *pcm = pc98_pcm_internal_device.init(&pc98_pcm_internal_device);
    CHECK(pcm != NULL);
    if (!pcm) {
        ports[0xa460] = id86;
        pc98_86_device.close(b86);
        return;
    }

    /* Power-on: decoder off, nothing routed, the -86 board owns its ID. */
    CHECK(codec_irq == 15 && codec_dma == 4);
    CHECK(!pc98_pcm_internal_claims_port(0xa460));
    CHECK(inb(0x0c24) == 0x1c);
    CHECK(inb(0xa460) == 0xff && inb(0x0f44) == 0xff && inb(0x0f48) == 0xff);
    CHECK(id86.read(0xa460, b86) == 0x40);

    /* Decoder on, as the ITF leaves it (0C24h = C1h): ID 73h, -86 off the bus. */
    outb(0x0c24, 0xc1);
    CHECK(inb(0x0c24) == 0xdd);
    CHECK(pc98_pcm_internal_claims_port(0xa460));
    CHECK(inb(0xa460) == 0x73 && inb(0x0f48) == 0xa2);
    CHECK(id86.read(0xa460, b86) == 0xff);
    CHECK((inb(0xa460) & id86.read(0xa460, b86)) == 0x73); /* What the guest sees. */
    CHECK(inb(0x0f44) == 0xc0 && inb(0x0f47) == 0xc3);     /* CS4231 at +4..+7. */

    /* INT5 and DMA channel 3, the factory setting. */
    outb(0x0f40, 0x23);
    CHECK(inb(0x0f40) == 0x23 && codec_irq == 12 && codec_dma == 3);

    /* Writes to A460h still reach the -86 board (OPNA extended mode); its
     * ID reads 41h below once the built-in sound lets go of the port. */
    id86.write(0xa460, 0x01, b86);

    /* Move the ID to B460h: A460h is the -86 board's again. */
    outb(0x0c24, 0xe1);
    outb(0x0c2b, 0x60);
    outb(0x0c2d, 0xb4);
    CHECK(inb(0x0c2b) == 0x60 && inb(0x0c2d) == 0xb4);
    CHECK(!pc98_pcm_internal_claims_port(0xa460) && pc98_pcm_internal_claims_port(0xb460));
    CHECK(!ports[0xa460].priv && inb(0xb460) == 0x73);
    CHECK(id86.read(0xa460, b86) == 0x41);
    outb(0x0c2b, 0x60);
    outb(0x0c2d, 0xa4);
    CHECK(pc98_pcm_internal_claims_port(0xa460) && !ports[0xb460].priv);

    /* Decoder off (0C24h = 41h, the setting off): the -86 board answers. */
    outb(0x0c24, 0x41);
    CHECK(!pc98_pcm_internal_claims_port(0xa460));
    CHECK(inb(0xa460) == 0xff && id86.read(0xa460, b86) == 0x41);

    pc98_pcm_internal_device.close(pcm);
    CHECK(!pc98_pcm_internal_claims_port(0xa460));
    CHECK(!ports[0xa460].priv && !ports[0x0f40].priv && !ports[0x0f48].priv);
    CHECK(!ports[0x0c24].priv && !ports[0x0c2b].priv && !ports[0x0c2d].priv);
    CHECK(id86.read(0xa460, b86) == 0x41);
    ports[0xa460] = id86;
    pc98_86_device.close(b86);
    CHECK(!ports[0xa460].priv && active_count == 0);
}

static void
test_86_opna_mask(void)
{
    /* A460h bit 1 cuts off the OPNA's ports and nothing else. */
    for (unsigned i = 0; i < 2; i++) {
        const uint16_t base = i ? 0x288 : 0x188;
        config_base         = (int) i;
        config_irq          = 0; /* INT5 */
        void *dev           = pc98_86_device.init(&pc98_86_device);
        CHECK(dev != NULL);
        if (!dev)
            continue;

        /* An SSG tone, and timer A due while the ports are cut off. */
        outb(0xa460, 1);
        reg(base, 0, 0x00, 0x40);
        reg(base, 0, 0x01, 0x00);
        reg(base, 0, 0x07, 0x3e);
        reg(base, 0, 0x08, 0x0f);
        reg(base, 0, 0x24, 0xff);
        reg(base, 0, 0x25, 0x03);
        reg(base, 0, 0x27, 0x05);
        reg(base, 0, 0x02, 0x35);
        for (unsigned bits = 2; bits < 4; bits++) {
            outb(0xa460, (uint8_t) (0x40 | bits));
            CHECK((inb(0xa460) & 3) == bits);
            for (unsigned offset = 0; offset < 8; offset += 2)
                CHECK(inb(base + offset) == 0xff);
            outb(base, 0x02);
            outb(base + 2, 0x59); /* Dropped. */
            CHECK(inb(0xa466) != 0xff && inb(0xa468) != 0xff && inb(0xa46a) != 0xff);
        }

        /* The chip runs on: the interrupt arrives and the tone still plays. */
        advance(1000);
        CHECK(irq_lines == (1u << 12));
        int32_t buffer[512 * 2] = { 0 };
        sound_pos_global        = 512;
        first_mix(buffer, 512, mix_priv);
        CHECK(stereo_peak(buffer, 0, 512, 0) > 100);
        sound_pos_global = 0;

        /* A flag reset does not get through either. */
        outb(base, 0x27);
        outb(base + 2, 0x10);
        CHECK(irq_lines == (1u << 12));

        outb(0xa460, 1);
        CHECK(inb(base) & 1);
        CHECK(read_reg(base, 0, 0x02) == 0x35);
        reg(base, 0, 0x27, 0x10);
        CHECK(irq_lines == 0 && !(inb(base) & 1));

        outb(0xa460, 2);
        pc98_86_device.reset(dev);
        CHECK((inb(0xa460) & 3) == 0 && inb(base) != 0xff);
        pc98_86_device.close(dev);
        CHECK(active_count == 0);
    }
    config_base = 0;
    config_irq  = 3;
}

static void
test_86_ssg_levels(void)
{
    /* Each volume against volume 15, as recorded from a real board. */
    static const double level[16] = {
        0.0, 0.00704, 0.01340, 0.01881, 0.02720, 0.03793, 0.05553, 0.07303,
        0.10508, 0.14077, 0.20230, 0.27040, 0.38637, 0.51701, 0.74645, 1.00000
    };
    const uint16_t base = 0x188;
    int32_t        full = 0;

    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    reg(base, 0, 0x00, 0x40);
    reg(base, 0, 0x01, 0x00);
    reg(base, 0, 0x07, 0x3f); /* No tone or noise: a steady level. */
    /* Reach full volume by the envelope as well: it holds at level 31. */
    reg(base, 0, 0x0b, 0x01);
    reg(base, 0, 0x0c, 0x00);
    reg(base, 0, 0x0d, 0x0d);
    for (int volume = 16; volume >= 0; volume--) {
        int32_t buffer[SOUNDBUFLEN * 2];

        reg(base, 0, 0x08, (uint8_t) volume);
        for (unsigned pass = 0; pass < 2; pass++) { /* The first settles the step. */
            memset(buffer, 0, sizeof(buffer));
            sound_pos_global = SOUNDBUFLEN;
            first_mix(buffer, SOUNDBUFLEN, mix_priv);
            sound_pos_global = 0;
        }
        const int32_t peak = stereo_peak(buffer, 0, SOUNDBUFLEN, 0);
        CHECK(peak == stereo_peak(buffer, 0, SOUNDBUFLEN, 1));
        if (volume == 16) {
            full = peak;
        } else {
            const double want = full * level[volume];
            CHECK(peak >= want - 1.5 && peak <= want + 1.5);
        }
    }
    CHECK(full >= 2006 && full <= 2012); /* 16382 * 2/3 * the SSG gain / 8 */
    pc98_86_device.close(dev);
    config_irq = 3;
}

/* Point the ADPCM unit at a start address, up to the top of memory. */
static void
opna_adpcm_setup(uint16_t base, uint8_t control, uint16_t start)
{
    reg(base, 1, 0x00, 0x01);
    reg(base, 1, 0x10, 0x80);
    reg(base, 1, 0x00, 0x20);
    reg(base, 1, 0x01, control);
    reg(base, 1, 0x02, start & 0xff);
    reg(base, 1, 0x03, start >> 8);
    reg(base, 1, 0x04, 0xff);
    reg(base, 1, 0x05, 0xff);
    reg(base, 1, 0x0c, 0xff);
    reg(base, 1, 0x0d, 0xff);
}

static void
test_86_adpcm_without_ram(void)
{
    /* Start in 32-byte units, and the byte 8-bit mode reads there. */
    static const struct {
        uint16_t start;
        uint8_t  want;
    } page[] = {
        { 0x0000, 0x01 }, { 0x0010, 0x01 }, { 0x0020, 0x03 }, { 0x0080, 0x09 },
        { 0x0550, 0x55 }, { 0x0aa0, 0xab }, { 0x0ff0, 0xff }, { 0x1000, 0x01 },
        { 0x1230, 0x23 }, { 0x1ff0, 0xff }
    };
    const uint16_t base = 0x188;

    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    outb(0xa460, 0x01);
    for (unsigned n = 0; n < sizeof(page) / sizeof(page[0]); n++) {
        opna_adpcm_setup(base, 0x02, page[n].start);
        (void) read_reg(base, 1, 0x08); /* Two dummy reads. */
        (void) read_reg(base, 1, 0x08);
        for (unsigned i = 0; i < 512; i++)
            CHECK(read_reg(base, 1, 0x08) == page[n].want);
        /* 1-bit DRAM and ROM modes read FFh. */
        for (unsigned control = 0; control < 4; control++) {
            if (control == 2)
                continue;
            opna_adpcm_setup(base, control, page[n].start);
            (void) read_reg(base, 1, 0x08);
            (void) read_reg(base, 1, 0x08);
            CHECK(read_reg(base, 1, 0x08) == 0xff);
        }
    }

    /* Data written does not come back, so software finds no RAM. */
    opna_adpcm_setup(base, 0x02, 0);
    reg(base, 1, 0x00, 0x60);
    for (unsigned i = 0; i < 32; i++)
        reg(base, 1, 0x08, 0x5a);
    opna_adpcm_setup(base, 0x02, 0);
    (void) read_reg(base, 1, 0x08);
    (void) read_reg(base, 1, 0x08);
    CHECK(read_reg(base, 1, 0x08) == 0x01);

    /* Playback sees the same bytes: 01h climbs, where FFh falls. */
    for (unsigned control = 0; control <= 2; control += 2) {
        int32_t buffer[SOUNDBUFLEN * 2] = { 0 };

        opna_adpcm_setup(base, 0xc0 | control, 0);
        reg(base, 1, 0x09, 0x00);
        reg(base, 1, 0x0a, 0x80);
        reg(base, 1, 0x0b, 0xff);
        reg(base, 1, 0x00, 0xa0);
        sound_pos_global = SOUNDBUFLEN;
        first_mix(buffer, SOUNDBUFLEN, mix_priv);
        sound_pos_global = 0;
        const int32_t last = buffer[SOUNDBUFLEN * 2 - 2];
        CHECK(control ? (last > 100) : (last < -100));
    }
    pc98_86_device.close(dev);
    config_irq = 3;
}

static void
test_86_opna_with_internal_pcm(void)
{
    /* The Xe10 firmware writes 73h to A460h with the built-in sound on, and
     * a real one then reads FFh from an -86 board's OPNA. The board's own bit
     * decides that, not who answers A460h. The harness holds one handler per
     * port, so the board's A460h handler is called directly. */
    config_base            = 0;
    void        *board     = pc98_86_device.init(&pc98_86_device);
    const port_t id        = ports[0xa460];
    const uint16_t base    = 0x188;
    ports[0xa460]          = (port_t) { 0 };
    void *pcm              = pc98_pcm_internal_device.init(&pc98_pcm_internal_device);
    CHECK(board != NULL && pcm != NULL);
    if (board && pcm) {
        outb(0x0c24, 0xc0);
        outb(0xa460, 0x73);
        id.write(0xa460, 0x73, board);
        CHECK(inb(0xa460) == 0x73);
        for (unsigned offset = 0; offset < 8; offset += 2)
            CHECK(inb(base + offset) == 0xff);

        /* Turning the built-in sound off does not bring the OPNA back. */
        outb(0x0c24, 0x40);
        CHECK(id.read(0xa460, board) == 0x43 && inb(base) == 0xff);

        /* Clearing the bit does, with the built-in sound still on. */
        outb(0x0c24, 0xc0);
        id.write(0xa460, 0x70, board);
        CHECK(pc98_pcm_internal_claims_port(0xa460));
        CHECK(read_reg(base, 0, 0xff) == 0x01);
        CHECK(inb(base + 4) == 0xff && inb(base + 6) == 0xff);
        id.write(0xa460, 0x71, board);
        CHECK(inb(base + 4) != 0xff);
    }
    if (pcm)
        pc98_pcm_internal_device.close(pcm);
    ports[0xa460] = id;
    if (board)
        pc98_86_device.close(board);
    CHECK(active_count == 0);
}

static void
test_wsn_internal_pcm_id(void)
{
    sound_card_current[0] = SOUND_INTERNAL;
    void *wsn = pc98_wsn_sound_device.init(&pc98_wsn_sound_device);
    CHECK(wsn != NULL);
    if (!wsn) {
        sound_card_current[0] = SOUND_NONE;
        return;
    }

    /* WAB.VXD probes the WSN-A sound ID even when the Xe10 owns the codec. */
    CHECK(!ports[0x0f40].priv && !ports[0x0f44].priv);
    outb(0xa460, 0x73);
    pc98_wsn_snd_set_ctrl(wsn, 0, 0x40, 0xf7);
    CHECK(inb(0xa460) == 0x73);
    pc98_wsn_snd_set_ctrl(wsn, 0, 0x70, 0xf7);
    CHECK(inb(0xa460) == 0x43);
    pc98_wsn_snd_set_ctrl(wsn, 0, 0x50, 0xf7);
    CHECK(inb(0xa460) == 0x63);
    pc98_wsn_snd_set_ctrl(wsn, 0, 0, 0xf7);
    CHECK(inb(0xa460) == 0xff);

    pc98_wsn_sound_device.close(wsn);
    CHECK(!ports[0xa460].priv && !ports[0x188].priv);

    /* A WSN-V without the FM option has no active sound device left. */
    wsn = pc98_wsn_pcm_sound_device.init(&pc98_wsn_pcm_sound_device);
    CHECK(wsn != NULL);
    if (wsn) {
        CHECK(!ports[0xa460].priv && !ports[0x0f40].priv);
        pc98_wsn_pcm_sound_device.close(wsn);
    }
    sound_card_current[0] = SOUND_NONE;
}

static void
render_audio(int32_t *buffer, unsigned frames)
{
    memset(buffer, 0, (size_t) frames * 2u * sizeof(*buffer));
    mix(buffer, (uint16_t) frames, mix_priv);
}

static bool
range_in(const int32_t *buffer, unsigned start, unsigned end, unsigned channel, int32_t lo, int32_t hi)
{
    for (unsigned i = start; i < end; i++) {
        const int32_t v = buffer[2 * i + channel];
        if (v < lo || v > hi)
            return false;
    }
    return true;
}

static void
test_opna_direct_dac(void)
{
    config_base         = 1;
    config_irq          = 3;
    const uint16_t base = 0x188;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    int32_t buffer[512 * 2];

    /* Start an audible FM tone on channel 4 (bank 1). */
    for (unsigned op = 0; op < 4; op++) {
        reg(base, 1, 0x30 + op * 4, 1);
        reg(base, 1, 0x40 + op * 4, 0);
        reg(base, 1, 0x50 + op * 4, 0x1f);
        reg(base, 1, 0x80 + op * 4, 0x0f);
    }
    reg(base, 1, 0xb0, 7);
    reg(base, 1, 0xb4, 0xc0);
    reg(base, 1, 0xa4, 0x22);
    reg(base, 1, 0xa0, 0x69);
    reg(base, 0, 0x28, 0xf4);
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 0, 512, 0) > 100);
    CHECK(stereo_peak(buffer, 0, 512, 1) > 100);

    /* Key off FM to isolate Direct DAC enable/scaling/panning checks. */
    reg(base, 0, 0x28, 0x04);
    reg(base, 0, 0x08, 0x00);
    render_audio(buffer, 512);

    /* Direct DAC must stay inactive unless both SAMPLE and DA/AD are set. */
    reg(base, 1, 0x0b, 0x00); /* LEVEL = 0 must not attenuate Direct DAC. */
    reg(base, 1, 0x0e, 0x40);
    reg(base, 1, 0x01, 0xc4); /* DA/AD=1, SAMPLE=0 */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 0, 0));
    CHECK(range_in(buffer, 64, 512, 1, 0, 0));

    reg(base, 1, 0x01, 0xc8); /* SAMPLE=1, DA/AD=0 (A/D mode) */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 0, 0));
    CHECK(range_in(buffer, 64, 512, 1, 0, 0));
    CHECK(read_reg(base, 1, 0x0f) == 0x00);

    /* Direct DAC active: signed 8-bit two's complement scaling & sign. */
    reg(base, 1, 0x01, 0xcc); /* SAMPLE=1, DA/AD=1, L+R */
    reg(base, 1, 0x0e, 0x40); /* +64 -> ~+16384 */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 16384 - 512, 16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, 16384 - 512, 16384 + 512));

    reg(base, 1, 0x0e, 0xc0); /* -64 -> ~-16384 */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, -16384 - 512, -16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, -16384 - 512, -16384 + 512));

    reg(base, 1, 0x0e, 0x00); /* 0 -> 0 */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 0, 0));
    CHECK(range_in(buffer, 64, 512, 1, 0, 0));

    /* Left-only and right-only panning. */
    reg(base, 1, 0x0e, 0x40);
    reg(base, 1, 0x01, 0x8c); /* Left only */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 16384 - 512, 16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, 0, 0));

    reg(base, 1, 0x01, 0x4c); /* Right only */
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 0, 0));
    CHECK(range_in(buffer, 64, 512, 1, 16384 - 512, 16384 + 512));

    /* SPOFF=1 ($100=0x08), RESET=1 ($100=0x01) and $10F writes must not
     * mute or alter Direct DAC output. */
    reg(base, 1, 0x01, 0xcc);
    reg(base, 1, 0x00, 0x08);
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 16384 - 512, 16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, 16384 - 512, 16384 + 512));

    reg(base, 1, 0x00, 0x01);
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 16384 - 512, 16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, 16384 - 512, 16384 + 512));

    reg(base, 1, 0x0f, 0xa5);
    render_audio(buffer, 512);
    CHECK(range_in(buffer, 64, 512, 0, 16384 - 512, 16384 + 512));
    CHECK(range_in(buffer, 64, 512, 1, 16384 - 512, 16384 + 512));

    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x01, 0xc0);

    /* YM3016 output mux replacement + SSG independence. */
    reg(base, 0, 0x28, 0xf4); /* Re-key FM ch 4. */
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 64, 512, 0) > 100);
    CHECK(stereo_peak(buffer, 64, 512, 1) > 100);

    reg(base, 1, 0x0e, 0x00);
    reg(base, 1, 0x01, 0xcc); /* Direct DAC replaces FM with 0. */
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 64, 512, 0) == 0);
    CHECK(stereo_peak(buffer, 64, 512, 1) == 0);

    reg(base, 1, 0x01, 0xc8); /* A/D mode also mutes FM. */
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 64, 512, 0) == 0);
    CHECK(stereo_peak(buffer, 64, 512, 1) == 0);
    CHECK(read_reg(base, 1, 0x0f) == 0x00);

    /* SSG tone remains audible while Direct DAC replaces FM. */
    reg(base, 1, 0x01, 0xcc);
    reg(base, 0, 0x00, 0xfe);
    reg(base, 0, 0x01, 0x00);
    reg(base, 0, 0x07, 0x3e);
    reg(base, 0, 0x08, 0x0f);
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 64, 512, 0) > 50);
    CHECK(stereo_peak(buffer, 64, 512, 1) > 50);

    /* Clear Direct DAC and mute SSG: FM immediately resumes. */
    reg(base, 0, 0x08, 0x00);
    reg(base, 1, 0x01, 0xc0);
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 64, 512, 0) > 100);
    CHECK(stereo_peak(buffer, 64, 512, 1) > 100);

    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[base].priv);
    CHECK(irq_lines == 0);
}

static void
test_opna_prescaler_eos(void)
{
    config_base         = 1;
    config_irq          = 3;
    const uint16_t base = 0x188;
    const uint16_t irq  = 1u << 12;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    /* P < 199 must never fire EOS even with EOS unmasked and IRQ enabled. */
    reg(base, 1, 0x10, 0x00);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x06, 100);
    reg(base, 1, 0x07, 0);
    reg(base, 1, 0x01, 0xcc);
    advance(500);
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);

    /* P = 498 -> 2 * (498 + 2) = 1000 MCLKs ~ 125.2 us at 7.9872 MHz.
     * Mask everything except EOS ($110 = 0x1B). */
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x06, 0xf2);
    reg(base, 1, 0x07, 0x01);
    reg(base, 1, 0x01, 0xcc);

    advance(100);
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);

    advance(40);
    CHECK(inb(base + 4) & 0x04);
    CHECK(!(inb(base + 4) & 0x08));
    CHECK(irq_lines == irq);

    /* Ack via $110 = 0x80 clears EOS/IRQ while preserving mask 0x1B. */
    reg(base, 1, 0x10, 0x80);
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);

    advance(135);
    CHECK(inb(base + 4) & 0x04);
    CHECK(irq_lines == irq);
    reg(base, 1, 0x10, 0x80);
    CHECK(irq_lines == 0);

    /* Confirm Timer A remained masked after $110 = 0x80. */
    reg(base, 0, 0x24, 0xff);
    reg(base, 0, 0x25, 0x03);
    reg(base, 0, 0x27, 0x05);
    advance(200);
    CHECK(!(inb(base + 4) & 0x01));
    reg(base, 0, 0x27, 0x10);

    /* Under $2F (/2 FM prescaler), $106-$107 period must remain ~125 us. */
    reg(base, 1, 0x01, 0xc0);
    reg(base, 0, 0x2f, 0x00);
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x06, 0xf2);
    reg(base, 1, 0x07, 0x01);
    reg(base, 1, 0x01, 0xcc);

    advance(100);
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);
    advance(40);
    CHECK(inb(base + 4) & 0x04);
    CHECK(irq_lines == irq);

    reg(base, 0, 0x2d, 0x00);
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x10, 0x80);
    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[base].priv);
    CHECK(irq_lines == 0);
}

static void
test_opna_cpu_bitbang(void)
{
    config_base         = 1;
    config_irq          = 3;
    const uint16_t base = 0x188;
    const uint16_t irq  = 1u << 12;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    int32_t buffer[512 * 2];

    reg(base, 1, 0x10, 0x13); /* Unmask BRDY & EOS only. */
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x88); /* SCH=1, enable BRDY IRQ. */
    reg(base, 1, 0x0b, 0xff);
    reg(base, 1, 0x01, 0xc0); /* Pan L+R, MEMDATA=0 via $100. */
    reg(base, 1, 0x09, 0x00); /* delta_n = 0x8000 (~36 us/nibble, ~72 us/byte). */
    reg(base, 1, 0x0a, 0x80);

    /* Writing $108 before START=1 must not start DSP or decode bogus nibbles. */
    reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x00, 0x80);
    CHECK((inb(base + 4) & 0x28) == 0x28); /* PCMBUSY + BRDY */
    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 0, 512, 0) == 0);
    CHECK(stereo_peak(buffer, 0, 512, 1) == 0);

    /* Clean restart to test Byte 0 / Byte 1 preload and BRDY IRQ timing. */
    reg(base, 1, 0x00, 0x01);
    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x13);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x88);
    reg(base, 1, 0x0b, 0xff);
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x09, 0x00);
    reg(base, 1, 0x0a, 0x80);
    reg(base, 1, 0x00, 0x80);
    CHECK((inb(base + 4) & 0x28) == 0x28);

    /* Byte 0 transfers immediately into l4, so BRDY remains 1 for Byte 1. */
    reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x10, 0x80);
    CHECK(inb(base + 4) & 0x08);

    /* Byte 1 fills l3: BRDY drops to 0 and IRQ deasserts. */
    reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x10, 0x80);
    CHECK(!(inb(base + 4) & 0x08));
    CHECK(irq_lines == 0);

    /* Advance past Nibble 0 into Nibble 1: BRDY latches and /IRQ asserts. */
    advance(100);
    CHECK(inb(base + 4) & 0x08);
    CHECK(irq_lines == irq);

    render_audio(buffer, 512);
    CHECK(stereo_peak(buffer, 0, 512, 0) > 100);
    CHECK(stereo_peak(buffer, 0, 512, 1) > 100);

    /* Stopping with $100 = 0x00 clears PCMBUSY and latches EOS. */
    reg(base, 1, 0x00, 0x00);
    CHECK(!(inb(base + 4) & 0x20));
    CHECK(inb(base + 4) & 0x04);

    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[base].priv);
    CHECK(irq_lines == 0);
}

static void
test_opna_status_and_ram_playback(void)
{
    /* Part A: stock RAM-less PC-9801-86 (Port 0 at 0x188 vs Port 2 at 0x18c). */
    config_base         = 0;
    config_irq          = 0;
    const uint16_t base = 0x188;
    const uint16_t irq  = 1u << 12;
    void          *dev  = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    outb(0xa460, 0x01); /* Enable extended OPNA ports. */

    /* $110 bit 0 holds TIMERA at 0 on both Port 0 and Port 2; stopping Timer A
     * then unmasking $110 = 0x1C must not resurrect a stale flag or IRQ. */
    reg(base, 1, 0x10, 0x1d);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x24, 0xff);
    reg(base, 0, 0x25, 0x03);
    reg(base, 0, 0x27, 0x05);
    advance(200);
    CHECK(!(inb(0x188) & 0x01));
    CHECK(!(inb(0x18c) & 0x01));
    CHECK(irq_lines == 0);
    reg(base, 0, 0x27, 0x00);
    reg(base, 1, 0x10, 0x1c);
    CHECK(!(inb(0x188) & 0x01));
    CHECK(!(inb(0x18c) & 0x01));
    CHECK(irq_lines == 0);

    /* $29 = 0x80 suppresses /IRQ while TIMERA and BRDY status bits still read 1. */
    reg(base, 1, 0x10, 0x14);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x80);
    reg(base, 0, 0x24, 0xff);
    reg(base, 0, 0x25, 0x03);
    reg(base, 0, 0x27, 0x05);
    advance(200);
    CHECK(inb(0x188) & 0x01);
    CHECK(inb(0x18c) & 0x01);
    CHECK(irq_lines == 0);
    reg(base, 0, 0x27, 0x10);
    reg(base, 1, 0x10, 0x80);

    reg(base, 1, 0x09, 0x00);
    reg(base, 1, 0x0a, 0x80);
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x00, 0x80);
    CHECK(inb(0x18c) & 0x08);
    CHECK(irq_lines == 0);
    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x80);

    /* Direct DAC prescaler EOS IRQ works on stock RAM-less PC-9801-86. */
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x06, 0xf2);
    reg(base, 1, 0x07, 0x01);
    reg(base, 1, 0x01, 0xcc);
    advance(140);
    CHECK(inb(0x18c) & 0x04);
    CHECK(irq_lines == irq);
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x10, 0x80);
    CHECK(irq_lines == 0);

    /* CPU-driven $108 BRDY status & IRQ work on stock RAM-less PC-9801-86. */
    reg(base, 1, 0x10, 0x13);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x88);
    reg(base, 1, 0x09, 0x00);
    reg(base, 1, 0x0a, 0x80);
    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x00, 0x80);
    CHECK((inb(0x18c) & 0x28) == 0x28);
    CHECK(irq_lines == irq);
    reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x10, 0x80);
    CHECK(inb(0x18c) & 0x08);
    reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x10, 0x80);
    CHECK(!(inb(0x18c) & 0x08));
    CHECK(irq_lines == 0);
    advance(100);
    CHECK(inb(0x18c) & 0x08);
    CHECK(irq_lines == irq);
    reg(base, 1, 0x00, 0x00);
    CHECK(!(inb(0x18c) & 0x20));
    CHECK(inb(0x18c) & 0x04);

    pc98_86_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[0x188].priv && !ports[0xa460].priv);
    CHECK(irq_lines == 0);

    /* Part B: Speak Board (256 KiB ADPCM-B RAM) PCMBUSY after EOS, RESET
     * preserving EOS, and REPEAT=1 firing EOS on consecutive loops. */
    config_base = 1;
    config_irq  = 3;
    dev         = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    /* Load one 32-byte block (start=0, end=0, limit=0x1fff). */
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 1, 0x01, 0x02);
    reg(base, 1, 0x02, 0x00);
    reg(base, 1, 0x03, 0x00);
    reg(base, 1, 0x04, 0x00);
    reg(base, 1, 0x05, 0x00);
    reg(base, 1, 0x0c, 0xff);
    reg(base, 1, 0x0d, 0x1f);
    reg(base, 1, 0x00, 0x60);
    for (unsigned n = 0; n < 32; n++)
        reg(base, 1, 0x08, 0x77);

    /* REPEAT=0 playback ($100 = 0xA0), delta_n = 0x8000 (~2.31 ms/block). */
    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x01, 0xc2);
    reg(base, 1, 0x02, 0x00);
    reg(base, 1, 0x03, 0x00);
    reg(base, 1, 0x04, 0x00);
    reg(base, 1, 0x05, 0x00);
    reg(base, 1, 0x0c, 0xff);
    reg(base, 1, 0x0d, 0x1f);
    reg(base, 1, 0x09, 0x00);
    reg(base, 1, 0x0a, 0x80);
    reg(base, 1, 0x0b, 0xff);
    reg(base, 1, 0x00, 0xa0);

    advance(3000);
    CHECK(inb(base + 4) & 0x04);
    CHECK(inb(base + 4) & 0x20); /* PCMBUSY remains 1 until $100 clears bit 7. */
    CHECK(irq_lines == irq);

    reg(base, 1, 0x00, 0x20); /* Clear bit 7 without RESET. */
    CHECK(!(inb(base + 4) & 0x20));
    CHECK(inb(base + 4) & 0x04);

    reg(base, 1, 0x00, 0x01); /* RESET must not clear EOS. */
    CHECK(inb(base + 4) & 0x04);

    reg(base, 1, 0x10, 0x80); /* $110 IRQ Reset clears EOS. */
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);

    /* REPEAT=1 playback ($100 = 0xB0): EOS fires at end of Loop 1 and Loop 2. */
    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x84);
    reg(base, 1, 0x00, 0xb0);

    advance(3000);
    CHECK(inb(base + 4) & 0x04);
    CHECK(inb(base + 4) & 0x20);
    CHECK(irq_lines == irq);

    reg(base, 1, 0x10, 0x80);
    CHECK(!(inb(base + 4) & 0x04));
    CHECK(irq_lines == 0);

    advance(3000);
    CHECK(inb(base + 4) & 0x04);
    CHECK(irq_lines == irq);

    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x80);
    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(!ports[base].priv);
    CHECK(irq_lines == 0);
}

/* Speak Board with one 32-byte block of 0x77 in ADPCM-B RAM at block 0. */
static void *
opna_load_block(uint16_t base)
{
    config_base = 1;
    config_irq  = 3;
    void *dev   = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return NULL;
    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 1, 0x01, 0x02);
    reg(base, 1, 0x02, 0x00);
    reg(base, 1, 0x03, 0x00);
    reg(base, 1, 0x04, 0x00);
    reg(base, 1, 0x05, 0x00);
    reg(base, 1, 0x0c, 0xff);
    reg(base, 1, 0x0d, 0x1f);
    reg(base, 1, 0x00, 0x60);
    for (unsigned n = 0; n < 32; n++)
        reg(base, 1, 0x08, 0x77);
    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x80);
    return dev;
}

/*
 * ADPCM-B RAM playback must be decoded sample by sample while the mixer
 * runs. A Timer 2 callback whose own update_to() reached the event used to
 * consume the freshly armed interval as well, jumping a whole loop at once,
 * so about half of the loop restarts never reached the output.
 */
static void
test_opna_adpcm_timer2_generate(void)
{
    const uint16_t base = 0x188;
    void          *dev  = opna_load_block(base);
    if (!dev)
        return;

    track_sound_start();
    reg(base, 1, 0x01, 0xc2);
    reg(base, 1, 0x09, 0x00); /* delta_n = 0x8000: 2.308 ms per 32-byte loop. */
    reg(base, 1, 0x0a, 0x80);
    reg(base, 1, 0x0b, 0xff);
    reg(base, 1, 0x00, 0xb0); /* REPEAT=1 RAM playback. */

    const uint64_t t0     = tsc;
    unsigned       events = 0;
    uint64_t       last = tsc, min_period = ~0ull, max_period = 0;
    while (tsc - t0 < 500000u) {
        advance(7);
        if (inb(base + 4) & 0x04) {
            if (events) {
                const uint64_t period = tsc - last;
                if (period < min_period)
                    min_period = period;
                if (period > max_period)
                    max_period = period;
            }
            last = tsc;
            events++;
            reg(base, 1, 0x10, 0x80);
        }
    }
    reg(base, 1, 0x00, 0x00);
    track_sound_stop();

    /* EOS latches as generate() decodes, which can lead or trail emulated
     * time by up to one 48 kHz host sample (20.8 us). */
    CHECK(events >= 214 && events <= 218);
    CHECK(min_period >= 2280 && max_period <= 2336);

    /* Each loop restarts the decoder from zero, so the left channel must
     * fall from near its peak to near zero once per loop. */
    int32_t peak = 0;
    for (unsigned i = 0; i < track_frames; i++)
        if (track_out[i * 2] > peak)
            peak = track_out[i * 2];
    CHECK(peak > 1000);
    unsigned restarts = 0;
    bool     high     = false;
    for (unsigned i = 0; i < track_frames; i++) {
        const int32_t v = track_out[i * 2];
        if (v > (peak * 3) / 4)
            high = true;
        else if (high && v < peak / 4) {
            high = false;
            restarts++;
        }
    }
    const unsigned expected = (unsigned) ((uint64_t) track_frames * 1000000u / 48000u / 2308u);
    CHECK(restarts + 3 >= expected && restarts <= expected + 3);

    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(irq_lines == 0);
}

/* ZERO counts only while the A/D input is outside -8..7; with no input
 * attached the A/D buffer reads 0 and ZERO must never set. */
static void
test_opna_zero_flag_quiet(void)
{
    config_base         = 1;
    config_irq          = 3;
    const uint16_t base = 0x188;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    reg(base, 1, 0x10, 0x0f); /* Unmask ZERO only. */
    reg(base, 1, 0x10, 0x80);
    reg(base, 0, 0x29, 0x90);
    reg(base, 1, 0x06, 0xf2);
    reg(base, 1, 0x07, 0x01);
    reg(base, 1, 0x01, 0xc8); /* SAMPLE=1, A/D direction. */
    advance(700000);          /* > 2 x 16384 FM frames. */
    CHECK(!(inb(base + 4) & 0x10));
    CHECK(irq_lines == 0);

    reg(base, 1, 0x00, 0xc0); /* CPU-driven record also runs the ZERO counter. */
    reg(base, 1, 0x01, 0xc0);
    advance(700000);
    CHECK(!(inb(base + 4) & 0x10));
    CHECK(irq_lines == 0);

    reg(base, 1, 0x00, 0x00);
    reg(base, 1, 0x10, 0x80);
    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
    CHECK(irq_lines == 0);
}

/* The SAR completes for $106-$107 >= 199 (YM2608-LLE); P = 198 never does. */
static void
test_opna_sar_threshold(void)
{
    config_base         = 1;
    config_irq          = 3;
    const uint16_t base = 0x188;
    void          *dev  = pc98_speakboard_device.init(&pc98_speakboard_device);
    CHECK(dev != NULL);
    if (!dev)
        return;

    reg(base, 1, 0x10, 0x1b);
    reg(base, 1, 0x10, 0x80);
    reg(base, 1, 0x06, 198);
    reg(base, 1, 0x07, 0);
    reg(base, 1, 0x01, 0xcc);
    advance(1000);
    CHECK(!(inb(base + 4) & 0x04));

    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x10, 0x80);
    reg(base, 1, 0x06, 199); /* 2 * (199 + 2) = 402 MCLKs ~ 50.3 us. */
    reg(base, 1, 0x01, 0xcc);
    advance(45);
    CHECK(!(inb(base + 4) & 0x04));
    advance(10);
    CHECK(inb(base + 4) & 0x04);

    reg(base, 1, 0x01, 0xc0);
    reg(base, 1, 0x10, 0x80);
    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
}

/* Clearing START sets EOS when $100 MEMDATA ends up 0 (YM2608-LLE), whatever
 * the previous mode or the RESET bit; keeping MEMDATA set does not. */
static void
test_opna_eos_on_stop(void)
{
    static const struct {
        uint8_t start, stop;
        bool    eos;
    } cases[] = {
        { 0x80, 0x00, true  }, /* CPU playback */
        { 0x80, 0x01, true  }, /* CPU playback, stopped with RESET */
        { 0xc0, 0x00, true  }, /* CPU record */
        { 0xa0, 0x00, true  }, /* RAM playback */
        { 0xa0, 0x01, true  }, /* RAM playback, stopped with RESET */
        { 0xe0, 0x00, true  }, /* RAM record */
        { 0xa0, 0x20, false }, /* RAM playback, MEMDATA kept */
        { 0xe0, 0x60, false }, /* RAM record, MEMDATA kept */
        { 0x20, 0x00, false }, /* Idle */
    };
    const uint16_t base = 0x188;
    void          *dev  = opna_load_block(base);
    if (!dev)
        return;

    reg(base, 1, 0x01, 0xc2);
    reg(base, 1, 0x04, 0xff); /* Far end address: no EOS from the data. */
    reg(base, 1, 0x05, 0x1f);
    reg(base, 1, 0x06, 0x00);
    reg(base, 1, 0x07, 0x01);
    reg(base, 1, 0x09, 0x00);
    reg(base, 1, 0x0a, 0x10);
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reg(base, 1, 0x00, cases[i].start);
        advance(500);
        reg(base, 1, 0x10, 0x80);
        CHECK(!(inb(base + 4) & 0x04));
        reg(base, 1, 0x00, cases[i].stop);
        advance(10);
        CHECK(!!(inb(base + 4) & 0x04) == cases[i].eos);
        reg(base, 1, 0x00, 0x00);
        reg(base, 1, 0x10, 0x80);
    }

    pc98_speakboard_device.close(dev);
    CHECK(active_count == 0);
}

/* Squared amplitude of one frequency in the left channel; twocos is
 * 2 * cos(2 * pi * f / 48000). The buffer must hold whole cycles of it. */
static double
tone_power(const int32_t *buffer, double twocos)
{
    double s1 = 0.0;
    double s2 = 0.0;

    for (unsigned i = 0; i < SOUNDBUFLEN; i++) {
        const double s0 = buffer[i * 2] + twocos * s1 - s2;
        s2              = s1;
        s1              = s0;
    }
    return (s1 * s1 + s2 * s2 - twocos * s1 * s2) * 4.0 / ((double) SOUNDBUFLEN * SOUNDBUFLEN);
}

static void
test_86_ssg_aliasing(void)
{
    /* A 15.6 kHz square wave has its third harmonic at 46.8 kHz, which must
     * not come out as a 1.2 kHz tone. */
    const uint16_t base = 0x188;
    int32_t        buffer[SOUNDBUFLEN * 2];

    config_base = 0;
    config_irq  = 0;
    void *dev   = pc98_86_device.init(&pc98_86_device);
    CHECK(dev != NULL);
    if (!dev)
        return;
    reg(base, 0, 0x00, 0x08);
    reg(base, 0, 0x01, 0x00);
    reg(base, 0, 0x07, 0x3e);
    reg(base, 0, 0x08, 0x0f);
    for (unsigned pass = 0; pass < 2; pass++) { /* The first settles the step. */
        memset(buffer, 0, sizeof(buffer));
        sound_pos_global = SOUNDBUFLEN;
        first_mix(buffer, SOUNDBUFLEN, mix_priv);
        sound_pos_global = 0;
    }
    const double tone  = tone_power(buffer, -0.90798099947909); /* 15600 Hz */
    const double alias = tone_power(buffer, 1.97537668119028);  /* 1200 Hz */
    CHECK(tone > 250000.0);
    CHECK(alias < tone / 1000000.0); /* 60 dB down; picking samples gives about 10. */
    pc98_86_device.close(dev);
    config_irq = 3;
}

int
main(void)
{
    for (unsigned irq = 0; irq < 4; ++irq)
        test_music_generator(irq & 1 ? 0x9a : 8, irq);
    for (unsigned base = 0; base < 2; base++)
        for (unsigned irq = 0; irq < 4; irq++)
            test_speak(base, irq);
    test_spark();
    test_26k();
    test_86_pcm_clock();
    test_86_pcm_irq();
    test_86_pcm_reset_hold();
    test_86_internal();
    test_86_cd_line_in(&pc98_86_device);
    test_86_cd_line_in(&pc98_86_internal_device);
    test_pcm_internal_86_id();
    test_86_opna_mask();
    test_86_ssg_levels();
    test_86_adpcm_without_ram();
    test_86_opna_with_internal_pcm();
    test_wsn_internal_pcm_id();
    test_86_joystick(0, 0x188);
    test_86_joystick(1, 0x288);
    test_86_joystick(1, 0x188); /* Fixed joystick alias at the default base. */
    test_opna_direct_dac();
    test_opna_prescaler_eos();
    test_opna_cpu_bitbang();
    test_opna_status_and_ram_playback();
    test_opna_adpcm_timer2_generate();
    test_opna_zero_flag_quiet();
    test_opna_sar_threshold();
    test_opna_eos_on_stop();
    test_86_ssg_aliasing();
    printf("PC-98 sound: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
