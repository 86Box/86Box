/* NEC PC-98 DIP switches, software switches and display frequency. */

#include <string.h>

#include "pc98_board.h"
#include <86box/io.h>
#include <86box/machine.h>
#include <86box/sound.h>
#include <86box/plat_unused.h>

#define PC98_VX_DSW3_DEFAULT 0x7eu

/* DA software-DIP NVR image: five decoded bytes. */
#define PC98_DA_SDIP_SIZE 5u

static char *
pc98_sdip_filename(pc98_model_t model)
{
    switch (model) {
        case PC98_MODEL_BX4: return (pc98_board_variant == PC98_VARIANT_XE10) ? "pc9821xe10.sdip" : "pc9801bx4.sdip";
        case PC98_MODEL_DA:  return "pc9801da.sdip";
        case PC98_MODEL_AP2: return (pc98_board_variant == PC98_VARIANT_AN) ? "pc9821an.sdip" : "pc9821ap2.sdip";
        default:            return "pc9801vx.sdip";
    }
}

/* DA 861Eh bit5=0 removes the 128KB at 80000h-9FFFFh: the real machine
 * reads/writes it as absent (DAMAP LOW 0/32), while bit5=1 maps it as the
 * top 128KB of the 640KB base (32/32).  Reads return open-bus FFh and writes
 * are discarded, which is how the 86Box memory core exposes an absent range. */
static uint8_t
pc98_da_ram_hole_read_b(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffu;
}

static uint16_t
pc98_da_ram_hole_read_w(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffu;
}

static uint32_t
pc98_da_ram_hole_read_l(uint32_t addr, void *priv)
{
    (void) addr;
    (void) priv;
    return 0xffffffffu;
}

