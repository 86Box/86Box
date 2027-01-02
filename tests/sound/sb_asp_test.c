/* The Sound Blaster 16 ASP: program uploads, the host interface, playback and
   recording through a running program. */
#include <stdarg.h>
#include "../../src/sound/snd_sb_dsp.c"

#define FRAMES 200
#define BASE   0x220

uint64_t TIMER_USEC = 100ULL << 32;
uint64_t tsc        = 1000;
int      sound_pos_global;

static unsigned    checks;
static unsigned    failures;
static pc_timer_t *timers[16];
static int         timer_count;
static uint16_t    dma_data[FRAMES * 2];
static int         dma_pos;
static sb_dsp_t    dsp;

#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* Swaps the channels of what the PC plays. Both programs answer a host
   parameter with its value plus one. */
static const uint32_t play_swap[] = {
    0x88000200,
    0x88000200,
    0x88000440,
    0x88000480,
    0x88000780,
    0xa8080000,
    0xa8080000,
    0xa8080000,
    0x742bffff,
    0x62900000,
    0x6821d1ff,
    0x688ee0ff,
    0xf8600000,
    0x742b0000,
    0x62900000,
    0x68830000,
    0x88000400,
    0xa8080000,
    0x742bffff,
    0x62900000,
    0x8e8006c0,
    0xfc600800,
    0x0c2b0000,
    0x62808058,
    0xfc600801,
    0x0c2b0000,
    0x62808048,
    0x742b0000,
    0x62900000,
    0xa8080000,
    0xfc600808,
    0x0c2b0000,
    0x00002001,
    0x74050001,
    0x62808088,
    0xa8080000,
};

/* The same for what the PC records. */
static const uint32_t record_swap[] = {
    0x88000200,
    0x88000200,
    0x88000440,
    0x88000600,
    0x88000640,
    0xa8080000,
    0xa8080000,
    0xa8080000,
    0x742bffff,
    0x62900000,
    0x6821d1ff,
    0x688ef0ff,
    0xf8600000,
    0x742b0000,
    0x62900000,
    0x68830000,
    0x88000400,
    0xfc600806,
    0x0c2b0000,
    0x62808038,
    0xfc600807,
    0x0c2b0000,
    0x62808028,
    0xa8080000,
    0xa8080000,
    0xfc600808,
    0x0c2b0000,
    0x00002001,
    0x74050001,
    0x62808088,
    0xa8080000,
};

void
fatal(const char *fmt, ...)
{
    (void) fmt;
    abort();
}

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    memset(timer, 0, sizeof(*timer));
    timer->callback       = callback;
    timer->priv           = priv;
    timers[timer_count++] = timer;
    if (start_timer)
        timer_enable(timer);
}

void
timer_enable(pc_timer_t *timer)
{
    timer->flags |= TIMER_ENABLED;
}

void
timer_disable(pc_timer_t *timer)
{
    timer->flags &= ~TIMER_ENABLED;
}

static void
run_until(const uint64_t end)
{
    while (1) {
        pc_timer_t *next = NULL;

        for (int i = 0; i < timer_count; i++) {
            if (timer_is_enabled(timers[i]) && (!next || TIMER_LESS_THAN(timers[i], next)))
                next = timers[i];
        }
        if (!next || (next->ts_integer > end))
            break;
        if (next->ts_integer > tsc)
            tsc = next->ts_integer;
        timer_disable(next);
        if (next->callback)
            next->callback(next->priv);
    }
    tsc = end;
}

int
dma_channel_read(int channel)
{
    (void) channel;
    return (dma_pos < (FRAMES * 2)) ? dma_data[dma_pos++] : DMA_NODATA;
}

int
dma_channel_write(int channel, uint16_t val)
{
    (void) channel;
    if (dma_pos >= (FRAMES * 2))
        return DMA_NODATA;
    dma_data[dma_pos++] = val;
    return 0;
}

void
dma_set_drq(int channel, int set)
{
    (void) channel;
    (void) set;
}

void
picint_common(uint16_t mask, int level, int set, uint8_t *p)
{
    (void) mask;
    (void) level;
    (void) set;
    (void) p;
}

