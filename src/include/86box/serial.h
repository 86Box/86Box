/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the serial subsystem: the UART chips, the
 *          backend seam between a chip and whatever is on the other
 *          side of the port, and the host-side port table.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 */
#ifndef EMU_SERIAL_H
#define EMU_SERIAL_H

#include <86box/char.h>
#include <86box/device.h>

/* ------------------------------------------------------------------------ */
/* Port definitions                                                         */
/* ------------------------------------------------------------------------ */

#define SERIAL_8250          0
#define SERIAL_16450         3
#define SERIAL_16550         4
#define SERIAL_16650         5
#define SERIAL_16750         6
#define SERIAL_16850         7
#define SERIAL_16950         8

#define SERIAL_FIFO_SIZE 16

/* Default settings for the standard ports. */
#define COM1_ADDR 0x03f8
#define COM1_IRQ  4
#define COM2_ADDR 0x02f8
#define COM2_IRQ  3
#define COM3_ADDR 0x03e8
#define COM3_IRQ  4
#define COM4_ADDR 0x02e8
#define COM4_IRQ  3
// The following support being assingned IRQ 3, 4, 5, 9, 10, 11, 12 or 15
// There doesn't appear to be any specific standard however
// So defaults have been chosen arbitarily
// TODO: Allow configuration of the IRQ in the UI
//#define COM5_ADDR 0x03f0
//#define COM5_IRQ  3
#define COM5_ADDR 0x02f0
#define COM5_IRQ  11
#define COM6_ADDR 0x03e0
#define COM6_IRQ  10
#define COM7_ADDR 0x02e0
#define COM7_IRQ  9

/* ------------------------------------------------------------------------ */
/* Backend interface: the seam between a chip and what is on the other side */
/* ------------------------------------------------------------------------ */

/* A backend is what the chip talks to. Every method is optional: a backend
   that has no modem control lines leaves ->status NULL, one that cannot
   receive leaves ->read_byte NULL, and the chip falls back to what it did
   before this interface existed (no polling, no data). */
typedef struct serial_backend_s {
    int      (*read_byte)(void *priv);                 /* next byte, or -1 */
    void     (*write_byte)(void *priv, uint8_t val);   /* byte out of the port */
    uint32_t (*status)(void *priv);                    /* CTS/DSR/RI/DCD bits */
    void     (*control)(void *priv, uint32_t flags);   /* DTR/RTS/loopback */
    void     (*set_format)(void *priv, int baud, int data_bits, int parity, int stop_bits);

    /* Hooks an in-machine device asked for through serial_attach_ex*(). */
    void     (*set_lcr)(void *priv, uint8_t lcr);
    void     (*rcr)(void *priv);
    void     (*dtr)(void *priv, int on);
    void     (*transmit_period)(void *priv, double period);

    void      *priv;
} serial_backend_t;

struct serial_s;
struct serial_device_s;

/* Storage for a backend. Each chip owns one, so two chips on the same port index
   can no longer overwrite each other's adapter, and a closed chip takes its
   adapter with it. The `priv` handed to every method points here. */
typedef struct serial_backend_store_s {
    serial_backend_t        be;
    char_port_t            *port;   /* chardev backend only */
    struct serial_s        *serial; /* device backend only */
    struct serial_device_s *sd;     /* device backend only */
} serial_backend_store_t;

/* Adapter for a host chardev; the storage belongs to the calling chip. */
extern const serial_backend_t *serial_backend_from_chardev(char_port_t *port,
                                                           serial_backend_store_t *store);

/* Adapter for another emulated device (modem, serial mouse, tablet, ...). */
extern const serial_backend_t *serial_backend_from_device(struct serial_s *serial,
                                                          struct serial_device_s *sd,
                                                          serial_backend_store_t *store);

/* ------------------------------------------------------------------------ */
/* In-machine device callbacks                                              */
/* ------------------------------------------------------------------------ */

typedef struct serial_device_s {
    void    (*rcr_callback)(struct serial_s *serial, void *priv);
    void    (*dtr_callback)(struct serial_s *serial, int status, void *priv);
    void    (*dev_write)(struct serial_s *serial, void *priv, uint8_t data);
    void    (*lcr_callback)(struct serial_s *serial, void *priv, uint8_t lcr);
    void    (*transmit_period_callback)(struct serial_s *serial, void *priv, double transmit_period);
    void    (*control_callback)(void *priv, uint32_t flags);
    void    (*format_callback)(void *priv, int baud, int data_bits, int parity, int stop_bits);
    void     *priv;
} serial_device_t;

/* ------------------------------------------------------------------------ */
/* UART state (NS8250 family)                                               */
/* ------------------------------------------------------------------------ */

/* ------------------------------------------------------------------------ */
/* Device side interface: what an in-machine device can do to the chip      */
/* ------------------------------------------------------------------------ */

