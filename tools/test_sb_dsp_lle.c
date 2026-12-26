/* SPDX-License-Identifier: BSD-3-Clause
 * Standalone firmware integration test, no guest or emulator stubs.
 * cc -Isrc/sound tools/test_sb_dsp_lle.c src/sound/ct1741.c
 *    src/sound/ct1351.c src/sound/ct1748.c src/sound/mcs51/mcs51.c -o test_sb_dsp_lle
 * Usage: test_sb_dsp_lle decrypted-ROM major minor
 */
#ifdef NDEBUG
#    undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ct1741.h"
#include "ct1351.h"

typedef struct firmware_dsp_t {
    ct1741_t *modern;
    ct1351_t *classic;
} firmware_dsp_t;

static int
run(firmware_dsp_t *d, int cycles)
{
    return d->classic ? ct1351_run(d->classic, cycles) : ct1741_run(d->modern, cycles);
}
static uint8_t
host_read(firmware_dsp_t *d, uint8_t port)
{
    return d->classic ? ct1351_host_read(d->classic, port) : ct1741_host_read(d->modern, port);
}
static void
host_write(firmware_dsp_t *d, uint8_t port, uint8_t data)
{
    if (d->classic)
        ct1351_host_write(d->classic, port, data);
    else
        ct1741_host_write(d->modern, port, data);
}
static int
midi_receive(firmware_dsp_t *d, uint8_t data)
{
    return d->classic ? ct1351_midi_receive(d->classic, data) : ct1741_midi_receive(d->modern, data);
}

typedef struct test_t {
    int      irq8, irq16, irq_mpu, reads, word, speaker, armed, compressed, duplex;
    int16_t  last_l, last_r;
    int16_t  output[4096];
    int      outputs;
    int      limit, writes;
    uint16_t captured[512];
    int16_t  output_r[4096];
    uint8_t  midi[256];
    int      midi_count;
} test_t;

static void
midi(void *p, uint8_t data)
{
    test_t *t = p;
    assert(t->midi_count < 256);
    t->midi[t->midi_count++] = data;
}