static void
pc98_da_ram_hole_write_b(uint32_t addr, uint8_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_w(uint32_t addr, uint16_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_write_l(uint32_t addr, uint32_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}

static void
pc98_da_ram_hole_update(pc98_mb_t *d)
{
    if (d->model != PC98_MODEL_DA || d->da_ram_hole.size == 0)
        return;
    if (d->sdip[2] & 0x20u)
        mem_mapping_disable(&d->da_ram_hole);
    else
        mem_mapping_enable(&d->da_ram_hole);
}

/* DA software DIP and strap bytes.
 *
 * 841Eh bit 0, 851Eh bit 4 and 861Eh bit 7 are odd-parity bits.  The
 * DA boot ROM at 0xE0155 checks 861Eh; if its parity is even it writes
 * 841Eh=7Fh, 851Eh=E3h and 861Eh=7Fh, resetting the whole set.  Setup
 * writes the parity bit itself, so keep the bytes exactly as the guest
 * wrote them and do not synthesize parity on read: a raw write with bad
 * parity must survive until the next boot, just as on the real machine.
 *
 * 861Eh bit 5 selects the internal RAM size: 1 = 640KB base, 0 = 512KB
 * base (real-machine POST, 2026-12-09).  The boot ROM reads 7FDBh bit 6
 * before choosing its memory table; the emulated DA mirrors the switch by
 * leaving 80000h-9FFFFh unmapped when bit 5 is clear.
 *
 * 881Eh is a read-only strap on the DA: the real machine returns FFh
 * and ignores writes, so the 26K IRQ stays fixed at INT5/IRQ12.  The
 * YM2203 status bit 7 seen in SNDIRQ is its BUSY flag, not an IRQ flag.
 * 8B1Eh is likewise not touched by the IPL or the 26K sound ROM; do not
 * attach behavior that firmware cannot see.
 */
static void
pc98_sdip_translate(pc98_mb_t *d)
{
    const unsigned old_bank = pc98_fdc_selected_bank(d);

    if (d->model == PC98_MODEL_DA) {
        /* The DA decodes 841Eh/851Eh/861Eh as its three software-DIP
         * bytes and stores 881Eh/8B1Eh as two more.  It has no bank latch.
         * dsw1 bit 0 is the physical display-type switch and reads as the
         * DA high-resolution default; 841Eh bit 0 is parity, not SW1-1.
         * 861Eh bit 0/1 have the opposite polarity to 86Box's dsw3 FDD
         * mode bits.  861Eh bit 5 is the internal-RAM-space switch; it
         * drives dsw3 bit 5 inverted so 7FDBh bit 6 reads 0 for 640KB
         * (real DADIP 02h) and 1 for 512KB.  Bit 7 is parity, not SW3-8. */
        d->dsw1 = (uint8_t) ((d->sdip[0] & 0xfeu) | 1u);
        d->dsw2 = (uint8_t) (d->sdip[1] & 0xefu);
        d->dsw3 = (uint8_t) (((~d->sdip[2]) & 0x23u) | (d->sdip[2] & 0x1cu));
        pc98_da_ram_hole_update(d);
    } else {
        d->dsw1 = d->sdip[0] | 1u;
        d->dsw2 = (uint8_t) (d->sdip[1] & 0xefu);
        /* 871Eh bit 5 is the AP2 board's sound-presence strap.  Do not
         * derive PPI 31h bit 4 from it: the AP2 firmware treats that
         * input as "onboard sound present" and re-enables the sound
         * function in A3FEAh on every cold boot, so Setup's
         * "use no sound" choice cannot survive a reboot.  Keep 871Eh
         * itself untouched; only the derived strap is held low. */
        if (d->model != PC98_MODEL_AP2)
            d->dsw2 |= (uint8_t) ((d->sdip[3] & 0x20u) >> 1);
        d->dsw3 = ((d->sdip[2] & 3u) ^ 1u) | (d->sdip[2] & 0x7cu);
    }
    if (pc98_fdc_selected_bank(d) != old_bank) {
        pc98_fdc_apply_core_route(d);
        pc98_fdc_apply_dma_gate(d);
    }
    if (d->video) {
        /* The DA setup table is explicit: SW2-8 ON = GDC 5 MHz, and the
         * factory byte 851Eh=8Ah has bit 7 set while the setup screen shows
         * 5 MHz.  BX4 keeps the inverted convention of its own image. */
        if (d->model == PC98_MODEL_DA)
            d->video->graph_clock_fast = (d->dsw2 & 0x80u) != 0;
        else
            d->video->graph_clock_fast = !(d->dsw2 & 0x80u);
        /* Front-bank SDIP 8E1Eh bit 2 maps the CG backup RAM over 56xx/57xx. */
        if ((d->model == PC98_MODEL_AP2) &&
            pc9801_video_set_cg_backup(d->video_dev, (d->sdip[10] & 0x04u) != 0))
            nec_pc98_update_sound_switch(d->chipset);
    }
}

static int
pc98_sdip_load(pc98_mb_t *d)
{
    uint8_t image[sizeof(d->sdip)];
    const size_t size = (d->model == PC98_MODEL_DA) ? PC98_DA_SDIP_SIZE
                                                    : sizeof(d->sdip);
    char *path = pc98_sdip_filename(d->model);

    memset(d->sdip, 0xff, sizeof(d->sdip));
    FILE *f = nvr_fopen(path, "rb");
    if (!f)
        return 0;

    const size_t got = fread(image, 1, size, f);
    const int valid = (got == size) && (fgetc(f) == EOF);
    fclose(f);
    if (!valid) {
        pclog("[PC98] %s: invalid software-DIP image, using defaults\n", path);
        (void) remove(nvr_path(path));
        return 0;
    }
    memcpy(d->sdip, image, size);
    pc98_sdip_translate(d);
    return 1;
}

void
pc98_sdip_save(const pc98_mb_t *d)
{
    FILE *f = nvr_fopen(pc98_sdip_filename(d->model), "wb");
    if (!f)
        return;
    /* A DA image is the five raw bytes, not the BX4 24-byte bank image. */
    const size_t size = (d->model == PC98_MODEL_DA) ? PC98_DA_SDIP_SIZE
                                                   : sizeof(d->sdip);
    (void) fwrite(d->sdip, 1, size, f);
    fclose(f);
}

static int
pc98_sdip_da_offset(uint16_t port)
{
    switch (port) {
        case 0x841e: return 0; /* software DIP 1 */
        case 0x851e: return 1; /* software DIP 2 */
        case 0x861e: return 2; /* software DIP 3 */
        case 0x881e: return 3; /* stored, no parity bit */
        case 0x8b1e: return 4; /* stored, no parity bit */
        default:     return -1;
    }
}

static uint8_t
pc98_sdip_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = priv;
    if (d->model == PC98_MODEL_DA) {
        const int offset = pc98_sdip_da_offset(port);

        if (offset < 0)
            return 0xffu;
        switch (offset) {
            case 0:
                /* 841Eh bit 1 is the sound-BIOS disable latch, but the DA
                 * does not read that latch back: real-machine DADIP sees
                 * bit 1 set whether Setup has the ROM enabled or cut off
                 * (2026-12-09).  Keep the stored bit for the 26K mapping
                 * and force the readback high.  Keep the stored parity
                 * bit: the DA does not synthesize it on read, and the boot
                 * ROM resets all three SDIP bytes when 861Eh carries bad
                 * parity.  Masking bit 0 here made a valid 841Eh=7Fh read
                 * back as 7Eh (even parity) and triggered that reset. */
                return (uint8_t) (d->sdip[offset] | 0x02u);
            case 1:
            case 2:
                return d->sdip[offset];
            case 3:
                /* 881Eh is a read-only strap on the DA: the real machine
                 * always returns FFh and DA881E writes have no effect. */
                return 0xffu;
            case 4:
                /* The DA hard-wires 8B1Eh to F2h (bit 6 = ROM BASIC
                 * present) and ignores writes; keep the readback stable
                 * even if an older five-byte image stored something else. */
                return 0xf2u;
            default:
                return d->sdip[offset];
        }
    }
    return d->sdip[d->sdip_bank * 12u + ((port >> 8) - 0x84u)];
}

static void
pc98_sdip_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = priv;
    if (d->model == PC98_MODEL_DA) {
        const int offset = pc98_sdip_da_offset(port);
        if (offset < 0)
            return;
        /* 881Eh and 8B1Eh are read-only straps on the DA.  881Eh
         * always reads FFh (DA881E has no effect); 8B1Eh is likewise
         * not writable.  Do not let the guest change the stored byte. */
        if (offset == 3 || offset == 4)
            return;
        /* Store the byte exactly as written, including its odd-parity bit.
         * The real DA does not synthesize parity on read: a guest that
         * writes bad parity persists it, and the boot ROM resets all three
         * SDIP bytes when 861Eh fails its check.  BIOS Setup supplies the
         * correct parity itself. */
        if (d->sdip[offset] == val)
            return;
        d->sdip[offset] = val;
        if (offset == 0)
            pc98_26k_set_internal_bios(!(val & 0x02u));
        pc98_sdip_translate(d);
        pc98_sdip_save(d);
        return;
    }
    if (port == 0x8f1f) {
        if (val == 0x80u || val == 0xc0u)
            d->sdip_bank = (val >> 6) & 1u;
    } else {
        const unsigned offset = d->sdip_bank * 12u + ((port >> 8) - 0x84u);
        if (d->sdip[offset] == val)
            return;
        d->sdip[offset] = val;
        pc98_sdip_translate(d);
        /* Persist guest writes, including setup followed by an immediate
         * reset. No firmware bytes or synthesized parity are supplied. */
        pc98_sdip_save(d);
    }
}