typedef struct serial_port_ops_s {
    int  (*can_receive)(void *chip);                     /* room for one more byte? */
    void (*receive)(void *chip, uint8_t byte);           /* queue a byte for the guest */
    void (*set_line)(void *chip, uint32_t line, int on); /* CTS/DSR/RI/DCD or DTR/RTS */
    int  (*get_line)(void *chip, uint32_t line);
} serial_port_ops_t;

/* ------------------------------------------------------------------------ */
/* The seam                                                                  */
/* ------------------------------------------------------------------------ */

/* One end of the connection between a chip and whatever sits on the other
   side of its port. A chip owns this object, which means a chip can be wired
   up with or without a COM port: com_ports[] points at one, and a board that
   carries its own chip keeps the endpoint in the chip and talks to it
   directly. */
typedef struct serial_endpoint_s {
    void                    *chip;  /* the chip's private state */
    const serial_port_ops_t *ops;   /* how the device side reaches the chip */

    /* Whatever is on the other side; NULL when nothing is attached. The store
       belongs to this endpoint, so two chips on one port index cannot
       overwrite each other's adapter. */
    const serial_backend_t *be;
    serial_backend_store_t  store;

    /* Callbacks handed in by an in-machine device. */
    serial_device_t         dev;

    /* The chip's serial_t when it has one, NULL for chips without (i8251). */
    struct serial_s        *serial;

    /* Called after a backend is installed or released, so the chip can push
       its character format and line state at the new side. */
    void (*on_attach)(void *chip);
} serial_endpoint_t;

extern void serial_endpoint_init(serial_endpoint_t *ep, void *chip, const serial_port_ops_t *ops);
extern void serial_endpoint_attach_device(serial_endpoint_t *ep, const serial_device_t *sd);
extern void serial_endpoint_attach_chardev(serial_endpoint_t *ep, char_port_t *port);
extern void serial_endpoint_detach(serial_endpoint_t *ep);

/* Device side: what an in-machine device can do to a chip, with or without a
   COM port. serial_port_*() below are the same calls through a port entry. */
extern int  serial_endpoint_can_receive(serial_endpoint_t *ep);
extern void serial_endpoint_receive(serial_endpoint_t *ep, uint8_t byte);
extern void serial_endpoint_set_line(serial_endpoint_t *ep, uint32_t line, int on);
extern int  serial_endpoint_get_line(serial_endpoint_t *ep, uint32_t line);

typedef struct serial_s {
    uint8_t lsr;
    uint8_t thr;
    uint8_t mctrl;
    uint8_t rcr;
    uint8_t iir;
    uint8_t ier;
    uint8_t lcr;
    uint8_t msr;
    uint8_t dat;
    uint8_t int_status;
    uint8_t scratch;
    uint8_t fcr;
    uint8_t irq;
    uint8_t type;
    uint8_t inst;
    uint8_t transmit_enabled;
    uint8_t fifo_enabled;
    uint8_t bits;

    /* Divides the receive timer down for the modem status poll. */
    uint8_t status_divider;
    uint8_t data_bits;
    uint8_t baud_cycles;
    uint8_t txsr;
    uint8_t txsr_empty;
    uint8_t tx_burst; /* FIFO mode: two bytes were in the transmit FIFO at once since THRE was last set. */
    uint8_t tx_held;  /* FIFO mode: the transmit FIFO is empty, but THRE does not show it yet. */
    uint8_t rx_wait;  /* Bit times until the next character from the host can have arrived. */
    uint8_t msr_set;
    uint8_t irq_state;
    uint8_t irq_direct; /* The interrupt output goes straight to the IRQ, not through OUT2. */

    uint16_t dlab;
    uint16_t base_address;
    uint16_t out_new;
    uint16_t thr_empty;

    uint8_t *reg_91;

    void *rcvr_fifo;
    void *xmit_fifo;

    pc_timer_t transmit_timer;
    pc_timer_t timeout_timer;
    pc_timer_t receive_timer;
    double     clock_src;
    double     transmit_period;
    double     rx_period; /* 0 = receive follows the transmit divisor */

    /* Told of every change of the LSR, for a chip that brings its status bits out. */
    void  (*lsr_callback)(struct serial_s *serial, uint8_t lsr, void *priv);
    void   *lsr_priv;
    uint8_t lsr_told; /* The LSR lsr_callback was last told of. */

    /* Where the interrupt output goes if not to an IRQ, as on a PC Card. */
    void (*irq_callback)(int level, void *priv);
    void  *irq_priv;

    /* The chip's end of the seam: backend, device callbacks and the ops the
       device side reaches this chip through. Owned by the chip, so it goes
       away with it. */
    serial_endpoint_t ep;

} serial_t;


/* ------------------------------------------------------------------------ */
/* Port table (host side policy)                                            */
/* ------------------------------------------------------------------------ */

