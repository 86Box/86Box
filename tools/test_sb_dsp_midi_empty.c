/* SPDX-License-Identifier: BSD-3-Clause
 * Original-firmware MPU false-ready regression. No host MIDI data is sent.
 * CT3990 register-05 readback makes the stock 4.13 R0 preservation bug
 * visible during PCM; original 4.16 is the negative control.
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
    unsigned armed, dma_reads, frames, midi_bytes, nonzero_bytes;
} test_t;

static int
dma_read(void *priv, int word)
{
    test_t *t = priv;
    assert(!word);
    if (!t->armed)
        return -1;
    t->dma_reads++;
    return 0x80;
}

static void
output(void *priv, int16_t left, int16_t right)
{
    (void) left;
    (void) right;
    ((test_t *) priv)->frames++;
}

static void
midi(void *priv, uint8_t value)
{
    test_t *t = priv;
    t->midi_bytes++;
    t->nonzero_bytes += value != 0;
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

int
main(int argc, char **argv)
{
    assert(argc == 3);
    const int minor = atoi(argv[2]);
    assert(minor == 13 || minor == 16);
    uint8_t rom[8192];
    FILE *file = fopen(argv[1], "rb");
    assert(file && fread(rom, 1, sizeof(rom), file) == sizeof(rom) && fgetc(file) == EOF);
    fclose(file);
    unsigned spurious_cases = 0, spurious_bytes = 0;
    for (int pcm = 0; pcm < 2; pcm++) {
        for (int phase = 0; phase < 32; phase++) {
            test_t t = {0};
            const sb_dsp_callbacks_t cb = {.dma_read = dma_read, .output = output, .midi = midi, .priv = &t};
            ct1741_t *d = ct1741_create(rom, &cb);
            assert(d);
            ct1741_host_write(d, 6, 1);
            ct1741_run(d, 10);
            ct1741_host_write(d, 6, 0);
            assert(receive(d) == 0xaa);
            send(d, 0xe1);
            assert(receive(d) == 4);
            assert(receive(d) == minor);
            ct1741_mpu_write(d, 1, 0x3f);
            ct1741_run(d, 2000);
            assert(ct1741_mpu_read(d, 0) == 0xfe);
            assert(!t.midi_bytes);
            ct1741_run(d, phase);
            if (pcm) {
                send(d, 0x41);
                send(d, 0x56);
                send(d, 0x22);
                send(d, 0xc6); /* 8-bit auto-init PCM, FIFO enabled. */
                send(d, 0);
                send(d, 15);
                t.armed = 1;
                send(d, 0);
            }
            /* Run 200 ms without any host MPU/DSP MIDI data writes. */
            ct1741_run(d, 400000);
            if (pcm) {
                assert(t.dma_reads && t.frames);
                spurious_cases += t.midi_bytes != 0;
                spurious_bytes += t.midi_bytes;
                assert(!t.nonzero_bytes);
            } else
                assert(!t.midi_bytes);
            ct1741_destroy(d);
        }
    }
    if (minor == 13)
        assert(spurious_cases && spurious_bytes);
    else
        assert(!spurious_cases && !spurious_bytes);
    printf("PASS: original 4.%02d, 32 idle/32 PCM phases, unsolicited-byte cases=%u bytes=%u\n",
           minor, spurious_cases, spurious_bytes);
    return 0;
}