/* Host services for parts of the card that are not used here. */
void
azt2316a_enable_wss(uint8_t enable, void *priv)
{
    (void) enable;
    (void) priv;
}
void
azt2320_enable_wss(uint8_t enable, void *priv)
{
    (void) enable;
    (void) priv;
}
void
aztpr16_wss_mode(uint8_t mode, void *priv)
{
    (void) mode;
    (void) priv;
}
int
fifo_get_empty(void *priv)
{
    (void) priv;
    return 1;
}
int
fifo_get_full(void *priv)
{
    (void) priv;
    return 0;
}
void *
fifo_init(int len)
{
    (void) len;
    return NULL;
}
uint8_t
fifo_read(void *priv)
{
    (void) priv;
    return 0;
}
void
fifo_reset(void *priv)
{
    (void) priv;
}
void
fifo_set_trigger_len(void *priv, int len)
{
    (void) priv;
    (void) len;
}
void
fifo_write(uint8_t val, void *priv)
{
    (void) val;
    (void) priv;
}
void
midi_tx_reset(midi_tx_t *tx)
{
    (void) tx;
}
void
midi_tx_write(midi_tx_t *tx, uint8_t val)
{
    (void) tx;
    (void) val;
}
uint8_t
MPU401_ReadData(mpu_t *mpu)
{
    (void) mpu;
    return 0;
}
void
mpu401_setirq(mpu_t *mpu, int irq)
{
    (void) mpu;
    (void) irq;
}

void
midi_tx_init(midi_tx_t *tx, uint8_t *fifo, unsigned int size, void (*complete)(void *), void *priv)
{
    (void) tx;
    (void) fifo;
    (void) size;
    (void) complete;
    (void) priv;
}

void
sound_source_set_rate_by_clock(const int *clock, double rate)
{
    (void) clock;
    (void) rate;
}

void
timer_on_auto(pc_timer_t *timer, double period)
{
    if (period > 0.0)
        timer_set_delay_u64(timer, (uint64_t) (period * (double) TIMER_USEC));
    else
        timer_disable(timer);
}

static void
command(const int count, ...)
{
    va_list args;

    va_start(args, count);
    for (int i = 0; i < count; i++) {
        sb_write(BASE + 0xc, va_arg(args, int), &dsp);
        run_until(tsc + 1200);
    }
    va_end(args);
}

static int
reply(void)
{
    return (dsp.sb_read_rp == dsp.sb_read_wp) ? -1 : sb_read(BASE + 0xa, &dsp);
}

/* Returns the reply to the checksum. */
static int
upload(const uint32_t *program, const int words, const int checksum_error)
{
    const int size = (words * 4) + 4;
    uint16_t  sum  = checksum_error;
    int       ret;

    command(3, 0x01, (size - 1) & 0xff, (size - 1) >> 8);
    CHECK(reply() == 0x00);
    for (int i = 0; i < (words * 4); i++) {
        const uint8_t plain = program[i >> 2] >> ((i & 3) * 8);
        const uint8_t val   = ((plain & 0xa0) >> 5) | ((plain & 0x50) >> 3) | ((plain & 0x0a) << 3) | ((plain & 0x05) << 5);

        sum += val;
        command(1, val);
    }
    command(2, sum & 0xff, sum >> 8);
    ret = reply();
    command(2, 0x34, 0x12);
    return ret;
}

static void
reset(const int asp)
{
    timer_count = 0;
    memset(&dsp, 0, sizeof(dsp));
    sb_dsp_init(&dsp, SB16_DSP_405, SB_SUBTYPE_DEFAULT, NULL);
    sb_dsp_setirq(&dsp, 5);
    sb_dsp_setdma8(&dsp, 1);
    sb_dsp_setdma16(&dsp, 5);
    dsp.sb_16_dma_enabled   = 1;
    dsp.sb_16_dma_supported = 1;
    dsp.asp_disabled        = !asp;
    sb_write(BASE + 6, 1, &dsp);
    run_until(tsc + 1000);
    sb_write(BASE + 6, 0, &dsp);
    run_until(tsc + 100000);
    while (reply() != -1)
        ;
}

static void
run_samples(const int count, int16_t *out)
{
    for (int i = 0; i < count; i++) {
        run_until(tsc + (100000000 / 22050));
        if (out) {
            out[i * 2]       = dsp.sbdatl;
            out[(i * 2) + 1] = dsp.sbdatr;
        }
    }
}

