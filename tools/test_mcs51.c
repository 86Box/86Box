/* SPDX-License-Identifier: BSD-3-Clause
 * cc -Isrc/sound tools/test_mcs51.c src/sound/mcs51/mcs51.c -o test_mcs51
 * Runs instruction streams through the public code/XDATA/port interface.
 */
#ifdef NDEBUG
#    undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "mcs51/mcs51.h"

static uint8_t code[65536], results[256];
static int     pc, count, gate;
static uint8_t
read_code(void *p, uint16_t a)
{
    (void) p;
    return code[a];
}
static void
write_data(void *p, uint16_t a, uint8_t v)
{
    (void) p;
    (void) a;
    assert(count < 256);
    results[count++] = v;
}
static uint8_t
read_port(void *p, int n)
{
    (void) p;
    return n ? 0xff : (gate ? 0xff : 0xfe);
}
static void
emit(int a)
{
    code[pc++] = a;
}
static void
mov(int a, int v)
{
    emit(0x75);
    emit(a);
    emit(v);
}
static void
out(int direct)
{
    emit(0xe5);
    emit(direct);
    emit(0xf0);
}
static mcs51_t *
start(int is52)
{
    static const mcs51_callbacks_t cb = { .read_code = read_code, .write_xdata = write_data, .read_port = read_port };
    count = gate = 0;
    return is52 ? mcs51_create_8052(&cb) : mcs51_create(&cb);
}
static void
clear(void)
{
    memset(code, 0, sizeof(code));
    pc = 0;
}
static void
halt(void)
{
    emit(0x80);
    emit(0xfe);
}

int
main(void)
{
    for (int is52 = 0; is52 < 2; is52++) {
        clear();
        mov(0x40, 0x11);
        emit(0x78);
        emit(0xc0);
        emit(0x76);
        emit(0x5a);
        out(0x40);
        emit(0xe6);
        emit(0xf0);
        halt();
        mcs51_t *c = start(is52);
        mcs51_execute(c, 100);
        assert(count == 2 && results[0] == (is52 ? 0x11 : 0x5a) && results[1] == 0x5a);
        mcs51_destroy(c);
    }
    clear();
    mov(0xe0, 0x20);
    mov(0xf0, 0x10);
    emit(0xa4);
    out(0xd0);
    mov(0xe0, 0x80);
    emit(0xd3);
    emit(0x94);
    emit(0x7f);
    out(0xd0);
    halt();
    mcs51_t *c = start(1);
    mcs51_execute(c, 100);
    assert(count == 2 && (results[0] & 4) && (results[1] & 4));
    mcs51_destroy(c);

    /* Timer 2 auto-reload overflow must vector to 002Bh. The ISR clears
       TF2 and stops TR2 explicitly; neither is automatically cleared. */
    clear();
    emit(0x02);
    emit(0x01);
    emit(0x00);
    pc = 0x2b;
    mov(0xe0, 0x5a);
    emit(0xf0);
    mov(0xc8, 0);
    emit(0x32);
    pc = 0x100;
    mov(0xca, 0);
    mov(0xcb, 0xff);
    mov(0xcc, 0xfe);
    mov(0xcd, 0xff);
    mov(0xa8, 0xa0);
    mov(0xc8, 4);
    halt();
    c = start(1);
    mcs51_execute(c, 1000);
    assert(count == 1 && results[0] == 0x5a);
    mcs51_destroy(c);

    /* External T2 counter: three falling edges from FFFEh produce one
       overflow, reload 1234h, then increment to 1235h. */
    clear();
    mov(0xca, 0x34);
    mov(0xcb, 0x12);
    mov(0xcc, 0xfe);
    mov(0xcd, 0xff);
    mov(0xc8, 6);
    emit(0x30);
    emit(0x80);
    emit(0xfd);
    out(0xc8);
    out(0xcc);
    out(0xcd);
    halt();
    c = start(1);
    mcs51_execute(c, 100);
    for (int i = 0; i < 3; i++) {
        mcs51_set_irq_line(c, MCS51_T2_LINE, 1);
        mcs51_set_irq_line(c, MCS51_T2_LINE, 0);
    }
    gate = 1;
    mcs51_execute(c, 100);
    assert(count == 3 && (results[0] & 0x80) && results[1] == 0x35 && results[2] == 0x12);
    mcs51_destroy(c);

    clear();
    mov(0xcc, 0x34);
    mov(0xcd, 0x12);
    mov(0xc8, 9);
    emit(0x30);
    emit(0x80);
    emit(0xfd);
    out(0xc8);
    out(0xca);
    out(0xcb);
    halt();
    c = start(1);
    mcs51_execute(c, 100);
    mcs51_set_irq_line(c, MCS51_T2EX_LINE, 1);
    gate = 1;
    mcs51_execute(c, 100);
    assert(count == 3 && (results[0] & 0x40) && results[1] == 0x34 && results[2] == 0x12);
    mcs51_destroy(c);

    /* Interrupt entry/RETI preserve the return PC, not general registers.
       An ISR which pushes R0 after changing it must return the changed R0.
       Preserving it automatically would conceal stock CT1741 firmware bugs. */
    for (int save_first = 0; save_first < 2; save_first++) {
        clear();
        emit(0x02); /* LJMP 0100h */
        emit(0x01);
        emit(0x00);
        pc = 0x13; /* INT1 vector */
        if (save_first) {
            emit(0xc0); /* PUSH bank-0 R0 */
            emit(0x00);
        }
        mov(0x00, 5);
        if (!save_first) {
            emit(0xc0);
            emit(0x00);
        }
        emit(0xd0); /* POP bank-0 R0 */
        emit(0x00);
        emit(0x32); /* RETI */
        pc = 0x100;
        mov(0x00, 0);
        mov(0x88, 4); /* INT1 falling-edge mode */
        mov(0xa8, 0x84); /* EA + EX1 */
        emit(0x30); /* Wait for P0.0 */
        emit(0x80);
        emit(0xfd);
        out(0x00);
        halt();
        c = start(1);
        mcs51_execute(c, 100);
        mcs51_set_irq_line(c, MCS51_INT1_LINE, 1);
        mcs51_execute(c, 100);
        assert(count == 0);
        gate = 1;
        mcs51_execute(c, 100);
        assert(count == 1 && results[0] == (save_first ? 0 : 5));
        mcs51_destroy(c);
    }
    puts("PASS: 8031/8052 RAM, MUL/SUBB overflow, Timer 2 interrupt/reload/counter/capture, INT1 software register save");
}
