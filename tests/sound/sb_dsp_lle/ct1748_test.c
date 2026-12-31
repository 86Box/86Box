/* SPDX-License-Identifier: BSD-3-Clause
 * Replay CT3990 measurements directly and through unmodified DSP firmware.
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
#include "ct1748.h"
#include "ct1748_exec.h"
#include "fixtures/ct3990-csp.h"
#include "fixtures/ct3990-csp-alias.h"
#include "fixtures/ct3990-csp-windows.h"

typedef struct bus_t {
    ct1748_t *csp;
    ct1741_t *dsp;
} bus_t;

static void
send(bus_t *b, uint8_t data)
{
    int timeout = 20000;
    while ((ct1741_host_read(b->dsp, 0x0c) & 0x80) && --timeout)
        ct1741_run(b->dsp, 1);
    assert(timeout);
    ct1741_host_write(b->dsp, 0x0c, data);
    ct1741_run(b->dsp, 400);
}

static uint8_t
receive(bus_t *b)
{
    int timeout = 20000;
    while (!(ct1741_host_read(b->dsp, 0x0e) & 0x80) && --timeout)
        ct1741_run(b->dsp, 1);
    assert(timeout);
    return ct1741_host_read(b->dsp, 0x0a);
}

static void
reset(bus_t *b)
{
    ct1741_host_write(b->dsp, 6, 1);
    ct1741_run(b->dsp, 10);
    ct1741_host_write(b->dsp, 6, 0);
    assert(receive(b) == 0xaa);
}

static uint8_t
read_reg(bus_t *b, uint8_t addr)
{
    if (!b->dsp)
        return ct1748_read(b->csp, addr);
    send(b, 0x0f);
    send(b, addr);
    return receive(b);
}

static void
write_reg(bus_t *b, uint8_t addr, uint8_t data)
{
    if (!b->dsp) {
        ct1748_write(b->csp, addr, data);
        return;
    }
    send(b, 0x0e);
    send(b, addr);
    send(b, data);
}

static void
mode(bus_t *b, uint8_t value)
{
    if (!b->dsp) {
        ct1748_write(b->csp, 0x82, value);
        return;
    }
    send(b, 4);
    send(b, value);
}

static void
write_ram(bus_t *b, const uint8_t *data, unsigned length)
{
    mode(b, 0xfc);
    mode(b, 0xfa);
    for (unsigned i = 0; i < length; i++)
        write_reg(b, 0x83, data[i]);
}

static void
read_ram(bus_t *b, uint8_t *data, unsigned length)
{
    mode(b, 0xfc);
    mode(b, 0xf9);
    for (unsigned i = 0; i < length; i++)
        data[i] = read_reg(b, 0x83);
}

static void
memory_executor_bridge(bus_t *b)
{
    /* The immediate_1234 and immediate_aaaa programs and their expected
       mailbox reads were measured on the CT3990. Exercise the device RAM
       interface before handing the retrieved bytes to the diagnostic core. */
    const uint32_t words[] = {
        0x88000200, 0x88000040, 0x88000080, 0x880000c0,
        0x88000100, 0x88000140, 0x88000180, 0x880001c0,
        0xc5636808, 0x742b1234, 0x62808088, 0x880002c0
    };
    const unsigned sources[] = { 5, 4, 7, 6, 1, 0, 3, 2 };
    const uint8_t expected[] = { 0x34, 0x34, 0xaa };
    uint8_t original[sizeof(words)], replacement[sizeof(words)], captured[sizeof(words)];
    void *executors[3];
    unsigned sums[2] = { 0, 0 };

    for (unsigned i = 0; i < sizeof(words); i++) {
        const unsigned shift = (i % 4) * 8;
        const uint32_t old_word = words[i / 4];
        const uint32_t new_word = i / 4 == 9 ? 0x742baaaa : old_word;
        uint8_t old_byte = 0, new_byte = 0;
        for (unsigned bit = 0; bit < 8; bit++) {
            old_byte |= ((old_word >> (shift + sources[bit])) & 1) << bit;
            new_byte |= ((new_word >> (shift + sources[bit])) & 1) << bit;
        }
        original[i] = old_byte;
        replacement[i] = new_byte;
        sums[0] += old_byte;
        sums[1] += new_byte;
    }
    assert(sums[0] == 1700 && sums[1] == 1721);

    write_ram(b, original, sizeof(original));
    read_ram(b, captured, sizeof(captured));
    assert(!memcmp(captured, original, sizeof(original)));
    executors[0] = ct1748_exec_create_encoded(captured, sizeof(captured), 0, 0, 2);
    assert(executors[0]);

    /* Three bytes do not commit the changed word. */
    mode(b, 0xfc);
    mode(b, 0xfa);
    for (unsigned i = 0; i < 9 * 4 + 3; i++)
        write_reg(b, 0x83, replacement[i]);
    read_ram(b, captured, sizeof(captured));
    assert(!memcmp(captured, original, sizeof(original)));
    executors[1] = ct1748_exec_create_encoded(captured, sizeof(captured), 0, 0, 2);
    assert(executors[1]);

    /* A fourth byte commits the replacement word. */
    mode(b, 0xfc);
    mode(b, 0xfa);
    for (unsigned i = 0; i < 10 * 4; i++)
        write_reg(b, 0x83, replacement[i]);
    read_ram(b, captured, sizeof(captured));
    assert(!memcmp(captured, replacement, sizeof(replacement)));
    executors[2] = ct1748_exec_create_encoded(captured, sizeof(captured), 0, 0, 2);
    assert(executors[2]);
    memset(captured, 0x5a, sizeof(captured));

    for (unsigned i = 0; i < 3; i++) {
        assert(!ct1748_exec_run(executors[i], 10000));
        for (unsigned read = 0; read < 4; read++) {
            uint8_t value = 0;
            assert(!ct1748_exec_host_read(executors[i], &value, 10000));
            assert(value == expected[i]);
        }
        ct1748_exec_destroy(executors[i]);
    }
    mode(b, 0xfc);
    mode(b, 0);
}