typedef struct ser_port_s {
    uint8_t enabled;
    uint8_t hotunplug;
    int     device;

    /* The chip's end of the seam, set by the chip when it takes this port and
       cleared when it goes away. The host layer hands a chardev or a device
       backend to it, or releases it with NULL. */
    serial_endpoint_t *ep;

    /* The host-side backend lives with the port, not with the chip. */
    char_port_t char_port;

    serial_t *serial;
} ser_port_t;

/* After the COM ports, one for the UART of a card in each PC Card socket. */
#define SERIAL_SOCKETS 4
#define SERIAL_PORTS   (SERIAL_MAX + SERIAL_SOCKETS)

extern ser_port_t com_ports[SERIAL_PORTS];

/* Storage for an in-machine device's callbacks; owned by serial_host.c. */
extern void serial_device_attach(int port);

/* ------------------------------------------------------------------------ */
/* Attach API                                                               */
/* ------------------------------------------------------------------------ */

extern ser_port_t *serial_attach_ex(int port,
                                  void (*rcr_callback)(struct serial_s *serial, void *priv),
                                  void (*dev_write)(struct serial_s *serial, void *priv, uint8_t data),
                                  void (*transmit_period_callback)(struct serial_s *serial, void *priv, double transmit_period),
                                  void (*lcr_callback)(struct serial_s *serial, void *priv, uint8_t data_bits),
                                  void *priv);

extern ser_port_t *serial_attach_ex_2(int port,
                                  void (*rcr_callback)(struct serial_s *serial, void *priv),
                                  void (*dev_write)(struct serial_s *serial, void *priv, uint8_t data),
                                  void (*dtr_callback)(struct serial_s *serial, int status, void *priv),
                                  void *priv);

extern ser_port_t *serial_attach_ex_3(int port,
                                  void (*rcr_callback)(struct serial_s *serial, void *priv),
                                  void (*dev_write)(struct serial_s *serial, void *priv, uint8_t data),
                                  void (*dtr_callback)(struct serial_s *serial, int status, void *priv),
                                  void (*control_callback)(void *priv, uint32_t flags),
                                  void (*format_callback)(void *priv, int baud, int data_bits, int parity, int stop_bits),
                                  void *priv);

#define serial_attach(port, rcr_callback, dev_write, priv) \
        serial_attach_ex(port, rcr_callback, dev_write, NULL, NULL, priv);

/* Device side: what an in-machine device can do to the chip on its port. */
extern void serial_port_receive(ser_port_t *port, uint8_t byte);
extern int  serial_port_can_receive(ser_port_t *port);
extern void serial_port_set_line(ser_port_t *port, uint32_t line, int on);
extern int  serial_port_get_line(ser_port_t *port, uint32_t line);
extern void serial_port_detach(ser_port_t *port);

/* ------------------------------------------------------------------------ */
/* UART driver API                                                          */
/* ------------------------------------------------------------------------ */

extern void      serial_devices_init(void);
extern void      serial_devices_close(int soft);
extern void      serial_devices_reset(void);
extern void      serial_remove(serial_t *dev);
extern void      serial_setup(serial_t *dev, uint16_t addr, uint8_t irq);
extern void      serial_irq(serial_t *dev, uint8_t irq);
extern void      serial_set_irq_direct(serial_t *dev, int direct);
extern void      serial_write_fifo(serial_t *dev, uint8_t dat);
extern void      serial_set_next_inst(int ni);
extern void      serial_standalone_init(void);
extern void      serial_set_clock_src(serial_t *dev, double clock_src);
extern void      serial_set_split_rx(serial_t *dev, int baud);
extern void      serial_set_type(serial_t *dev, uint8_t type);
extern void      serial_set_card_selected_feedback(serial_t *dev, uint8_t *reg_91);
extern void      serial_reset_port(serial_t *dev);
extern uint8_t   serial_read(uint16_t addr, void *priv);
extern void      serial_write(uint16_t addr, uint8_t val, void *priv);
extern void      serial_device_timeout(void *priv);

/* The 16550 of a card in PC Card socket socket, which is not in the device list:
   it comes and goes with the card. The card hands serial_read() and serial_write()
   its accesses, and gets the interrupt output. */
extern serial_t *serial_card_open(int socket, void (*irq_callback)(int level, void *priv), void *priv);
extern void      serial_card_reset(serial_t *dev);
extern void      serial_card_close(serial_t *dev);
extern void      serial_set_cts(serial_t *dev, uint8_t enabled);
extern void      serial_set_dsr(serial_t *dev, uint8_t enabled);
extern void      serial_set_dcd(serial_t *dev, uint8_t enabled);
extern void      serial_set_ri(serial_t *dev, uint8_t enabled);
extern int       serial_get_ri(serial_t *dev);
extern uint8_t   serial_get_shadow(serial_t *dev);

