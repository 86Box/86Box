/* SPDX-License-Identifier: BSD-3-Clause
 * CT3990 ADC FIFO reference: original firmware, no host-side command parser.
 * Native byte/word and mono/stereo sweeps drain 17 channel samples when
 * register 16h bit 1 holds FIFO input. Stereo block lengths count bus units.
 */
#ifdef NDEBUG
#    undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "ct1741.h"

typedef struct test_t {
    unsigned word, limit, transferred;
    int irq8, irq16;
    unsigned ramp, outputs;
    int16_t last_l, last_r;
} test_t;

static void
output(void *priv, int16_t left, int16_t right)
{
    test_t *t = priv;
    t->last_l = left;
    t->last_r = right;
    t->outputs++;
}

static void
irq(void *priv, int irq8, int irq16)
{
    test_t *t = priv;
    t->irq8 = irq8;
    t->irq16 = irq16;
}

static int
capture(void *priv, int word, uint16_t data)
{
    test_t *t = priv;
    (void) data;
    assert(word == (int) t->word);
    if (t->transferred == t->limit)
        return 0;
    t->transferred++;
    return 1;
}

static int
playback(void *priv, int word)
{
    test_t *t = priv;
    assert(word == (int) t->word);
    if (t->transferred == t->limit)
        return -1;
    t->transferred++;
    if (t->ramp)
        return word ? t->transferred << 8 : t->transferred;
    return word ? 0x1200 : 0x92;
}

static void
input(void *priv, int16_t *left, int16_t *right)
{
    (void) priv;
    *left  = 0x1200;
    *right = -0x1200;
}

static void
send(ct1741_t *d, uint8_t value)
{
    unsigned timeout = 20000;
    while ((ct1741_host_read(d, 12) & 0x80) && --timeout)
        ct1741_run(d, 1);
    assert(timeout);
    ct1741_host_write(d, 12, value);
    ct1741_run(d, 400);
}

static uint8_t
receive(ct1741_t *d)
{
    unsigned timeout = 20000;
    while (!(ct1741_host_read(d, 14) & 0x80) && --timeout)
        ct1741_run(d, 1);
    assert(timeout);
    return ct1741_host_read(d, 10);
}

static void
put(ct1741_t *d, uint8_t reg, uint8_t value)
{
    send(d, 0x0e);
    send(d, reg);
    send(d, value);
}

static uint8_t
get(ct1741_t *d, uint8_t reg)
{
    send(d, 0x0f);
    send(d, reg);
    return receive(d);
}