static uint8_t
pc98_display_frequency_in(uint16_t port, void *priv)
{
    (void) port;
    return ((pc98_mb_t *) priv)->display_frequency;
}

static void
pc98_display_frequency_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;
    /* Later PC-98 monitor-frequency selector. Bits 0..1 are writable;
     * bit 7 stays low. */
    d->display_frequency = val & 3u;
    pc9801_video_set_display_freq(d->video_dev, d->display_frequency);
}

uint8_t
pc98_mb_sdip(const void *priv, unsigned index)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;

    if ((d == NULL) || (index >= sizeof(d->sdip)))
        return 0xffu;
    return d->sdip[index];
}

void
pc98_sdip_install_io(pc98_mb_t *d)
{
    if (d->model == PC98_MODEL_DA) {
        /* Three software-DIP bytes plus the stored 881Eh/8B1Eh; the DA
         * has no bank latch (bauxite wiki, Undoc2 io_sdip.txt). */
        io_sethandler(0x841e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x851e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x861e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x881e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x8b1e, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
    } else if (PC98_MODEL_IS_486(d->model)) {
        for (uint16_t p = 0x841e; p <= 0x8f1e; p += 0x100)
            io_sethandler(p, 1, pc98_sdip_in, NULL, NULL, pc98_sdip_out, NULL, NULL, d);

        io_sethandler(0x8f1f, 1, NULL, NULL, NULL, pc98_sdip_out, NULL, NULL, d);
        io_sethandler(0x09a8, 1, pc98_display_frequency_in, NULL, NULL,
                      pc98_display_frequency_out, NULL, NULL, d);
    }
}

void
pc98_switches_init(pc98_mb_t *d)
{
    /* VX factory DIP defaults.  In particular SW2 bit 1 must be 1: a zero
     * selects Terminal Mode and the firmware intentionally avoids the normal
     * local display path.  SW1 bit 0 selects the normal PC-98 24 kHz display.
     * SW1-3 reads high for a CRT, rather than a plasma display. */
    d->dsw1 = PC98_SW1_1 | PC98_SW1_3;
    d->dsw2 = 0xe3;
    if ((d->model == PC98_MODEL_VX) && machine_get_config_int("gdc_clock_fast"))
        d->dsw2 &= ~0x80u;
    if (d->video) {
        d->video->graph_clock_fast   = !(d->dsw2 & 0x80u);
        d->video->ex_video_ff[0x41]  = d->video->ex_video_ff[0x42] = d->video->graph_clock_fast ? 1u : 0u;
    }
    /* The VX ships with SW3-1 and SW3-2 OFF. BEh D2 reads 0 for automatic
     * switching and D3 reads 1 for the 1MB startup preference. */
    d->dsw3 = PC98_VX_DSW3_DEFAULT;
    if (d->model == PC98_MODEL_VX) {
        if (machine_get_config_int("floppy_fixed_ports"))
            d->dsw3 |= 1u;
        d->floppy_startup_density = machine_get_config_int("floppy_startup_density");
    } else if (PC98_MODEL_IS_486(d->model)) {
        if (!pc98_sdip_load(d))
            pc98_sdip_translate(d);
    } else if (d->model == PC98_MODEL_DA) {
        /* The DA setup menu stores five software-DIP bytes (841Eh/851Eh/861Eh
         * plus the extended 881Eh/8B1Eh storage) in battery-backed memory.
         * With no saved image, use the factory-menu values from the DA
         * guidebook screenshots: 841Eh=34h, 851Eh=8Ah, 861Eh=A1h (parity bits
         * are generated on read).  This keeps the ports and the normalized dsw
         * bytes consistent instead of exposing all-ones. */
        if (machine_get_config_int("initialize_memory_switch")) {
            (void) remove(nvr_path("pc9801da.sdip"));
            pc98_log("[PC98] DA: memory switch initialized (front DIP SW3)\n");
        }
        if (!pc98_sdip_load(d)) {
            memset(d->sdip, 0xff, sizeof(d->sdip));
            d->sdip[0] = 0x34u;
            d->sdip[1] = 0x8au;
            d->sdip[2] = 0xa1u;
            d->sdip[3] = 0xffu;
            d->sdip[4] = 0xf2u; /* real DA hard-wires 8B1Eh; see pc98_sdip_in */
            pc98_sdip_translate(d);
        }
        mem_mapping_add(&d->da_ram_hole, 0x80000u, 0x20000u,
                        pc98_da_ram_hole_read_b, pc98_da_ram_hole_read_w, pc98_da_ram_hole_read_l,
                        pc98_da_ram_hole_write_b, pc98_da_ram_hole_write_w, pc98_da_ram_hole_write_l,
                        NULL, MEM_MAPPING_INTERNAL, d);
        pc98_da_ram_hole_update(d);

    }
}