/*
 * Calls callback with the LSR now and on every change of it, for a chip that
 * brings the UART's status out to other units, like the Intel 386EX's DMA
 * requests; NULL stops it. It can be called in the middle of a register
 * access, before the access is done, so it must not access the UART.
 */
extern void      serial_set_lsr_callback(serial_t *dev, void (*callback)(serial_t *serial, uint8_t lsr, void *priv), void *priv);

/* ------------------------------------------------------------------------ */
/* Standalone serial boards                                                 */
/* ------------------------------------------------------------------------ */

extern int             serial_board_get_ndev(void);
extern int             serial_board_is_valid(int m, int board);
extern int             serial_board_get_ports(int m, int board);
extern int             serial_default_ports(int m);
extern int             serial_board_get_default(int m, int enabled);
extern const device_t *serial_board_get_uart(int board);
extern const device_t *serial_board_get_device(int board);
extern const char     *serial_board_get_internal_name(int board);
extern int             serial_board_get_from_internal_name(const char *s);
extern const device_t  ibm_at_serial_16450_device;
extern const device_t  ibm_pc_serial_8250_device;
extern const device_t  isa_serial_16550_device;
extern const device_t  pc9861k_device;
extern const device_t  robotron_ask_device;
extern const device_t  ibm_mca_serial_device;

/* ------------------------------------------------------------------------ */
/* Intel 8251A                                                              */
/* ------------------------------------------------------------------------ */

/* The chip's end of the seam, for a board that carries the part itself and
   wants to hand it a backend without taking a COM port. */
extern serial_endpoint_t *i8251_endpoint(void *priv);
typedef void (*i8251_line_cb)(void *opaque, int level);

/* Status byte layout of i8251_get_status()/the control-port read. */
#define I8251_ST_TXRDY   0x01
#define I8251_ST_RXRDY   0x02
#define I8251_ST_TXEMPTY 0x04
#define I8251_ST_PE      0x08
#define I8251_ST_OE      0x10
#define I8251_ST_FE      0x20
#define I8251_ST_SYNDET  0x40
#define I8251_ST_DSR     0x80

/* Board-owned use: create the chip with i8251_create() (or device_add_params()
   with local's low byte at 0xff, no COM port), wire the ports through the _ctl
   accessors and pick the chip's seam up with i8251_endpoint(). */
extern void     *i8251_create(void);
extern void      i8251_destroy(void *priv);
extern void      i8251_reset_chip(void *priv);
extern uint8_t   i8251_read(uint16_t addr, void *priv);
extern void      i8251_write(uint16_t addr, uint8_t val, void *priv);
extern uint8_t   i8251_read_ctl(void *priv, int control);
extern void      i8251_write_ctl(void *priv, int control, uint8_t val);
extern void      i8251_receive(void *priv, uint8_t val, int parity_error, int framing_error);
extern void      i8251_set_cts(void *priv, int asserted);
extern void      i8251_set_dsr(void *priv, int asserted);
extern uint8_t   i8251_get_status(void *priv);
/* The modem inputs as CHAR_COM_CTS/DSR/RI/DCD bits, for a board that brings
   them out on its own port (the PC-98 reads CI/CS/CD through port 33h). */
extern uint32_t  i8251_get_modem_status(void *priv);
extern void      i8251_set_status_callbacks(void *priv, void *opaque, i8251_line_cb rxrdy_cb,
                                            i8251_line_cb txrdy_cb, i8251_line_cb txempty_cb);
extern void      i8251_set_irq(void *priv, int irq_mask);
extern void      i8251_set_clock(void *priv, double hz);
/* The time one character takes on the line, in microseconds. */
extern double    i8251_get_char_period(void *priv);

/* ------------------------------------------------------------------------ */
/* Signetics SCN2661                                                        */
/* ------------------------------------------------------------------------ */

/* The chip's end of the seam, for a board that carries the part itself and
   wants to hand it a backend without taking a COM port. */
extern serial_endpoint_t *scn26x1_endpoint(void *priv);

extern uint8_t   scn26x1_read(uint16_t addr, void *priv);
extern void      scn26x1_write(uint16_t addr, uint8_t val, void *priv);
extern void      scn26x1_set_irq(void *priv, int irq_mask);

/* ------------------------------------------------------------------------ */
/* Device declarations                                                      */
/* ------------------------------------------------------------------------ */

extern const device_t i8251_device;
extern const device_t ns8250_device;
extern const device_t ns16450_device;
extern const device_t ns16550_device;
extern const device_t ns16650_device;
extern const device_t ns16750_device;
extern const device_t ns16850_device;
extern const device_t ns16950_device;
extern const device_t scn2661b_device;
extern const device_t scn2661c_device;

#endif /*EMU_SERIAL_H*/
