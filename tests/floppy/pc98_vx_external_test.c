/* Use the real PC-98 floppy controller and IMG back end for the VX's external pair. */
#define main pc98_floppy_base_main
#include "pc98_floppy_test.c"
#undef main

static int
tick_external(pc98_mb_t *b)
{
    pc_timer_t *next = NULL;
    pc_timer_t *timers[] = { &b->fdc->fdc->timer, &b->fdc->seek_irq_timer[0], &b->fdc->seek_irq_timer[1],
                            &drives[0].poll_time, &drives[0].seek_timer, &drives[0].ready_timer,
                            &drives[1].poll_time, &drives[1].seek_timer, &drives[1].ready_timer,
                            &drives[2].poll_time, &drives[2].seek_timer, &drives[2].ready_timer,
                            &drives[3].poll_time, &drives[3].seek_timer, &drives[3].ready_timer };
    for (unsigned i = 0; i < sizeof(timers) / sizeof(timers[0]); i++)
        if (timer_is_enabled(timers[i]) && (!next || TIMER_LESS_THAN(timers[i], next)))
            next = timers[i];
    if (!next)
        return 0;
    fire(next);
    return 1;
}

static void
external_pattern(uint8_t *data, unsigned size, unsigned unit, unsigned sector)
{
    for (unsigned i = 0; i < size; i++)
        data[i] = (uint8_t) (unit * 31 + sector * 7 + i);
}

static void
test_external_controls(void)
{
    pc98_mb_t b;
    fdc_t f;
    setup(&b, &f);
    b.fdc->model = b.model = PC98_MODEL_VX;
    pc98_fdc_set_switches(b.fdc, 0); /* Let BEh select the I/O bank. */
    for (unsigned unit = 2; unit < 4; unit++) {
        fdd_set_type(&drives[unit], pc98_floppy_type());
        drives[unit].empty = 0;
    }
    fdc_out(0xbe, 0, b.fdc); /* Internal 640KB mode, CAh identity. */
    fdc_out(0xcc, 0, b.fdc); /* Internal motors off; no external MTON pin. */
    CHECK(!drives[0].motoron && !drives[1].motoron);
    for (unsigned unit = 2; unit < 4; unit++) {
        CHECK(drives[unit].motoron);
        fire(&drives[unit].ready_timer);
        const uint8_t sense[] = { 4, unit };
        uint8_t res[7];
        command(&b, 0, sense, sizeof(sense));
        fire(&f.timer);
        CHECK(result(&b, 0, res) == 1 && (res[0] & 0x20));
        CHECK(f.rate == 0 && f.bit_rate == 500);
        CHECK(f.densel_polarity == 0); /* No mounted HD medium in this register-only case. */
        CHECK(fdc_in(0xcc, b.fdc) & PC98_FDC_SW_RDY);
        CHECK((fdc_in(0xcc, b.fdc) & (PC98_FDC_SW_TYP0 | PC98_FDC_SW_TYP1)) == PC98_FDC_SW_TYP0);
    }
    fdc_out(0x4be, 0x51, b.fdc); /* No external three-mode latch. */
    CHECK(fdc_in(0x4be, b.fdc) == 0);
    CHECK(!b.fdc->fdc_3mode_144[0] && !b.fdc->fdc_3mode_144[1]);
    fdc_out(0xcc, 0x80, b.fdc);
    fdc_out(0xcc, 0, b.fdc);
    CHECK(drives[2].motoron && drives[3].motoron);
    CHECK(!drives[0].motoron && !drives[1].motoron);
    CHECK((f.dor & 0xc0) == 0xc0);
    fire(&f.timer);
    b.fdc->model = b.model = PC98_MODEL_DA;
    fdd_set_motor_enable(&drives[2], 0);
    fdd_set_motor_enable(&drives[3], 0);
    pc98_fdc_motor_update(b.fdc);
    CHECK(!drives[2].motoron && !drives[3].motoron);
    for (unsigned unit = 0; unit < 4; unit++) {
        timer_disable(&drives[unit].poll_time);
        timer_disable(&drives[unit].ready_timer);
    }
    fifo_close(f.fifo_p);
}

static int
external_transfer(pc98_mb_t *b, unsigned unit, unsigned head, unsigned n, int write)
{
    const uint8_t cmd[] = { write ? 0x45 : 0x46, unit | (head << 2),
                             3, head, 2, n, 2, 0x1b, 0xff };
    uint8_t res[7] = { 0xff };
    dma_target = 2;
    dma_count = 0;
    dma_length = 128u << n;
    command(b, 1, cmd, sizeof(cmd));
    for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b->fdc) & 0xf0) != 0xd0; i++)
        if (!tick_external(b))
            break;
    const unsigned count = result(b, 1, res);
    const int ok = count == 7 && !(res[0] & 0xc0) && !res[1] && !res[2] && dma_count == dma_length;
    if (!ok)
        fprintf(stderr, "VX unit %u head %u %s: %u result bytes, ST0/ST1/ST2=%02x/%02x/%02x, DMA=%u\n",
                unit, head, write ? "write" : "read", count, res[0], res[1], res[2], (unsigned) dma_count);
    CHECK(ok);
    CHECK(!drq[2] && !drq[3]);
    return ok;
}