static void
uploads(void)
{
    const int words = sizeof(play_swap) / sizeof(play_swap[0]);

    reset(1);

    /* How drivers look for the chip: a register that holds what is written. */
    command(2, 0x04, 0xfc);
    command(3, 0x0e, 0x83, 0x55);
    command(2, 0x0f, 0x83);
    CHECK(reply() == 0x55);
    command(2, 0x04, 0x00);

    CHECK(upload(play_swap, words, 1) == 0xff);
    CHECK(upload(play_swap, words, 0) == 0x00);
    command(1, 0x09);
    CHECK(reply() == 0x34);
    CHECK(reply() == 0x12);

    /* Program memory reads back, and the address advances by itself. */
    command(2, 0x04, 0x8c);
    command(2, 0x04, 0x89);
    for (int i = 0; i < 8; i++) {
        command(2, 0x0f, 0x83);
        CHECK(reply() == dsp.asp.pram_raw[i]);
    }

    /* Nothing is uploaded while locked. */
    command(1, 0x06);
    command(3, 0x01, 0x07, 0x00);
    CHECK(reply() == -1);
    CHECK(!dsp.asp_data_len);
    command(1, 0x07);
}

static void
host(void)
{
    reset(1);
    CHECK(upload(play_swap, sizeof(play_swap) / sizeof(play_swap[0]), 0) == 0x00);
    for (int i = 0; i < 4; i++) {
        command(3, 0x05, i * 50, 0x80);
        command(1, 0x03);
        CHECK(reply() == ((i * 50) + 1));
    }
    /* Halted. */
    command(2, 0x04, 0xc0);
    command(3, 0x05, 0x77, 0x80);
    command(1, 0x03);
    CHECK(reply() == 151);
}

static void
playback(const int asp)
{
    int16_t out[(FRAMES + 20) * 2];
    int     delay = 0;
    int     bad   = 0;

    reset(asp);
    CHECK(upload(play_swap, sizeof(play_swap) / sizeof(play_swap[0]), 0) == (asp ? 0x00 : 0xff));
    for (int i = 0; i < (FRAMES * 2); i++)
        dma_data[i] = 1000 + i;
    dma_pos = 0;
    command(3, 0x41, 22050 >> 8, 22050 & 0xff);
    command(4, 0xb6, 0x30, 0xff, 0x0f);
    run_samples(FRAMES + 20, out);

    while ((delay < 20) && (out[delay * 2] != (asp ? 1001 : 1000)))
        delay++;
    CHECK(delay < 20);
    for (int i = 0; (i < FRAMES) && (delay < 20); i++) {
        bad += out[(i + delay) * 2] != (1000 + (i * 2) + asp);
        bad += out[((i + delay) * 2) + 1] != (1001 + (i * 2) - asp);
    }
    CHECK(!bad);
}

/* Creative's programs wait for up to two samples before they accept a
   parameter, which the PC may send right after the start. */
static void
start_up(void)
{
    static const uint32_t program[] = {
        0x82000000, /* wait for a sample */
        0x82000040, /* and another one */
        0x742b0081, /* TRB #0x0081 -> A */
        0xfd600808, /* INI E1 = 0x808 */
        0x0400200a, /* A -> E[E1] */
        0x88000140  /* wait */
    };

    reset(1);
    CHECK(upload(program, sizeof(program) / sizeof(program[0]), 0) == 0x00);
    for (int i = 0; i < 2; i++) {
        command(1, 0x03);
        CHECK(reply() == 0x81);
        command(4, 0x04, 0xc0, 0x04, 0x70);
    }
}

/* Gives each of the 832 words of data memory a value of its own, and reads them
   all back, so that a word which answers at two addresses is noticed as well.
   Runs on a real CT1748A with the same results. */