static void
write_csp_pair(bus_t *b, uint8_t data, uint8_t command)
{
    if (b->dsp) {
        send(b, 5);
        send(b, data);
        send(b, command);
    } else {
        write_reg(b, 0x80, data);
        write_reg(b, 0x81, command);
    }
}

static void
windows_nt_memory_probe(bus_t *b)
{
    /* Original CSPMANNT.SYS (AWENTPNP.EXE), ImageBase 10000h, 107A1h:
       interleave held-address reads with advancing writes, compare the
       complemented word, restore it, then compare the original word.
       SHA256 f5fa3102b8586e69cd607e77fdf66d766da4227d0595e327ff185ef0e043b190.
       This checks the driver's memory-presence probe, not CSP execution. */
    uint8_t saved[4], got[4];
    write_ram(b, windows_nt_before, sizeof(windows_nt_before));
    write_csp_pair(b, 0, 0);
    mode(b, 0xfc);
    mode(b, 0xfa);
    for (unsigned i = 0; i < sizeof(saved); i++) {
        const uint8_t data = read_reg(b, 0x83);
        saved[i] = data;
        assert(data == windows_nt_before[i]);
        write_reg(b, 0x83, data ^ 0xff);
    }
    read_ram(b, got, sizeof(got));
    assert(!memcmp(got, windows_nt_complement, sizeof(got)));
    write_ram(b, saved, sizeof(saved));
    read_ram(b, got, sizeof(got));
    assert(!memcmp(saved, got, sizeof(saved)));

    /* Earlier CSP.SYS 1.09.06, offset CA4h, uses FC mode for a single-byte
       complement test. That exact probe also fails on the physical CT3990:
       all three reads are zero. Do not alter hardware behavior to make the
       old probe succeed. This does not cover every Win3.x driver revision. */
    write_csp_pair(b, 0, 0);
    mode(b, 0xfc);
    const uint8_t data = read_reg(b, 0x83);
    assert(data == windows_early_reads[0]);
    write_reg(b, 0x83, data ^ 0xff);
    assert(read_reg(b, 0x83) == windows_early_reads[1]);
    write_reg(b, 0x83, data);
    assert(read_reg(b, 0x83) == windows_early_reads[2]);
    mode(b, 0);
}