int
main(int argc, char **argv)
{
    assert(argc == 3);
    uint8_t rom[8192];
    FILE   *file = fopen(argv[1], "rb");
    assert(file && fread(rom, 1, sizeof(rom), file) == sizeof(rom) && fgetc(file) == EOF);
    fclose(file);
    const unsigned lengths[] = { 1, 2, 3, 4, 7, 8, 15, 16, 17, 18, 31, 32, 33 };
    unsigned       cases     = 0;
    for (unsigned variant = 0; variant < 16; variant++) {
        const unsigned word = variant & 1, stereo = (variant >> 1) & 1;
        const unsigned fifo = (variant >> 2) & 1, automatic = variant >> 3;
        test_t t = {.word = word, .ramp = 1};
        const sb_dsp_callbacks_t cb = {.dma_read = playback, .output = output, .irq = irq, .priv = &t};
        ct1741_t *d = ct1741_create(rom, &cb);
        assert(d);
        ct1741_host_write(d, 6, 1);
        ct1741_run(d, 10);
        ct1741_host_write(d, 6, 0);
        assert(receive(d) == 0xaa);
        send(d, 0x41);
        send(d, 0x56);
        send(d, 0x22);
        send(d, (word ? 0xb0 : 0xc0) | (fifo ? 2 : 0) | (automatic ? 4 : 0));
        send(d, 0x10 | (stereo ? 0x20 : 0));
        send(d, 127);
        send(d, 0);
        t.limit = 128;
        ct1741_run(d, 50000);
        assert(t.transferred == 128 && (word ? t.irq16 : t.irq8));
        /* Native analog marker sweeps: single-cycle loses two pending
           channel samples in bypass, eighteen with FIFO. This is not a
           reason to postpone the MCU's DMA terminal-count interrupt. */
        const unsigned delivered = automatic ? 128 : 128 - (fifo ? 18 : 2);
        assert(t.outputs == delivered / (stereo ? 2 : 1));
        assert(t.last_l == (int16_t) ((delivered - stereo) << 8));
        assert(t.last_r == (int16_t) (delivered << 8));
        ct1741_destroy(d);
        cases++;
    }
    if (atoi(argv[2]) == 13) {
        test_t t = {0};
        const sb_dsp_callbacks_t cb = {.dma_read = playback, .priv = &t};
        ct1741_t *d = ct1741_create(rom, &cb);
        assert(d);
        ct1741_host_write(d, 6, 1);
        ct1741_run(d, 10);
        ct1741_host_write(d, 6, 0);
        assert(receive(d) == 0xaa);
        send(d, 0x41);
        send(d, 0x1f);
        send(d, 0x40);
        send(d, 0xf9);
        send(d, 0x37);
        assert(receive(d) == 45);
        assert(get(d, 9) == 0xf8);
        send(d, 0xc0);
        send(d, 0);
        send(d, 7);
        send(d, 0);
        assert(get(d, 9) == 45);
        ct1741_destroy(d);
        cases++;
    }
    for (unsigned word = 0; word < 2; word++) {
        test_t t = {.word = word};
        const sb_dsp_callbacks_t cb = {.dma_read = playback, .irq = irq, .priv = &t};
        ct1741_t *d = ct1741_create(rom, &cb);
        assert(d);
        ct1741_host_write(d, 6, 1);
        ct1741_run(d, 10);
        ct1741_host_write(d, 6, 0);
        assert(receive(d) == 0xaa);
        send(d, 0x41);
        send(d, 0x56);
        send(d, 0x22);
        send(d, word ? 0xb2 : 0xc2);
        send(d, word ? 0x10 : 0);
        send(d, 7);
        send(d, 0);
        put(d, 9, 1);
        t.limit = 128;
        ct1741_run(d, 20000);
        assert(t.transferred == 8);
        /* Native CT3990 IRQ arrives with DMA completion, independently of
           the remaining low-rate FIFO output. */
        assert(word ? t.irq16 : t.irq8);
        ct1741_destroy(d);
        cases++;
    }
    for (unsigned word = 0; word < 2; word++) {
        for (unsigned stereo = 0; stereo < 2; stereo++) {
            for (unsigned n = 0; n < sizeof(lengths) / sizeof(lengths[0]); n++) {
                test_t                   t  = { .word = word };
                const sb_dsp_callbacks_t cb = { .dma_write = capture, .input = input, .priv = &t };
                ct1741_t                *d  = ct1741_create(rom, &cb);
                assert(d);
                ct1741_host_write(d, 6, 1);
                ct1741_run(d, 10);
                ct1741_host_write(d, 6, 0);
                assert(receive(d) == 0xaa);
                send(d, 0xe1);
                assert(receive(d) == 4);
                assert(receive(d) == atoi(argv[2]));
                send(d, 0x42);
                send(d, 0x56);
                send(d, 0x22);
                send(d, word ? 0xba : 0xca);
                send(d, (word ? 0x10 : 0) | (stereo ? 0x20 : 0));
                send(d, 0xff);
                send(d, 0xff);
                put(d, 9, 128);
                ct1741_run(d, 100000);
                put(d, 9, 0);
                assert(get(d, 0x17) == 0xfd);
                put(d, 0x16, 2);
                put(d, 9, 1);
                t.limit = lengths[n];
                ct1741_run(d, 240000);
                put(d, 9, 0);
                const unsigned moved = lengths[n] < 17 ? lengths[n] : 17;
                assert(t.transferred == moved);
                assert(get(d, 0x17) == (moved < 16 ? 0x7c : moved == 16 ? 0x7e
                                                                        : 0x3e));
                assert(get(d, 7) == 0xf0);
                assert(get(d, 6) == 0xf0);
                ct1741_destroy(d);
                cases++;
            }
            for (unsigned length = 1; length < 18; length++) {
                test_t                   t  = { .word = word };
                const sb_dsp_callbacks_t cb = { .dma_write = capture, .input = input, .priv = &t };
                ct1741_t                *d  = ct1741_create(rom, &cb);
                assert(d);
                ct1741_host_write(d, 6, 1);
                ct1741_run(d, 10);
                ct1741_host_write(d, 6, 0);
                assert(receive(d) == 0xaa);
                send(d, 0x42);
                send(d, 0x56);
                send(d, 0x22);
                send(d, word ? 0xba : 0xca);
                send(d, (word ? 0x10 : 0) | (stereo ? 0x20 : 0));
                send(d, length - 1);
                send(d, 0);
                t.limit = 128;
                ct1741_run(d, 20000);
                if (t.transferred != length)
                    fprintf(stderr, "word=%u stereo=%u length=%u transferred=%u\n", word, stereo, length, t.transferred);
                assert(t.transferred == length);
                ct1741_destroy(d);
                cases++;
            }
            for (unsigned length = 1; length < 18; length++) {
                test_t                   t  = { .word = word };
                const sb_dsp_callbacks_t cb = { .dma_read = playback, .priv = &t };
                ct1741_t                *d  = ct1741_create(rom, &cb);
                assert(d);
                ct1741_host_write(d, 6, 1);
                ct1741_run(d, 10);
                ct1741_host_write(d, 6, 0);
                assert(receive(d) == 0xaa);
                send(d, 0x41);
                send(d, 0x56);
                send(d, 0x22);
                send(d, word ? 0xb2 : 0xc2);
                send(d, (word ? 0x10 : 0) | (stereo ? 0x20 : 0));
                send(d, length - 1);
                send(d, 0);
                t.limit = 128;
                ct1741_run(d, 20000);
                if (t.transferred != length)
                    fprintf(stderr, "playback word=%u stereo=%u length=%u transferred=%u\n", word, stereo, length, t.transferred);
                assert(t.transferred == length);
                ct1741_destroy(d);
                cases++;
            }
        }
    }
    printf("PASS: original 4.%02d, %u ADC/DAC FIFO, IRQ and DMA-length cases\n", atoi(argv[2]), cases);
    return 0;
}