static void
memory(void)
{
    static const uint32_t program[] = {
        0x88000200, 0x88000200, 0x88000200, 0x88000200, 0x88000200, 0x88000200,
        0x88000200, 0x88000200,
        /* Set up, and clear X[0]. */
        0x6821d1ff, 0x742b0000, 0x6280000c,
        /* Fill X, Y and both halves of E. */
        0x742b1234, 0xf8400000, 0xca0001bf, 0x0000201d, 0x74059e37, 0xd3400000,
        0xca00017f, 0x00002045, 0x74059e37, 0xfc400000, 0xca0001ff, 0x00002109,
        0x74059e37, 0xfc400100, 0xca0001ff, 0x00002109, 0x74059e37,
        /* Room for a fault. */
        0x00000000, 0x00000000,
        /* Read everything back and collect the differences in B. */
        0x742b1234, 0x04278000, 0xf8400000, 0xca0003bf, 0x04182011, 0x045b8001,
        0x00002001, 0x74059e37, 0xd3400000, 0xca00037f, 0x14182041, 0x045b8001,
        0x00002001, 0x74059e37, 0xfc400000, 0xca0003ff, 0x0c182101, 0x045b8001,
        0x00002001, 0x74059e37, 0xfc400100, 0xca0003ff, 0x0c182101, 0x045b8001,
        0x00002001, 0x74059e37,
        /* Answer 5Ah if B is 0, and EEh if not. */
        0x045bb001, 0x8c000f00, 0x742b00ee, 0x88000f40, 0x742b005a, 0x62808088,
        0x88000f80
    };
    /* A store of a wrong value to the first and the last word of each part. */
    static const uint32_t faults[] = {
        0x6280000c, 0x62800bfc, 0x62800004, 0x628007f4,
        0x62800008, 0x62800ff8, 0x62801008, 0x62801ff8
    };
    enum {
        WORDS = sizeof(program) / sizeof(program[0])
    };
    uint32_t code[WORDS];

    for (int i = 0; i < 10; i++) {
        memcpy(code, program, sizeof(code));
        /* The second time, every bit has the opposite value. */
        for (int j = 0; (i == 1) && (j < WORDS); j++) {
            if (code[j] == 0x742b1234)
                code[j] = 0x742bedcb;
            else if (code[j] == 0x74059e37)
                code[j] = 0x740561c9;
        }
        if (i >= 2) {
            code[28] = 0x742b4321;
            code[29] = faults[i - 2];
        }

        reset(1);
        CHECK(upload(code, WORDS, 0) == 0x00);
        run_until(tsc + 1000000);
        command(1, 0x03);
        CHECK(reply() == ((i < 2) ? 0x5a : 0xee));
    }
}

/* While a program asks for no data, none is taken from the PC, even if the
   program is not connected to the audio path yet. Bit 1 withdraws the request. */
static void
playback_held(void)
{
    static const uint16_t request[] = { 0x0000, 0xfffd, 0x0002, 0xffff };

    for (int i = 0; i < 4; i++) {
        const uint32_t program[] = { 0x742b0000 | request[i], 0x62900000, 0x88000080 };

        reset(1);
        CHECK(upload(program, 3, 0) == 0x00);
        dma_pos = 0;
        command(3, 0x41, 22050 >> 8, 22050 & 0xff);
        command(4, 0xb6, 0x30, 0xff, 0x0f);
        run_samples(100, NULL);
        CHECK((i < 2) ? (dma_pos > 100) : !dma_pos);
    }
}

static void
recording(const int asp)
{
    int bad   = 0;
    int start = 0;

    reset(asp);
    upload(record_swap, sizeof(record_swap) / sizeof(record_swap[0]), 0);
    command(3, 0x42, 22050 >> 8, 22050 & 0xff);

    /* Keep the input ahead of the card. */
    for (int i = 0; i < 65536; i += 2) {
        dsp.record_buffer[i]     = 1 + (i >> 1);
        dsp.record_buffer[i + 1] = -1 - (i >> 1);
    }
    dsp.record_pos_read      = 0;
    dsp.record_pos_write_mic = 4096;
    memset(dma_data, 0, sizeof(dma_data));
    dma_pos = 0;
    command(4, 0xbe, 0x30, 0xff, 0x0f);
    /* Starting a transfer clears the input. */
    for (int i = 0; i < 65536; i += 2) {
        dsp.record_buffer[i]     = 1 + (i >> 1);
        dsp.record_buffer[i + 1] = -1 - (i >> 1);
    }
    for (int i = 0; i < (FRAMES + 20); i++) {
        dsp.record_pos_write_mic = (dsp.record_pos_write_mic + 2) & 0xffff;
        run_samples(1, NULL);
    }

    CHECK(dma_pos == (FRAMES * 2));
    start = (int16_t) dma_data[20 + asp];
    for (int i = 10; i < FRAMES; i++) {
        bad += (int16_t) dma_data[(i * 2) + asp] != (start + i - 10);
        bad += (int16_t) dma_data[(i * 2) + !asp] != -(start + i - 10);
    }
    CHECK(start > 0);
    CHECK(!bad);
}

#define JMP(addr)            (0x88000000U | ((uint32_t) (addr) * 0x40))
#define JMP_COND(cond, addr) (0x88000000U | ((uint32_t) (cond) << 23) | ((uint32_t) (addr) * 0x40))
#define COND_BE3             4
#define ADD_X0_A             0x00450000U

/* Instruction sequences that leave a result in A. The results were measured on
   a CT1748A. */