static void
replay(bus_t *b)
{
    uint8_t pattern[2048], got[4096];
    mode(b, 0);
    assert(read_reg(b, 0x82) == 0x10);
    mode(b, 0xc0);
    assert(read_reg(b, 0x82) == 0x10);
    for (unsigned test = 0; test < 2; test++) {
        for (unsigned i = 0; i < sizeof(pattern); i++)
            pattern[i] = (i * 37) ^ (i >> 3) ^ (test ? 0xa5 : 0x5a);
        write_ram(b, pattern, sizeof(pattern));
        read_ram(b, got, sizeof(got));
        assert(!memcmp(pattern, got, sizeof(pattern)));
        assert(!memcmp(pattern, got + 2048, sizeof(pattern)));
    }
    for (unsigned m = 0; m < sizeof(read_traces) / sizeof(read_traces[0]); m++) {
        mode(b, 0xfc);
        mode(b, read_traces[m].mode);
        for (unsigned i = 0; i < sizeof(read_traces[m].data); i++)
            assert(read_reg(b, 0x83) == read_traces[m].data[i]);
    }
    for (unsigned m = 0; m < sizeof(write_traces) / sizeof(write_traces[0]); m++) {
        write_ram(b, pattern, sizeof(pattern));
        mode(b, 0xfc);
        mode(b, write_traces[m].mode);
        for (unsigned i = 0; i < 16; i++)
            write_reg(b, 0x83, 0x30 + i);
        read_ram(b, got, 20);
        assert(!memcmp(got, write_traces[m].data, 20));
    }
    for (unsigned n = 0; n < sizeof(partial_traces) / sizeof(partial_traces[0]); n++) {
        write_ram(b, pattern, 16);
        mode(b, 0xfc);
        mode(b, 0xfa);
        for (unsigned i = 0; i < partial_traces[n].writes; i++)
            write_reg(b, 0x83, 0x50 + i);
        read_ram(b, got, 16);
        assert(!memcmp(got, partial_traces[n].data, 16));
    }
    for (unsigned m = 0; m < sizeof(upload_write_traces) / sizeof(upload_write_traces[0]); m++) {
        write_ram(b, pattern, sizeof(pattern));
        mode(b, 0xfc);
        mode(b, upload_write_traces[m].mode);
        for (unsigned i = 0; i < 16; i++)
            write_reg(b, 0x83, 0x30 + i);
        read_ram(b, got, 16);
        assert(!memcmp(got, upload_write_traces[m].data, 16));
    }
    for (unsigned n = 0; n < sizeof(transition_traces) / sizeof(transition_traces[0]); n++) {
        write_ram(b, pattern, 16);
        mode(b, 0xfc);
        mode(b, 0xfa);
        for (unsigned i = 0; i < 3; i++)
            write_reg(b, 0x83, 0x50 + i);
        mode(b, 0xf9);
        for (unsigned i = 0; i < transition_traces[n].reads; i++)
            assert(read_reg(b, 0x83) == transition_traces[n].read_data[i]);
        mode(b, 0xfa);
        for (unsigned i = 0; i < 3; i++)
            write_reg(b, 0x83, 0x60 + i);
        read_ram(b, got, 16);
        assert(!memcmp(got, transition_traces[n].memory, 16));
    }
    write_ram(b, pattern, 16);
    mode(b, 0xfc);
    mode(b, 0xfa);
    for (unsigned i = 0; i < 3; i++)
        write_reg(b, 0x83, 0x50 + i);
    mode(b, 0xfc);
    mode(b, 0xfa);
    write_reg(b, 0x83, 0x60);
    read_ram(b, got, 16);
    assert(!memcmp(got, reset_partial_trace, 16));
    write_ram(b, pattern, sizeof(pattern));
    if (b->dsp)
        reset(b);
    read_ram(b, got, sizeof(pattern));
    assert(!memcmp(pattern, got, sizeof(pattern)));
    for (unsigned t = 0; t < sizeof(alias_traces) / sizeof(alias_traces[0]); t++) {
        write_ram(b, pattern, 16);
        mode(b, 0xfc);
        mode(b, alias_traces[t].mode);
        for (unsigned i = 0; i < 4; i++) {
            assert(read_reg(b, 0x81) == alias_traces[t].triples[i][0]);
            assert(read_reg(b, 0x82) == alias_traces[t].triples[i][1]);
            assert(read_reg(b, 0x83) == alias_traces[t].triples[i][2]);
        }
    }
    for (unsigned t = 0; t < sizeof(peek_traces) / sizeof(peek_traces[0]); t++) {
        write_ram(b, pattern, 16);
        mode(b, 0xfc);
        mode(b, 0xfa);
        for (unsigned i = 0; i < peek_traces[t].writes; i++)
            write_reg(b, 0x83, 0x50 + i);
        assert(read_reg(b, 0x81) == peek_traces[t].before_reset[0]);
        assert(read_reg(b, 0x82) == peek_traces[t].before_reset[1]);
        mode(b, 0xfc);
        assert(read_reg(b, 0x81) == peek_traces[t].after_reset[0]);
        assert(read_reg(b, 0x82) == peek_traces[t].after_reset[1]);
        assert(read_reg(b, 0x83) == peek_traces[t].read83);
        assert(read_reg(b, 0x81) == peek_traces[t].after_read[0]);
        assert(read_reg(b, 0x82) == peek_traces[t].after_read[1]);
    }
    windows_nt_memory_probe(b);
    mode(b, 0xfc);
    mode(b, 0);
    /* Unsupported signal processing must not acknowledge a successful load. */
    assert(read_reg(b, 0x80) == 0xff);
    assert(read_reg(b, 0x81) == 0x10);
    memory_executor_bridge(b);
}