/* Four distinct containers expose a wrong unit selection as well as writes
 * leaking into the internal pair. Use the real ports, timers, FDC and IMG. */
static void
test_external_media(int turbo, int five_inch)
{
    printf("VX media: turbo=%d, 5.25-inch=%d\n", turbo, five_inch);
    fflush(stdout);
    const unsigned n = five_inch ? 2 : 3;
    const unsigned size = 128u << n;
    const unsigned sectors = five_inch ? 15 : 8;
    const unsigned total = (five_inch ? 80 : 77) * 2 * sectors;
    char names[4][64];
    uint8_t data[1024], expected[1024];
    unsigned written[4] = { 0 };
    for (unsigned unit = 0; unit < 4; unit++) {
        snprintf(names[unit], sizeof(names[unit]), "pc98-external-generated-%u.img", unit);
        int fd = open(names[unit], O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
        FILE *file = fd < 0 ? NULL : fdopen(fd, "wb");
        if (!file)
            fatal("Cannot create external test image %s\n", names[unit]);
        for (unsigned sector = 0; sector < total; sector++) {
            external_pattern(data, size, unit, sector);
            CHECK(fwrite(data, 1, size, file) == size);
        }
        CHECK(fclose(file) == 0);
    }
    pc98_mb_t b;
    fdc_t *f = calloc(1, sizeof(*f));
    if (!f)
        fatal("Cannot allocate external test FDC\n");
    setup(&b, f);
    b.fdc->model = b.model = PC98_MODEL_VX;
    pc98_fdc_set_switches(b.fdc, 0);
    const int drive_type = five_inch ? fdd_get_from_internal_name("525_2hd") : pc98_floppy_type();
    CHECK(drive_type != 0);
    for (unsigned unit = 0; unit < 4; unit++) {
        fdd_set_type(&drives[unit], drive_type);
        fdd_set_check_bpb(&drives[unit], 0);
        fdd_set_turbo(&drives[unit], turbo);
        d86f_setup(&drives[unit]);
        img_load(&drives[unit], names[unit]);
        drives[unit].empty = 0;
        fdd_do_seek(&drives[unit], 0);
    }
    select_bank(&b, 1);
    fdc_out(0x94, 0, b.fdc);
    const uint8_t specify[] = { 3, 0xef, 2 };
    command(&b, 1, specify, sizeof(specify));
    for (unsigned unit = 0; unit < 4; unit++) {
        const uint64_t deadline = tsc + 1000000;
        for (unsigned i = 0; i < 8000000 && tsc < deadline && !fdd_is_ready(&drives[unit]); i++)
            if (!tick_external(&b))
                break;
        CHECK(fdd_is_ready(&drives[unit]));
        const uint8_t seek[] = { 0x0f, unit, 3 }, sis[] = { 8 };
        uint8_t res[7];
        command(&b, 1, seek, sizeof(seek));
        fire(&b.fdc->seek_irq_timer[1]);
        command(&b, 1, sis, sizeof(sis));
        CHECK(result(&b, 1, res) == 2 && (res[0] & 3) == unit && res[1] == 3);
        CHECK(fdd_current_track(&drives[unit]) == 3);
        CHECK(fdd_getrpm(&drives[unit]) == 360);
        if (five_inch)
            CHECK(fdd_get_densel(&drives[unit]) == 1);
        for (unsigned head = 0; head < 2; head++) {
            memset(dma_bytes, 0, sizeof(dma_bytes));
            int readable = external_transfer(&b, unit, head, n, 0);
            external_pattern(expected, size, unit, (3 * 2 + head) * sectors + 1);
            CHECK(readable && !memcmp(dma_bytes, expected, size));
            if (unit < 2 || !readable)
                continue;
            for (unsigned i = 0; i < size; i++)
                dma_bytes[i] = (uint8_t) (0x90 ^ unit ^ head ^ i);
            if (external_transfer(&b, unit, head, n, 1))
                written[unit] |= 1u << head;
            memset(dma_bytes, 0, sizeof(dma_bytes));
            CHECK(external_transfer(&b, unit, head, n, 0));
            for (unsigned i = 0; i < size; i++)
                expected[i] = (uint8_t) (0x90 ^ unit ^ head ^ i);
            CHECK(!memcmp(dma_bytes, expected, size));
        }
        if (unit >= 2) {
            const uint8_t protected_write[] = { 0x45, unit, 3, 0, 2, n, 2, 0x1b, 0xff };
            drives[unit].writeprot = 1;
            memset(dma_bytes, 0x55, sizeof(dma_bytes));
            dma_count = 0;
            command(&b, 1, protected_write, sizeof(protected_write));
            for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b.fdc) & 0xf0) != 0xd0; i++)
                if (!tick_external(&b))
                    break;
            CHECK(result(&b, 1, res) == 7 && (res[0] & 0xc0) == 0x40 && (res[1] & 2));
            CHECK(dma_count == 0);
            drives[unit].writeprot = 0;
            drives[unit].empty = 1;
            const uint8_t read_id[] = { 0x4a, unit };
            command(&b, 1, read_id, sizeof(read_id));
            for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b.fdc) & 0xf0) != 0xd0; i++)
                if (!tick_external(&b))
                    break;
            CHECK(result(&b, 1, res) == 7 && (res[0] & 0x48) == 0x48);
            drives[unit].empty = 0;
        }
    }
    /* Exercise the generic DOR reset path with real mounted media. It used
     * to clear the external motor pins even after a successful command. */
    fdc_out(0x94, 0x80, b.fdc);
    fdc_out(0x94, 0, b.fdc);
    fire(&f->timer);
    for (unsigned unit = 0; unit < 4; unit++) {
        uint8_t res[7];
        const uint8_t home[] = { 7, unit }, seek[] = { 0x0f, unit, 3 }, sis[] = { 8 };
        command(&b, 1, home, sizeof(home));
        fire(&b.fdc->seek_irq_timer[1]);
        command(&b, 1, sis, sizeof(sis));
        CHECK(result(&b, 1, res) == 2 && res[1] == 0);
        CHECK(fdd_current_track(&drives[unit]) == 0);
        command(&b, 1, seek, sizeof(seek));
        fire(&b.fdc->seek_irq_timer[1]);
        command(&b, 1, sis, sizeof(sis));
        CHECK(result(&b, 1, res) == 2 && res[1] == 3);
        for (unsigned head = 0; head < 2; head++) {
            const uint8_t id[] = { 0x4a, unit | (head << 2) };
            command(&b, 1, id, sizeof(id));
            for (unsigned i = 0; i < 1000000 && (fdc_in(0x90, b.fdc) & 0xf0) != 0xd0; i++)
                if (!tick_external(&b))
                    break;
            CHECK(result(&b, 1, res) == 7 && !(res[0] & 0xc0) && !res[1] && !res[2]);
            CHECK(res[3] == 3 && res[4] == head && res[5] >= 1 && res[5] <= sectors && res[6] == n);
            CHECK(external_transfer(&b, unit, head, n, 0));
            external_pattern(expected, size, unit, (3 * 2 + head) * sectors + 1);
            if (unit >= 2)
                for (unsigned i = 0; i < size; i++)
                    expected[i] = (uint8_t) (0x90 ^ unit ^ head ^ i);
            CHECK(!memcmp(dma_bytes, expected, size));
        }
    }
    for (unsigned unit = 0; unit < 4; unit++) {
        CHECK(written[unit] == (unit < 2 ? 0u : 3u));
        img_close(&drives[unit]);
        FILE *file = fopen(names[unit], "rb");
        CHECK(file != NULL);
        if (file) {
            for (unsigned sector = 0; sector < total; sector++) {
                external_pattern(expected, size, unit, sector);
                for (unsigned head = 0; head < 2; head++)
                    if ((written[unit] & (1u << head)) && sector == (3 * 2 + head) * sectors + 1)
                        for (unsigned i = 0; i < size; i++)
                            expected[i] = (uint8_t) (0x90 ^ unit ^ head ^ i);
                CHECK(fread(data, 1, size, file) == size && !memcmp(data, expected, size));
            }
            CHECK(fgetc(file) == EOF && !ferror(file));
            CHECK(fclose(file) == 0);
        }
        CHECK(unlink(names[unit]) == 0);
        timer_disable(&drives[unit].poll_time);
        timer_disable(&drives[unit].seek_timer);
        timer_disable(&drives[unit].ready_timer);
        d86f_destroy(&drives[unit]);
    }
    fifo_close(f->fifo_p);
    free(f);
}

int
main(void)
{
    test_external_controls();
    for (int turbo = 0; turbo < 2; turbo++)
        for (int five_inch = 0; five_inch < 2; five_inch++)
            test_external_media(turbo, five_inch);

    printf("PC-9801VX external floppy: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}
