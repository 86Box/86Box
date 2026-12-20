/* Exercise production PC-98 keyboard, mouse, PIC and printer with host services mocked. */
#include "../../src/machine/m_pc98.c"
#include "../../src/device/keyboard_pc98x1.c"
#include "../../src/pic.c"
#include "../pc98_pic_stubs.h"

static unsigned checks, failures;
#define CHECK(expr)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                                \
        }                                                              \
    } while (0)

uint64_t              TIMER_USEC = 1ULL << 32, tsc, timer_target;
double                cpuclock;
CPU                  *cpu_s;
int                   mouse_type = MOUSE_TYPE_INTERNAL, mouse_input_mode, mouse_capture = 1;
int                   video_fullscreen, fullscreen_ui_visible, mouse_automation;
void keyboard_update_states(UNUSED(uint8_t cl), UNUSED(uint8_t nl), UNUSED(uint8_t sl), UNUSED(uint8_t kl)) {}
int                   keyboard_repeat_mode = KEYBOARD_REPEAT_EMULATED;
static int            host_x, host_y, host_buttons, coord_polls;
static unsigned       irqs, irq_withdrawals;
int                   jumpered_internal_ecp_dma = -1;
static unsigned       io_installs, printed;
static uint8_t        printed_bytes[16];
static int            printer_busy;
static const device_t host_printer_device = { .name = "Test Printer" };
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "%s\n", fmt);
    abort();
}

/* This fixture drives host events and device ticks on the same thread. */
int
thread_wait_mutex(UNUSED(mutex_t *mutex))
{
    return 0;
}

int
thread_release_mutex(UNUSED(mutex_t *mutex))
{
    return 0;
}

void
keyboard_repeat_host_start(uint32_t *last_ms)
{
    *last_ms = 0;
}

int
keyboard_repeat_host_due(UNUSED(uint32_t *last_ms), UNUSED(uint32_t interval_us))
{
    return 1;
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
void
timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start ? TIMER_ENABLED : 0;
}
void
timer_stop(pc_timer_t *timer)
{
    timer_disable(timer);
}

void
serial_setup(UNUSED(serial_t *dev), UNUSED(uint16_t addr), UNUSED(uint8_t irq))
{
}

void
fdc_set_irq(UNUSED(fdc_t *fdc), UNUSED(int irq))
{
}

void
fdc_set_dma_ch(UNUSED(fdc_t *fdc), UNUSED(int dma_ch))
{
}

int
device_get_instance(void)
{
    return 1;
}
int
machine_has_bus(int index, uint64_t bus)
{
    (void) index;
    (void) bus;
    return 0;
}
int machine;
void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *),
              uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
              void (*outb)(uint16_t, uint8_t, void *),
              void (*outw)(uint16_t, uint16_t, void *),
              void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) base;
    (void) size;
    (void) inb;
    (void) inw;
    (void) inl;
    (void) outb;
    (void) outw;
    (void) outl;
    (void) priv;
    io_installs++;
}
void
io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *),
                 uint16_t (*inw)(uint16_t, void *), uint32_t (*inl)(uint16_t, void *),
                 void (*outb)(uint16_t, uint8_t, void *),
                 void (*outw)(uint16_t, uint16_t, void *),
                 void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) base;
    (void) size;
    (void) inb;
    (void) inw;
    (void) inl;
    (void) outb;
    (void) outw;
    (void) outl;
    (void) priv;
}
void
dma_set_drq(int ch, int state)
{
    (void) ch;
    (void) state;
}
int
dma_channel_read(int ch)
{
    (void) ch;
    return DMA_NODATA;
}
int
dma_channel_write(int ch, uint16_t value)
{
    (void) ch;
    (void) value;
    return DMA_NODATA;
}
const device_t *
char_get_device(const int id)
{
    (void) id;
    return &host_printer_device;
}
static size_t
host_printer_write(uint8_t *buf, size_t length, void *priv)
{
    (void) priv;
    for (size_t i = 0; i < length; i++)
        printed_bytes[printed++] = buf[i];
    return length;
}
static uint32_t
host_printer_status(void *priv)
{
    (void) priv;
    return CHAR_LPT_ERROR | CHAR_LPT_SELECT | CHAR_LPT_ACK | (printer_busy ? CHAR_LPT_BUSY : 0);
}
void *
char_init(char_port_t *port, const device_t *device, int instance)
{
    (void) device;
    (void) instance;
    port->attached       = 1;
    port->chardev.flags  = CHAR_LPT_USESTROBE;
    port->chardev.write  = host_printer_write;
    port->chardev.status = host_printer_status;
    port->chardev.priv   = port;
    return port;
}
void
char_update_status(char_port_t *port)
{
    (void) port;
}
void *
device_add_inst(const device_t *device, int instance)
{
    (void) device;
    (void) instance;
    return NULL;
}
static void
irq_notification(uint16_t mask, int set, void *priv)
{
    (void) priv;
    if (set && (mask & (1u << 13)))
        irqs++;
    if (!set && (mask & (1u << 13)))
        irq_withdrawals++;
}
static void
test_update_pending(void)
{
}
int acpi_rtc_status;
void
smi_raise(void)
{
}
int
mouse_get_buttons_ex(void)
{
    return host_buttons;
}
void
mouse_subtract_coords(int *x, int *y, int *ox, int *oy,
                      int min, int max, int invert, int abs)
{
    (void) ox;
    (void) oy;
    (void) min;
    (void) max;
    (void) invert;
    (void) abs;
    *x     = host_x;
    *y     = host_y;
    host_x = host_y = 0;
    coord_polls++;
}
void
postcard_pc98_diag_write(uint8_t value)
{
    (void) value;
}
int sound_card_current[SOUND_CARD_MAX];
void
cpu_bus_stall(int clocks)
{
    (void) clocks;
}
void
mem_mapping_enable(mem_mapping_t *map)
{
    map->enable = 1;
}
void
mem_mapping_disable(mem_mapping_t *map)
{
    map->enable = 0;
}
void
mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size)
{
    map->enable = 1;
    map->base   = base;
    map->size   = size;
}
void
pc9801_video_set_cg_backup(void *priv, int select)
{
    (void) priv;
    (void) select;
}

