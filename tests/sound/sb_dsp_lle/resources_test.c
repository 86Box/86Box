/* SPDX-License-Identifier: GPL-2.0-or-later
 * Original MCU firmware and production DSP/DMA adapters, with passive bus
 * endpoints. Resource changes must move live signals without advancing time.
 */
#include "../../../src/sound/snd_sb_dsp.c"
#include "../../../src/sound/snd_sb_dsp_hle.c"

static unsigned checks, failures;
static uint16_t irq_lines;
static uint8_t drq_lines, allowed_dma;
static unsigned dma_reads[8], dma_writes[8], invalid_dma;
uint64_t tsc, TIMER_USEC = UINT64_C(1) << 32;
int timer_cb_active, sound_pos_global;
uint128_t timer_cb_ts;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

void
picint_common(uint16_t mask, int level, int set, uint8_t *state)
{
    (void) level;
    (void) state;
    if (set)
        irq_lines |= mask;
    else
        irq_lines &= ~mask;
}

void
dma_set_drq(int channel, int set)
{
    if (channel < 0 || channel >= 8 || channel == ISAPNP_DMA_DISABLED) {
        invalid_dma++;
        return;
    }
    if (set)
        drq_lines |= 1 << channel;
    else
        drq_lines &= ~(1 << channel);
}

static int
dma_ready(int channel)
{
    if (channel < 0 || channel >= 8 || channel == ISAPNP_DMA_DISABLED) {
        invalid_dma++;
        return 0;
    }
    return !!(drq_lines & allowed_dma & (1 << channel));
}

int
dma_channel_read(int channel)
{
    if (!dma_ready(channel))
        return DMA_NODATA;
    dma_reads[channel]++;
    return channel < 4 ? 0x90 : 0x1000;
}

int
dma_channel_write(int channel, uint16_t value)
{
    (void) value;
    if (!dma_ready(channel))
        return DMA_NODATA;
    dma_writes[channel]++;
    return 0;
}

/* This harness never enables an ESS-only path or schedules a host timer. */
void mpu401_setirq(UNUSED(mpu_t *mpu), UNUSED(int irq)) { abort(); }
void timer_stop(pc_timer_t *timer) { timer->flags = 0; }
void timer_enable(UNUSED(pc_timer_t *timer)) { abort(); }
void timer_disable(UNUSED(pc_timer_t *timer)) { abort(); }
void midi_tx_reset(UNUSED(midi_tx_t *tx)) { abort(); }
void midi_tx_write(UNUSED(midi_tx_t *tx), UNUSED(uint8_t value)) { abort(); }
uint8_t MPU401_ReadData(UNUSED(mpu_t *mpu)) { abort(); }
void fifo_reset(UNUSED(void *priv)) { abort(); }
void azt2316a_enable_wss(UNUSED(uint8_t enable), UNUSED(void *priv)) { abort(); }
void azt2320_enable_wss(UNUSED(uint8_t enable), UNUSED(void *priv)) { abort(); }
void aztpr16_wss_mode(UNUSED(uint8_t mode), UNUSED(void *priv)) { abort(); }
void fatal(UNUSED(const char *fmt), ...) { abort(); }

static void
advance_us(sb_dsp_t *dsp, unsigned us)
{
    tsc += us;
    (void) sb_read(dsp->sb_addr + 12, dsp);
}

static void
send_byte(sb_dsp_t *dsp, uint8_t value)
{
    unsigned left = 20000;
    while ((sb_read(dsp->sb_addr + 12, dsp) & 0x80) && --left)
        advance_us(dsp, 1);
    if (!left)
        abort();
    sb_write(dsp->sb_addr + 12, value, dsp);
    advance_us(dsp, 400);
}

static uint8_t
read_reply(sb_dsp_t *dsp)
{
    unsigned left = 20000;
    while (!(sb_read(dsp->sb_addr + 14, dsp) & 0x80) && --left)
        advance_us(dsp, 1);
    if (!left)
        abort();
    return sb_read(dsp->sb_addr + 10, dsp);
}

static void
test_reset(sb_dsp_t *dsp)
{
    allowed_dma = 0;
    sb_doreset(dsp);
    CHECK(read_reply(dsp) == 0xaa);
    CHECK(!irq_lines && !drq_lines);
    sb_dsp_setirq(dsp, 5);
    sb_dsp_setdma8(dsp, 1);
    memset(dma_reads, 0, sizeof(dma_reads));
    memset(dma_writes, 0, sizeof(dma_writes));
}