static const struct {
    const char *name;
    uint16_t    result;
    int         length;
    uint32_t    code[20];
    int         tail; /* How many copies of ADD X0, A->A follow. */
} core_cases[] = {
    { "T loaded from A is seen by the ALU at once",   0x2468, 9,  { 0x742b0000, 0x6280000c, 0xf8400000, 0x00000000, 0x742b1357, 0x00002001, 0x742b2468, 0x742a4a5b, 0x04292001 },                                     0  },
    { "the same from the ALU latch",                  0x4a5b, 9,  { 0x742b0000, 0x6280000c, 0xf8400000, 0x00000000, 0x742b1357, 0x00002001, 0x742b2468, 0x742a4a5b, 0x04290001 },                                     0  },
    { "hardware loop",                                0x003f, 5,  { 0x742b0001, 0x6280070c, 0xf8400070, 0x742b0000, 0xca600503 },                                                                                     45 },
    { "hardware loop with the 5th length bit",        0x006f, 5,  { 0x742b0001, 0x6280070c, 0xf8400070, 0x742b0000, 0xca680503 },                                                                                     45 },
    { "the longest loop, delayed by 2",               0x008d, 5,  { 0x742b0001, 0x6280070c, 0xf8400070, 0x742b0000, 0xca682f03 },                                                                                     45 },
    { "shift count limit",                            0xffea, 10, { 0x742b0003, 0x62820000, 0x684054c0, 0x742b000c, 0x62820000, 0x64c0070c, 0x00000000, 0xf8400070, 0x00000000, 0x00290000 },                         0  },
    { "shift count without a limit",                  0xffec, 10, { 0x742b0003, 0x62820000, 0x68405480, 0x742b000c, 0x62820000, 0x64c0070c, 0x00000000, 0xf8400070, 0x00000000, 0x00290000 },                         0  },
    { "limited count never rises",                    0xffe3, 12, { 0x742b000c, 0x62820000, 0x68405440, 0x742b0003, 0x62820000, 0x742b0014, 0x62820000, 0x64c0070c, 0x00000000, 0xf8400070, 0x00000000, 0x00290000 }, 0  },
    { "CTRL bypasses the limit",                      0xffef, 9,  { 0x684054c0, 0x68407880, 0x742b0014, 0x62820000, 0x64c0070c, 0x00000000, 0xf8400070, 0x00000000, 0x00290000 },                                     0  },
    { "limit switched off",                           0xffec, 11, { 0x742b0003, 0x62820000, 0x684054c0, 0x68400040, 0x742b000c, 0x62820000, 0x64c0070c, 0x00000000, 0xf8400070, 0x00000000, 0x00290000 },             0  },
    { "a loop counts instructions, not addresses",    0x0017, 10, { 0x742b0001, 0x6280070c, 0xf8400070, 0x742b0000, 0xca600502, ADD_X0_A, JMP(18), ADD_X0_A, ADD_X0_A, ADD_X0_A },                                    12 },
    { "the same with a longer body",                  0x001c, 10, { 0x742b0001, 0x6280070c, 0xf8400070, 0x742b0000, 0xca600503, ADD_X0_A, JMP(18), ADD_X0_A, ADD_X0_A, ADD_X0_A },                                    12 },
    { "second set of accumulators",                   0x1111, 4,  { 0x742b1111, 0x68202020, 0x742b3333, 0x68200020 },                                                                                                 0  },
    { "restoring the control register switches back", 0x1111, 5,  { 0x742b1111, 0x650e0000, 0x68202020, 0x742b3333, 0x65ca0000 },                                                                                     0  },
    { "a result too large to double is remembered",   0x097f, 7,  { 0x742b0000, 0x04002001, 0x04120000, 0x742b4000, 0x742b0000, 0x04005001, 0x04290000 },                                                             0  },
    { "a smaller one is not",                         0x087f, 7,  { 0x742b0000, 0x04002001, 0x04120000, 0x742b2000, 0x742b0000, 0x04005001, 0x04290000 },                                                             0  },
};

static void
core(void)
{
    for (size_t i = 0; i < (sizeof(core_cases) / sizeof(core_cases[0])); i++) {
        static asp_t asp;
        int          pc = 8;

        asp_init(&asp);
        asp.pram[0] = JMP(pc);
        for (int j = 0; j < core_cases[i].length; j++)
            asp.pram[pc++] = core_cases[i].code[j];
        for (int j = 0; j < core_cases[i].tail; j++)
            asp.pram[pc++] = ADD_X0_A;
        asp.pram[pc] = JMP(pc);
        asp_start(&asp);
        asp.ctl &= ~0x0400; /* N unsigned, integer products. */
        asp_run(&asp, 1000);
        if ((asp.a >> 16) != core_cases[i].result)
            printf("%s: %04x\n", core_cases[i].name, asp.a >> 16);
        CHECK((asp.a >> 16) == core_cases[i].result);
    }
}