static uint8_t
read_nibble(pc98_mb_t *d, uint8_t select)
{
    ppi_mouse_out(0x7fdd, select, d);
    return ppi_mouse_in(0x7fd9, d);
}

static void
check_keyboard_byte(pc98_kbd_t *board, uint8_t expected)
{
    CHECK(pc98_kbd_in(0x43, board) & I8251_ST_RXRDY);
    CHECK(pc98_kbd_in(0x41, board) == expected);
    CHECK(!(pc98_kbd_in(0x43, board) & I8251_ST_RXRDY));
}

static void
advance_keyboard(pc98_kbd_t *board, unsigned ticks)
{
    for (unsigned i = 0; i < ticks; i++)
        pc98_kbd_tick(board);
}

static void
test_keyboard(void)
{
    const unsigned first_repeat = PC98_KBD_TICKS(500u);
    const unsigned repeat_rate  = PC98_KBD_TICKS(60u);
    pc98_kbd_t     board        = { 0 };

    device_t uart = i8251_device;
    uart.local = 0xff;
    board.usart_kbd = uart.init(&uart);
    i8251_set_status_callbacks(board.usart_kbd, &board, pc98_kbd_rxrdy, NULL, NULL);
    const serial_device_t keyboard = {
        .control_callback = pc98_kbd_control,
        .dev_write = pc98_kbd_dev_write,
        .priv = &board
    };
    serial_endpoint_attach_device(i8251_endpoint(board.usart_kbd), &keyboard);
    pc98_kbd_clear(&board);
    pc98_kbd_out(0x43, 0x5e, &board);
    pc98_kbd_out(0x43, 0x16, &board);

    /* #9763: leave the make unread while the game masks IRQ1. The release
     * is still in the keyboard FIFO when the keyboard is reset. */
    pc98_keyboard_host(0x01, 1, &board); /* Esc is PC-98 code 00h. */
    advance_keyboard(&board, 1);
    pc98_keyboard_host(0x01, 0, &board);
    advance_keyboard(&board, 10);
    CHECK((pic.irr & 2) && board.kbd_count == 1);
    pc98_kbd_out(0x43, 0x3a, &board); /* VX BIOS keyboard reset sequence. */
    pc98_kbd_out(0x43, 0x32, &board);
    pc98_kbd_out(0x43, 0x16, &board);
    advance_keyboard(&board, 2);
    CHECK(!(pic.irr & 2));
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    /* A key still held through reset must be reported exactly once. */
    pc98_keyboard_host(0x1c, 1, &board);
    advance_keyboard(&board, 1);
    pc98_kbd_dev_write(NULL, &board, 0xff);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1c);
    pc98_keyboard_host(0x1c, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9c);
    advance_keyboard(&board, 1);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    pc98_keyboard_host(0x14b, 1, &board);
    pc98_keyboard_host(0x14b, 1, &board); /* Host repeat must not toggle the VX BIOS bitmap. */
    advance_keyboard(&board, 1);
    CHECK(pic.irr & 2);
    check_keyboard_byte(&board, 0x3b);
    CHECK(!(pic.irr & 2));
    advance_keyboard(&board, first_repeat - 2);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, repeat_rate - 1);
    check_keyboard_byte(&board, 0xbb);
    pc98_keyboard_host(0x14b, 0, &board); /* Release during a queued repeat. */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);
    advance_keyboard(&board, first_repeat);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    pc98_keyboard_host(0x14b, 1, &board);
    pc98_keyboard_host(0x14d, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3b);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x3c);
    pc98_keyboard_host(0x14d, 0, &board);
    advance_keyboard(&board, first_repeat);
    check_keyboard_byte(&board, 0xbc); /* The preceding Left key never resumes repeating. */
    advance_keyboard(&board, repeat_rate);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    pc98_keyboard_host(0x14b, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xbb);

    board.host_keyboard_layout = PC98_HOST_KEYS_US_PC98;
    pc98_kbd_out(0x43, 0x12, &board); /* Receiver disabled. */
    pc98_keyboard_host(0x1c, 1, &board);
    pc98_keyboard_host(0x11c, 1, &board); /* Keypad and main Enter share one code. */
    pc98_keyboard_host(0x11c, 0, &board);
    advance_keyboard(&board, first_repeat * 2);
    CHECK(board.kbd_count == 1); /* Pausing RX does not accumulate repeats. */
    pc98_kbd_out(0x43, 0x16, &board);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1c);
    pc98_keyboard_host(0x1c, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9c);

    /* A US-layout symbol can move to another guest scan code when the
     * physical Shift key changes while the symbol is held. */
    pc98_keyboard_host(0x03, 1, &board); /* 2 */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x02);
    pc98_keyboard_host(0x2a, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    advance_keyboard(&board, first_repeat - 2);
    check_keyboard_byte(&board, 0x82);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x1a); /* @ */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    pc98_keyboard_host(0x03, 0, &board);
    pc98_keyboard_host(0x2a, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x9a);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    /* PC-9801-119 keys: VF5 always; right Shift apart and the Windows and
     * Application keys only on a 486 board after command 95h mode 3. */
    board.host_keyboard_layout = PC98_HOST_KEYS_NATIVE;
    pc98_keyboard_host(0x5d, 1, &board); /* F13 / VF5 */
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x56);
    pc98_keyboard_host(0x5d, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xd6);
    pc98_kbd_dev_write(NULL, &board, 0x95); /* VX: no 9xh commands at all */
    advance_keyboard(&board, 1);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));
    pc98_keyboard_host(0x15b, 1, &board);
    pc98_keyboard_host(0x15b, 0, &board);
    pc98_keyboard_host(0x036, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70); /* Windows key dropped, right Shift is Shift */
    pc98_keyboard_host(0x036, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    board.is_486 = 1;
    board.is_119 = 1;
    pc98_kbd_dev_write(NULL, &board, 0x95);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_kbd_dev_write(NULL, &board, 0x03);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_keyboard_host(0x15b, 1, &board);
    pc98_keyboard_host(0x15c, 1, &board);
    pc98_keyboard_host(0x15d, 1, &board);
    pc98_keyboard_host(0x036, 1, &board);
    pc98_keyboard_host(0x02a, 1, &board);
    static const uint8_t mode3[] = { 0x77, 0x78, 0x79, 0x7d, 0x70, 0xf7, 0xf8, 0xf9, 0xfd, 0xf0 };
    for (size_t i = 0; i < sizeof(mode3); i++) {
        if (i == 5) {
            pc98_keyboard_host(0x15b, 0, &board);
            pc98_keyboard_host(0x15c, 0, &board);
            pc98_keyboard_host(0x15d, 0, &board);
            pc98_keyboard_host(0x036, 0, &board);
            pc98_keyboard_host(0x02a, 0, &board);
        }
        advance_keyboard(&board, 1);
        check_keyboard_byte(&board, mode3[i]);
    }
    advance_keyboard(&board, first_repeat); /* None of them repeats. */
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    pc98_kbd_dev_write(NULL, &board, 0x95); /* Mode 1, the Windows 95 default */
    pc98_kbd_dev_write(NULL, &board, 0x01);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_keyboard_host(0x15d, 1, &board);
    pc98_keyboard_host(0x15d, 0, &board);
    pc98_keyboard_host(0x036, 1, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0x70);
    pc98_keyboard_host(0x036, 0, &board);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xf0);

    /* A keyboard reset returns to mode 0. */
    pc98_kbd_dev_write(NULL, &board, 0x95);
    pc98_kbd_dev_write(NULL, &board, 0x03);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    advance_keyboard(&board, 1);
    check_keyboard_byte(&board, 0xfa);
    pc98_kbd_dev_write(NULL, &board, 0xff);
    pc98_keyboard_host(0x15c, 1, &board);
    pc98_keyboard_host(0x15c, 0, &board);
    advance_keyboard(&board, 2);
    CHECK(!(pc98_kbd_in(0x43, &board) & I8251_ST_RXRDY));

    uart.close(board.usart_kbd);
    free(board.kbd_fifo);
}

