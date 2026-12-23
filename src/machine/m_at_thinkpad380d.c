/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Implementation of the IBM ThinkPad 380D (2635).
 *
 *          The real machine has an Intel 430MX (82437MX MTSC + 82438MX
 *          MTDP), an 82371MX MPIIX, a NeoMagic NM2093 on PCI device 3, a
 *          Cirrus Logic CL-PD6729 on PCI device 13h, a NS PC87338 Super
 *          I/O and an IBM ASIC at 15E8h-15EFh that pages the 512 KiB
 *          flash through a 128 KiB window.
 *
 *          The 82437MX MTSC is the 430FX code with the MX differences; the
 *          82371MX MPIIX is its own device, and the I/O at 15E8h-15EFh is
 *          decoded through its programmable chip select (PCSC). MPIIX SMOUT
 *          bit 3 switches ports 70h/71h to a second 128-byte CMOS bank
 *          (measured on a 380D), kept here in tp380d_cmos2.nvr.
 *
 *          Temporary approximations, to be replaced:
 *          - a generic PS/2 keyboard controller in place of IBM's;
 *          - the IBM ASIC: the flash page select (15EAh bits 1:0) and the
 *            15EEh/15EFh index 08h bit 0 the boot block tests are modelled,
 *            the other registers are stored and logged;
 *          - the microcontroller mailbox at 15E8h/15E9h: command 4Fh (an
 *            SMBus transfer, used to read the SO-DIMM's SPD) is modelled;
 *            the other commands the BIOS sends are accepted with their
 *            parameter and result counts, but do nothing and mostly return
 *            zeros; it sends no events (lid, Fn keys);
 *          - the second CMOS bank starts out zero, not with the laptop's
 *            (unknown) contents;
 *          - the NM2093 maps its own VBIOS at C0000, rather than the copy
 *            in the system flash at 60000.
 *
 * Authors: Dizzy O'Malley-Morrison
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/mem.h>
#include <86box/io.h>
#include <86box/rom.h>
#include <86box/device.h>
#include <86box/chipset.h>
#include <86box/keyboard.h>
#include <86box/mouse.h>
#include <86box/random.h>
#include <86box/flash.h>
#include <86box/timer.h>
#include <86box/pit.h>
#include <86box/nvr.h>
#include <86box/sio.h>
#include <86box/video.h>
#include "cpu.h"
#include <86box/machine.h>
#include <86box/pci.h>
#include <86box/plat_unused.h>
#include <86box/pcmcia.h>
#include <86box/sound.h>
#include <86box/i2c.h>
#include <86box/spd.h>

#ifdef ENABLE_TP380D_LOG
int tp380d_do_log = ENABLE_TP380D_LOG;

static void
tp380d_log(const char *fmt, ...)
{
    va_list ap;

    if (tp380d_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tp380d_log(fmt, ...)
#endif

#define TP380D_ASIC_BASE 0x15e8

#define TP380D_EC_OBF    0x01 /* 15E8h status: a byte waits at 15E9h [B]. */
#define TP380D_EC_EVENT  0x80 /* With OBF: the byte is an event code, not a reply [B]. */
#define TP380D_EC_ACK    0xfa
#define TP380D_EC_SMBUS  0x4f
/*
   Power off. Win98's Shut Down sends APM 5307 with state 3 (off), and the SMM's answer is
   three controller commands: 21h (14h, 80h), 40h and 4Ah. That 21h write is also sent for
   standby, and the reads of 40h and 4Ah never occur in a boot, a Win98 session or a standby
   [E: command trace of each]; only the off request issues 4Ah. I take it to be the one that
   cuts the supply, as an APM laptop powers itself off at this point [I], but which of the
   three does it is not known [I]. Without it Windows ends in its own `jmp $`, never reaching
   its "safe to turn off" screen, because it expects APM to do the job.
 */
#define TP380D_EC_POWER_OFF 0x4a
#define TP380D_EC_MAXLEN    32 /* Longest SMBus transfer accepted here [I]. */

/*
   Events the microcontroller sends unasked, found by feeding every code to the BIOS and
   watching what the SMM does (B000:A3FA reads them; the router at B000:1450 and the
   handlers behind it act on them) [B, E]. The controller raises SRBTN# and the SMM reads
   the codes, which show as status bit 7 with OBF at 15E8h:
   - 30h-3Bh: Fn+F1-F12 and 3Ch-3Dh two more Fn keys. Contiguous, and the two seen to
     act in the BIOS match IBM's key list [D: PS2.MSG]: 32h is screen off (Fn+F3;
     the SMM's commands 56h/88h; the owner says F3 is "screen off" [M], PS2.MSG calls it
     standby) and 33h Standby/suspend (Fn+F4; the SMM's suspend commands and the MPIIX
     suspend, the way it resumes). The rest are passed to the OS as a notification (APM, the SMAPI
     driver) after at most one EC status query (3Ah: command 41h; 3Bh: command 40h) [I];
   - 02h, 06h, 0Dh: also lead the SMM into a suspend; which of them the lid, a timer
     or a low battery sends is not known. IBM says closing the lid suspends [D: PS2.MSG,
     "PS2 Cover"];
   - Ending the screen-off state (Fn+F3): of the codes tried, 0Ch, 12h, 13h, 16h, 1Eh, 20h
     and 21h restored it after a while, 1Dh and the others did not [E]; the real code is
     unknown. Here a key press with Fn up sends 20h, as the laptop restores the screen on
     any key but not while Fn is held [M]. The commands 56h/88h begin it and 57h/87h end it,
     in the BIOS's screen-off and suspend sequences [B];
   - 14h standby request; 10h-21h in pairs set or clear a bit of the SMM's copy of the
     EC status byte (what command 41h returns): 10/11 bit 2, 12/13 bit 7, 14/15 bit 5,
     16/17 bit 3, 1Ch/1Dh bit 1, 20h/21h bit 0 [B]. Which bits are lid, AC adapter, dock
     is not known.
 */
#define TP380D_EV_SUSPEND_02 0x02
#define TP380D_EV_FN_F1      0x30 /* Fn+F1; F2 = 31h ... F12 = 3Bh. */
#define TP380D_EV_FN_F3      0x32
#define TP380D_EV_FN_F4      0x33
#define TP380D_EV_SCREEN_ON  0x20

/*
   The battery/AC window at 15ECh (index; bit 7 reads as "busy") and 15EDh (data) [B: BIOS
   F000:7CDC, which reads indexes 00h-07h for the main battery, 08h-0Fh for a second one].
   Byte 0 is a status (00h = good); bytes 1-7 are what the APM code keeps at [EBDA+C8h..CEh]:
   - byte 1: bit 7 valid, bit 6 AC adapter online, bit 5 battery present, bit 3 charging,
     bits 2:0 a coarse level (6 = full, 5 = 80 %, 4 = low) that is used when byte 2 is unknown;
   - byte 2: bit 7 valid, bits 6:0 charge in percent;
   - bytes 3-4: minutes of charge left, bit 15 valid.
   A 380D read [M] 00 E6 00 FF 7F FF FF 00 with AC in and the battery full (no second
   battery: all FFh). Unplugged, byte 1 was B6h (so bit 4 is probably "discharging" [I]);
   replugged, F6h and then EFh while charging. What bytes 5-6 mean is unknown, and so are
   the writes the BIOS does at indexes 30h and 34h (F000:7D3B).
 */
#define TP380D_BATT_AC      0x40
#define TP380D_BATT_PRESENT 0x20
#define TP380D_BATT_CHARGE  0x08

/* The on-board memory: two rows of 8 MiB (BIOS E000:17B8 sizes rows 0 and 1 as 2 x 4 MiB
   each without asking anything) [B]. The SO-DIMM is rows 2 and 3. */
#define TP380D_ONBOARD_MB 16

/*
   The microcontroller behind 15E8h (status on read, command on write) and 15E9h (data)
   [B: BIOS E000:189E and its wait loops E000:1A0B-1A87].

   Each command and each parameter byte is answered with FAh; result bytes follow.
   How many of each a command has is taken from the SMM's one send routine and its call
   sites (ec(command, parameters, results)) [B]. Command 4Fh is an SMBus
   transfer, with parameters [control, 7-bit address, length, data...]:
   - control bits 7:6 select a bus, bit 0 set is a write. The BIOS reads the SO-DIMM's
     SPD at address 50h on bus 2 (for row 2) and bus 3 (for row 3), and expects the same
     kind of module data from both; that both reach the one SO-DIMM EEPROM is our
     inference [I];
   - a write of one byte sets the EEPROM's address pointer;
   - when the transfer is done the controller sends 00h, followed for a read by the
     data bytes.
   The BIOS treats a missing 00h as "no module". What the real controller sends when
   nothing answers on the bus is unknown, so no completion is sent at all [I].
 */
/*
   The other commands: how many parameter and result bytes the BIOS exchanges [B].
   What they do is mostly unknown, so nothing happens, and results are zero except:
   - 1Dh: a word the SMM compares with 66, 84 and 86, raising a different event
     above each; taken to be a temperature in degrees C [I], and reported as 40;
   - 42h: bit 0 of the second byte is what the SMM polls for, after command 52h,
     on the way out of a suspend [B]; reported set ("ready") [I].
 */
typedef struct tp380d_ec_cmd_t {
    uint8_t cmd;
    uint8_t nparam;
    uint8_t nresult;
    uint8_t result[4];
} tp380d_ec_cmd_t;

static const tp380d_ec_cmd_t tp380d_ec_cmds[] = {
    { 0x1d, 0, 2, { 40 } },
    { 0x21, 2, 0 },
    { 0x2b, 2, 0 },
    { 0x2d, 1, 0 },
    { 0x2f, 2, 0 },
    { 0x30, 0, 1 },
    { 0x34, 0, 3 },
    { 0x35, 0, 1 },
    { 0x3b, 0, 2 },
    { 0x3e, 0, 1 },
    { 0x3f, 1, 1 },
    { 0x41, 0, 2 },
    { 0x42, 0, 2, { 0x00, 0x01 } },
    { 0x43, 0, 0 },
    { 0x44, 0, 0 },
    { 0x45, 0, 0 },
    { 0x48, 0, 0 },
    { 0x49, 0, 0 },
    { 0x4a, 0, 0 },
    { 0x4c, 0, 0 },
    { 0x4e, 0, 0 },
    { 0x50, 0, 0 },
    { 0x51, 0, 0 },
    { 0x52, 0, 0 },
    { 0x53, 0, 0 },
    { 0x54, 0, 0 },
    { 0x55, 0, 0 },
    { 0x56, 0, 0 },
    { 0x57, 0, 0 },
    { 0x61, 0, 0 },
    { 0x63, 1, 0 },
    { 0x64, 2, 0 },
    { 0x65, 2, 0 },
    { 0x66, 4, 0 },
    { 0x67, 3, 0 },
    { 0x6b, 1, 0 },
    { 0x6f, 1, 0 },
    { 0x71, 0, 2 },
    { 0x72, 0, 2 },
    { 0x7b, 0, 1 },
    { 0x7c, 1, 0 },
    { 0x82, 0, 0 },
    { 0x83, 0, 0 },
    { 0x84, 0, 0 },
    { 0x85, 0, 0 },
    { 0x87, 0, 0 },
    { 0x88, 0, 0 },
    { 0x91, 0, 0 },
    { 0xd0, 0, 1 },
    { 0xd1, 1, 1 },
    { 0xd3, 1, 1 },
    { 0xd4, 1, 1 },
    { 0xd5, 1, 2 },
    { 0xd6, 1, 2 },
    { 0xd7, 1, 2 },
    { 0xd8, 1, 2 },
    { 0xdf, 1, 2 },
    { 0xe0, 1, 1 },
    { 0xe3, 0, 4 }
};

typedef struct tp380d_ec_t {
    const tp380d_ec_cmd_t *info; /* The table entry of the command taking parameters. */
    uint8_t                cmd;
    uint8_t                nparam;
    uint8_t                param[3 + TP380D_EC_MAXLEN];
    uint8_t                out[64];
    uint8_t                out_head;
    uint8_t                out_count;
    uint8_t                events[16]; /* Event codes the BIOS has not read yet. */
    uint8_t                event_count;
    uint8_t                screen_off; /* Fn+F3 was handled; the next key press ends it. */
    uint8_t                last;
    uint8_t                spd_ptr;
    uint8_t                spd_present;
    uint8_t                spd[SPD_DATA_SIZE];
} tp380d_ec_t;

/* The IBM ASIC behind the MPIIX PCSC decode at 15E8h-15EFh. */
typedef struct tp380d_asic_t {
    uint8_t    regs[8];
    uint8_t    idx[256]; /* Data behind the 15EEh index / 15EFh data pair. */
    uint8_t    batt[16]; /* Battery gauge bytes behind the 15ECh index / 15EDh data pair. */
    void      *flash;
    void      *mpiix; /* For SRBTN#, which tells the BIOS an event is waiting. */
    int        fn_keys; /* Machine option: Win + F1-F12 stand in for Fn + F1-F12. */
    pc_timer_t tick;    /* Drives the 256 Hz counter at ASIC indexes 0Bh/0Ch. */
    uint16_t   counter;
    uint16_t   base; /* Where the MPIIX's PCSC decode puts it; 0 = not decoded. */
    uint16_t   size;
    /* Second 128-byte CMOS bank behind ports 70h/71h while MPIIX SMOUT (0CEh)
       bit 3 is set. [M] 380D probe (private/380d-caps/cmos-smout-result.txt):
       static, no RTC bytes, 00h-6Fh sum to 00h (BIOS check, E000:4D33), content
       unknown to us. Default here is all zero [I]; it is kept in a file. */
    uint8_t     alt[128];
    nvr_t      *nvr;
    tp380d_ec_t ec;
} tp380d_asic_t;

/* An event is read when no command is in progress and no reply waits. */
static int
tp380d_ec_event_ready(const tp380d_ec_t *ec)
{
    return ec->event_count && !ec->out_count && !ec->cmd;
}

/* Queue an event for the BIOS and tell it through SRBTN# (it resumes a suspended system). */
static void
tp380d_ec_event(tp380d_asic_t *dev, uint8_t code)
{
    tp380d_ec_t *ec = &dev->ec;

    if (ec->event_count >= sizeof(ec->events)) {
        tp380d_log("TP380D EC: event queue full, %02X dropped\n", code);
        return;
    }
    if (code == TP380D_EV_FN_F3)
        ec->screen_off = 1;
    ec->events[ec->event_count++] = code;
    mpiix_srbtn(dev->mpiix);
}

static void
tp380d_ec_push(tp380d_ec_t *ec, uint8_t val)
{
    if (ec->out_count < sizeof(ec->out)) {
        ec->out[(ec->out_head + ec->out_count) % sizeof(ec->out)] = val;
        ec->out_count++;
    } else
        tp380d_log("TP380D EC: output overflow, %02X dropped\n", val);
}

static uint8_t
tp380d_ec_pop(tp380d_ec_t *ec)
{
    if (ec->out_count) {
        ec->last     = ec->out[ec->out_head];
        ec->out_head = (ec->out_head + 1) % sizeof(ec->out);
        ec->out_count--;
    }

    return ec->last;
}

/* Run a complete 4Fh SMBus transfer; returns 0 if no device answered. */
static int
tp380d_ec_smbus(tp380d_ec_t *ec)
{
    const uint8_t ctl  = ec->param[0];
    const uint8_t bus  = ctl >> 6;
    const uint8_t addr = ec->param[1];
    const uint8_t len  = ec->param[2];

    if (!ec->spd_present || (addr != SPD_BASE_ADDR) || ((bus != 2) && (bus != 3))) {
        tp380d_log("TP380D EC: SMBus %s bus %d address %02X: no device\n",
                   (ctl & 0x01) ? "write" : "read", bus, addr);
        return 0;
    }

    if (ctl & 0x01) {
        /* Only setting the pointer; the SPD EEPROM is not written here. */
        if (len != 1) {
            tp380d_log("TP380D EC: SPD write of %d bytes not supported\n", len);
            return 0;
        }
        ec->spd_ptr = ec->param[3];
        tp380d_ec_push(ec, 0x00);
    } else {
        tp380d_ec_push(ec, 0x00);
        for (uint8_t i = 0; i < len; i++)
            tp380d_ec_push(ec, ec->spd[ec->spd_ptr++]);
    }

    return 1;
}

/* All of a table command's parameters are in: send its results. */
static void
tp380d_ec_finish(tp380d_ec_t *ec)
{
    for (uint8_t i = 0; i < ec->info->nresult; i++)
        tp380d_ec_push(ec, ec->info->result[i]);
    ec->cmd  = 0x00;
    ec->info = NULL;
}

static void
tp380d_ec_write_cmd(tp380d_ec_t *ec, uint8_t val)
{
    ec->cmd       = 0x00;
    ec->nparam    = 0;
    ec->out_count = 0;
    ec->info      = NULL;

    if (val == TP380D_EC_SMBUS) {
        ec->cmd = val;
        tp380d_ec_push(ec, TP380D_EC_ACK);
        return;
    }

    if ((val == TP380D_EC_POWER_OFF) && in_smm) {
        tp380d_log("TP380D EC: power off request\n");
        plat_power_off();
        return;
    }

    for (size_t i = 0; i < (sizeof(tp380d_ec_cmds) / sizeof(tp380d_ec_cmds[0])); i++) {
        if (tp380d_ec_cmds[i].cmd == val) {
            ec->cmd  = val;
            ec->info = &tp380d_ec_cmds[i];
            tp380d_log("TP380D EC: command %02X\n", val);
            tp380d_ec_push(ec, TP380D_EC_ACK);
            if (ec->info->nparam == 0)
                tp380d_ec_finish(ec);
            return;
        }
    }

    tp380d_log("TP380D EC: command %02X not supported, no reply\n", val);
}

static void
tp380d_ec_write_data(tp380d_ec_t *ec, uint8_t val)
{
    uint8_t len;

    if (ec->info != NULL) {
        tp380d_log("TP380D EC: parameter %02X\n", val);
        tp380d_ec_push(ec, TP380D_EC_ACK);
        if (++ec->nparam == ec->info->nparam)
            tp380d_ec_finish(ec);
        return;
    }
    if (ec->cmd != TP380D_EC_SMBUS) {
        tp380d_log("TP380D EC: data %02X with no command, ignored\n", val);
        return;
    }

    ec->param[ec->nparam++] = val;
    tp380d_ec_push(ec, TP380D_EC_ACK);
    if (ec->nparam < 3)
        return;

    len = ec->param[2];
    if ((len == 0) || (len > TP380D_EC_MAXLEN)) {
        tp380d_log("TP380D EC: SMBus length %d not supported\n", len);
        ec->cmd = 0x00;
        return;
    }
    /* A write is complete once its data is in; a read once the header is. */
    if ((ec->param[0] & 0x01) && (ec->nparam < (3 + len)))
        return;

    tp380d_ec_smbus(ec);
    ec->cmd = 0x00;
}

/*
   The SPD data of the SO-DIMM: the memory above the on-board 16 MiB. The BIOS reads bytes
   2 (type: EDO), 3, 4 and 6 (row size from row/column bits and width, both module rows
   alike), 5 (rows), 9 (tRAC), and 12 (refresh; 7.8 or 3.9 us disables the row, bit 7
   (self refresh) clear changes CMOS 79h bit 5) [B]. It handles only symmetric modules
   of up to 32 MiB a row [B]. Geometry, timing and the other bytes are typical of 60 ns
   EDO SO-DIMMs, not read from an IBM module [I].
 */
static void
tp380d_ec_spd_init(tp380d_ec_t *ec)
{
    spd_edo_t *edo     = (spd_edo_t *) ec->spd;
    uint32_t   dimm_mb = (mem_size >> 10) - TP380D_ONBOARD_MB;
    uint32_t   row_mb;
    uint8_t    rows;

    memset(ec->spd, 0x00, sizeof(ec->spd));
    ec->spd_present = 0;

    if ((mem_size >> 10) <= TP380D_ONBOARD_MB)
        return;

    /* The module sizes the BIOS can size: 8 MiB (one row) and 16, 32 or 64 MiB (two). */
    rows = (dimm_mb >= 16) ? 2 : 1;
    if (dimm_mb >= 64)
        row_mb = 32;
    else if (dimm_mb >= 32)
        row_mb = 16;
    else
        row_mb = 8;
    if ((row_mb * rows) != dimm_mb)
        tp380d_log("TP380D EC: no SO-DIMM of %d MiB, presenting %d MiB\n", dimm_mb, row_mb * rows);

    edo->bytes_used     = 0x80;
    edo->spd_size       = 0x08;
    edo->mem_type       = SPD_TYPE_EDO;
    edo->row_bits       = 7 + log2i(row_mb); /* 2^(row + column) x 8 bytes = row_mb */
    edo->col_bits       = 10;
    edo->banks          = rows;
    edo->data_width_lsb = 64;
    edo->signal_level   = SPD_SIGNAL_LVTTL;
    edo->trac           = 60;
    edo->tcac           = 15;
    edo->config         = SPD_CONFIG_NONE;
    edo->refresh_rate   = 0x80; /* 15.625 us, self refresh */
    edo->dram_width     = (row_mb == 16) ? 8 : 16;
    edo->spd_rev        = 0x12;
    for (int i = 0; i < 63; i++)
        edo->checksum += ec->spd[i];

    ec->spd_present = 1;
}

static void
tp380d_smout(uint8_t val, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    if (dev->nvr != NULL)
        nvr_at_set_alt_bank(dev->nvr, (val & 0x08) ? dev->alt : NULL);

    /* Bit 1 connects the TrackPoint to the AUX channel. The BIOS clears it when
       the saved ThinkPad Features setting (CMOS 20h bit 5) disables the stick,
       then resets a plain mouse, and sets it before the E2h probe [B: E000:3BA6,
       7503; polarity from the code]. */
    mouse_ps2_trackpoint_wire(1, !!(val & 0x02));
}

/*
   15EAh bits 1:0 page the flash: the 128 KiB window shows flash page
   3 - (bits 1:0), so 00 (the reset state) shows the boot block's page
   [B: BIOS F000:D086, flshbios.sys function 8; the reset state is I].
 */
static void
tp380d_asic_set_page(tp380d_asic_t *dev)
{
    const uint32_t page = 3 - (dev->regs[2] & 0x03);

    intel_flash_bios_set_page(dev->flash, page << 17);
}

static uint8_t
tp380d_asic_read(uint16_t port, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    uint8_t        ret = 0xff;

    /* The ASIC is the upper half of the 16-byte PCSC window the BIOS programs [B]. */
    if ((port & 0xfff8) == TP380D_ASIC_BASE) {
        switch (port & 7) {
            case 0:
                /* Bit 1 (IBF, "byte not yet taken") stays clear: each byte is taken at once [I]. */
                if (dev->ec.out_count)
                    ret = TP380D_EC_OBF;
                else if (tp380d_ec_event_ready(&dev->ec))
                    ret = TP380D_EC_OBF | TP380D_EC_EVENT;
                else
                    ret = 0x00;
                break;
            case 1:
                if (tp380d_ec_event_ready(&dev->ec)) {
                    ret = dev->ec.events[0];
                    memmove(dev->ec.events, &dev->ec.events[1], --dev->ec.event_count);
                    /* The next one raises SRBTN# again once this SMI is done with. */
                    if (dev->ec.event_count)
                        mpiix_srbtn(dev->mpiix);
                } else
                    ret = tp380d_ec_pop(&dev->ec);
                break;
            case 4:
                /* The index; bit 7 would read as "gauge busy", never here [B, I]. */
                ret = dev->regs[4] & 0x7f;
                break;
            case 5:
                ret = (dev->regs[4] & 0x7f) < sizeof(dev->batt) ? dev->batt[dev->regs[4] & 0x7f] : 0x00;
                break;
            case 7:
                /*
                   Indexes 0Bh/0Ch are a free-running 256 Hz counter, low and high
                   byte, read XORed with 1111h [M: 380D under Windows; B: SMM
                   B000:9288 undoes the XOR and uses it as its time base].
                 */
                if (dev->regs[6] == 0x0b)
                    ret = (dev->counter ^ 0x1111) & 0xff;
                else if (dev->regs[6] == 0x0c)
                    ret = (dev->counter ^ 0x1111) >> 8;
                else
                    ret = dev->idx[dev->regs[6]];
                break;
            default:
                ret = dev->regs[port & 7];
                break;
        }
    }

    tp380d_log("TP380D ASIC: read  %04X = %02X\n", port, ret);

    return ret;
}

static void
tp380d_asic_write(uint16_t port, uint8_t val, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    const uint8_t  old = dev->regs[port & 7];

    tp380d_log("TP380D ASIC: write %04X = %02X\n", port, val);
    if ((port & 0xfff8) != TP380D_ASIC_BASE)
        return;

    if ((port & 7) == 0)
        tp380d_ec_write_cmd(&dev->ec, val);
    else if ((port & 7) == 1)
        tp380d_ec_write_data(&dev->ec, val);
    else if ((port & 7) == 7)
        dev->idx[dev->regs[6]] = val;
    if ((port & 7) != 7)
        dev->regs[port & 7] = val;
    if (((port & 7) == 2) && ((old ^ val) & 0x03))
        tp380d_asic_set_page(dev);
}

static void
tp380d_asic_pcs(uint16_t base, uint16_t size, int enable, void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    if (dev->base) {
        io_removehandler(dev->base, dev->size, tp380d_asic_read, NULL, NULL, tp380d_asic_write, NULL, NULL, dev);
        dev->base = 0;
    }
    if (enable) {
        dev->base = base;
        dev->size = size;
        io_sethandler(dev->base, dev->size, tp380d_asic_read, NULL, NULL, tp380d_asic_write, NULL, NULL, dev);
    }
    tp380d_log("TP380D ASIC: decode %s, base %04X\n", dev->base ? "on" : "off", base);
}

/* Latch input edges on the UI thread. Only the emulation thread drives
   SRBTN# or changes the EC mailbox, even for taps shorter than a tick. */
static atomic_uint tp380d_fn_events;
static atomic_int  tp380d_suspended;

#define TP380D_KEY_NORMAL (1u << 12)
#define TP380D_KEY_WAKE   (1u << 13)

static void
tp380d_suspend(int suspended)
{
    atomic_store(&tp380d_suspended, suspended);
}

static int
tp380d_fn_key(int key)
{
    if (atomic_load(&tp380d_suspended)) {
        if (!key)
            atomic_fetch_or(&tp380d_fn_events, TP380D_KEY_WAKE);
        return 1;
    }
    if (key)
        atomic_fetch_or(&tp380d_fn_events, key < 0 ? TP380D_KEY_NORMAL : 1u << (key - 1));
    return 0;
}

static void
tp380d_fn_poll(tp380d_asic_t *dev)
{
    const unsigned events = atomic_exchange(&tp380d_fn_events, 0);

    if (atomic_load(&tp380d_suspended)) {
        if (events & TP380D_KEY_WAKE)
            mpiix_srbtn(dev->mpiix);
        return;
    }

    /* On the laptop a new key with Fn up restores the display [M].
       The actual EC code is unknown; 20h restores it in the BIOS [E]. */
    if (dev->ec.screen_off && (events & TP380D_KEY_NORMAL)) {
        dev->ec.screen_off = 0;
        tp380d_ec_event(dev, TP380D_EV_SCREEN_ON);
    }
    for (int i = 0; i < 12; i++) {
        if (events & (1u << i))
            tp380d_ec_event(dev, TP380D_EV_FN_F1 + i);
    }
}

static void
tp380d_asic_tick(void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    dev->counter++;
    if (dev->fn_keys)
        tp380d_fn_poll(dev);
    timer_on_auto(&dev->tick, 1000000.0 / 256.0);
}

static void
tp380d_asic_reset(void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;

    memset(dev->regs, 0x00, sizeof(dev->regs));
    memset(dev->idx, 0x00, sizeof(dev->idx));
    /*
       Index 08h bit 0: the boot block (F000:E500, called at E1B7) tests it. Clear,
       it jumps to a serial-console ROM monitor on COM1 (0:CB86 after a copy to
       RAM); set, it runs the normal POST [B]. That the laptop's value is 01h at
       power-on follows from its booting normally; the other bits are unknown [I].
     */
    dev->idx[0x08] = 0x01;
    tp380d_asic_set_page(dev);

    /* The bytes a 380D read with AC connected and its one battery full [M]: no
       percentage or time estimate, and the second battery's block all FFh. */
    memset(dev->batt, 0x00, sizeof(dev->batt));
    dev->batt[1] = 0x80 | TP380D_BATT_AC | TP380D_BATT_PRESENT | 0x06;
    dev->batt[3] = 0xff;
    dev->batt[4] = 0x7f;
    dev->batt[5] = 0xff;
    dev->batt[6] = 0xff;
    memset(&dev->batt[8], 0xff, 8);

    dev->ec.info        = NULL;
    dev->ec.cmd         = 0x00;
    dev->ec.nparam      = 0;
    dev->ec.out_count   = 0;
    dev->ec.event_count = 0;
    tp380d_suspend(0);
    atomic_store(&tp380d_fn_events, 0);
    dev->ec.screen_off  = 0;
    dev->ec.spd_ptr     = 0;
}

static void tp380d_soft_reset(void *priv);

static void *
tp380d_asic_init(UNUSED(const device_t *info))
{
    tp380d_asic_t *dev = (tp380d_asic_t *) calloc(1, sizeof(tp380d_asic_t));

    dev->flash = device_add(&intel_flash_bxt_paged_device);
    tp380d_ec_spd_init(&dev->ec);
    tp380d_asic_reset(dev);
    timer_add(&dev->tick, tp380d_asic_tick, dev, 0);
    timer_on_auto(&dev->tick, 1000000.0 / 256.0);

    soft_reset_hook      = tp380d_soft_reset;
    soft_reset_hook_priv = dev;

    dev->nvr = device_get_priv(&nvr_at_device);
    {
        char  fn[] = "tp380d_cmos2.nvr";
        char  md[] = "rb";
        FILE *fp   = nvr_fopen(fn, md);

        if (fp != NULL) {
            if (fread(dev->alt, 1, sizeof(dev->alt), fp) != sizeof(dev->alt))
                memset(dev->alt, 0x00, sizeof(dev->alt));
            fclose(fp);
        }
    }

    return dev;
}

/* The BIOS's IRQ0 test (E000:49B8) sets PIT channel 0 to mode 0 and unmasks IRQ0
   without reprogramming it first, and fails with error 103 if a request is
   already waiting. A channel DOS or Windows left free-running latches one
   while IRQ0 is masked, so a warm restart (KBC reset pulse) halted there. The
   real laptop restarts from Windows [M], so its channel 0 is quiet after the
   reset. How the real chipset does that is unmeasured [I]; this puts channel 0
   in mode 0 awaiting a count, the state a reset leaves, through the control
   port so the board's wiring is kept. */
static void
tp380d_soft_reset(void *priv)
{
    tp380d_asic_t *dev = (tp380d_asic_t *) priv;
    /* POST resets the processor itself to leave protected mode, with a shutdown
       code in CMOS 0Fh; that is not a restart and the BIOS has set the timer up. */
    if ((dev->nvr->regs[0x0f] == 0x00) && (pit_devs[0].data != NULL))
        pit_devs[0].write(0x43, 0x30, pit_devs[0].data);
}

static void
tp380d_asic_close(void *priv)
{
    tp380d_asic_t *dev  = (tp380d_asic_t *) priv;
    if (soft_reset_hook == tp380d_soft_reset)
        soft_reset_hook = NULL;
    char           fn[] = "tp380d_cmos2.nvr";
    char           md[] = "wb";
    FILE          *fp   = nvr_fopen(fn, md);

    if (fp != NULL) {
        fwrite(dev->alt, 1, sizeof(dev->alt), fp);
        fclose(fp);
    }
    if (dev->fn_keys)
        keyboard_fn_handler = NULL;
    mouse_ps2_trackpoint_wire(0, 1);
    free(priv);
}

static const device_t tp380d_asic_device = {
    .name          = "IBM ThinkPad 380D ASIC",
    .internal_name = "tp380d_asic",
    .flags         = 0,
    .local         = 0,
    .init          = tp380d_asic_init,
    .close         = tp380d_asic_close,
    .reset         = tp380d_asic_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_config_t tp380d_config[] = {
    // clang-format off
    {
        .name           = "fn_keys",
        .description    = "Win + F1-F12 act as Fn + F1-F12",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name           = "epr",
        .description    = "Docked in an Enhanced Port Replicator",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t tp380d_device = {
    .name          = "IBM ThinkPad 380D",
    .internal_name = "tp380d",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = tp380d_config
};

/* The flash holds the machine's vital product data at F000:FFA0: the BIOS ID, then
   the 7-character system unit serial number, the 11-character system board serial
   number and the 7-character type-model, then a byte that makes the sum from the
   BIOS ID on 00h [M: live capture; B: A000:B7CC, ThinkPad Features reads them
   through SMAPI]. The update image has spaces in the three fields (the updater
   keeps a real unit's). A VM that has no flash file yet gets numbers of its own,
   made once, which the flash file then keeps like a real unit does. */
#define TP380D_VPD_ID   0x5ffad
#define TP380D_VPD_DATA 0x5ffb6
#define TP380D_VPD_SUM  0x5ffcf

static char
tp380d_vpd_char(const int letter)
{
    return letter ? (char) ('A' + (random_generate() % 26)) : (char) ('0' + (random_generate() % 10));
}

static void
tp380d_vpd_generate(void)
{
    /* D = digit, L = letter: the formats of a real 380D's numbers. */
    static const char unit_fmt[]  = "DDLLDDD";
    static const char board_fmt[] = "DLLLLDDDDLL";
    uint8_t           sum         = 0;
    char              fn[1024];
    FILE             *fp;

    /* A VM that has its flash file already keeps whatever is in it. */
    snprintf(fn, sizeof(fn), "%s.bin", machine_get_nvr_name_ex(machine));
    fp = nvr_fopen(fn, "rb");
    if (fp != NULL) {
        fclose(fp);
        return;
    }

    /* Only an image with blank fields. */
    for (int i = 0; i < 25; i++)
        if (rom[TP380D_VPD_DATA + i] != ' ')
            return;

    for (int i = 0; i < 7; i++)
        rom[TP380D_VPD_DATA + i] = tp380d_vpd_char(unit_fmt[i] == 'L');
    for (int i = 0; i < 11; i++)
        rom[TP380D_VPD_DATA + 7 + i] = tp380d_vpd_char(board_fmt[i] == 'L');
    memcpy(&rom[TP380D_VPD_DATA + 18],
           (cpu_s->rspeed == 166666666) ? "26356AU" : "26353AU", 7);

    for (uint32_t i = TP380D_VPD_ID; i < TP380D_VPD_SUM; i++)
        sum += rom[i];
    rom[TP380D_VPD_SUM] = (uint8_t) -sum;
}

int
machine_at_tp380d_init(const machine_t *model)
{
    int   ret;
    int   epr;
    void *mpiix;
    void *asic;

    /* The whole 512 KiB flash; file offset = flash offset [B]. */
    ret = bios_load_linear("roms/machines/tp380d/i1et49ww.bin",
                           0x00080000, 524288, 0);

    if (bios_only || !ret)
        return ret;

    tp380d_vpd_generate();

    machine_at_common_init(model);

    tp380d_log("TP380D: a generic KBC stands in "
               "for the IBM keyboard controller\n");

    /* The two devices behind the bridge take the normal slots in this order:
       the NM2093 at 03h, then the PD6729 at 13h [M: pci.txt]. */
    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x03, PCI_CARD_NORMAL, 1, 0, 0, 0);
    pci_register_slot(0x13, PCI_CARD_NORMAL, 2, 0, 0, 0);

    /* The Enhanced Port Replicator's TI PCI1131 is device 07h, both functions on PIRQB [B: POST
       E000:6DC9 looks for it there, the B10Eh routing table]. Docking is read at power-on only. */
    device_context(model->device);
    epr = machine_get_config_int("epr");
    device_context_restore();
    if (epr)
        pci_register_slot(0x07, PCI_CARD_NORMAL, 2, 2, 0, 0);

    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));
    /* The onboard Crystal CS4236 [PSREF]; the BIOS configures it through SLAM at POST [B]. */
    if (sound_card_current[0] == SOUND_INTERNAL)
        device_add(machine_get_snd_device(machine));
    /* Here, not in pcmcia_reset(), so that it takes slot 13h whatever else is fitted. */
    if (pcmcia_enabled && pcmcia_controller_is_internal(pcmcia_controller_type))
        device_add(machine_get_pcmcia_device(machine));
    /* After the PD6729, so that it takes slot 07h and sockets C and D. */
    if (epr) {
        if (pcmcia_enabled && pcmcia_controller_is_internal(pcmcia_controller_type))
            device_add(&pcic_pci1131_device);
        else
            tp380d_log("TP380D: the dock's PCI1131 needs the internal PC Card controller\n");
    }

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);
    device_add(&i430mx_device);
    mpiix = device_add(&mpiix_device);
    device_add_params(&pc873xx_device, (void *) (PC87338 | PCX730X_02E));
    asic                            = device_add(&tp380d_asic_device);
    ((tp380d_asic_t *) asic)->mpiix = mpiix;
    device_context(model->device);
    ((tp380d_asic_t *) asic)->fn_keys = machine_get_config_int("fn_keys");
    device_context_restore();
    if (((tp380d_asic_t *) asic)->fn_keys) {
        keyboard_fn_handler = tp380d_fn_key;
        mpiix_set_suspend_handler(mpiix, tp380d_suspend);
    }
    mpiix_set_pcs_handler(mpiix, tp380d_asic_pcs, asic);
    mouse_ps2_trackpoint_wire(1, 1);
    mpiix_set_smout_handler(mpiix, tp380d_smout, asic);

    return ret;
}
