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
} test_t;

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
    printf("PASS: original 4.%02d, %u ADC FIFO/DMA-length cases\n", atoi(argv[2]), cases);
    return 0;
}