static void
test_soft_keyboard(void)
{
    pc98_kbd_t board;
    memset(&board, 0, sizeof(board));
    memset(board.host_code, 0xff, sizeof(board.host_code));
    memset(board.soft_code, 0xff, sizeof(board.soft_code));
    board.kbd_repeat_scan     = 0xffff;
    board.kbd_repeat_delay_ms = 500;
    board.kbd_repeat_rate_ms  = 60;
    board.kbd_generation      = 42;
    board.host_keyboard_layout = PC98_HOST_KEYS_US_PC98;

    device_t uart = i8251_device;
    uart.local    = 0xff;
    board.usart_kbd = uart.init(&uart);
    i8251_set_status_callbacks(board.usart_kbd, &board, pc98_kbd_rxrdy, NULL, NULL);
    const serial_device_t kbd_sd = {
        .control_callback = pc98_kbd_control,
        .dev_write        = pc98_kbd_dev_write,
        .priv             = &board
    };
    serial_endpoint_attach_device(i8251_endpoint(board.usart_kbd), &kbd_sd);
    /* Enable 8251 receiver */
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x00, &board);
    pc98_kbd_out(0x43, 0x40, &board);
    pc98_kbd_out(0x43, 0x5e, &board);
    pc98_kbd_out(0x43, 0x15, &board);

    /* Direct PC-98 scancodes bypass host US ANSI translation. */
    pc98_kbd_soft_key_board(&board, 0x1a, 1); /* @ */
    pc98_kbd_soft_key_board(&board, 0x1a, 0);
    pc98_kbd_soft_key_board(&board, 0x0c, 1); /* ^ */
    pc98_kbd_soft_key_board(&board, 0x0c, 0);
    CHECK(board.kbd_count == 4);
    CHECK(board.kbd_fifo[0] == 0x1a && board.kbd_fifo[1] == 0x9a);
    CHECK(board.kbd_fifo[2] == 0x0c && board.kbd_fifo[3] == 0x8c);
    board.kbd_rp = board.kbd_count = 0;

    /* Refcount coexistence with host keyboard: 1 make, 1 break. */
    pc98_keyboard_host(0x1e, 1, &board); /* host A -> 0x1d */
    pc98_kbd_soft_key_board(&board, 0x1d, 1);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0x1d);
    pc98_keyboard_host(0x1e, 0, &board);
    CHECK(board.kbd_count == 1); /* still held by soft key */
    pc98_kbd_state_t st;
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.active == 1 && st.is_486 == 0 && st.generation == 42);
    CHECK(st.down[0x1d] == 1 && st.host_down[0x1d] == 0);
    pc98_kbd_soft_key_board(&board, 0x1d, 0);
    CHECK(board.kbd_count == 2 && board.kbd_fifo[1] == 0x9d);
    board.kbd_rp = board.kbd_count = 0;

    /* Classic VX: Right Shift maps to 0x70; Win95 keys (0x77..0x79) are ignored. */
    pc98_kbd_soft_key_board(&board, 0x7d, 1);
    pc98_kbd_soft_key_board(&board, 0x77, 1);
    pc98_kbd_soft_key_board(&board, 0x78, 1);
    pc98_kbd_soft_key_board(&board, 0x79, 1);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0x70);
    pc98_kbd_soft_release_all_board(&board);
    CHECK(board.kbd_count == 2 && board.kbd_fifo[1] == 0xf0);
    board.kbd_rp = board.kbd_count = 0;

    /* 486 BX4 in mode 3 (95h 03h): separate RShift (0x7d) & Win/App even with US layout. */
    board.is_486   = 1;
    board.is_119   = 1;
    board.kbd_leds = 0x0c; /* CAPS + KANA */
    pc98_kbd_command(&board, 0x95);
    pc98_kbd_command(&board, 0x03);
    board.kbd_rp = board.kbd_count = 0;
    pc98_kbd_soft_key_board(&board, 0x7d, 1);
    pc98_kbd_soft_key_board(&board, 0x77, 1);
    pc98_kbd_soft_key_board(&board, 0x79, 1);
    CHECK(board.kbd_count == 3);
    CHECK(board.kbd_fifo[0] == 0x7d && board.kbd_fifo[1] == 0x77 && board.kbd_fifo[2] == 0x79);
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.is_486 == 1 && st.leds == 0x0c && st.ext_mode == 3);
    CHECK(st.down[0x7d] == 1 && st.down[0x77] == 1 && st.down[0x79] == 1);

    /* Keyboard reset returns to mode 0; releasing 0x7d still breaks 0x7d cleanly. */
    pc98_kbd_clear(&board);
    board.kbd_rp = board.kbd_count = 0;
    pc98_kbd_soft_key_board(&board, 0x7d, 0);
    CHECK(board.kbd_code_users[0x7d] == 0);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[0] == 0xfd);
    pc98_kbd_soft_release_all_board(&board);
    board.kbd_rp = board.kbd_count = 0;

    /* Soft-key repeat works even when keyboard_repeat_mode == KEYBOARD_REPEAT_HOST. */
    int saved_repeat_mode = keyboard_repeat_mode;
    keyboard_repeat_mode  = KEYBOARD_REPEAT_HOST;
    pc98_kbd_soft_key_board(&board, 0x10, 1); /* Q */
    CHECK(board.kbd_repeat_scan == (PC98_KBD_REPEAT_SOFT | 0x10u));
    CHECK(board.kbd_repeat_ticks > 0);
    board.kbd_rp = board.kbd_count = 0;
    board.kbd_repeat_ticks         = 1;
    board.kbd_repeat_wait_us       = 0;
    pc98_kbd_tick(&board);
    /* First byte (break 0x90) is immediately drained into the 8251; make 0x10 remains queued. */
    CHECK(pc98_kbd_in(0x41, &board) == 0x90);
    CHECK(board.kbd_count == 1 && board.kbd_fifo[board.kbd_rp] == 0x10);
    pc98_kbd_soft_key_board(&board, 0x10, 0);
    keyboard_repeat_mode = saved_repeat_mode;

    /* Release-all does not disturb host-held keys. */
    board.kbd_rp = board.kbd_count = 0;
    pc98_keyboard_host(0x1f, 1, &board); /* host S -> 0x1e */
    pc98_kbd_soft_key_board(&board, 0x20, 1); /* soft F */
    pc98_kbd_soft_release_all_board(&board);
    pc98_kbd_get_state_board(&board, &st);
    CHECK(st.host_down[0x1e] == 1 && st.down[0x1e] == 1 && st.down[0x20] == 0);
    pc98_keyboard_host(0x1f, 0, &board);

    uart.close(board.usart_kbd);
    free(board.kbd_fifo);
}