static void
irq(void *p, int a, int b)
{
    test_t *t = p;
    t->irq8   = a;
    t->irq16  = b;
}
static void
mpu_irq(void *p, int set)
{
    ((test_t *) p)->irq_mpu = set;
}
static void
speaker(void *p, int on)
{
    ((test_t *) p)->speaker = on;
}
static int
dma_read(void *p, int word)
{
    test_t *t = p;
    if (!t->armed)
        return -1;
    assert(word == t->word);
    if (t->reads >= t->limit)
        return -1;
    if (t->compressed)
        return t->reads++ ? ((t->compressed == 2) ? 0x11 : 0) : 0x80;
    return word ? (++t->reads * 256) : ++t->reads;
}
static int
dma_write(void *p, int word, uint16_t data)
{
    test_t *t = p;
    assert(word == (t->duplex ? !t->word : t->word));
    if (!t->armed || t->writes >= t->limit)
        return 0;
    t->captured[t->writes++] = data;
    return 1;
}
static void
input(void *p, int16_t *l, int16_t *r)
{
    (void) p;
    *l = 0x1200;
    *r = -0x3400;
}
static void
output(void *p, int16_t l, int16_t r)
{
    test_t *t = p;
    t->last_l = l;
    t->last_r = r;
    if (t->outputs < 4096) {
        t->output[t->outputs]     = l;
        t->output_r[t->outputs++] = r;
    }
}
static void
send(firmware_dsp_t *d, int data)
{
    int n = 20000;
    while ((host_read(d, 0x0c) & 0x80) && --n)
        run(d, 1);
    assert(n);
    host_write(d, 0x0c, data);
    run(d, 400);
}
static int
receive(firmware_dsp_t *d)
{
    int n = 20000;
    while (!(host_read(d, 0x0e) & 0x80) && --n)
        run(d, 1);
    assert(n);
    return host_read(d, 0x0a);
}
static void
reset(firmware_dsp_t *d)
{
    host_write(d, 6, 1);
    run(d, 10);
    host_write(d, 6, 0);
    assert(receive(d) == 0xaa);
}
int
main(int argc, char **argv)
{
    assert(argc == 4);
    FILE *f = fopen(argv[1], "rb");
    assert(f);
    uint8_t      rom[8192];
    const int    classic  = atoi(argv[2]) < 4;
    const size_t rom_size = classic ? 4096 : 8192;
    assert(fread(rom, 1, rom_size, f) == rom_size);
    assert(fgetc(f) == EOF);
    fclose(f);
    test_t t                        = { 0 };
    t.limit                         = 32;
    const sb_dsp_callbacks_t cb     = { .irq = irq, .speaker = speaker, .dma_read = dma_read, .dma_write = dma_write, .input = input, .output = output, .midi = midi, .mpu_irq = mpu_irq, .priv = &t };
    firmware_dsp_t           device = { 0 }, *d = &device;
    if (classic)
        d->classic = ct1351_create(rom, atoi(argv[2]) == 3, &cb);
    else
        d->modern = ct1741_create(rom, &cb);
    assert(d->classic || d->modern);
    reset(d);
    send(d, 0xe1);
    assert(receive(d) == atoi(argv[2]));
    assert(receive(d) == atoi(argv[3]));
    if (!classic) {
        /* CT3990 idle and masked-DMA snapshots expose the high nibble of
           the completion/phase status registers as ones. */
        send(d, 0x0f);
        send(d, 0x06);
        assert(receive(d) == 0xf0);
        send(d, 0x0f);
        send(d, 0x07);
        assert(receive(d) == 0xf0);
        /* Physical CT3990 / DSP 4.13: all 256 write values, two reads each.
           The low three control bits latch; bits 3..7 read high. Firmware
           manipulates the same register through DEh/DFh and its ISRs. */
        for (int value = 0; value < 256; value++) {
            send(d, 0x0e);
            send(d, 0x05);
            send(d, value);
            send(d, 0x0f);
            send(d, 0x05);
            assert(receive(d) == ((value & 7) | 0xf8));
        }
        send(d, 0x0e);
        send(d, 0x05);
        send(d, 0xc3);
        send(d, 0xdf);
        send(d, 0x0f);
        send(d, 0x05);
        /* 4.04/4.05/4.11/4.12 clear bit 0; 4.13/4.16 clear bit 1. */
        assert(receive(d) == (atoi(argv[3]) < 13 ? 0xfa : 0xf9));
        send(d, 0xde);
        send(d, 0x0f);
        send(d, 0x05);
        assert(receive(d) == 0xfb);
        /* Both FIFO control registers have the same measured low-three-bit
           readback mask, independently swept through all 256 values. */
        for (int channel = 0; channel < 2; channel++) {
            const int reg = channel ? 0x16 : 0x0e;
            for (int value = 0; value < 256; value++) {
                send(d, 0x0e);
                send(d, reg);
                send(d, value);
                send(d, 0x0f);
                send(d, reg);
                assert(receive(d) == ((value & 7) | 0xf8));
            }
            send(d, 0x0e);
            send(d, reg);
            send(d, 4);
        }
        /* Windows reads the sample-clock divisor through the original
           firmware's 0Fh X-bus command. Read back the actual register,
           including a value programmed through 0Eh, rather than FFh. */
        send(d, 0x0f);
        send(d, 0x09);
        assert(receive(d) == 0xf8); /* Original cold-boot initialization. */
        send(d, 0x0e);
        send(d, 0x09);
        send(d, 0x7c);
        send(d, 0x0f);
        send(d, 0x09);
        assert(receive(d) == 0x7c);
        send(d, 0x0e);
        send(d, 0x09);
        send(d, 0xf8);
    }
    send(d, 0xe0);
    send(d, 0x5a);
    assert(receive(d) == 0xa5);
    send(d, 0xf2);
    run(d, 1000);
    assert(t.irq8);
    host_read(d, 0x0e);
    assert(!t.irq8);
    if (!classic) {
        send(d, 0xf3);
        run(d, 1000);
        assert(t.irq16);
        send(d, 0xf2);
        run(d, 1000);
        assert(t.irq8 && t.irq16);
        host_read(d, 0x0e);
        assert(!t.irq8 && t.irq16);
        host_read(d, 0x0f);
        assert(!t.irq16);
    }
    reset(d);
    send(d, 0xd1);
    send(d, 0x10);
    send(d, 0x90);
    assert(t.last_l == 4096 && t.last_r == 4096);
    for (int variant = 0; !classic && variant < 4; variant++) {
        const int word = variant & 1;
        const int automatic = variant >> 1;
        t.armed = 0;
        reset(d);
        t.reads = t.outputs = 0;
        t.word              = word;
        send(d, 0x41);
        send(d, 0x56);
        send(d, 0x22); /* 22050 Hz */
        send(d, (word ? 0xb0 : 0xc0) | (automatic ? 4 : 0));
        send(d, 0x10);
        send(d, 31);
        t.armed = 1;
        send(d, 0);
        run(d, 20000);
        assert(t.reads == 32);
        assert(word ? t.irq16 : t.irq8);
        /* Native CT3990: single-cycle completion discards the two pending
           channel samples even in bypass. Auto-init preserves that tail. */
        assert(t.outputs == (automatic ? 32 : 30));
        for (int i = 0; i < t.outputs; i++)
            assert(t.output[i] == (i + 1) * 256);
    }
    const int commands[] = { 0x14, 0x75, 0x77, 0x17 };
    for (unsigned k = 0; k < sizeof(commands) / sizeof(commands[0]); k++) {
        t.armed = 0;
        reset(d);
        t.reads = t.outputs = t.word = 0;
        t.compressed                 = k ? ((k == 1) ? 2 : 1) : 0;
        send(d, 0x40);
        send(d, 0xd3); /* 22222 Hz time constant */
        send(d, commands[k]);
        send(d, 31);
        t.armed = 1;
        send(d, 0);
        run(d, 100000);
        fprintf(stderr, "command %02x: DMA=%d samples=%d IRQ=%d\n", commands[k], t.reads, t.outputs, t.irq8);
        assert(t.reads == 32 && t.irq8);
        const int samples[] = { classic ? 32 : 30, 63, 94, 125 };
        assert(t.outputs == samples[k]);
        if (k) {
            for (int i = 0; i < t.outputs; i++)
                assert(t.output[i] == ((k == 1) ? i * 256 : 0));
        }
    }
    if (!classic) {
        for (int word = 0; word < 2; word++) {
            t.armed = 0;
            reset(d);
            t.reads = t.outputs = t.compressed = 0;
            t.word                             = word;
            send(d, 0x41);
            send(d, 0x56);
            send(d, 0x22);
            send(d, word ? 0xb6 : 0xc6); /* FIFO, auto-init, signed stereo */
            send(d, 0x30);
            send(d, 31);
            t.armed = 1;
            send(d, 0);
            run(d, 20000);
            assert(t.reads == 32 && t.outputs == 16);
            for (int i = 0; i < 16; i++) {
                assert(t.output[i] == (i * 2 + 1) * 256);
                assert(t.output_r[i] == (i * 2 + 2) * 256);
            }
            t.armed = 0;
            reset(d);
            t.reads = t.outputs = 0;
            t.limit             = 96;
            send(d, 0x41);
            send(d, 0x56);
            send(d, 0x22);
            send(d, word ? 0xb6 : 0xc6); /* FIFO, auto-init, signed mono */
            send(d, 0x10);
            send(d, 15);
            t.armed = 1;
            send(d, 0);
            run(d, 500);
            send(d, word ? 0xd5 : 0xd0);
            const int paused = t.reads;
            run(d, 10000);
            assert(t.reads == paused);
            send(d, word ? 0xd6 : 0xd4);
            run(d, 30000);
            assert(t.reads == 96 && t.outputs == 96);
            t.limit = 32;
        }
    }
    /* Capture through the firmware and hardware ADC/DMA path. */
    if (classic) {
        t.armed = 0;
        reset(d);
        t.reads = t.outputs = t.compressed = t.word = 0;
        t.limit                                     = 96;
        send(d, 0x40);
        send(d, 0xd3);
        send(d, 0x48);
        send(d, 15);
        send(d, 0);
        t.armed = 1;
        send(d, 0x1c);
        run(d, 1500);
        send(d, 0xd0);
        const int paused = t.reads;
        run(d, 10000);
        assert(t.reads == paused);
        send(d, 0xd4);
        run(d, 20000);
        assert(t.reads == 96 && t.outputs == 96 && t.irq8);
        t.armed = 0;
        t.limit = 32;
        puts("PASS: classic auto-init, pause and resume");
    }
    for (int word = 0; word < (classic ? 1 : 2); word++) {
        t.armed = 0;
        reset(d);
        t.word   = word;
        t.writes = 0;
        send(d, 0x40);
        send(d, 0xd3);
        if (classic) {
            send(d, 0x24);
            send(d, 31);
        } else {
            send(d, word ? 0xb8 : 0xc8);
            send(d, word ? 0x10 : 0);
            send(d, 31);
        }
        t.armed = 1;
        send(d, 0);
        run(d, 100000);
        assert(t.writes == 32 && (word ? t.irq16 : t.irq8));
        fprintf(stderr, "ADC%d: first=%04x\n", word ? 16 : 8, t.captured[0]);
        for (int i = 0; i < 32; i++) {
            if (t.captured[i] != (word ? 0x1200 : 0x92))
                fprintf(stderr, "ADC%d sample %d=%04x\n", word ? 16 : 8, i, t.captured[i]);
            assert(t.captured[i] == (word ? 0x1200 : 0x92));
        }
    }
    if (atoi(argv[2]) == 3) {
        t.armed = 0;
        reset(d);
        t.word = t.writes = 0;
        send(d, 0xa8);
        send(d, 0x40);
        send(d, 0xd3);
        send(d, 0x48);
        send(d, 31);
        send(d, 0);
        t.armed = 1;
        send(d, 0x99);
        run(d, 100000);
        assert(t.writes == 32 && t.irq8);
        for (int i = 0; i < 32; i++)
            assert(t.captured[i] == ((i & 1) ? 0x4c : 0x92));
        puts("PASS: SB Pro firmware stereo ADC channel multiplexer");
    }
    if (!classic) {
        for (int word = 0; word < 2; word++) {
            t.armed = 0;
            reset(d);
            t.word   = word;
            t.writes = 0;
            send(d, 0x42);
            send(d, 0x56);
            send(d, 0x22);
            send(d, word ? 0xba : 0xca); /* FIFO, signed stereo capture. */
            send(d, 0x30);
            send(d, 31);
            t.armed = 1;
            send(d, 0);
            run(d, 20000);
            assert(t.writes == 32 && (word ? t.irq16 : t.irq8));
            for (int i = 0; i < 32; i++) {
                if (t.captured[i] != ((i & 1) ? (word ? 0xcc00 : 0xcc) : (word ? 0x1200 : 0x12)))
                    fprintf(stderr, "ADC stereo%d sample %d=%04x\n", word ? 16 : 8, i, t.captured[i]);
                assert(t.captured[i] == ((i & 1) ? (word ? 0xcc00 : 0xcc) : (word ? 0x1200 : 0x12)));
            }
            t.armed = 0;
            reset(d);
            t.writes = 0;
            t.limit  = 96;
            send(d, 0x42);
            send(d, 0x56);
            send(d, 0x22);
            send(d, word ? 0xbe : 0xce); /* FIFO, auto-init capture. */
            send(d, 0x10);
            send(d, 15);
            t.armed = 1;
            send(d, 0);
            run(d, 500);
            send(d, word ? 0xd5 : 0xd0);
            const int paused = t.writes;
            run(d, 10000);
            assert(t.writes == paused);
            send(d, word ? 0xd6 : 0xd4);
            run(d, 30000);
            assert(t.writes == 96);
            t.limit = 32;
        }
        puts("PASS: stereo FIFO ADC and auto-init capture pause/resume");
        for (int play_word = 0; play_word < 2; play_word++) {
            t.armed = 0;
            reset(d);
            t.word   = play_word;
            t.duplex = 1;
            t.reads = t.writes = t.outputs = 0;
            send(d, 0x41);
            send(d, 0x56);
            send(d, 0x22);
            send(d, play_word ? 0xcc : 0xbc); /* Auto-init duplex: preserve the output tail. */
            send(d, play_word ? 0 : 0x10);
            send(d, 31);
            send(d, 0);
            send(d, play_word ? 0xb4 : 0xc4);
            send(d, 0x10);
            send(d, 31);
            t.armed = 1;
            send(d, 0);
            run(d, 100000);
            assert(t.reads == 32 && t.writes == 32 && t.outputs == 32);
            assert(t.irq8 && t.irq16);
            for (int i = 0; i < 32; i++)
                assert(t.captured[i] == (play_word ? 0x92 : 0x1200));
            t.duplex = 0;
        }
        puts("PASS: simultaneous 8/16-bit playback and capture in both directions");
    }
    t.armed = 0;
    reset(d);
    t.word = t.writes = 0;
    t.armed           = 1;
    send(d, 0xe2);
    send(d, 0);
    run(d, 10000);
    assert(t.writes == 1 && t.captured[0] == 0x40);
    t.armed = 0;
    reset(d);
    t.midi_count         = 0;
    const uint8_t note[] = { 0x90, 0x40, 0x7f };
    for (unsigned i = 0; i < sizeof(note); i++) {
        send(d, 0x38);
        send(d, note[i]);
    }
    run(d, 3000);
    assert(t.midi_count == 3 && !memcmp(t.midi, note, 3));
    send(d, 0x34);
    for (unsigned i = 0; i < sizeof(note); i++) {
        assert(midi_receive(d, note[i]));
        run(d, 2000);
        assert(receive(d) == note[i]);
    }
    reset(d); /* Firmware warm-boot signatures survive MCU reset. */
    send(d, 0xe1);
    assert(receive(d) == atoi(argv[2]) && receive(d) == atoi(argv[3]));
    if (!classic) {
        /* The original MIDI UART firmware takes its warm-boot path after
           reset. Native CT3990 measurements retain register 09h=7Ch and
           the low register-05 bits; firmware 4.13 sets bit 1 on return.
           The other original ROMs leave them alone, except 4.16 sets 0/1.
           A second reset takes cold boot and reprograms the clock. */
        for (int value = 0; value < 8; value++) {
            send(d, 0x0e);
            send(d, 0x05);
            send(d, value);
            send(d, 0x0e);
            send(d, 0x09);
            send(d, 0x7c);
            send(d, 0x34);
            reset(d);
            send(d, 0x0f);
            send(d, 0x05);
            const int warm_bits = atoi(argv[3]) == 13 ? 2 : atoi(argv[3]) == 16 ? 3
                                                                                : 0;
            assert(receive(d) == (value | warm_bits | 0xf8));
            send(d, 0x0f);
            send(d, 0x09);
            assert(receive(d) == 0x7c);
            reset(d);
            send(d, 0x0f);
            send(d, 0x09);
            assert(receive(d) == 0xf8);
        }
        puts("PASS: measured X-bus control readback and MIDI warm-reset register retention");
        ct1741_mpu_write(d->modern, 1, 0xff);
        assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
        assert(!t.irq_mpu);
        run(d, 2000);
        ct1741_mpu_write(d->modern, 1, 0x3f);
        assert(ct1741_mpu_read(d->modern, 1) & 0x80); /* No fabricated UART ACK. */
        run(d, 10000);
        assert(t.irq_mpu);
        assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
        assert(!t.irq_mpu);
        t.midi_count = 0;
        for (unsigned i = 0; i < sizeof(note); i++) {
            int limit = 20000;
            while ((ct1741_mpu_read(d->modern, 1) & 0x40) && --limit)
                run(d, 1);
            assert(limit);
            ct1741_mpu_write(d->modern, 0, note[i]);
            assert(ct1741_mpu_read(d->modern, 1) & 0x40);
        }
        run(d, 10000);
        assert(t.midi_count == 3 && !memcmp(t.midi, note, 3));
        for (unsigned i = 0; i < sizeof(note); i++) {
            assert(midi_receive(d, note[i]));
            run(d, 3000);
            assert(t.irq_mpu);
            assert(ct1741_mpu_read(d->modern, 0) == note[i]);
            assert(!t.irq_mpu);
        }
        ct1741_mpu_write(d->modern, 1, 0xff);
        assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
        run(d, 2000);
        ct1741_mpu_write(d->modern, 1, 0x3f);
        run(d, 10000);
        assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
        puts("PASS: MPU reset, firmware ACK, TX/RX, busy latch, shared IRQ, mode re-entry");
        /* CT3990 measurements: leaving UART mode does not advertise an
           ACK, although raw host reads return FEh. A subsequent reset in
           command mode does advertise it. X-bus 02h mirrors status with
           low six bits high; the host output is a replaceable byte latch. */
        ct1741_mpu_write(d->modern, 1, 0xff);
        assert(ct1741_mpu_read(d->modern, 1) & 0x80);
        assert(!t.irq_mpu);
        assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
        run(d, 2000);
        for (int uart_mode = 0; uart_mode < 2; uart_mode++) {
            ct1741_mpu_write(d->modern, 1, 0xff);
            assert(!(ct1741_mpu_read(d->modern, 1) & 0x80));
            assert(t.irq_mpu);
            assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
            if (uart_mode) {
                ct1741_mpu_write(d->modern, 1, 0x3f);
                run(d, 10000);
                assert(ct1741_mpu_read(d->modern, 0) == 0xfe);
            }
            const uint8_t posted[] = { 0, 0x5a, 0xa5, 0xfe };
            for (unsigned i = 0; i < sizeof(posted); i++) {
                send(d, 0x0e);
                send(d, 2);
                send(d, posted[i]);
                send(d, 0x0f);
                send(d, 2);
                assert(receive(d) == 0x3f);
                assert(ct1741_mpu_read(d->modern, 0) == (uart_mode ? posted[i] : 0xfe));
                assert(!t.irq_mpu);
                assert(ct1741_mpu_read(d->modern, 0) == (uart_mode ? posted[i] : 0xfe));
                send(d, 0x0f);
                send(d, 2);
                assert(receive(d) == 0xbf);
            }
            send(d, 0x0e);
            send(d, 2);
            send(d, 0x5a);
            send(d, 0x0e);
            send(d, 2);
            send(d, 0xa5);
            assert(ct1741_mpu_read(d->modern, 0) == (uart_mode ? 0xa5 : 0xfe));
        }
        puts("PASS: measured MPU reset status, command-mode data, X-bus status and overwrite semantics");
    }
    ct1741_destroy(d->modern);
    ct1351_destroy(d->classic);
    puts("PASS: reset/version, IRQ, PCM, ADPCM, FIFO/stereo/auto-init/pause (SB16), ADC, DMA ID, MIDI TX/RX, warm reset");
    return 0;
}
