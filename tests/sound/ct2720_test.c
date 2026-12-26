/* Production CT2720 IRQ/DMA adapter, with passive PIC and DMA endpoints.
   Controller transfers themselves are covered by pc98_dma_test.c. */
#include "../../src/sound/snd_sb.c"

static unsigned checks, failures;
static uint16_t irq_lines;
static uint8_t drq;
static int input[4], input_pos, channel_seen, word_seen;
static uint8_t output[4];
static int output_pos;

/* This adapter-only suite uses the retained HLE path, never an MCU backend. */
void
sb_dsp_lle_sync(sb_dsp_t *dsp)
{
    (void) dsp;
    abort();
}

void
sb_dsp_lle_dma_refresh(sb_dsp_t *dsp)
{
    (void) dsp;
    abort();
}

/* The ESS-only resource readback path is not used by this card. */
void
mpu401_setirq(mpu_t *mpu, int irq)
{
    (void) mpu;
    (void) irq;
    abort();
}

#define CHECK(expr) do { \
    checks++; \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
        failures++; \
    } \
} while (0)

void
picint_common(uint16_t mask, int level, int set, uint8_t *p)
{
    (void) level;
    (void) p;
    if (set)
        irq_lines |= mask;
    else
        irq_lines &= ~mask;
}

void
dma_set_drq(int channel, int set)
{
    if (channel < 0 || channel > 7)
        return;
    if (set)
        drq |= 1 << channel;
    else
        drq &= ~(1 << channel);
}

int
dma_channel_read(int channel)
{
    channel_seen = channel;
    return input[input_pos++];
}

int
dma_channel_write(int channel, uint16_t val)
{
    channel_seen = channel;
    output[output_pos++] = val;
    return input[input_pos++];
}

int
dma_channel_read_pc98_word(int channel)
{
    channel_seen = channel;
    word_seen++;
    return input[input_pos++];
}

int
dma_channel_write_pc98_word(int channel, uint16_t val)
{
    channel_seen = channel;
    word_seen++;
    output[output_pos++] = val;
    output[output_pos++] = val >> 8;
    return input[input_pos++];
}

static void
shared_irqs(void)
{
    for (unsigned int i = 0; i < 4; i++) {
        sb_ct2720_t dev = { 0 };
        dev.irq_select = 1 << i;
        dev.opn_irq = sb_ct2720_irq[i];
        sb_ct2720_sb_irq(&dev, 1);
        CHECK(irq_lines == (1 << dev.opn_irq));
        sb_ct2720_opn_irq(&dev, 1);
        sb_ct2720_sb_irq(&dev, 0);
        CHECK(irq_lines == (1 << dev.opn_irq));
        sb_ct2720_opn_irq(&dev, 0);
        CHECK(!irq_lines);
        dev.irq_select = 0x0f;
        sb_ct2720_sb_irq(&dev, 1);
        CHECK(irq_lines == ((1 << 3) | (1 << 5) | (1 << 10) | (1 << 12)));
        dev.irq_select = 0;
        sb_ct2720_update_irq(&dev);
        CHECK(!irq_lines);
    }
}

static void
dma_routes(void)
{
    sb_ct2720_t dev = { 0 };
    sb_dsp_t *dsp = &dev.sb.dsp;
    for (int low = 0; low < 3; low++) {
        for (int high = 0; high < 3; high++) {
            const int lch[] = { 0xff, 0, 3 };
            const int hch[] = { lch[low], 0, 3 };
            sb_ct2720_set_dma(&dev, low | (high << 5));
            CHECK(dsp->sb_8_dmanum == lch[low]);
            CHECK(dsp->sb_16_8_dmanum == hch[high]);
            CHECK(dsp->sb_16_dmanum == 0xff && !dsp->sb_16_dma_supported);
            CHECK(dsp->sb_16_dma_translate);
        }
    }
    sb_ct2720_set_dma(&dev, 2);
    input_pos = word_seen = 0;
    input[0] = 0x34;
    input[1] = 0x12 | DMA_OVER;
    CHECK(sb_ct2720_dma_readw(&dev) == (0x1234 | DMA_OVER));
    CHECK(channel_seen == 3 && input_pos == 2 && word_seen == 0);
    input_pos = 0;
    input[0] = DMA_NODATA;
    CHECK(sb_ct2720_dma_readw(&dev) == DMA_NODATA && input_pos == 1);
    input_pos = output_pos = 0;
    input[0] = 0;
    input[1] = DMA_OVER;
    CHECK(sb_ct2720_dma_writew(&dev, 0x5678) == 0); /* DSP callbacks report failure, not TC. */
    CHECK(output_pos == 2 && output[0] == 0x78 && output[1] == 0x56);
    sb_ct2720_set_dma(&dev, 0x21);
    input_pos = 0;
    input[0] = 0xabcd | DMA_OVER;
    CHECK(sb_ct2720_dma_readw(&dev) == (0xabcd | DMA_OVER));
    CHECK(channel_seen == 0 && word_seen == 1 && input_pos == 1);
    dsp->sb_16_enable = 1;
    sb_ct2720_set_dma(&dev, 0x42);
    CHECK(drq == (1 << 3));
    sb_ct2720_set_dma(&dev, 0);
    CHECK(!drq);
    input_pos = 0;
    CHECK(sb_ct2720_dma_readb(&dev) == DMA_NODATA);
    CHECK(sb_ct2720_dma_readw(&dev) == DMA_NODATA);
    CHECK(input_pos == 0);
}

int
main(void)
{
    shared_irqs();
    dma_routes();
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