int
main(int argc, char **argv)
{
    bus_t b = { 0 };
    assert(argc == 1 || argc == 4 || argc == 5 || argc == 7);
    if (argc == 1) {
        b.csp = ct1748_create();
        assert(b.csp);
    } else {
        uint8_t rom[8192];
        FILE   *f = fopen(argv[1], "rb");
        assert(f && fread(rom, 1, sizeof(rom), f) == sizeof(rom));
        assert(fgetc(f) == EOF);
        fclose(f);
        b.dsp = ct1741_create(rom, NULL);
        assert(b.dsp);
        reset(&b);
        send(&b, 0xe1);
        assert(receive(&b) == atoi(argv[2]));
        assert(receive(&b) == atoi(argv[3]));
        assert(read_reg(&b, 0x82) == 0xff);
        ct1741_set_csp_enabled(b.dsp, 1);
    }
    replay(&b);
    if (b.dsp) {
        if (argc >= 5) {
            uint8_t code[8192], got[8192];
            FILE   *f = fopen(argv[4], "rb");
            assert(f);
            const size_t length = fread(code, 1, sizeof(code), f);
            assert(fgetc(f) == EOF && length >= 8 && length <= 2048 && !(length & 3));
            fclose(f);
            unsigned sum = 0;
            for (unsigned i = 0; i < length - 4; i++)
                sum += code[i];
            assert((sum & 0xffff) == (unsigned) (code[length - 4] | (code[length - 3] << 8)));
            send(&b, 1);
            assert(receive(&b) == 0);
            send(&b, (length - 1) & 0xff);
            send(&b, (length - 1) >> 8);
            for (unsigned i = 0; i < length; i++)
                send(&b, code[i]);
            assert(receive(&b) == 0xff);
            send(&b, 9);
            assert(receive(&b) == code[length - 2]);
            assert(receive(&b) == code[length - 1]);
            read_ram(&b, got, length - 4);
            assert(!memcmp(got, code, length - 4));
            if (argc == 7) {
                char *end = NULL;
                const unsigned long expected_pc = strtoul(argv[5], &end, 0);
                assert(end != argv[5] && *end == '\0' && expected_pc < 512);
                void *exec = ct1748_exec_create_encoded(got, length - 4, 0, 0, 0);
                assert(exec);
                assert(ct1748_exec_run(exec, 10000));
                assert(ct1748_exec_pc(exec) == expected_pc);
                assert(!strcmp(ct1748_exec_error(exec), argv[6]));
                ct1748_exec_destroy(exec);
                puts("PASS: device RAM readback reaches the expected diagnostic stop");
            }
            mode(&b, 0xfc);
            mode(&b, 0);
            puts("PASS: original CSP packet transport/checksum/program-ID and code-window readback; execution remains unsupported");
        }
        send(&b, 1);
        assert(receive(&b) == 0);
        send(&b, 7); /* Four code bytes + checksum + program ID. */
        send(&b, 0);
        for (unsigned i = 0; i < 6; i++)
            send(&b, 0);
        assert(receive(&b) == 0xff); /* No simulated CSP execution. */
        send(&b, 0);
        send(&b, 0);
        ct1741_set_csp_enabled(b.dsp, 0);
        assert(read_reg(&b, 0x82) == 0xff);
        ct1741_destroy(b.dsp);
    }
    ct1748_destroy(b.csp);
    puts("PASS: CT3990 memory traces, 32-bit commits, mode transitions, 2 KiB wrap, reset retention, absent/unsupported CSP");
    return 0;
}
