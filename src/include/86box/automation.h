/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the automation control socket.
 *
 *          The automation socket lets an external program (test harness,
 *          scripting bridge, AI agent) hold the emulated machine, advance
 *          it by an exact amount of emulated time, inject input, and read
 *          back the screen and memory. See doc/specifications/automation.md.
 *
 * Authors: Justin Akers, <5621217+dafugg@users.noreply.github.com>
 *
 *          Copyright 2026 Justin Akers.
 */
#ifndef EMU_AUTOMATION_H
#define EMU_AUTOMATION_H

#ifdef __cplusplus
extern "C" {
#endif

#ifdef USE_AUTOMATION
struct monitor_t;

extern char automation_path[1024];       /* unix:<path>, tcp:[host:]port, or bare (see doc) */
extern char automation_token_file[1024]; /* TCP: where the per-run token is written */
extern int  automation_start_held;
extern int  automation_seed_set;    /* --automation-seed given */
extern uint32_t automation_seed;
extern int  automation_allow_remote; /* TCP: permit a non-loopback bind address */
extern int  automation_insecure;     /* TCP: accept clients without a token */

extern void automation_init(void);
extern void automation_close(void);
/* Called by the main loop on the CPU thread, once per scheduler pass. */
extern void automation_poll(void);
/* Called by the main loop on the CPU thread after each pc_run(). */
extern void automation_quantum(void);
/* Called by the video core whenever a frame is handed to the renderer. */
extern void automation_frame(int x, int y, int w, int h, struct monitor_t *monitor);
/* Called by the CPU core on every reset (hard = 1 for power-on/hard reset). */
extern void automation_reset(int hard);
/* Called by the sound core with every block of a stream (any thread). */
extern void automation_audio(int src, const void *buf, int size);
/* For COM ports with the "automation" backend (char_automation.c), on the
   CPU thread; port is 1 for COM1. The buffers outlive the backend, which a
   hard reset closes and opens again. */
extern void     automation_serial_attach(int port, int attached);
extern void     automation_serial_out(int port, uint8_t val);
/* byte_us: the time one character takes on the guest's line (0: not paced). */
extern int      automation_serial_in(int port, uint8_t *val, double byte_us);
extern uint32_t automation_serial_lines(int port);
extern void     automation_serial_control(int port, uint32_t control);
/* Called with everything 86Box logs (any thread, also before
   automation_init()); newline: append one. */
extern void automation_log_text(const char *text, int newline);
/* Called on a fatal error, instead of automation_close(): the client gets
   the message before the connection closes. */
extern void automation_fatal(const char *msg);
/* Interrupt trace (inttrace command): the CPU core calls
   automation_int_enter() for an INT n instruction of a vector traced, before
   it runs, automation_int_fault() if it faulted, and automation_int_check()
   after each instruction while automation_int_pending is nonzero. */
extern int     automation_int_on;
extern int     automation_int_pending;
extern uint8_t automation_int_traced[32];
#    define automation_int_traced_vector(v) (automation_int_on && (automation_int_traced[(v) >> 3] & (1 << ((v) &7))))
extern void    automation_int_enter(uint8_t vector);
extern void    automation_int_fault(void);
extern void    automation_int_check(void);
/* I/O log (iolog command): io.c's outb()/outw()/outl() and inb()/inw()/inl()
   call automation_io_log() for every access to a port logged, once dispatch
   is done. Only accesses made on the CPU thread are logged (automation_io_log()
   drops the others), which keeps the ring single-writer. Reads are logged only
   when asked for. A word or doubleword access is logged when any byte port it
   covers is in the filter. */
extern int     automation_io_on;
extern int     automation_io_reads;
extern uint8_t automation_io_ports[8192]; /* bitmap of the ports logged */
#    define automation_io_logged(port)      (automation_io_on && (automation_io_ports[(port) >> 3] & (1 << ((port) & 7))))
#    define automation_io_read_logged(port) (automation_io_reads && automation_io_logged(port))
/* Any byte port of a port..port+size-1 access in the filter? automation_io_on
   comes first, so the cost when the log is off is one load and one branch. */
#    define automation_io_logged_range(port, size)      (automation_io_on && automation_io_range_logged((port), (size)))
#    define automation_io_read_logged_range(port, size) (automation_io_reads && automation_io_logged_range((port), (size)))
extern int  automation_io_range_logged(uint16_t port, int size);
extern void automation_io_log(uint16_t port, int size, uint32_t val, int write, int found);
#else
#    define automation_init()
#    define automation_close()
#    define automation_poll()
#    define automation_quantum()
#    define automation_frame(x, y, w, h, monitor)
#    define automation_reset(hard)
#    define automation_audio(src, buf, size)
#    define automation_log_text(text, newline)
#    define automation_fatal(msg)
#    define automation_int_pending 0
#    define automation_int_traced_vector(v) 0
#    define automation_int_enter(vector)
#    define automation_int_fault()
#    define automation_int_check()
#    define automation_io_logged(port)                       0
#    define automation_io_read_logged(port)                  0
#    define automation_io_logged_range(port, size)           0
#    define automation_io_read_logged_range(port, size)      0
#    define automation_io_log(port, size, val, write, found) ((void) 0)
#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_AUTOMATION_H*/