int
main(void)
{
    /* Actual edge-PIC IRR logic, with scheduling alone replaced. Keep the
     * slave masked as during POST: a source may latch before BIOS unmasks it. */
    update_pending = test_update_pending;
    pic.icw3       = 0x80; /* PC-98 slave cascade on master IR7. */
    pic2.icw1      = 0x11;
    pic2.imr       = 0xff;
    pic_set_irq_callback(irq_notification, NULL);

    /* A timer callback can reprogram the PIT with OUT still high. */
    pc98_pit_irq(1, 0, NULL);
    CHECK(pic.irr & 1);
    pic.interrupt = 0;
    pic_acknowledge(&pic);
    pic_action(&pic, 0, 1, 0);
    pc98_pit_irq(1, 1, NULL);
    CHECK(!(pic.irr & 1));
    pc98_pit_irq(0, 1, NULL);
    pc98_pit_irq(1, 0, NULL);
    CHECK(pic.irr & 1);
    pc98_pit_irq(0, 1, NULL);

    test_keyboard();
    test_soft_keyboard();

    pc98_mb_t board;
    memset(&board, 0, sizeof(board));
    board.dsw3 = 0x7c; /* VX power-on DIP setting: internal RAM connected. */
    logibus_counter_reset(&board.mouse, LOGIBUS_IRQ_OFF);
    ppi_ctx_mouse.mb    = &board;
    ppi_ctx_mouse.which = 2;
    pc98_ppi_setup(&board.ppi_mouse, &ppi_ctx_mouse);
    i8255_reset(&board.ppi_mouse);
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0xe0);
    CHECK(ppi_mouse_in(0x7fdb, &board) == 0x40);
    CHECK(ppi_mouse_in(0x7fdd, &board) == 0x08);
    /* BX4 SDIP's conventional-RAM setting must reach the legacy input pin.
     * Keep the high-speed clock pin low and the CPU mode on port C intact. */
    board.model   = PC98_MODEL_BX4;
    board.sdip[0] = 0xff;
    board.sdip[2] = 0xdf; /* SW3-6 off. */
    pc98_sdip_translate(&board);
    CHECK(ppi_mouse_in(0x7fdb, &board) == 0x00);
    CHECK(ppi_mouse_in(0x7fdd, &board) == 0x0b);
    board.sdip[2] = 0xff; /* SW3-6 on. */
    pc98_sdip_translate(&board);
    CHECK(ppi_mouse_in(0x7fdb, &board) == 0x40);
    CHECK(ppi_mouse_in(0x7fdd, &board) == 0x0b);
    board.model = PC98_MODEL_VX;
    board.dsw1  = 0;
    board.dsw3  = 0x7c;
    /* SW1-5/6 and CPU mode pins must still be readable beside mouse control. */
    board.dsw1 = PC98_SW1_5 | PC98_SW1_6;
    CHECK(ppi_mouse_in(0x7fdd, &board) == 0x0b);
    board.dsw3 = 0x80;
    CHECK(ppi_mouse_in(0x7fdd, &board) == 0x0f);
    board.dsw3 = 0;

    ppi_mouse_out(0x7fdd, 0, &board); /* input direction cannot enable IRQ */
    pc98_mouse_tick(&board);
    CHECK(irqs == 0);
    ppi_mouse_out(0x7fdf, 0x93, &board); /* A/B input, C upper output */
    CHECK(ppi_mouse_in(0x7fdf, &board) == 0x93);

    /* Firmware inhibits IRQs, then the Windows 95 bus mouse driver
     * reconfigures the PPI. Mode set clears the output latch and enables IRQs. */
    ppi_mouse_out(0x7fdf, 0x09, &board);
    ppi_mouse_out(0x7fdd, 0xff, &board);
    CHECK(board.mouse.control & LOGIBUS_IRQ_OFF);
    ppi_mouse_out(0x7fdf, 0x91, &board);
    ppi_mouse_out(0x7fdb, 0xa5, &board);
    ppi_mouse_out(0x7fdf, 0x11, &board);
    CHECK(!(board.mouse.control & LOGIBUS_IRQ_OFF));
    ppi_mouse_out(0x7fdf, 0x93, &board);

    host_x = 0x3c;
    host_y = -37;
    pc98_mouse_poll(&board);
    ppi_mouse_out(0x7fdd, 0x90, &board); /* latch & clear; IRQ inhibited */
    CHECK(board.mouse.x == 0 && board.mouse.y == 0);
    CHECK(read_nibble(&board, 0x90) == 0xec);
    CHECK(read_nibble(&board, 0xb0) == 0xe3);
    CHECK(read_nibble(&board, 0xd0) == 0xeb);
    CHECK(read_nibble(&board, 0xf0) == 0xed);
    CHECK(read_nibble(&board, 0xf0) == 0xed); /* reads don't destroy snapshot */
    host_x       = 9;
    host_y       = 7;
    host_buttons = 1;
    pc98_mouse_poll(&board);
    CHECK(read_nibble(&board, 0x90) == 0x6c);        /* left button active low, old X */
    CHECK(board.mouse.x == 9 && board.mouse.y == 7); /* still accumulating */
    CHECK(read_nibble(&board, 0x10) == 0x69);        /* live counter */
    ppi_mouse_out(0x7fdf, 0x0f, &board);             /* BSR: PC7 rising edge */
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0x69);
    CHECK(board.mouse.x == 0 && board.mouse.y == 0);
    ppi_mouse_out(0x7fdf, 0x0d, &board); /* BSR: PC6 select Y */
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0x67);
    host_buttons = 2;
    pc98_mouse_poll(&board);
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0xc7);
    host_buttons = 3;
    pc98_mouse_poll(&board);
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0x47);
    host_buttons = 4;
    pc98_mouse_poll(&board); /* two-button guest */
    CHECK(ppi_mouse_in(0x7fd9, &board) == 0xe7);

    ppi_mouse_out(0x7fdf, 0x0e, &board); /* release hold */
    host_x = 250;
    pc98_mouse_poll(&board);
    host_x = 12;
    pc98_mouse_poll(&board);
    CHECK(board.mouse.x == 6); /* physical eight-bit wrap */

    /* A disabled mouse cannot cancel a peer card's pending IRQ13. Neither a
     * PPI write nor a disabled clock tick may clear the PIC's latched edge. */
    picint(1u << 13); /* Stand in for a SCSI card asserting the physical input. */
    CHECK(pic2.irr & 0x20);
    ppi_mouse_out(0x7fdf, 0x09, &board);
    CHECK(pic2.irr & 0x20);
    ppi_mouse_out(0x7fdd, 0x10, &board);
    CHECK(pic2.irr & 0x20);
    unsigned previous_irqs = irqs;
    pc98_mouse_tick(&board);
    CHECK(irqs == previous_irqs && (pic2.irr & 0x20));
    pic2.interrupt = 5;
    pic_acknowledge(&pic2); /* Only actual PIC acknowledgement consumes it. */
    CHECK(!(pic2.irr & 0x20));
    pic2.isr = 0;

    /* Stationary mouse must still generate interrupts. Inhibit stops future
     * pulses while preserving the current edge and any unrelated slave IRQ. */
    irqs = 0;
    pc98_mouse_tick(&board);
    CHECK(irqs == 0);
    ppi_mouse_out(0x7fdf, 0x08, &board); /* BSR: clear IRQ inhibit */
    pc98_mouse_tick(&board);
    pc98_mouse_tick(&board);
    CHECK(irqs == 2 && (pic2.irr & 0x20));
    picint(1u << 12);
    CHECK(pic2.irr == 0x30);
    unsigned previous_withdrawals = irq_withdrawals;
    pc98_mouse_tick(&board);
    CHECK(irqs == 3 && pic2.irr == 0x30);
    CHECK(irq_withdrawals == previous_withdrawals);
    ppi_mouse_out(0x7fdf, 0x09, &board);
    CHECK(pic2.irr == 0x30);
    pc98_mouse_tick(&board);
    CHECK(irqs == 3 && pic2.irr == 0x30);
    for (unsigned divider = 0; divider < 4; divider++) {
        tsc = 0;
        pc98_mouse_rate_out(0xbfdb, (uint8_t) (0xfc | divider), &board);
        uint64_t period = (board.mouse_timer.ts_integer << 32) | board.mouse_timer.ts_frac;
        CHECK(board.mouse_divider == divider);
        CHECK(period == (uint64_t) ((1000000.0 / (120u >> divider)) * TIMER_USEC));
    }

    mouse_capture = 0;
    host_x        = 4;
    int polls     = coord_polls;
    pc98_mouse_tick(&board);
    CHECK(coord_polls == polls && host_x == 4);
    video_fullscreen = 1;
    pc98_mouse_tick(&board);
    CHECK(host_x == 0);
    mouse_type = MOUSE_TYPE_NONE;
    host_x     = 5;
    pc98_mouse_tick(&board);
    CHECK(host_x == 5);

    logibus_counter_reset(&board.mouse, LOGIBUS_IRQ_OFF);
    CHECK(board.mouse.control == LOGIBUS_IRQ_OFF);
    CHECK(board.mouse.x == 0 && board.mouse.latched_x == 0);
    CHECK(logibus_counter_data(&board.mouse) == 0xe0);

    /* Native printer owns the PPI ports and uses the real common LPT/char
     * strobe pipeline. The host endpoint alone is mocked, just like a file. */
    lpt_ports[0].enabled = 1;
    lpt_ports[0].device  = 1;
    lpt_set_next_inst(0);
    board.printer = lpt_port_native_device.init(&lpt_port_native_device);
    CHECK(board.printer != NULL && board.printer->addr == 0xffff);
    CHECK(io_installs == 0 && board.printer->irq == 0xff);
    lpt_devices_init();
    ppi_ctx_prn.mb    = &board;
    ppi_ctx_prn.which = 1;
    pc98_ppi_setup(&board.ppi_prn, &ppi_ctx_prn);
    i8255_reset(&board.ppi_prn);
    board.sys_port_c = PC98_SYS_C_PSTM;
    ppi_prn_out(0x40, 'X', &board); /* reset PPI directions are inputs */
    CHECK(printed == 0 && board.printer->dat == 0);
    ppi_prn_out(0x46, 0x82, &board); /* printer A/C output, B input */
    ppi_prn_out(0x46, 15, &board);   /* PC7 high: idle */
    board.sys_port_c = 0;
    pc98_printer_control(&board);
    ppi_prn_out(0x40, 'A', &board);
    CHECK(printed == 0);
    ppi_prn_out(0x46, 14, &board);
    CHECK(printed == 0);
    ppi_prn_out(0x46, 15, &board);
    CHECK(printed == 1 && printed_bytes[0] == 'A');
    ppi_prn_out(0x46, 15, &board);
    CHECK(printed == 1);
    ppi_prn_out(0x40, 'B', &board);
    ppi_prn_out(0x44, 0x00, &board);
    ppi_prn_out(0x44, 0x80, &board);
    CHECK(printed == 2 && printed_bytes[1] == 'B');
    /* PSTBM must suppress the raw strobe even when the printer PPI toggles. */
    board.sys_port_c = PC98_SYS_C_PSTM;
    pc98_printer_control(&board);
    ppi_prn_out(0x40, 'C', &board);
    ppi_prn_out(0x46, 14, &board);
    ppi_prn_out(0x46, 15, &board);
    CHECK(printed == 2);
    board.sys_port_c = 0;
    pc98_printer_control(&board);
    printer_busy     = 0;
    uint8_t identity = ppi_prn_in(0x42, &board);
    CHECK(identity & 4);
    printer_busy = 1;
    CHECK(ppi_prn_in(0x42, &board) == (identity & ~4u));
    lpt_port_native_device.close(board.printer);

    /* BX4 98D7h mouse IRQ select & enable, plus extended RS-232C (0034h, 0130h-013Ah, 0434h). */
    pc98_mb_t bx4 = { 0 };
    bx4.model             = PC98_MODEL_BX4;
    bx4.mbcfg_regs[0x81]  = 0x01u;
    pic2.irr              = 0;
    pc98_mouse_irq_out(0x98d7, 0x09u, &bx4); /* vec 4 -> IRQ 10 (pic2 bit 2), enabled */
    pc98_mouse_tick(&bx4);
    CHECK(pic2.irr & (1u << 2));
    pic2.irr = 0;
    pc98_mouse_irq_out(0x98d7, 0x08u, &bx4); /* disabled */
    pc98_mouse_tick(&bx4);
    CHECK(!(pic2.irr & (1u << 2)));

    device_t rs_uart = i8251_device;
    rs_uart.local    = 0xff;
    bx4.usart_rs     = rs_uart.init(&rs_uart);
    bx4.rs_enabled   = 1;
    i8251_set_status_callbacks(bx4.usart_rs, &bx4, pc98_rs_line, pc98_rs_line, NULL);
    CHECK(usart_rs_in(0x0032, &bx4) != 0xffu);
    pc98_rs_fifo_out(0x013a, 0xffu, &bx4);
    CHECK(pc98_rs_fifo_in(0x013a, &bx4) == 0x8fu);
    const uint8_t iir1 = pc98_rs_fifo_in(0x0136, &bx4);
    const uint8_t iir2 = pc98_rs_fifo_in(0x0136, &bx4);
    CHECK(((iir1 ^ iir2) & 0x40u) == 0x40u);
    pc98_rs_fifo_out(0x0138, 0x01u, &bx4);
    CHECK(pc98_rs_fifo_in(0x0138, &bx4) == 0x01u);
    pc98_rs_ext_irq_out(0x0034, 0xb8u, &bx4);
    CHECK((pc98_rs_ext_irq_in(0x0034, &bx4) & 0xb8u) == 0xb8u);
    pc98_rs_ext_ctrl_out(0x0434, 0x01u, &bx4);
    CHECK(usart_rs_in(0x0032, &bx4) == 0xffu && !(pic.irr & (1u << 4)));
    pc98_rs_ext_ctrl_out(0x0434, 0x00u, &bx4);
    CHECK(usart_rs_in(0x0032, &bx4) != 0xffu);
    pc98_mbcfg_out(0x0411, 0x81u, &bx4);
    pc98_mbcfg_out(0x0413, 0x00u, &bx4);
    CHECK(usart_rs_in(0x0032, &bx4) == 0xffu && !(pic.irr & (1u << 4)));
    rs_uart.close(bx4.usart_rs);

    printf("PC98 keyboard/mouse/printer: %u checks, %u failures\n", checks, failures);
    return failures ? 1 : 0;
}

const machine_t machines[] = { { .bus_flags = MACHINE_PC98 } };

int
machine_at_tandy_vis_init(const machine_t *model)
{
    (void) model;
    abort();
}