static void
pending_irq(sb_dsp_t *dsp, int modern)
{
    test_reset(dsp);
    send_byte(dsp, 0xf2);
    advance_us(dsp, 1000);
    CHECK(irq_lines == (1 << 5));
    sb_dsp_setirq(dsp, 7);
    CHECK(irq_lines == (1 << 7));
    sb_dsp_setirq(dsp, ISAPNP_IRQ_DISABLED);
    CHECK(!irq_lines && dsp->sb_irq8);
    advance_us(dsp, 1000);
    CHECK(!irq_lines);
    sb_dsp_setirq(dsp, 10);
    CHECK(irq_lines == (1 << 10));
    if (modern) {
        send_byte(dsp, 0xf3);
        advance_us(dsp, 1000);
        CHECK(dsp->sb_irq8 && dsp->sb_irq16);
        sb_dsp_setirq(dsp, 5);
        CHECK(irq_lines == (1 << 5));
        (void) sb_read(dsp->sb_addr + 14, dsp);
        CHECK(irq_lines == (1 << 5) && !dsp->sb_irq8 && dsp->sb_irq16);
        (void) sb_read(dsp->sb_addr + 15, dsp);
    } else
        (void) sb_read(dsp->sb_addr + 14, dsp);
    CHECK(!irq_lines);
}

static void
start_byte_dma(sb_dsp_t *dsp)
{
    send_byte(dsp, 0x40);
    send_byte(dsp, 0xd3);
    send_byte(dsp, 0x14);
    send_byte(dsp, 63);
    send_byte(dsp, 0);
    CHECK(drq_lines == (1 << 1));
}

static void
byte_dma_routes(sb_dsp_t *dsp)
{
    test_reset(dsp);
    start_byte_dma(dsp);
    sb_dsp_setdma8(dsp, 3);
    CHECK(drq_lines == (1 << 3));
    allowed_dma = 1 << 3;
    advance_us(dsp, 500);
    CHECK(dma_reads[3] > 0 && !dma_reads[1]);
    allowed_dma = 0;
    advance_us(dsp, 500);
    const unsigned before = dma_reads[3];
    sb_dsp_setdma8(dsp, ISAPNP_DMA_DISABLED);
    CHECK(!drq_lines);
    allowed_dma = 0xff;
    advance_us(dsp, 1000);
    CHECK(dma_reads[3] == before);
    sb_dsp_setdma8(dsp, 1);
    CHECK(drq_lines == (1 << 1));
    allowed_dma = 1 << 1;
    advance_us(dsp, 5000);
    CHECK(dma_reads[1] + dma_reads[3] == 64);
    CHECK(dsp->sb_irq8 && irq_lines == (1 << 5));
    CHECK(!drq_lines);

    /* Work accrued before the write must still use the old DMA channel. */
    test_reset(dsp);
    start_byte_dma(dsp);
    allowed_dma = (1 << 1) | (1 << 3);
    tsc += 500;
    sb_dsp_setdma8(dsp, 3);
    CHECK(dma_reads[1] > 0 && !dma_reads[3]);
    advance_us(dsp, 500);
    CHECK(dma_reads[3] > 0);
}

static void
word_dma_routes(sb_dsp_t *dsp)
{
    test_reset(dsp);
    sb_dsp_setdma16(dsp, 5);
    sb_dsp_setdma16_8(dsp, 0);
    sb_dsp_setdma16_supported(dsp, 1);
    sb_dsp_setdma16_enabled(dsp, 1);
    sb_dsp_setdma16_translate(dsp, 0);
    send_byte(dsp, 0x41);
    send_byte(dsp, 0x56);
    send_byte(dsp, 0x22);
    send_byte(dsp, 0xb0);
    send_byte(dsp, 0x10);
    send_byte(dsp, 63);
    send_byte(dsp, 0);
    CHECK(drq_lines == (1 << 5));
    sb_dsp_setdma16(dsp, 6);
    CHECK(drq_lines == (1 << 6));
    sb_dsp_setdma16_translate(dsp, 1);
    CHECK(drq_lines == (1 << 0));
    sb_dsp_setdma16_8(dsp, 3);
    CHECK(drq_lines == (1 << 3));
    allowed_dma = 1 << 3;
    advance_us(dsp, 500);
    CHECK(dma_reads[3] > 0 && !(dma_reads[3] & 1));
    allowed_dma = 0;
    advance_us(dsp, 500);
    sb_dsp_setdma16_supported(dsp, 0);
    sb_dsp_setdma16_translate(dsp, 0);
    CHECK(drq_lines == (1 << 3));
    sb_dsp_setdma16_enabled(dsp, 0);
    CHECK(drq_lines == (1 << 1));
    sb_dsp_setdma8(dsp, ISAPNP_DMA_DISABLED);
    CHECK(!drq_lines);
    sb_dsp_setdma8(dsp, 1);
    CHECK(drq_lines == (1 << 1));
    sb_dsp_setdma16_enabled(dsp, 1);
    CHECK(drq_lines == (1 << 3));
    sb_dsp_setdma16_supported(dsp, 1);
    CHECK(drq_lines == (1 << 6));
    sb_dsp_setdma16(dsp, 4); /* Existing shared-low-DMA selection. */
    CHECK(drq_lines == (1 << 1));
    sb_dsp_setdma16(dsp, 0xff);
    CHECK(!drq_lines);
    sb_dsp_setdma16(dsp, 5);
    CHECK(drq_lines == (1 << 5));
    allowed_dma = 1 << 5;
    advance_us(dsp, 5000);
    CHECK(dma_reads[5] + dma_reads[3] / 2 == 64);
    CHECK(dsp->sb_irq16 && irq_lines == (1 << 5));
    CHECK(!drq_lines);
}