/* BE3 and BE5 are the sample interrupts that wait, and testing one cancels it. */
static void
sample_clock(void)
{
    static asp_t asp;

    asp_init(&asp);
    asp.pram[0] = JMP_COND(COND_BE3, 3);
    asp.pram[1] = JMP(1);
    asp.pram[3] = JMP_COND(COND_BE3, 5);
    asp.pram[4] = JMP(4);
    asp.pram[5] = JMP(5);
    asp_start(&asp);
    asp.ctl &= ~0x0400; /* N unsigned, integer products. */
    asp_run(&asp, 10);
    CHECK(asp.pc == 1);
    asp_start(&asp);
    asp.ctl &= ~0x0400; /* N unsigned, integer products. */
    asp_irq(&asp, ASP_VEC_ADC);
    asp_irq(&asp, ASP_VEC_DAC);
    asp_run(&asp, 10);
    CHECK(asp.pc == 4);
    CHECK(!(asp.irq_pending & (1 << ASP_VEC_ADC)));
    CHECK(asp.irq_pending & (1 << ASP_VEC_DAC));
}

static uint16_t
test_port(void *priv, const uint16_t port)
{
    (void) priv;
    return port;
}

/* Every kind of direct read reaches the ports. */
static void
port_reads(void)
{
    static const uint32_t code[] = {
        0x7d218000, /* ASL #0, E[0x800] -> A */
        0x7d218010, /* ASL #0, E[0x801] -> A */
        0x45298060  /* TRA E[0x806] -> A */
    };
    static asp_t asp;

    for (int i = 0; i < 3; i++) {
        asp_init(&asp);
        asp.port_read = test_port;
        asp.pram[0]   = code[i];
        asp.pram[1]   = JMP(1);
        asp_start(&asp);
        asp_run(&asp, 10);
        CHECK((asp.a >> 16) == ((code[i] >> 4) & 0xfff));
    }
}

/* A register store with destination field 0 stores nothing. */
static void
store_nowhere(void)
{
    static asp_t asp;

    asp_init(&asp);
    asp.pram[0] = 0x64C00001;
    asp.pram[1] = JMP(1);
    asp.xram[0] = 0x1234;
    asp.yram[0] = 0x5678;
    asp_start(&asp);
    asp.ctl &= ~0x0400; /* N unsigned, integer products. */
    asp_run(&asp, 10);
    CHECK(asp.xram[0] == 0x1234);
    CHECK(asp.yram[0] == 0x5678);
}

/* Waiting with a jump to itself is not emulated step by step. */
static void
waiting(void)
{
    static asp_t asp;

    asp_init(&asp);
    asp.pram[0]  = JMP(8);
    asp.pram[2]  = 0xa8080000; /* Return from interrupt. */
    asp.pram[3]  = JMP(12);
    asp.pram[8]  = JMP(9);
    asp.pram[9]  = 0x70000003; /* Multiply X0 by 3. */
    asp.pram[10] = JMP(10);
    asp.pram[12] = 0x742b1357; /* 1357h to A. */
    asp.pram[13] = 0xa8080000;
    asp.xram[0]  = 5;
    asp_start(&asp);
    asp.ctl &= ~0x0400; /* N unsigned, integer products. */
    asp.irq_mask   = 0x30;
    asp.irq_enable = 1;

    /* An interrupt that returns to a jump elsewhere is not a wait. */
    asp_run(&asp, 1);
    CHECK(asp.pc == 8);
    asp_irq(&asp, ASP_VEC_ADC);
    asp_run(&asp, 100);
    CHECK(asp.pc == 10);

    /* The product arrives, and an interrupt ends the wait. */
    CHECK(asp.p == 15);
    asp_irq(&asp, ASP_VEC_DAC);
    asp_run(&asp, 100);
    CHECK((asp.a >> 16) == 0x1357);
    CHECK(asp.pc == 10);
}

int
main(void)
{
    core();
    waiting();
    sample_clock();
    store_nowhere();
    port_reads();
    uploads();
    host();
    start_up();
    memory();
    playback_held();
    for (int asp = 0; asp < 2; asp++) {
        playback(asp);
        recording(asp);
    }
    printf("%u checks, %u failures\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