static void
shared_duplex_routes(sb_dsp_t *dsp)
{
    for (int play_word = 0; play_word < 2; play_word++) {
        test_reset(dsp);
        sb_dsp_setdma16_8(dsp, 1);
        sb_dsp_setdma16_supported(dsp, 0);
        sb_dsp_setdma16_enabled(dsp, 1);
        sb_dsp_setdma16_translate(dsp, 1);
        send_byte(dsp, 0x41);
        send_byte(dsp, 0x56);
        send_byte(dsp, 0x22);
        send_byte(dsp, play_word ? 0xc8 : 0xb8);
        send_byte(dsp, play_word ? 0 : 0x10);
        send_byte(dsp, 31);
        send_byte(dsp, 0);
        send_byte(dsp, play_word ? 0xb0 : 0xc0);
        send_byte(dsp, 0x10);
        send_byte(dsp, 31);
        send_byte(dsp, 0);
        advance_us(dsp, 500);
        CHECK(drq_lines == (1 << 1));
        sb_dsp_setdma8(dsp, 3);
        CHECK(drq_lines == ((1 << 1) | (1 << 3)));
        sb_dsp_setdma16_8(dsp, 3);
        CHECK(drq_lines == (1 << 3));
        allowed_dma = 1 << 3;
        advance_us(dsp, 5000);
        CHECK(dma_reads[3] == (play_word ? 64 : 32));
        CHECK(dma_writes[3] == (play_word ? 32 : 64));
        CHECK(dsp->sb_irq8 && dsp->sb_irq16 && irq_lines == (1 << 5));
        CHECK(!drq_lines);
    }
}

int
main(int argc, char **argv)
{
    if (argc != 4)
        return EXIT_FAILURE;
    const int major = atoi(argv[2]), minor = atoi(argv[3]);
    const size_t rom_size = major < 4 ? 4096 : 8192;
    uint8_t rom[8192];
    FILE *file = fopen(argv[1], "rb");
    if (!file || fread(rom, 1, rom_size, file) != rom_size || fgetc(file) != EOF)
        return EXIT_FAILURE;
    fclose(file);
    sb_dsp_t *dsp = calloc(1, sizeof(*dsp));
    sb_dsp_lle_t *lle = calloc(1, sizeof(*lle));
    if (!dsp || !lle)
        abort();
    for (int type = SB_DSP_103; type <= SBAWE64_DSP_416; type++)
        if (sb_dsp_versions[type] == ((major << 8) | minor))
            dsp->sb_type = type;
    CHECK(dsp->sb_type != 0);
    dsp->lle = lle;
    dsp->sb_addr = 0x220;
    dsp->irq_update = sb_irq_update_pic;
    dsp->irq_priv = dsp;
    dsp->dma_readb = sb_8_read_dma;
    dsp->dma_readw = sb_16_read_dma;
    dsp->dma_writeb = sb_8_write_dma;
    dsp->dma_writew = sb_16_write_dma;
    dsp->dma_priv = dsp;
    lle->dsp = dsp;
    const sb_dsp_callbacks_t cb = {
        .dma_read = lle_dma_read, .dma_write = lle_dma_write,
        .irq = lle_irq, .drq = lle_drq, .priv = dsp
    };
    if (major < 4)
        lle->classic = ct1351_create(rom, major == 3, &cb);
    else
        lle->chip = ct1741_create(rom, &cb);
    if (!lle->classic && !lle->chip)
        abort();
    pending_irq(dsp, major == 4);
    byte_dma_routes(dsp);
    if (major == 4) {
        word_dma_routes(dsp);
        shared_duplex_routes(dsp);
    }
    test_reset(dsp);
    CHECK(!invalid_dma);
    send_byte(dsp, 0xf2);
    advance_us(dsp, 1000);
    CHECK(irq_lines == (1 << 5));
    sb_dsp_close(dsp);
    CHECK(!irq_lines && !drq_lines);
    free(dsp);
    printf("DSP %d.%02d: %u checks, %u failures\n", major, minor, checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
