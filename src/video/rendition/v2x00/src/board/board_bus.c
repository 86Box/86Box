/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-053, RDV-EVID-061, RDV-EVID-074, RDV-EVID-076, RDV-EVID-077: PCI and native register
 * bridge (Rendition §5/§6). No unknown register returns a fabricated success: unsupported writes
 * are stored only as diagnostic shadow bytes, not as functional hardware.
 */
#include "../memory_controller/fabric_internal.h"
#include "../risc/pipeline_internal.h"
#include "rdv2x/board_bus.h"
#include "rdv2x/vga_compat.h"
#include "vrd_board_jit.h"
#include <stdlib.h>
#include <string.h>

static uint32_t bar_mask(unsigned bar) {
    return bar == 0u ? 0xff000000u : bar == 1u ? 0xffffff01u : 0xfffc0000u;
}
static uint8_t read_byte(uint32_t n, unsigned index) {
    return (uint8_t)(n >> (8u * index));
}
static void wr32(uint8_t *mem, unsigned off, uint32_t n) {
    for (unsigned i = 0; i < 4u; ++i)
        mem[off + i] = read_byte(n, i);
}
/* V2200 Rev B §5 Table 5 p38, §5.15 Table 5.15a p48, §7 Table 7a p51,
 * §8 Table 8a p53: map RISC MMIO peripheral addresses to native PCI offsets. */
static bool risc_native_map(uint32_t address, unsigned *offset, bool *byte_reg, bool *read_only) {
    *byte_reg = false;
    *read_only = false;
    if (address >= 0xffe00400u && address <= 0xffe00560u && !(address & 31u)) {
        *offset = (address - 0xffe00000u) / 8u; /* 0x80..0xac: CRTC, MemCtl, CursorBase */
        return true;
    }
    if (address >= 0xffe00580u && address <= 0xffe005f8u && !(address & 7u)) {
        *offset = 0xb0u + (address - 0xffe00580u) / 8u; /* 0xb0..0xbf: Palette & Cursor */
        *byte_reg = true;
        return true;
    }
    if (address == 0xffe00600u) {
        *offset = 0xc0u; /* PClkPLL */
        return true;
    }
    if (address == 0xffe00620u) {
        *offset = 0x68u; /* SClkPLL (RISC read-only per Table 5.15a) */
        *read_only = true;
        return true;
    }
    if (address >= 0xffe00680u && address <= 0xffe006e0u && !(address & 31u)) {
        *offset = 0xd0u + (address - 0xffe00680u) / 8u; /* 0xd0..0xdc: VideoIn & WriteIntr */
        return true;
    }
    return false;
}

static bool v1000_peripheral(uint32_t address, unsigned *offset) {
    if (address < 0xffe00400u || address >= 0xffe00800u)
        return false;
    *offset = 0x80u + (address - 0xffe00400u) / 8u;
    return true;
}
/* Rev B §10 Table 10: context readback has zero in unused bits. Keep raw
 * SPR values available to the register model and the renderer. */
static rdv_result board_pixel_state_read(const rdv_board_bus *b, uint8_t index, uint32_t *out) {
    static const uint32_t read_mask[RDV_PIXEL_TEX4_PALETTE_FIRST] = {
        [RDV_PIXEL_SRC_MODE] = 0x0003feffu,
        [RDV_PIXEL_SRC_MASK] = 0x07ff07ffu,
        [RDV_PIXEL_STRIDE] = 0x00777777u,
        [RDV_PIXEL_DST_MODE] = 0x03fd7fffu,
        [RDV_PIXEL_DST_FMT] = 0x0000000fu,
        [RDV_PIXEL_PAT_MODE] = 0x0003001fu,
        [RDV_PIXEL_PAT_OFFSET] = 0x0000001fu,
        [RDV_PIXEL_DITHER_OFFSET] = 0x00000033u,
        [RDV_PIXEL_FOG_COLOR] = 0x00ffffffu,
        [RDV_PIXEL_YUV_CONTRAST] = 0x000000ffu,
        [RDV_PIXEL_PICK] = 0x00030000u,
        [RDV_PIXEL_ALPHA_THRESHOLD] = 0x000000ffu,
        [RDV_PIXEL_SPEC_COLOR] = 0x00ffffffu,
    };
    rdv_result rc = rdv_pixel_registers_read(&b->pixel_state, index, out);
    if (rc == RDV_OK && index < RDV_PIXEL_TEX4_PALETTE_FIRST) {
        uint32_t mask = read_mask[index];
        if (index == RDV_PIXEL_SCISSOR_X || index == RDV_PIXEL_SCISSOR_Y) {
            const rvux_pixel_config *pixel = &b->device.risc.profile.pixel;
            mask = ((1u << pixel->scissor_min_bits) - 1u) |
                   (((1u << pixel->scissor_max_bits) - 1u) << 16);
        }
        if (mask)
            *out &= mask;
    }
    return rc;
}

static rdv_result board_risc_mmio_read(void *user, uint32_t address, unsigned width,
                                       uint32_t *out) {
    rdv_board_bus *b = user;
    unsigned off;
    bool byte_reg, read_only;
    if (!b || !b->initialized || !out)
        return RDV_ERR_CONFIG;
    const bool v1000 = b->device.chip == RDV_CHIP_V1000;
    if (v1000 && v1000_peripheral(address, &off)) {
        const bool ramdac = off >= 0xb0u && off < 0xc0u;
        const unsigned native_width = ramdac ? 1u : width == 2u ? 4u : width;
        if (!b->native_read_hook ||
            !b->native_read_hook(b->native_changed_user, off, native_width, out))
            return RDV_ERR_UNIMPLEMENTED;
        if (width == 2u)
            *out = (*out >> ((address & 2u) ? 0u : 16u)) & 0xffffu;
        return RDV_OK;
    }
    if (!v1000 && risc_native_map(address, &off, &byte_reg, &read_only)) {
        const unsigned native_width = byte_reg ? 1u : 4u;
        if (byte_reg ? (width != 1u && width != 4u)
                     : (width != 4u && !b->pixel_state.permissive_hardware))
            return RDV_ERR_ALIGNMENT;
        if (b->native_read_hook &&
            b->native_read_hook(b->native_changed_user, off, native_width, out))
            return RDV_OK;
        return rdv_board_native_read(b, off, native_width, out);
    }
    /* Pixel Engine & Draw shadow state readback: StateIndex * 8 (§10 Table 10 p56).
     * Indices 128..130 (Decode IR/PC/S1) are host-only (n/a for RISC). */
    if (address >= 0xffe00800u && address < 0xffe01000u && (v1000 || !(address & 7u))) {
        unsigned index = (address - 0xffe00800u) / 8u;
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        if (index >= 112u && index <= 133u && (index < 128u || index > 130u) &&
            rdv_software_graphics_read_state(&b->software_graphics, (uint8_t)index, out))
            return RDV_OK;
        if (index < RDV_PIXEL_REGISTER_COUNT)
            return board_pixel_state_read(b, (uint8_t)index, out);
        if (b->pixel_state.permissive_hardware) {
            *out = 0u;
            return RDV_OK;
        }
        return RDV_ERR_UNIMPLEMENTED;
    }
    if (b->pixel_state.permissive_hardware) {
        *out = 0u;
        return RDV_OK;
    }
    return RDV_ERR_UNIMPLEMENTED;
}
/* RDV-EVID-088: reset EPROM accesses documented write-only RISC MMIO registers
 * in bootstrap; peripheral MMIO writes mirror native registers. */
static rdv_result board_risc_mmio_write(void *user, uint32_t address, unsigned width,
                                        uint32_t value) {
    rdv_board_bus *b = (rdv_board_bus *)user;
    if (!b || !b->initialized)
        return RDV_ERR_CONFIG;
    unsigned off;
    bool byte_reg, read_only;
    if (b->device.chip == RDV_CHIP_V1000) {
        if (v1000_peripheral(address, &off) && b->native_changed) {
            const bool ramdac = off >= 0xb0u && off < 0xc0u;
            const unsigned native_width = ramdac && (off != 0xb1u || width != 4u) ? 1u : 4u;
            b->native_changed(b->native_changed_user, off, native_width, value);
        }
        return RDV_OK;
    }
    if (risc_native_map(address, &off, &byte_reg, &read_only)) {
        const bool pal_data_32 = (off == 0xb1u && width == 4u);
        const unsigned native_width = pal_data_32 ? 4u : (byte_reg ? 1u : 4u);
        if (byte_reg ? (width != 1u && width != 4u) : (width != 4u))
            return RDV_ERR_ALIGNMENT;
        if (read_only)
            return RDV_OK; /* SClkPLL is read-only for RISC (Table 5.15a) */
        const uint32_t out_val = (byte_reg && !pal_data_32) ? (value & 255u) : value;
        rdv_result rc = rdv_board_native_write(b, off, native_width, out_val);
        if (rc == RDV_OK && b->native_changed)
            b->native_changed(b->native_changed_user, off, native_width, out_val);
        return rc;
    }
    if (address == 0xffe00700u) {
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        /* Subsystem Vendor ID (low word), Subsystem ID (high word). */
        wr32(b->pci_config, 0x2cu, value);
        return RDV_OK;
    }
    if (address == 0xffe00704u) {
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        /* This dword overlaps PCI Status at config 0x06: bit 5 is the
         * 66 MHz capability flag (dword bit 21). */
        b->pci_config[0x06u] =
            (uint8_t)((b->pci_config[0x06u] & ~0x20u) | ((value & (1u << 21)) ? 0x20u : 0u));
        return RDV_OK;
    }
    if (b->pixel_state.permissive_hardware)
        return RDV_OK;
    return RDV_ERR_UNIMPLEMENTED;
}
/* RDV-EVID-080: the software renderer has one serialized work queue;
 * Sync therefore drains all earlier graphics before accepting the SPR. */
static uint32_t board_pixel_status(void *user) {
    const rdv_pixel_registers *p = user;
    return (p->pick_valid ? 0x10000u : 0u) | (p->pick_hit ? 0x20000u : 0u);
}
static rdv_result board_pixel_sync(void *user, bool conditional) {
    rdv_board_bus *b = user;
    (void)conditional;
    return rdv_risc_graphics_busy(&b->device.risc) ? RDV_STALL_DEPENDENCY : RDV_OK;
}
static void board_pixel_initialize(rdv_board_bus *b) {
    rdv_pixel_registers_init(&b->pixel_state, &b->device.mem);
    if (b->device.chip == RDV_CHIP_V1000) {
        rdv_pixel_registers_apply_hardware_defaults(&b->pixel_state);
        rdv_software_graphics_apply_hardware_defaults(&b->software_graphics);
    }
    /* RDV-EVID-133: correct GETPC relocation lets the reference driver
     * initialize the pixel state before drawing. No inferred empty reset
     * scissor is needed; unspecified reset fields remain unknown. */
}
/* RDV-EVID-131: FIFOLowIntr is latched when free entries rise above the
 * programmed watermark. Clearing its latch while still above is not an edge. */
static inline bool board_graphics_busy(const rdv_risc *r) {
    return r->graphics_fill.valid || r->graphics_tri.valid || r->graphics_draw.valid;
}
static inline void board_update_fifo_low(rdv_board_bus *b) {
    const unsigned free_entries =
        b->host_fifo_count ? 0u
                           : (unsigned)(b->device.risc.input.limit - b->device.risc.input.size);
    const bool above = free_entries > (b->native[0x49] & 31u);
    if (above && !b->fifo_low_above)
        b->interrupt_status |= 2u;
    b->fifo_low_above = above;
}

/* V2200 Rev B §3.6 Table 3.6 p27, §5.5 p42, §8 Table 8a p53:
 * Memory write interrupt watchpoints trigger on local memory writes matching
 * the double-word address[23:3] in WriteIntr0Adr (0xd8) or WriteIntr1Adr (0xdc). */
static void board_check_write_intr(rdv_board_bus *b, uint32_t address, unsigned bytes) {
    if (!b || !bytes || address >= RDV_LOCAL_MAX)
        return;
    const uint32_t first_dw = address & 0x00fffff8u;
    const uint32_t last_dw = (address + bytes - 1u) & 0x00fffff8u;
    for (unsigned i = 0u; i < 2u; ++i) {
        if (!b->write_intr_armed[i])
            continue;
        const uint32_t target = b->write_intr_addr[i] & 0x00fffff8u;
        if (target >= first_dw && target <= last_dw) {
            b->interrupt_status |= (uint16_t)(1u << (11u + i));
            if (i == 0u)
                b->device.risc.riscintr = (b->device.risc.riscintr & ~(1u << 15u)) | (1u << 4u);
            else
                b->device.risc.riscintr |= (1u << 5u) | (1u << 15u);
        }
    }
}
static void board_write_watch(void *user, uint32_t address, unsigned bytes) {
    board_check_write_intr((rdv_board_bus *)user, address, bytes);
}
static rdv_result board_bus_init(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes,
                                  const uint8_t *risc_rom, size_t rom_bytes,
                                  const rdv_fabric_profile *fabric, const rvux_profile *profile) {
    rdv_pci_identity identity;
    rdv_result rc;
    rvux_profile v1000;
    if (!b || !vram || !fabric || bytes < 4u || (bytes & 3u) || bytes > RDV_LOCAL_MAX ||
        rdv_pci_identity_for(chip, &identity) != RDV_OK)
        return RDV_ERR_CONFIG;
    memset(b, 0, sizeof(*b));
    rdv_device_init(&b->device, chip, vram, bytes, risc_rom, rom_bytes);
    if (!profile && chip == RDV_CHIP_V1000) {
        if (!rvux_profile_load(&v1000, "v1000"))
            return RDV_ERR_CONFIG;
        profile = &v1000;
    }
    if (profile) {
        rc = rdv_risc_set_profile(&b->device.risc, profile);
        if (rc != RDV_OK)
            return rc;
    }
    if (chip == RDV_CHIP_V1000)
        b->device.risc.strict_hazards = false;
    b->device.mem.mmio_user = b;
    b->device.mem.mmio_write = board_risc_mmio_write;
    b->device.mem.mmio_read = board_risc_mmio_read;
    /* RELDIAG5 builds 0x01e00400 for host-injected CRTC stores. */
    if (chip == RDV_CHIP_V1000)
        b->device.mem.mmio_alias_base = 0x01e00000u;
    b->device.mem.write_watch_user = b;
    b->device.mem.write_watch = NULL;
    b->risc_reset_armed = chip == RDV_CHIP_V2200 || (chip == RDV_CHIP_V1000 && rom_bytes);
    rc = rdv_fabric_init(&b->fabric, fabric);
    if (rc != RDV_OK)
        return rc;
    rc = rdv_fabric_attach(&b->fabric, &b->device.mem);
    if (rc != RDV_OK)
        return rc;
    if (b->device.risc.profile.fabric_enabled) {
        rc = rdv_fabric_bind_risc(&b->fabric, &b->device.risc);
        if (rc != RDV_OK) {
            rdv_fabric_detach(&b->fabric);
            return rc;
        }
    } else {
        /* DMA and the renderer still use the fabric. With RISC timing off,
         * instruction and data reads go directly to live memory. */
        b->device.mem.read_observer = NULL;
        b->device.mem.read_observer_user = NULL;
    }
    wr32(b->pci_config, 0, ((uint32_t)identity.device_id << 16) | identity.vendor_id);
    b->pci_config[0x0a] = 0x00u; /* VGA compatible class, see spec §5.1 */
    b->pci_config[0x0b] = 0x03u;
    b->pci_config[0x3d] = 1u; /* INTA# */
    b->pci_config[0x14] = 1u; /* I/O space BAR1 */
    b->risc_held = true;
    b->fifo_low_above = true;
    b->chip_idle_previous = true; /* reset starts held and idle */
    b->native[0x48] = 2u;         /* HoldRISC = 1 at reset */
    b->native[0x72] = 2u;         /* VGA_Mode = 1 at reset */
    b->native[0x5c] = 4u;         /* VGA_Extend Compatibility = 4, spec 5.11 */
    b->device.vga_mode = true;
    b->device.display_mode_known = true;
    b->memctl = 1u << 13; /* HoldRefreshUntilBlank, spec §5.13 */
    /* RDV-EVID-082: use shared RISC VRAM/FIFO and explicit SDRAM mask
     * semantics until the guest selects SGRAM in MemCtl. */
    rdv_software_graphics_init(&b->software_graphics, &b->device.risc, false);
    b->software_graphics.fabric = &b->fabric;
    board_pixel_initialize(b);
    rdv_pixel_registers_bind_sync(&b->pixel_state, b, board_pixel_sync);
    rdv_risc_bind_pixel_status(&b->device.risc, &b->pixel_state, board_pixel_status);
    rdv_risc_bind_pixel_registers(&b->device.risc, &b->pixel_state, rdv_pixel_registers_write);
    rdv_software_graphics_bind_pixels(&b->software_graphics, &b->pixel_state);
    {
        const rdv_graphics_interface graphics =
            rdv_software_graphics_interface(&b->software_graphics);
        rdv_risc_bind_graphics(&b->device.risc, &graphics);
        b->device.risc.graphics_tick_only_when_busy = true;
    }
    wr32(b->native, 0xa0, b->memctl);
    rdv_dma_reset(&b->dma);
    (void)vrd_board_jit_init(b);
    b->initialized = true;
    return RDV_OK;
}

rdv_result rdv_board_bus_init(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes,
                              const uint8_t *risc_rom, size_t rom_bytes,
                              const rdv_fabric_profile *profile) {
    return board_bus_init(b, chip, vram, bytes, risc_rom, rom_bytes, profile, NULL);
}

rdv_result rdv_board_bus_init_profile(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes,
                                      const uint8_t *risc_rom, size_t rom_bytes,
                                      const rvux_profile *profile) {
    if (!profile)
        return RDV_ERR_CONFIG;
    return board_bus_init(b, chip, vram, bytes, risc_rom, rom_bytes, &profile->fabric, profile);
}

rdv_result rdv_board_bind_creative_flash(rdv_board_bus *b, const uint8_t *flash, size_t flash_bytes) {
    if (!b || !b->initialized || b->device.chip != RDV_CHIP_V1000 || b->clock ||
        !flash || flash_bytes != RDV_CREATIVE_FLASH_BYTES || b->device.mem.creative_flash)
        return RDV_ERR_CONFIG;
    b->device.mem.creative_flash = flash;
    return RDV_OK;
}

rdv_result rdv_board_bus_set_clocks(rdv_board_bus *b, const rdv_clock_profile *clocks,
                                    unsigned memory_bus_bytes, unsigned pci_hz) {
    if (!b || !b->initialized || !clocks || !memory_bus_bytes || !pci_hz ||
        !clocks->system_divisor || !clocks->memory_divisor)
        return RDV_ERR_CONFIG;
    const uint64_t system_hz = rdv_clock_system_hz(clocks);
    const uint64_t host_cycles = system_hz / pci_hz + (system_hz % pci_hz != 0u);
    if (!host_cycles || host_cycles > UINT32_MAX)
        return RDV_ERR_CONFIG;
    const rdv_result rc = rdv_fabric_reclock(&b->fabric, clocks->memory_ratio_num,
                                            clocks->memory_ratio_den);
    if (rc != RDV_OK)
        return rc;
    rdv_software_graphics *graphics = &b->software_graphics;
    const uint64_t bus_bytes = (uint64_t)memory_bus_bytes * clocks->memory_ratio_num;
    if (graphics->memory_bytes_per_clock != bus_bytes ||
        graphics->memory_clock_divisor != clocks->memory_ratio_den) {
        graphics->fill_clock_phase = 0u;
        graphics->span_bus_credit = 0u;
    }
    graphics->memory_bytes_per_clock = bus_bytes;
    graphics->memory_clock_divisor = clocks->memory_ratio_den;
    b->fabric.host_word_cycles = (uint32_t)host_cycles;
    return RDV_OK;
}

void rdv_board_bus_destroy(rdv_board_bus *b) {
    if (!b || !b->initialized)
        return;
    vrd_board_jit_destroy(b);
    rdv_fabric_detach(&b->fabric);
    free(b->host_fifo);
    b->host_fifo = NULL;
    b->host_fifo_count = b->host_fifo_capacity = b->host_fifo_head = 0u;
    b->initialized = false;
}
void rdv_board_jit_flush_all(rdv_board_bus *b) {
    vrd_board_jit_flush(b);
}
void rdv_board_jit_bind_hardware_mode(rdv_board_bus *b) {
    vrd_board_jit_bind_observers(b);
}
void rdv_board_jit_disable(rdv_board_bus *b) {
    vrd_board_jit_destroy(b);
}
uint8_t rdv_board_pci_read(const rdv_board_bus *b, unsigned offset) {
    if (!b || !b->initialized || offset >= 256u)
        return 0xffu;
    if (offset >= 0x10u && offset < 0x1cu) {
        unsigned bar = (offset - 0x10u) / 4u;
        unsigned shift = (offset - 0x10u) % 4u;
        return read_byte(b->bars[bar] | (bar == 1u ? 1u : 0u), shift);
    }
    if (offset >= 0x30u && offset < 0x34u)
        return read_byte(b->expansion_rom_bar, offset - 0x30u);
    return b->pci_config[offset];
}
rdv_result rdv_board_pci_write(rdv_board_bus *b, unsigned offset, uint8_t value) {
    uint32_t before, after;
    unsigned bar, shift;
    if (!b || !b->initialized || offset >= 256u)
        return RDV_ERR_CONFIG;
    if (offset == 0x04u) {
        b->pci_config[offset] = value & 7u;
        return RDV_OK;
    }
    if (offset == 0x05u || offset == 0x0cu || offset == 0x0du || offset == 0x3cu ||
        offset == 0x50u) {
        /* §11 p57: PCI config 0x50 bit 0 = PCI_2.1_Compliant, bits 7:1 = scratch. */
        b->pci_config[offset] = value;
        return RDV_OK;
    }
    if (offset >= 0x10u && offset < 0x1cu) {
        bar = (offset - 0x10u) / 4u;
        shift = (offset - 0x10u) % 4u;
        before = b->bars[bar];
        after = (before & ~(0xffu << (shift * 8u))) | ((uint32_t)value << (shift * 8u));
        b->bars[bar] = after & bar_mask(bar);
        return RDV_OK;
    }
    if (offset >= 0x30u && offset < 0x34u) {
        shift = offset - 0x30u;
        before = b->expansion_rom_bar;
        after = (before & ~(0xffu << (shift * 8u))) | ((uint32_t)value << (shift * 8u));
        b->expansion_rom_bar = after & 0xfffe0001u;
        return RDV_OK;
    }
    return RDV_OK; /* read-only PCI configuration field */
}
static bool width_ok(unsigned off, unsigned width) {
    return (width == 1u || width == 2u || width == 4u) && !(off & (width - 1u)) &&
           off + width <= 256u;
}
static uint32_t fifo_swap(uint32_t x, unsigned lane) {
    return rdv_dma_swap_word(x, lane);
}
static inline rdv_result board_fifo_insert(rdv_board_bus *b, unsigned lane, uint32_t value) {
    if (!rdv_fifo_push(&b->device.risc.input, fifo_swap(value, lane))) {
        b->interrupt_status |= 0x10u;
        return RDV_STALL_INPUT;
    }
    board_update_fifo_low(b);
    return RDV_OK;
}
/* RDV-EVID-057, RDV-EVID-076, RDV-EVID-077:
 * V2200 BankSelect is a 32-bit register mapped at 0x74. The actual V2200
 * option BIOS issues single-byte I/O writes to 0x76 (bits 23:16) when
 * selecting successive 64 KiB VESA windows. Treating BankSelect as a
 * dword-only I/O transaction silently discarded every one of those writes.
 *
 * x86 I/O byte-lane writes are merged into the register in little-endian
 * order. Only documented BankSelect bits 31 and 23:13 are readable/writable;
 * partial-byte semantics remain software-corroborated, not silicon-tested.
 */
static bool bank_access(unsigned offset, unsigned width) {
    return offset >= 0x74u && offset < 0x78u && width <= 0x78u - offset;
}

static uint32_t bank_width_mask(unsigned width) {
    return width == 4u ? UINT32_MAX : (UINT32_C(1) << (8u * width)) - 1u;
}

static rdv_result bank_write(rdv_board_bus *board, unsigned offset, unsigned width,
                             uint32_t value) {
    const unsigned shift = 8u * (offset - 0x74u);
    const uint32_t access_mask = bank_width_mask(width) << shift;
    const uint32_t merged = (board->bank_select & ~access_mask) | ((value << shift) & access_mask);

    board->bank_select = merged & (RDV_VGA_BANK_ROM | RDV_VGA_BANK_MASK);
    wr32(board->native, 0x74u, board->bank_select);
    return RDV_OK;
}
/* RDV-EVID-089: §12 reset semantics; timing of the minimum 1ms reset
 * pulse is not enforced. Cancel host-owned backend work before core reset. */
static void board_soft_reset(rdv_board_bus *b) {
    /* All host-issued FIFO writes prior to reset are cancelled as a group. */
    const bool strict_hazards = b->device.risc.strict_hazards;
    vrd_board_jit_flush(b);
    b->dynarec_fallback_active = false;
    b->host_fifo_count = b->host_fifo_head = 0u;
    rdv_software_graphics_reset(&b->software_graphics);
    rdv_risc_reset_held(&b->device.risc);
    /* V1000 resets retain the board's live execution policy. */
    if (b->device.chip == RDV_CHIP_V1000)
        b->device.risc.strict_hazards = strict_hazards;
    board_pixel_initialize(b);
    rdv_pixel_registers_bind_sync(&b->pixel_state, b, board_pixel_sync);
    rdv_risc_bind_pixel_status(&b->device.risc, &b->pixel_state, board_pixel_status);
    rdv_dma_reset(&b->dma);
    b->dma_due_valid = false;
    b->dma_pace_floor = 0u;
    b->interrupt_status = 0u;
    if (b->device.chip != RDV_CHIP_V1000)
        b->interrupt_enable = 0u;
    b->write_intr_armed[0] = b->write_intr_armed[1] = false;
    if (b->device.mem.write_watch == board_write_watch && b->device.mem.write_watch_user == b)
        b->device.mem.write_watch = NULL;
    b->risc_tick_status = RDV_OK;
    b->risc_input_stall_valid = false;
    b->risc_step_active = false;
    b->risc_reset_armed = b->device.chip != RDV_CHIP_V1000 || b->device.mem.rom_bytes != 0u;
    b->risc_held = true;
    b->fifo_low_above = true;
    b->chip_idle_previous = true;
    memset(b->flag_host_delay, 0, sizeof(b->flag_host_delay));
    rdv_fabric_invalidate_all(&b->fabric);
    if (b->device.chip == RDV_CHIP_V1000)
        return; /* The board's I/O configuration survives RISC reset. */
    /* MemCtl, PLLs, timing and VGA/native selection survive. Hercules 1.80
     * enables DMA before SoftReset and later submits DMA without re-enabling it.
     * The compatibility option retains DMA_En while canceling the transfer. */
    b->native[0x42] = b->native[0x43] = b->native[0x49] = 0u;
    b->native[0x60] = 0u;
    b->native[0x5c] = 4u;
    b->native[0x72] &= b->preserve_dma_enable_on_soft_reset ? 0x0au : 2u;
    b->bank_select = 0u;
    wr32(b->native, 0x74u, 0u);
    wr32(b->native, 0x84u, 0x300u); /* Sync polarity defaults; outputs off. */
    b->native[0xd7u] &= 0x3fu; /* RDV-EVID-216: clear VInEnable on reset. */
}
static bool board_core_drained(const rdv_board_bus *b) {
    const rdv_risc *r = &b->device.risc;
    return !r->stage[RDV_X1]->valid && !r->stage[RDV_X2]->valid && !r->stage[RDV_W]->valid &&
           !rdv_risc_graphics_busy(r);
}
static rdv_result board_state_read(rdv_board_bus *b, uint32_t *out) {
    /* RDV-EVID-090: E1 compatibility interpretation of §5.9 Idle, which
     * defines a host context-access boundary,
     * including FIFO stalls. Reconcile that with §5's held-only wording by
     * allowing read-only inspection at a drained, stable Idle boundary.
     * StateData instruction injection still requires an explicit hold. */
    const rdv_risc *r = &b->device.risc;
    const unsigned out_limit = rdv_risc_fifo_threshold(r, r->profile.risc.output_decode_limit);
    const bool stable_idle =
        board_core_drained(b) &&
        (r->halted || (b->risc_tick_status == RDV_STALL_INPUT && r->input.size == 0u) ||
         (b->risc_tick_status == RDV_STALL_OUTPUT && r->output.size >= out_limit));
    if (!b->risc_held && !stable_idle)
        return RDV_ERR_CONFIG;
    switch (b->native[0x60]) {
    case 128u:
    case 129u:
    case 130u: {
        /* StateData observes the same instruction it would replace.
         * After a debug step D may be empty while F holds the next word
         * and fetch_pc already points past it. */
        const rdv_latch *next = r->stage[RDV_D]->valid ? r->stage[RDV_D] : r->stage[RDV_F];
        const uint32_t pc = next->valid ? next->pc
                            : r->host_delay_slot_valid ? r->delay_slot_pc
                            : r->fetch_request_active ? r->fetch_request_pc
                                                      : r->fetch_pc;
        if (b->native[0x60] == 129u) {
            *out = pc;
            return RDV_OK;
        }
        uint32_t raw = 0u;
        if (next->valid)
            raw = next->ir.raw;
        else
            (void)rdv_memory_fetch(&b->device.mem, pc, &raw);
        *out = b->native[0x60] == 128u ? raw : rdv_risc_peek_reg(r, (uint8_t)raw);
        return RDV_OK;
    }
    default:
        if (rdv_software_graphics_read_state(&b->software_graphics, b->native[0x60], out))
            return RDV_OK;
        if (b->native[0x60] < RDV_PIXEL_REGISTER_COUNT)
            return board_pixel_state_read(b, b->native[0x60], out);
        return RDV_ERR_UNIMPLEMENTED;
    }
}
/* RDV-EVID-089: adjacent byte/halfword registers share PCI data lanes.
 * Compose every lane from live state, including mixed-width host reads.
 * RDV-EVID-090: FIFO counts saturate at field widths (5 and 3 bits);
 * empty/full endpoint saturation is corroborated by the V1000 reference,
 * but has not been measured on V2200 silicon. */
static uint8_t board_control_byte(const rdv_board_bus *b, unsigned off) {
    const rdv_risc *r = &b->device.risc;
    unsigned n;
    switch (off) {
    case 0x40u:
        /* InputFree cannot advertise real FIFO capacity while older host
         * writes have already been acknowledged but still await admission. */
        if (b->host_fifo_count)
            return 0u;
        n = r->input.limit - r->input.size;
        return (uint8_t)(n < 31u ? n : 31u);
    case 0x41u:
        return r->output.size < 7u ? r->output.size : 7u;
    case 0x42u:
        return (b->native[off] & 15u) | (b->flag_host_delay[2] & 0xf0u);
    case 0x43u:
        return (b->native[off] & 3u) | (b->dma.busy ? 0x80u : 0u);
    case 0x44u:
    case 0x45u:
        return read_byte(b->interrupt_status, off - 0x44u);
    case 0x46u:
    case 0x47u:
        return read_byte(b->interrupt_enable, off - 0x46u);
    case 0x4au: {
        /* §5.9 Table 5.9 p43: PixelIdle (bit 2) and FillIdle (bit 3) are independent. */
        const bool pixel_idle = !r->graphics_tri.valid && !r->graphics_draw.valid;
        const bool fill_idle = !r->graphics_fill.valid;
        uint8_t status = (r->halted ? 1u : 0u) | (b->risc_held ? 2u : 0u) |
                         (pixel_idle ? 0x04u : 0u) | (fill_idle ? 0x08u : 0u) |
                         (b->risc_tick_status == RDV_STALL_INPUT ? 0x10u : 0u) |
                         (b->risc_tick_status == RDV_STALL_OUTPUT ? 0x20u : 0u);
        if ((status & 0x33u) && (status & 0x0cu) == 0x0cu)
            status |= 0x80u;
        return status;
    }
    default:
        return b->native[off];
    }
}
/* RDV-EVID-137 / V2200 Rev B §5.5: IdleIntr is a transition latch, distinct from
 * the live Idle status in §5.9. Rendering continues while RISC is held or
 * halted. A W1C must not immediately relatch while the chip remains idle.
 * InputFIFOStall is only a stable idle boundary while the input is empty. */
static bool board_chip_idle(const rdv_board_bus *b) {
    const rdv_risc *r = &b->device.risc;
    bool idle = ((board_control_byte(b, 0x4au) & 0x80u) != 0u) && board_core_drained(b);
    if (b->risc_tick_status == RDV_STALL_INPUT && (r->input.size || b->host_fifo_count))
        idle = false;
    if (b->risc_tick_status == RDV_STALL_OUTPUT &&
        r->output.size < rdv_risc_fifo_threshold(r, r->profile.risc.output_decode_limit))
        idle = false;
    return idle;
}
static inline void board_update_idle_interrupt(rdv_board_bus *b) {
    const rdv_risc *r = &b->device.risc;
    if (!b->chip_idle_previous && !r->halted && !b->risc_held &&
        b->risc_tick_status != RDV_STALL_INPUT && b->risc_tick_status != RDV_STALL_OUTPUT)
        return;
    {
        const bool idle = board_chip_idle(b);
        if (idle && !b->chip_idle_previous)
            b->interrupt_status |= 0x400u;
        b->chip_idle_previous = idle;
    }
}

rdv_result rdv_board_native_read(rdv_board_bus *b, unsigned off, unsigned width, uint32_t *out) {
    uint32_t v = 0;
    if (!b || !b->initialized || !out)
        return RDV_ERR_CONFIG;
    /* The live adapter accepts VQuake's INL(io_base + 0x41) and other
     * unaligned reads across byte-addressed control blocks when enabled. */
    const bool allow_unaligned =
        b->pixel_state.permissive_hardware && !b->strict_native_io_alignment &&
        (width == 1u || width == 2u || width == 4u) &&
        ((off >= 0x40u && off + width <= 0x4cu) || (off >= 0x5cu && off + width <= 0x60u) ||
         (off >= 0x70u && off + width <= 0x78u));
    if (!allow_unaligned && !width_ok(off, width))
        return RDV_ERR_CONFIG;
    /* RDV-EVID-056..057: native VGA registers have byte/word widths. */
    if (off == 0x72u && width != 1u)
        return RDV_ERR_ALIGNMENT;
    if (off >= 0x5cu && off + width <= 0x60u) {
        for (unsigned k = 0u; k < width; ++k) {
            uint8_t byte = (off + k == 0x5eu) ? (uint8_t)(b->bars[0] >> 24u) : b->native[off + k];
            v |= (uint32_t)byte << (8u * k);
        }
        *out = v;
        return RDV_OK;
    }
    if (bank_access(off, width)) {
        const unsigned shift = 8u * (off - 0x74u);
        *out = (b->bank_select >> shift) & bank_width_mask(width);
        return RDV_OK;
    }
    if (off <= 0x0cu) {
        if (width != 4u || (off & 3u))
            return RDV_ERR_ALIGNMENT;
        if (!rdv_fifo_pop(&b->device.risc.output, &v)) {
            b->interrupt_status |= 0x10u;
            return RDV_STALL_OUTPUT;
        }
        *out = fifo_swap(v, off >> 2);
        return RDV_OK;
    }
    if (off >= 0x40u && off + width <= 0x4cu) {
        for (unsigned k = 0u; k < width; ++k)
            v |= (uint32_t)board_control_byte(b, off + k) << (8u * k);
        *out = v;
        return RDV_OK;
    }
    switch (off) {
    case 0x64u:
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        return board_state_read(b, out);
    case 0x50u:
        v = rdv_dma_command_status(&b->dma);
        break;
    case 0x54u:
        v = b->dma.data_address;
        break;
    case 0x58u:
        v = (b->dma.words_left << 2) | b->dma.swap;
        break;
    case 0x5eu:
        v = (b->bars[0] >> 24);
        break;
    case 0xa0u:
        v = b->memctl;
        break;
    case 0xa4u:
        v = b->memdiag;
        break;
    default:
        for (unsigned k = 0u; k < width; ++k)
            v |= (uint32_t)b->native[off + k] << (8u * k);
        break;
    }
    *out = width == 4u ? v : v & ((1u << (width * 8u)) - 1u);
    return RDV_OK;
}
rdv_result rdv_board_native_write(rdv_board_bus *b, unsigned off, unsigned width, uint32_t value) {
    rdv_result rc;
    if (!b || !b->initialized)
        return RDV_ERR_CONFIG;
    /* §7 p52: 32-bit Palette Data write at 0xb1; also allow unaligned multi-byte
     * writes across byte-addressed control registers 0x40..0x4b on live hardware. */
    const bool allow_unaligned_write =
        (off == 0xb1u && width == 4u) ||
        (b->pixel_state.permissive_hardware && !b->strict_native_io_alignment &&
         (width == 1u || width == 2u || width == 4u) &&
         off >= 0x40u && off + width <= 0x4cu);
    if (!allow_unaligned_write && !width_ok(off, width))
        return RDV_ERR_CONFIG;
    if (width < 4u)
        value &= (1u << (width * 8u)) - 1u;
    /* RDV-EVID-130: a PCI host word may span several byte control registers.
     * Dispatch each enabled little-endian lane through the same side effects
     * as a byte write; read-only status/count lanes ignore writes. */
    if (width > 1u && off >= 0x40u && off + width <= 0x4cu) {
        for (unsigned lane = 0u; lane < width; ++lane) {
            rc = rdv_board_native_write(b, off + lane, 1u, read_byte(value, lane));
            if (rc != RDV_OK)
                return rc;
        }
        return RDV_OK;
    }
    if ((off == 0x5cu || off == 0x72u) && width != 1u)
        return RDV_ERR_ALIGNMENT;
    if (bank_access(off, width))
        return bank_write(b, off, width, value);
    if (off == 0xa0u || off == 0xa4u) {
        uint32_t ctl = off == 0xa0u ? value : b->memctl;
        uint32_t diag = off == 0xa4u ? value : b->memdiag;
        const unsigned fitted_mb = (unsigned)(b->device.mem.local_bytes >> 20);
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        if (off == 0xa0u && b->v2200_fixed_vram_straps) {
            /* Rev B reset table maps MD[40:38] to CS0 and MD[43:41] to CS1.
             * Report the fitted single-chip-select topology even when guest
             * software programs MemCtl with a fixed board's timing word. */
            const unsigned cs0 = fitted_mb == 2u ? 0u :
                                 fitted_mb == 4u ? 2u :
                                 fitted_mb == 8u ? 3u : 4u;
            ctl = (ctl & ~(0x3fu << 2u)) | (cs0 << 2u);
        }
        if (b->fixed_sgram)
            ctl |= 1u;
        rc = rdv_fabric_configure_memctl(&b->fabric, ctl, diag, fitted_mb);
        if (rc != RDV_OK)
            return rc;
        if (off == 0xa0u)
            rdv_fabric_program_refresh(&b->fabric, b->clock);
        b->memctl = ctl;
        b->memdiag = diag;
        b->software_graphics.sgram = (ctl & 1u) != 0u;
        wr32(b->native, off, off == 0xa0u ? ctl : diag);
        return RDV_OK;
    }
    if (off <= 0x0cu) {
        if (width != 4u || (off & 3u))
            return RDV_ERR_ALIGNMENT;
        /* Discard host FIFO writes while SoftReset (0x48 bit 0) is held. */
        if ((b->native[0x48] & 1u) && b->pixel_state.permissive_hardware)
            return RDV_OK;
        return board_fifo_insert(b, off >> 2, value);
    }
    switch (off) {
    case 0x40u:
    case 0x41u:
    case 0x4au:
        return RDV_OK; /* Read-only FIFO counts and Status. */
    case 0x42u:
        if (width != 1u)
            return RDV_ERR_ALIGNMENT;
        b->native[0x42] = value & 15u;
        b->device.risc.flag = (b->device.risc.flag & ~0xf00u) | ((value & 15u) << 8);
        return RDV_OK;
    case 0x43u:
        if (width != 1u)
            return RDV_ERR_ALIGNMENT;
        b->native[off] = value & 3u;
        return RDV_OK;
    case 0x49u:
        if (width != 1u)
            return RDV_ERR_ALIGNMENT;
        b->native[off] = value & 31u;
        /* Reprogramming the threshold is not an increase in free entries. */
        b->fifo_low_above = !b->host_fifo_count &&
                            (unsigned)(b->device.risc.input.limit - b->device.risc.input.size) >
                                (b->native[off] & 31u);
        return RDV_OK;
    case 0x60u:
        b->native[off] = (uint8_t)value;
        return RDV_OK; /* Padding lanes 0x61..0x63 have no state. */
    case 0x64u: {
        rdv_risc *r = &b->device.risc;
        rdv_latch *d = r->stage[RDV_D];
        rdv_instruction instruction;
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        if (!b->risc_held)
            return RDV_ERR_CONFIG;
        rc = rdv_decode(value, &instruction);
        if (rc != RDV_OK)
            return rc;
        uint32_t pc;
        if (d->valid)
            pc = d->pc;
        else if (r->stage[RDV_F]->valid) {
            /* Consume the next fetched instruction; never insert a
             * later decode PC in front of an older fetch latch. */
            pc = r->stage[RDV_F]->pc;
            memset(r->stage[RDV_F], 0, sizeof(*r->stage[RDV_F]));
        } else if (r->host_delay_slot_valid) {
            /* RDV-EVID-091: the driver explicitly injects a NOP after
             * stepping JMP. Its decode location is the held slot, while
             * fetch_pc already names the target; do not skip that target. */
            pc = r->delay_slot_pc;
        } else {
            pc = r->fetch_request_active ? r->fetch_request_pc : r->fetch_pc;
            r->fetch_request_active = false;
            if (r->branch_redirect_pending && pc == r->delay_slot_pc) {
                r->fetch_pc = r->branch_redirect_target;
                r->branch_redirect_pending = false;
            } else
                r->fetch_pc = (pc & 0xff000000u) | ((pc + 4u) & 0x00ffffffu);
        }
        r->host_delay_slot_valid = false;
        b->risc_input_stall_valid = false;
        memset(d, 0, sizeof(*d));
        d->valid = true;
        d->pc = pc;
        d->ir = instruction;
        return RDV_OK;
    }
    case 0x48u:
        if (width != 1u)
            return RDV_ERR_ALIGNMENT;
        value &= 0x3fu;
        b->risc_input_stall_valid = false;
        if ((value & 1u) && !(b->native[0x48] & 1u))
            board_soft_reset(b);
        if (value & 1u) {
            b->risc_held = true;
            b->risc_step_active = false;
            b->dma.busy = false;
            b->software_graphics.active = false;
        }
        b->device.risc.host_hold = (value & 3u) != 0u;
        vrd_board_jit_flush(b);
        b->dynarec_fallback_active = false;
        if (!(value & 3u)) {
            b->risc_held = false;
            b->device.risc.host_delay_slot_valid = false;
        } else if (board_core_drained(b)) {
            b->risc_held = true;
        }
        if ((value & 4u) && !(value & 1u)) {
            /* A single instruction passes decode, then older work drains.
             * The StepRISC completion clock remains an inferred model. */
            b->risc_step_active = true;
            b->risc_step_issued = b->device.risc.issued;
            b->risc_held = false;
            b->device.risc.host_hold = false;
            /* Step resumes a halted pipeline without discarding the
             * injected decode instruction. Do not retain HALT drain. */
            if (b->device.risc.halted)
                b->device.risc.stopping = false;
            b->device.risc.halted = false;
        }
        /* RDV-EVID-088: release the initially held reset vector. A later
         * HoldRISC transition preserves the pipeline and register state.
         * The actual EPROM supplies all bootstrap instructions. */
        if (!(value & 3u) && b->risc_reset_armed) {
            if (b->device.risc.halted)
                rdv_risc_host_start(&b->device.risc, b->device.risc.fetch_pc);
            b->risc_reset_armed = false;
        }
        break;
    case 0x44u:
        b->interrupt_status &= (uint16_t)~value;
        if (value & 0x40u)
            b->dma.done = false;
        if (value & 4u) {
            b->device.risc.flag &= ~1u;
            for (unsigned k = 0u; k < 3u; ++k)
                b->flag_host_delay[k] &= 0xfeu;
        }
        return RDV_OK;
    case 0x45u:
        b->interrupt_status &= (uint16_t)~((value & 255u) << 8u);
        return RDV_OK;
    case 0x46u:
        b->interrupt_enable = (uint16_t)((b->interrupt_enable & 0xff00u) | (value & 255u));
        break;
    case 0x47u:
        b->interrupt_enable = (uint16_t)((b->interrupt_enable & 255u) | ((value & 255u) << 8u));
        break;
    case 0x50u:
        if (width != 4u)
            return RDV_ERR_ALIGNMENT;
        if ((value & ~3u) == 0u && (!(b->pci_config[4] & 4u) || !(b->native[0x72] & 8u))) {
            rdv_dma_reset(&b->dma);
            b->dma_due_valid = false;
            b->dma_pace_floor = 0u;
            break;
        }
        if (!(b->pci_config[4] & 4u) || !(b->native[0x72] & 8u))
            return RDV_ERR_CONFIG;
        rc = rdv_dma_start(&b->dma, value & ~3u);
        if (rc != RDV_OK)
            return rc;
        b->dma_due_valid = false;
        b->dma_pace_floor = 0u;
        break;
    default:
        break;
    }
    for (unsigned k = 0u; k < width; ++k)
        b->native[off + k] = read_byte(value, k);
    /* §8 Table 8a p53: latch WriteIntr0Adr (0xd8) and WriteIntr1Adr (0xdc). */
    if (off < 0xdcu && off + width > 0xd8u) {
        b->write_intr_addr[0] = (uint32_t)b->native[0xd8] | ((uint32_t)b->native[0xd9] << 8u) |
                                ((uint32_t)b->native[0xda] << 16u) |
                                ((uint32_t)b->native[0xdb] << 24u);
        b->write_intr_armed[0] = true;
        b->device.mem.write_watch = board_write_watch;
    }
    if (off < 0xe0u && off + width > 0xdcu) {
        b->write_intr_addr[1] = (uint32_t)b->native[0xdc] | ((uint32_t)b->native[0xdd] << 8u) |
                                ((uint32_t)b->native[0xde] << 16u) |
                                ((uint32_t)b->native[0xdf] << 24u);
        b->write_intr_armed[1] = true;
        b->device.mem.write_watch = board_write_watch;
    }
    /* The V2200's Scratch/Mode/Scratch1 form one little-endian 32-bit
     * host I/O word. A dword write beginning at Scratch (0x70) must update
     * the same VGA/native state as a byte write to Mode (0x72).
     * §6 p50 & §10 p56: clearing DMA_En (bit 3) stops active DMA. */
    if (off <= 0x72u && off + width > 0x72u) {
        b->device.vga_mode = (b->native[0x72] & 2u) != 0u;
        if (!(b->native[0x72] & 8u)) {
            b->dma_due_valid = false;
            b->dma_pace_floor = 0u;
        }
    }
    if (off == 0x48u)
        board_update_idle_interrupt(b);
    return RDV_OK;
}
/* RDV-EVID-136: host-to-device FIFO delivery for a synchronous 86Box PCI callback.
 * Backpressure at the hardware FIFO is not a failed x86 store: 86Box cannot
 * retry an I/O write once its callback returns. The old bounded wait path
 * returned after 32768 clocks and *lost* the dword, so a command packet or
 * completion token could be permanently truncated, leaving Win9x waiting.
 *
 * The host shadow queue is deliberately separate from the silicon FIFO. Its
 * occupancy is not exposed as device capacity; rather, the reported free
 * count is held at zero until earlier pending writes have been delivered.
 * This is a functional compatibility policy, not a claim that the PCI bus
 * has a million-word hardware buffer. No reordering, coalescing, or replay
 * of a delivered word is permitted. */
#define RDV_HOST_FIFO_MAX_WORDS (1024u * 1024u)
static rdv_result board_host_fifo_expand(rdv_board_bus *b) {
    size_t next = b->host_fifo_capacity ? b->host_fifo_capacity * 2u : 64u;
    rdv_host_fifo_word *data;
    if (next > RDV_HOST_FIFO_MAX_WORDS)
        return RDV_ERR_MEMORY;
    data = malloc(next * sizeof(*data));
    if (!data)
        return RDV_ERR_MEMORY;
    if (b->host_fifo_count) {
        /* Expansion is called only when the ring is full. */
        const size_t first = b->host_fifo_count - b->host_fifo_head;
        memcpy(data, b->host_fifo + b->host_fifo_head, first * sizeof(*data));
        if (b->host_fifo_head)
            memcpy(data + first, b->host_fifo, b->host_fifo_head * sizeof(*data));
    }
    free(b->host_fifo);
    b->host_fifo = data;
    b->host_fifo_capacity = next;
    b->host_fifo_head = 0u;
    return RDV_OK;
}
static rdv_result board_host_fifo_pump(rdv_board_bus *b) {
    while (b->host_fifo_count && b->device.risc.input.size < b->device.risc.input.limit) {
        const rdv_host_fifo_word *head = &b->host_fifo[b->host_fifo_head];
        rdv_result rc = rdv_board_native_write(b, head->offset, 4u, head->value);
        if (rc != RDV_OK)
            return rc;
        b->host_fifo_head = (b->host_fifo_head + 1u) & (b->host_fifo_capacity - 1u);
        --b->host_fifo_count;
        ++b->host_fifo_drained;
    }
    if (!b->host_fifo_count)
        b->host_fifo_head = 0u;
    board_update_fifo_low(b);
    return RDV_OK;
}
rdv_result rdv_board_host_fifo_write(rdv_board_bus *b, unsigned off, unsigned width,
                                     uint32_t value) {
    rdv_result rc;
    size_t tail;
    if (!b || !b->initialized || off > 0x0cu || (off & 3u))
        return RDV_ERR_CONFIG;
    if (width != 4u)
        return RDV_ERR_ALIGNMENT;
    /* Discard host FIFO writes while SoftReset (0x48 bit 0) is asserted. */
    if (b->native[0x48] & 1u)
        return RDV_OK;
    if (!b->host_fifo_count && b->device.risc.input.size < b->device.risc.input.limit) {
        /* Preserve an unobserved rising edge before filling the slot again.
         * When already above the watermark, the push can only reduce free space. */
        if (!b->fifo_low_above)
            board_update_fifo_low(b);
        return board_fifo_insert(b, off >> 2, value);
    }
    /* Deliver any older staged words before the newly issued transaction. */
    rc = board_host_fifo_pump(b);
    if (rc != RDV_OK)
        return rc;
    if (!b->host_fifo_count && b->device.risc.input.size < b->device.risc.input.limit)
        return rdv_board_native_write(b, off, width, value);
    if (b->host_fifo_count == b->host_fifo_capacity) {
        rc = board_host_fifo_expand(b);
        if (rc != RDV_OK)
            return rc;
    }
    /* Capacity starts at 64 and only doubles. */
    tail = (b->host_fifo_head + b->host_fifo_count) & (b->host_fifo_capacity - 1u);
    b->host_fifo[tail].offset = (uint8_t)off;
    b->host_fifo[tail].value = value;
    ++b->host_fifo_count;
    ++b->host_fifo_staged;
    board_update_fifo_low(b);
    return RDV_OK;
}
size_t rdv_board_host_fifo_pending(const rdv_board_bus *b) {
    return b && b->initialized ? b->host_fifo_count : 0u;
}

/* RDV-EVID-073: The x86 PCI host numbers the bytes of a 32-bit word
 * little-endian, while the V2x00 RISC addresses those same bytes big-endian.
 * Section 5.4 describes MemEndian as a permutation of the PCI *data lanes*,
 * not a permutation of already canonical RISC-addressed backing bytes.
 *
 * In particular, 00 (no swap) must preserve a 32-bit numeric value across
 * PCI and RISC, whereas 01 makes an x86 byte offset address the same RISC
 * byte offset, and 11 does the corresponding job for 16-bit halfwords.
 * The old implementation missed the initial host-vs-RISC endian reversal,
 * causing MemEndian=01 byte writes at address 0 to overwrite RISC byte 3.
 *
 * From the canonical big-endian RISC-memory viewpoint, the four lane maps
 * are the inverse of the raw host-to-bus swapping patterns in Table 5.4. */
static uint32_t host_lane(uint32_t addr, unsigned endian) {
    /* Each mode permutes the two lane bits and preserves the word address. */
    static const uint8_t lane_xor[4] = {3u, 0u, 2u, 1u};
    return addr ^ lane_xor[endian & 3u];
}
/* The aligned dword permutations are their own inverses. */
static uint32_t host_dword_lanes(uint32_t value, unsigned endian) {
    switch (endian & 3u) {
    case 0u:
        return (value >> 24u) | ((value >> 8u) & 0x0000ff00u) |
               ((value << 8u) & 0x00ff0000u) | (value << 24u);
    case 2u:
        return (value >> 16u) | (value << 16u);
    case 3u:
        return ((value >> 8u) & 0x00ff00ffu) | ((value << 8u) & 0xff00ff00u);
    default:
        return value;
    }
}
rdv_result rdv_board_host_vram_read(rdv_board_bus *b, uint32_t off, unsigned width, uint32_t *out) {
    uint32_t v = 0u;
    if (!b || !b->initialized || !out || (width != 1u && width != 2u && width != 4u) ||
        (uint64_t)off + width > b->device.mem.local_bytes)
        return RDV_ERR_CONFIG;
    if (width == 4u && !(off & 3u)) {
        const uint8_t *bytes = b->device.mem.local + off;
        const uint32_t word = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8u) |
                              ((uint32_t)bytes[2] << 16u) | ((uint32_t)bytes[3] << 24u);
        *out = host_dword_lanes(word, b->native[0x43]);
        return RDV_OK;
    }
    for (unsigned k = 0u; k < width; ++k)
        v |= (uint32_t)b->device.mem.local[host_lane(off + k, b->native[0x43])] << (8u * k);
    *out = v;
    return RDV_OK;
}
rdv_result rdv_board_host_vram_write(rdv_board_bus *b, uint32_t off, unsigned width, uint32_t v) {
    if (!b || !b->initialized || (width != 1u && width != 2u && width != 4u) ||
        (uint64_t)off + width > b->device.mem.local_bytes)
        return RDV_ERR_CONFIG;
    if (width == 4u && !(off & 3u))
        wr32(b->device.mem.local, off, host_dword_lanes(v, b->native[0x43]));
    else
        for (unsigned k = 0u; k < width; ++k)
            b->device.mem.local[host_lane(off + k, b->native[0x43])] = read_byte(v, k);
    const uint32_t inv_base = off & ~3u;
    const uint32_t inv_size = (((off + width - 1u) & ~3u) - inv_base) + 4u;
    if (b->dynarec)
        vrd_board_jit_invalidate(b, inv_base, inv_size);
    if (b->device.mem.write_observer)
        rdv_fabric_local_written(&b->fabric, inv_base, inv_size);
    if (b->write_intr_armed[0] || b->write_intr_armed[1])
        board_check_write_intr(b, off, width);
    return RDV_OK;
}
/* RDV-EVID-216: §8 Table 8c gives the destination for each input byte.
 * The identity order is an ordinary copy, independent of host MemEndian. */
static void video_input_copy(uint8_t *dst, const uint8_t *src, size_t bytes, unsigned order) {
    static const uint8_t source_byte[4][4] = {
        {1u, 2u, 3u, 0u}, {1u, 0u, 3u, 2u}, {0u, 1u, 2u, 3u}, {0u, 3u, 2u, 1u}
    };
    if (order == 2u) {
        memcpy(dst, src, bytes);
        return;
    }
    const uint8_t *map = source_byte[order];
    for (size_t i = 0; i < bytes; i += 4u) {
        dst[i] = src[i + map[0]];
        dst[i + 1u] = src[i + map[1]];
        dst[i + 2u] = src[i + map[2]];
        dst[i + 3u] = src[i + map[3]];
    }
}

size_t rdv_board_video_input_field(rdv_board_bus *b, bool odd,
                                   const rdv_video_input_line *lines, size_t line_count) {
    static const unsigned max_lines[8] = {240, 263, 287, 313, 540, 590, 720, 788};
    static const unsigned strides[8] = {1280, 1536, 1600, 2048, 2560, 3072, 3200, 4096};
    uint32_t even_ctl, odd_ctl;
    size_t stored = 0u;
    if (!b || !b->initialized || b->device.risc.chip != RDV_CHIP_V2200 ||
        (!lines && line_count))
        return 0u;
    if (rdv_board_native_read(b, 0xd0u, 4u, &even_ctl) != RDV_OK ||
        rdv_board_native_read(b, 0xd4u, 4u, &odd_ctl) != RDV_OK)
        return 0u;

    const unsigned mode = odd_ctl >> 30u;
    if (!mode)
        return 0u;
    const bool capture = !odd || !(odd_ctl & (1u << 29u));
    const unsigned height = max_lines[(even_ctl >> 24u) & 7u];
    const unsigned stride = strides[(even_ctl >> 27u) & 7u];
    const unsigned order = (odd_ctl >> 24u) & 3u;
    const size_t capacity = b->device.mem.local_bytes;
    uint32_t address = ((odd ? odd_ctl : even_ctl) & 0x1fffffu) << 3u;
    for (size_t i = 0, row = 0; capture && i < line_count && row < height && address < capacity; ++i) {
        const rdv_video_input_line *line = &lines[i];
        if (line->vertical_blank && mode == 1u)
            continue;
        const unsigned span = line->vertical_blank ? stride * 2u : stride;
        if (line->data) {
            size_t bytes = line->size < span ? line->size : span;
            if (bytes > capacity - address)
                bytes = capacity - address;
            bytes &= ~(size_t)3u;
            if (bytes) {
                video_input_copy(b->device.mem.local + address, line->data, bytes, order);
                if (b->dynarec)
                    vrd_board_jit_invalidate(b, address, (unsigned)bytes);
                if (b->device.mem.write_observer)
                    b->device.mem.write_observer(b->device.mem.write_observer_user, address,
                                                 (unsigned)bytes);
                stored += bytes;
            }
        }
        address += span;
        ++row;
    }
    b->interrupt_status |= (uint16_t)(1u << (odd ? 9u : 8u));
    b->device.risc.riscintr = (b->device.risc.riscintr & ~(1u << 14u)) |
                             (odd ? (1u << 14u) | (1u << 3u) : (1u << 2u));
    return stored;
}

static uint32_t board_wrap_lfb_offset(const rdv_board_bus *b, uint32_t off) {
    const size_t cap = b->device.mem.local_bytes;
    if ((cap & (cap - 1u)) == 0u)
        return off & (uint32_t)(cap - 1u);
    return off % (uint32_t)cap;
}
rdv_result rdv_board_host_lfb_read(rdv_board_bus *b, uint32_t off, unsigned width, uint32_t *out) {
    if (!b || !b->initialized || !out || (width != 1u && width != 2u && width != 4u) ||
        !b->device.mem.local_bytes || off >= UINT32_C(0x1000000))
        return RDV_ERR_CONFIG;
    const uint32_t wrapped = board_wrap_lfb_offset(b, off);
    if ((uint64_t)wrapped + width <= b->device.mem.local_bytes)
        return rdv_board_host_vram_read(b, wrapped, width, out);
    uint32_t v = 0u;
    for (unsigned k = 0u; k < width; ++k) {
        uint32_t byte_val = 0u;
        const rdv_result rc =
            rdv_board_host_vram_read(b, board_wrap_lfb_offset(b, off + k), 1u, &byte_val);
        if (rc != RDV_OK)
            return rc;
        v |= (byte_val & 0xffu) << (8u * k);
    }
    *out = v;
    return RDV_OK;
}
rdv_result rdv_board_host_lfb_write(rdv_board_bus *b, uint32_t off, unsigned width, uint32_t v) {
    if (!b || !b->initialized || (width != 1u && width != 2u && width != 4u) ||
        !b->device.mem.local_bytes || off >= UINT32_C(0x1000000))
        return RDV_ERR_CONFIG;
    const uint32_t wrapped = board_wrap_lfb_offset(b, off);
    if ((uint64_t)wrapped + width <= b->device.mem.local_bytes)
        return rdv_board_host_vram_write(b, wrapped, width, v);
    for (unsigned k = 0u; k < width; ++k) {
        const rdv_result rc = rdv_board_host_vram_write(b, board_wrap_lfb_offset(b, off + k), 1u,
                                                        (v >> (8u * k)) & 0xffu);
        if (rc != RDV_OK)
            return rc;
    }
    return RDV_OK;
}
/* A PCI I/O/MMIO write to the device's input FIFO can be delayed by
 * backpressure. 86Box's synchronous device callbacks cannot return a PCI
 * RETRY response. Instead advance the device until it has room, preserving
 * the exact word and the host write order. The finite limit diagnoses
 * unreachable producers, stopped cores, or a microcode/renderer fault.
 * No such buffering or wait is applied to any other register.
 */
rdv_result rdv_board_native_write_wait(rdv_board_bus *b, unsigned offset, unsigned width,
                                       uint32_t value, unsigned wait_clocks,
                                       unsigned *clocks_used) {
    rdv_result rc;
    unsigned elapsed = 0u;
    bool accepted = false;
    if (clocks_used)
        *clocks_used = 0u;
    rc = rdv_board_native_write(b, offset, width, value);
    if (rc != RDV_STALL_INPUT || offset > 0x0cu || width != 4u)
        return rc;
    while (elapsed < wait_clocks && rdv_board_work_pending(b)) {
        /* Check the real FIFO before each advance. Never fabricate capacity
         * or overwrite the oldest queued word. */
        if (b->device.risc.input.size < b->device.risc.input.limit) {
            rc = rdv_board_native_write(b, offset, width, value);
            accepted = rc == RDV_OK;
            break;
        }
        rc = rdv_board_tick(b);
        ++elapsed;
        if (rc != RDV_OK || b->device.risc.faulted)
            break;
    }
    if (!accepted && rc == RDV_OK && b->device.risc.input.size < b->device.risc.input.limit) {
        /* A tick just freed a slot at the end of the allotted wait. */
        rc = rdv_board_native_write(b, offset, width, value);
    }
    if (!accepted && rc == RDV_OK && b->device.risc.input.size == b->device.risc.input.limit)
        rc = RDV_STALL_INPUT;
    if (clocks_used)
        *clocks_used = elapsed;
    return rc;
}

void rdv_board_bind_host_dma(rdv_board_bus *b, rdv_host_bus bus) {
    if (b && b->initialized)
        b->host = bus;
}
/* RDV-EVID-061: do not run the speculative RISC/engine scheduler while
 * software holds the RISC at reset and no DMA or graphics work exists.
 * This is only a host-emulation optimization, not an observed silicon rule.
 */
bool rdv_board_work_pending(const rdv_board_bus *b) {
    return b && b->initialized &&
           ((!(b->native[0x48] & 1u) && !b->device.risc.halted && !b->device.risc.faulted &&
             !b->risc_held) ||
            (b->host_fifo_count && b->device.risc.input.size < b->device.risc.input.limit) ||
            b->dma.busy || rdv_risc_graphics_busy(&b->device.risc) ||
            (!(b->native[0x48] & 1u) && !b->chip_idle_previous && board_chip_idle(b)) ||
            b->flag_host_delay[2] != (uint8_t)(b->device.risc.flag & 0xf1u) ||
            b->flag_host_delay[0] != b->flag_host_delay[2] ||
            b->flag_host_delay[1] != b->flag_host_delay[2]);
}
static inline rdv_result board_tick_impl(rdv_board_bus *b) {
    rdv_result rc;
    uint64_t due;
    uint8_t flag_now;
    unsigned prev_in_size;
    ++b->clock;
    /* Admission may resume because an earlier RISC/graphics/DMA tick freed
     * space, or because the guest just resumed a held core. */
    if (b->host_fifo_count) {
        rdv_result host_rc = board_host_fifo_pump(b);
        if (host_rc != RDV_OK)
            return host_rc;
    }
    if (b->native[0x48] & 1u)
        return RDV_OK;
    board_update_fifo_low(b);
    prev_in_size = b->device.risc.input.size;
    /* Observe the busy side of short rendering transitions before the
     * current SClk can complete the last unit of work. */
    board_update_idle_interrupt(b);
    /* Three sampled core clocks implement the §3.2 host visibility delay.
     * Their association with board ticks is an inferred scheduling policy. */
    flag_now = (uint8_t)(b->device.risc.flag & 0xf1u);
    if (b->flag_host_delay[0] != flag_now || b->flag_host_delay[1] != flag_now ||
        b->flag_host_delay[2] != flag_now) {
        b->flag_host_delay[2] = b->flag_host_delay[1];
        b->flag_host_delay[1] = b->flag_host_delay[0];
        b->flag_host_delay[0] = flag_now;
    }
    if (b->flag_host_delay[2] & 1u)
        b->interrupt_status |= 4u;
    if (b->dma.busy && b->host.read_dword && b->host.bus_master_enabled &&
        (b->pci_config[4] & 4u) && (b->native[0x72] & 8u)) {
        if (!b->dma_due_valid) {
            rc = rdv_fabric_request_host(&b->fabric, b->clock, 1u, &due);
            if (rc != RDV_OK)
                return rc;
            b->dma_due = due;
            b->dma_due_valid = true;
        }
        /* A full FIFO stops payload delivery without moving its deadline.
         * Descriptor fetches and faults still run even when the FIFO is full. */
        if (b->clock >= b->dma_due &&
            (!b->dma.descriptor_loaded || prev_in_size < b->device.risc.input.limit ||
             b->dma.faulted)) {
            rc = rdv_dma_step(&b->dma, &b->host, &b->device.risc.input);
            if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT) {
                /* RDV-EVID-078: DMAErrorIntr is latched on a DMA transaction
                 * error regardless of the interrupt-enable mask (spec §5.5). */
                if (b->dma.faulted)
                    b->interrupt_status |= 0x20u;
                return rc;
            }
            if (rc != RDV_STALL_INPUT)
                b->dma_due_valid = false;
            board_update_fifo_low(b);
            prev_in_size = b->device.risc.input.size;
        }
    }
    if (b->dma.done)
        b->interrupt_status |= 0x40u;
    /* The PCI convenience path can advance board time while the RISC is
     * held. Fabric deadlines are global SClks, so resume the core on that
     * same timeline. Preserve the existing instruction-clock Timer contract;
     * a physical free-running timer during hold remains uncalibrated. */
    if ((!b->device.risc.halted && !b->risc_held) || board_graphics_busy(&b->device.risc)) {
        rdv_risc *r = &b->device.risc;
        if (b->clock - 1u > r->cycles) {
            const uint64_t skipped = b->clock - 1u - r->cycles;
            if (r->timer_epoch_cycle > UINT64_MAX - skipped)
                return RDV_ERR_CONFIG;
            r->timer_epoch_cycle += skipped;
            r->cycles += skipped;
        }
    }
    if (!b->device.risc.halted && !b->risc_held) {
        /* Clocked DMA keeps arbitration in the scheduler. Its X1 operations
         * can still use native kernels without moving any DMA or FIFO event. */
        if (b->dynarec && !b->dynarec_force_interpreter &&
            ((b->dynarec_pace_dma && b->dma.busy) || vrd_board_jit_uses_scheduler(b)))
            rc = vrd_board_jit_tick(b);
        else
            rc = b->risc_step_active ? rdv_risc_tick_single(&b->device.risc)
                                     : rdv_risc_tick(&b->device.risc);
        b->risc_tick_status = rc;
        b->risc_input_stall_valid = rc == RDV_STALL_INPUT && b->device.risc.stage[RDV_D]->valid;
        if (b->risc_input_stall_valid) {
            b->risc_input_stall_pc = b->device.risc.stage[RDV_D]->pc;
            b->risc_input_stall_ir = b->device.risc.stage[RDV_D]->ir.raw;
        }
        if (b->risc_step_active && b->device.risc.issued != b->risc_step_issued)
            b->device.risc.host_hold = true;
        if (rc == RDV_HALT)
            b->interrupt_status |= 8u;
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT && rc != RDV_STALL_OUTPUT &&
            rc != RDV_STALL_DEPENDENCY && rc != RDV_STALL_MEMORY)
            return rc;
    } else if (board_graphics_busy(&b->device.risc)) {
        rc = rdv_risc_graphics_tick(&b->device.risc);
        if (rc != RDV_OK)
            return rc;
    }
    if (b->risc_step_active && b->device.risc.issued != b->risc_step_issued &&
        board_core_drained(b)) {
        b->risc_step_active = false;
        b->native[0x48] &= 0xfbu;
        b->risc_held = (b->native[0x48] & 2u) != 0u;
        b->device.risc.host_hold = b->risc_held;
    }
    if ((b->native[0x48] & 2u) && !b->risc_held && !b->risc_step_active && board_core_drained(b)) {
        b->risc_held = true;
    }
    if (b->host_fifo_count) {
        rdv_result host_rc = board_host_fifo_pump(b);
        if (host_rc != RDV_OK)
            return host_rc;
    }
    if (b->device.risc.input.size != prev_in_size)
        board_update_fifo_low(b);
    board_update_idle_interrupt(b);
    return RDV_OK;
}
rdv_result rdv_board_tick(rdv_board_bus *b) {
    if (!b || !b->initialized)
        return RDV_ERR_CONFIG;
    return board_tick_impl(b);
}

/* A launched nonparallel draw emits at most one pixel per clock. With an
 * empty W stage and a full DMA FIFO, neither engine can release the RISC
 * until the last pixel. Keep ticking the renderer at its real timestamps. */
static inline bool board_draw_has_wait(const rdv_software_graphics *e) {
    return e->draw_remaining > 1u || e->span_startup_remaining ||
           (e->risc->custom_profile && (e->profile_startup_wait || e->profile_beat_wait));
}

static rdv_result board_run_blocked_draw(rdv_board_bus *b, unsigned *budget) {
    rdv_risc *r = &b->device.risc;
    rdv_software_graphics *e = &b->software_graphics;
    const rdv_latch *x2 = r->stage[RDV_X2];
    const uint8_t flag = (uint8_t)(r->flag & 0xf1u);
    if (*budget <= 1u || e->parallel || e->packet.kind != RDV_IC_DRAW ||
        b->risc_tick_status != RDV_STALL_DEPENDENCY ||
        !x2->valid || !x2->graphics_submitted || x2->mem_done || x2->ir.desc->cls != RDV_IC_DRAW ||
        x2->graphics_token != e->active_token || x2->stage_ready_cycle > r->cycles + 1u ||
        r->stage[RDV_W]->valid || r->graphics_fill.valid || r->graphics_tri.valid ||
        !r->graphics_draw.valid || r->graphics_draw.token != e->active_token ||
        !b->dma_due_valid || b->dma.faulted || r->input.size != r->input.limit ||
        b->fifo_low_above || b->chip_idle_previous || (b->native[0x48] & 7u) ||
        b->risc_held || b->risc_step_active || r->halted || r->faulted || r->log ||
        b->clock != r->cycles || b->write_intr_armed[0] || b->write_intr_armed[1] ||
        b->flag_host_delay[0] != flag || b->flag_host_delay[1] != flag ||
        b->flag_host_delay[2] != flag || ((flag & 1u) && !(b->interrupt_status & 4u)) ||
        (r->memory->write_watch &&
         (r->memory->write_watch != board_write_watch || r->memory->write_watch_user != b)) ||
        !vrd_board_jit_observes_writes(b))
        return RDV_OK;
    const rdv_graphics_interface software = rdv_software_graphics_interface(e);
    if (r->graphics.user != e || r->graphics.tick != software.tick ||
        r->graphics.poll != software.poll || e->risc != r)
        return RDV_OK;

    while (*budget && board_draw_has_wait(e)) {
        if (e->span_startup_remaining ||
            (r->custom_profile && (e->profile_startup_wait || e->profile_beat_wait))) {
            const unsigned wait = rdv_software_graphics_consume_draw_wait(e, *budget);
            if (wait) {
                b->clock += wait;
                r->cycles += wait;
                r->stalls += wait;
                *budget -= wait;
                continue;
            }
        }
        ++b->clock;
        --*budget;
        const rdv_result rc = rdv_risc_graphics_tick(r);
        if (rc != RDV_OK) {
            b->risc_tick_status = rdv_risc_fail(r, rc, NULL);
            return b->risc_tick_status;
        }
        ++r->stalls;
    }
    return RDV_OK;
}

/* RDV-EVID-094: exact batching of an observed empty-input ALU stall. This
 * changes host iteration cost, not emulated SClk count, timer rate or FIFO
 * behavior. No external graphics callback or memory transaction is skipped. The
 * board's known idle graphics tick is a no-op; arbitrary bindings fall back
 * to ordinary ticks. A younger outstanding fetch remains frozen, just as
 * it does in the single-clock issue-stall path. */
static bool board_batchable_input_stall(const rdv_board_bus *b) {
    const rdv_risc *r = &b->device.risc;
    const rdv_latch *d = r->stage[RDV_D];
    const uint8_t flag = (uint8_t)(r->flag & 0xf1u);
    const bool live_hw_stall_class_ok = b->pixel_state.permissive_hardware;
    const rdv_graphics_interface software =
        rdv_software_graphics_interface((rdv_software_graphics *)&b->software_graphics);
    return !b->host_fifo_count && b->chip_idle_previous && b->risc_input_stall_valid &&
           b->risc_tick_status == RDV_STALL_INPUT && !(b->native[0x48] & 7u) && !b->risc_held &&
           !b->risc_step_active && !r->host_hold && !r->halted && !r->faulted && !r->stopping &&
           b->clock == r->cycles && d->valid && d->fetch_error == RDV_OK && d->ir.desc &&
           (d->ir.desc->cls == RDV_IC_ALU || live_hw_stall_class_ok) &&
           d->pc == b->risc_input_stall_pc &&
           d->ir.raw == b->risc_input_stall_ir && r->input.size == 0u && board_core_drained(b) &&
           b->fifo_low_above == (r->input.limit > (b->native[0x49] & 31u)) &&
           !r->delay_slot_pending && !r->branch_redirect_pending && !r->host_delay_slot_valid &&
           !b->dma.busy && !b->dma_due_valid && !b->software_graphics.active &&
           (!r->graphics.tick ||
            (r->graphics.tick == software.tick && r->graphics.user == &b->software_graphics &&
             b->software_graphics.risc == r)) &&
           b->flag_host_delay[0] == flag && b->flag_host_delay[1] == flag &&
           b->flag_host_delay[2] == flag && (!(flag & 1u) || (b->interrupt_status & 4u)) &&
           (!b->dma.done || (b->interrupt_status & 0x40u));
}
/* Exact coalescing of proven pure memory-wait cycles (X2 data wait or empty-pipeline
 * fetch wait) while all external events, DMA, graphics, and flag delays are quiescent.
 * Preserves every cycle, stall, timing counter, cache tag, and pipeline register bit-for-bit. */
static unsigned board_batchable_memory_wait(rdv_board_bus *b, unsigned budget) {
    rdv_risc *r = &b->device.risc;
    const rdv_latch *x2 = r->stage[RDV_X2];
    const uint8_t flag = (uint8_t)(r->flag & 0xf1u);
    const rdv_graphics_interface software =
        rdv_software_graphics_interface(&b->software_graphics);
    uint64_t wait_left = 0u;
    bool is_data_wait = false;
    if (budget <= 1u || b->host_fifo_count || b->dma.busy || b->dma_due_valid ||
        b->software_graphics.active || (b->native[0x48] & 7u) || b->risc_held ||
        b->risc_step_active || r->host_hold || r->halted || r->faulted || r->stopping || r->log ||
        b->clock != r->cycles || b->flag_host_delay[0] != flag || b->flag_host_delay[1] != flag ||
        b->flag_host_delay[2] != flag || ((flag & 1u) && !(b->interrupt_status & 4u)) ||
        (b->dma.done && !(b->interrupt_status & 0x40u)) ||
        b->fifo_low_above != ((unsigned)(r->input.limit - r->input.size) > (b->native[0x49] & 31u)) ||
        (r->graphics.tick &&
         (r->graphics.tick != software.tick || r->graphics.user != &b->software_graphics ||
          b->software_graphics.risc != r)))
        return 0u;
    if (x2->valid && x2->memory_requested && !x2->mem_done && !r->stage[RDV_W]->valid &&
        r->cycles + 1u < x2->memory_ready_cycle && !b->chip_idle_previous) {
        wait_left = x2->memory_ready_cycle - r->cycles - 1u;
        is_data_wait = true;
    } else if (r->fetch_request_active && r->cycles + 1u < r->fetch_ready_cycle &&
               !r->stage[RDV_F]->valid && !r->stage[RDV_D]->valid && !r->stage[RDV_X1]->valid &&
               !r->stage[RDV_X2]->valid && !r->stage[RDV_W]->valid &&
               b->chip_idle_previous == board_chip_idle(b)) {
        wait_left = r->fetch_ready_cycle - r->cycles - 1u;
    } else {
        return 0u;
    }
    if (wait_left > budget)
        wait_left = budget;
    b->clock += wait_left;
    r->cycles += wait_left;
    if (is_data_wait) {
        r->stalls += wait_left;
        r->timing_counters.data_wait_cycles += wait_left;
    } else {
        r->timing_counters.fetch_wait_cycles += wait_left;
    }
    return (unsigned)wait_left;
}

static rdv_result board_dma_pump_paced(rdv_board_bus *b, uint64_t now) {
    unsigned steps = 0u;
    unsigned data_words = 0u;
    rdv_fifo *in = &b->device.risc.input;
    if (!b->dma.busy || b->dma.faulted || !b->host.read_dword || !b->host.bus_master_enabled ||
        !(b->pci_config[4] & 4u) || !(b->native[0x72] & 8u))
        return RDV_OK;
    const uint64_t period = (uint64_t)b->fabric.host_word_cycles + 1u;
    if (!b->dma_due_valid) {
        uint64_t due = 0u;
        rdv_result rc = rdv_fabric_request_host(&b->fabric, now + 1u, 1u, &due);
        if (rc != RDV_OK)
            return rc;
        b->dma_due = due;
        b->dma_due_valid = true;
    }
    while (b->dma.busy && !b->dma.faulted && b->dma_due_valid && b->dma_due <= now &&
           steps < 64u) {
        if (b->dma.descriptor_loaded && in->size >= in->limit) {
            if (now + 1u > b->dma_pace_floor)
                b->dma_pace_floor = now + 1u;
            break;
        }
        uint64_t t_first = b->dma_due;
        if (b->dma_pace_floor > t_first)
            t_first = b->dma_pace_floor;
        if (t_first > now)
            break;
        if (b->dma.descriptor_loaded && b->host.read_dwords && in->size < in->limit) {
            const unsigned tail = in->tail;
            unsigned space = (unsigned)(in->limit - in->size);
            const unsigned contig = (unsigned)(in->limit - tail);
            if (space > contig)
                space = contig;
            if (space > 64u - steps)
                space = 64u - steps;
            if (period) {
                const uint64_t due_words = 1u + (now - t_first) / period;
                if (due_words < space)
                    space = (unsigned)due_words;
            }
            const unsigned copied = rdv_dma_read_burst(&b->dma, &b->host, &in->data[tail], space);
            if (copied) {
                in->size = (uint8_t)(in->size + copied);
                in->tail = (uint8_t)((tail + copied) % in->limit);
                steps += copied;
                data_words += copied;
                const uint64_t t_last = t_first + (uint64_t)(copied - 1u) * period;
                if (copied > 1u) {
                    b->fabric.host_requests += copied - 1u;
                    b->fabric.stats.requests[RDV_MASTER_DMA] += copied - 1u;
                    if (t_last > b->fabric.host_bus_busy_until)
                        b->fabric.host_bus_busy_until = t_last;
                }
                b->dma_pace_floor = 0u;
                if (b->dma.busy && t_last < now) {
                    uint64_t due = 0u;
                    rdv_result rrc = rdv_fabric_request_host(&b->fabric, t_last + 1u, 1u, &due);
                    if (rrc != RDV_OK)
                        return rrc;
                    b->dma_due = due;
                    b->dma_due_valid = true;
                } else {
                    b->dma_due_valid = false;
                }
                continue;
            }
        }
        const unsigned before_in = in->size;
        rdv_result rc = rdv_dma_step(&b->dma, &b->host, in);
        ++steps;
        if (in->size > before_in)
            ++data_words;
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT) {
            if (b->dma.faulted)
                b->interrupt_status |= 0x20u;
            return rc;
        }
        if (rc != RDV_STALL_INPUT) {
            b->dma_pace_floor = 0u;
            if (b->dma.busy && t_first < now) {
                uint64_t due = 0u;
                rdv_result rrc = rdv_fabric_request_host(&b->fabric, t_first + 1u, 1u, &due);
                if (rrc != RDV_OK)
                    return rrc;
                b->dma_due = due;
                b->dma_due_valid = true;
            } else {
                b->dma_due_valid = false;
            }
        }
        if (rc == RDV_STALL_INPUT || rc == RDV_HALT)
            break;
    }
    if (steps >= 64u && data_words == 0u && b->dma.busy && !b->dma.faulted) {
        b->dma.busy = false;
        b->dma.faulted = true;
        b->dma.error = RDV_ERR_CONFIG;
        b->interrupt_status |= 0x20u;
    }
    if (b->dma.done)
        b->interrupt_status |= 0x40u;
    if (steps)
        board_update_fifo_low(b);
    return RDV_OK;
}

static rdv_result board_dma_pump_to_fifo(rdv_board_bus *b) {
    unsigned steps = 0u;
    unsigned data_words = 0u;
    if (!b->dma.busy || b->dma.faulted || !b->host.read_dword || !b->host.bus_master_enabled ||
        !(b->pci_config[4] & 4u) || !(b->native[0x72] & 8u))
        return RDV_OK;
    while (b->dma.busy && !b->dma.faulted &&
           b->device.risc.input.size < b->device.risc.input.limit && steps < 64u) {
        const unsigned before_in = b->device.risc.input.size;
        rdv_result rc = rdv_dma_step(&b->dma, &b->host, &b->device.risc.input);
        ++steps;
        if (b->device.risc.input.size > before_in)
            ++data_words;
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_INPUT) {
            if (b->dma.faulted)
                b->interrupt_status |= 0x20u;
            return rc;
        }
        b->dma_due_valid = false;
        if (rc == RDV_STALL_INPUT || rc == RDV_HALT)
            break;
    }
    if (steps >= 64u && data_words == 0u && b->dma.busy && !b->dma.faulted) {
        /* Guard against cyclic zero-length/link-only DMA chains on exit/crash. */
        b->dma.busy = false;
        b->dma.faulted = true;
        b->dma.error = RDV_ERR_CONFIG;
        b->interrupt_status |= 0x20u;
    }
    if (b->dma.done)
        b->interrupt_status |= 0x40u;
    if (steps)
        board_update_fifo_low(b);
    return RDV_OK;
}

static bool board_jit_can_schedule(const rdv_risc *r) {
    if (!r->custom_profile)
        return true;
    const rvux_risc_config *cfg = &r->profile.risc;
    if (cfg->forwarding != RVUX_FORWARD_PIPELINE ||
        cfg->special_forwarding != RVUX_FORWARD_PIPELINE ||
        rdv_risc_hazard_enabled(r, RVUX_HAZARD_REGISTER_TIMING))
        return false;
    for (unsigned stage = 0; stage < r->profile.risc.pipeline_depth; ++stage)
        if (cfg->stage_extra_clocks[stage])
            return false;
    return true;
}

/* Called inside a nonfinal paced descriptor with no staged host input.
 * The existing DMA reservation stays pending until the next FIFO pop. */
static bool board_dma_native_window(const rdv_board_bus *b) {
    const rdv_risc *r = &b->device.risc;
    const uint8_t flag = (uint8_t)(r->flag & 0xf1u);
    return b->dynarec && !b->dynarec_force_interpreter && b->dma_due_valid && !b->dma.faulted &&
           !b->software_graphics.active && r->input.size == r->input.limit &&
           r->memory == &b->device.mem &&
           !b->fifo_low_above && !b->chip_idle_previous && !(b->native[0x48] & 7u) &&
           !b->risc_held && !b->risc_step_active && !r->host_hold && !r->halted &&
           !r->stopping && !r->faulted && !r->log && b->clock == r->cycles &&
           (!r->timing_callback || (r->timing_callback == rdv_fabric_timing &&
                                    r->timing_user == &b->fabric)) &&
           (!b->device.mem.read_observer || (b->device.mem.read_observer == rdv_fabric_cached_read &&
                                            b->device.mem.read_observer_user == &b->fabric)) &&
           vrd_board_jit_observes_writes(b) &&
           !b->write_intr_armed[0] && !b->write_intr_armed[1] &&
           b->flag_host_delay[0] == flag && b->flag_host_delay[1] == flag &&
           b->flag_host_delay[2] == flag && (!(flag & 1u) || (b->interrupt_status & 4u)) &&
           !board_graphics_busy(r);
}

static unsigned board_run_stable_poll(rdv_board_bus *b, unsigned budget) {
    rdv_risc *r = &b->device.risc;
    rdv_memory *mem = r->memory;
    rdv_latch *load = r->stage[RDV_W];
    const rdv_latch *alu = r->stage[RDV_X1];
    const rdv_latch *branch = r->stage[RDV_D];
    const rdv_latch *fetch = r->stage[RDV_F];
    if (!b->native_stable_read || b->risc_tick_status != RDV_OK || !load->valid ||
        load->ir.opcode != 0x72u || !alu->valid || alu->ir.opcode != 0x14u ||
        !branch->valid || branch->ir.opcode != 0x60u || !fetch->valid ||
        r->stage[RDV_X2]->valid || r->strict_hazards || r->custom_instruction_timing ||
        r->custom_issue_rules || r->timing_callback || mem->read_observer ||
        mem->mmio_read != board_risc_mmio_read || mem->mmio_user != b ||
        (r->graphics.tick && !r->graphics_tick_only_when_busy) ||
        r->profile.risc.issue_width != 1u || r->profile.risc.pipeline_depth != RDV_PIPELINE_DEPTH ||
        !board_jit_can_schedule(r) ||
        r->fetch_request_active || r->delay_slot_pending || r->branch_redirect_pending ||
        r->host_delay_slot_valid)
        return 0u;

    /* AND tmp,tmp,mask; BEZ tmp,AND; LW tmp,disp(base) in the slot.
     * The taken branch discards the fourth (speculatively fetched) word. */
    const uint32_t pc = alu->pc;
    const unsigned dest = alu->ir.d;
    const unsigned mask = alu->ir.s1;
    const unsigned base = load->ir.s1;
    if (dest < 128u || mask < 128u || base < 128u || dest == mask || dest == base ||
        alu->ir.s2 != dest || branch->ir.s1 != dest || load->ir.d != dest ||
        (uint16_t)(branch->ir.raw >> 8u) != 0xfffeu ||
        branch->pc != pc + 4u || load->pc != pc + 8u || fetch->pc != load->pc ||
        fetch->ir.raw != load->ir.raw || r->fetch_pc != pc + 12u ||
        r->fetch_request_pc != load->pc || r->fetch_ready_cycle != r->cycles ||
        r->delay_slot_pc != load->pc || r->delay_slot_next_pc != pc ||
        !load->executed || !load->mem_done || !load->memory_requested ||
        load->memory_ready_cycle != r->cycles || load->width != 4u || load->next_pc != pc ||
        load->dest_physical != dest || alu->executed ||
        alu->a != load->result || alu->b != r->gpr[mask] || (alu->a & alu->b) != 0u ||
        r->gpr[dest] != 0u || !r->register_written_valid[dest] ||
        load->address != r->gpr[base] + load->ir.s2 * 4u ||
        pc >= RDV_LOCAL_MAX - 12u || pc + 16u > mem->local_bytes)
        return 0u;
    uint32_t word;
    if (rdv_memory_fetch(mem, pc, &word) != RDV_OK || word != alu->ir.raw ||
        rdv_memory_fetch(mem, branch->pc, &word) != RDV_OK || word != branch->ir.raw ||
        rdv_memory_fetch(mem, load->pc, &word) != RDV_OK || word != load->ir.raw)
        return 0u;

    uint32_t address = load->address;
    if (mem->mmio_alias_base && address - mem->mmio_alias_base <= 0xffcu)
        address = 0xffe00000u + (address - mem->mmio_alias_base);
    unsigned offset;
    uint32_t value;
    if (!v1000_peripheral(address, &offset) || (offset >= 0xb0u && offset < 0xc0u) ||
        !b->native_stable_read(b->native_changed_user, offset, 4u, &value) || value != load->result)
        return 0u;
    const unsigned clocks = budget & ~3u;
    const unsigned periods = clocks / 4u;
    if (!vrd_board_jit_run_poll(b, pc, address, dest, value, periods))
        return 0u;

    /* The live stages return to this phase after each four clocks. Keep
     * their request timestamps and issue ordinals on the board timeline. */
    const uint64_t insns = (uint64_t)periods * 3u;
    b->clock += clocks;
    r->cycles += clocks;
    r->retired += insns;
    r->issued += insns;
    r->branches += periods;
    r->timing_counters.retired_once_checks += insns;
    r->timing_counters.fetch_requests += clocks;
    r->timing_counters.data_requests += periods;
    r->fetch_ready_cycle += clocks;
    load->memory_ready_cycle += clocks;
    r->register_written_issued[dest] += insns;
    b->risc_input_stall_valid = false;
    return clocks;
}

rdv_result rdv_board_run_clocks(rdv_board_bus *b, unsigned budget) {
    unsigned poll_reads = 0u;
    const bool live_hw = b && b->initialized && b->pixel_state.permissive_hardware;
    if (!b || !b->initialized)
        return RDV_ERR_CONFIG;
    const bool scheduled_timing = vrd_board_jit_uses_scheduler(b);
    const bool paced_block_dma = live_hw && b->dynarec && !b->dynarec_force_interpreter &&
                                 b->dynarec_paced_block_dma && !scheduled_timing;
    const bool batch_dma = live_hw && b->dynarec && !b->dynarec_pace_dma && !scheduled_timing;
    rdv_risc *const risc = &b->device.risc;
    const bool native_dma = b->device.chip == RDV_CHIP_V1000 && b->dynarec &&
                            !b->dynarec_force_interpreter;
    while (budget) {
        vrd_board_jit_restore_fifo_latch(b);
        /* DMA precedes RISC issue at each clock. A reserved nonfinal payload
         * remains pending while the input FIFO is full and the RISC leaves it alone. */
        while (budget && b->dynarec_pace_dma && !paced_block_dma && b->dma.busy &&
               b->dma.descriptor_loaded &&
               b->dma.words_left > 1u && !b->dma.done && !b->host_fifo_count &&
               !(b->native[0x48] & 1u)) {
            if (native_dma && budget >= 16u && b->dma_due_valid &&
                risc->input.size == risc->input.limit && !b->software_graphics.active &&
                risc->stage[RDV_D]->valid && risc->stage[RDV_D]->fast_scalar &&
                risc->stage[RDV_F]->valid && risc->stage[RDV_F]->fast_scalar &&
                board_dma_native_window(b)) {
                rdv_result status;
                unsigned ran = board_run_stable_poll(b, budget);
                if (!ran &&
                    (b->risc_tick_status == RDV_OK || b->risc_tick_status == RDV_STALL_DEPENDENCY ||
                     b->risc_tick_status == RDV_STALL_MEMORY) &&
                    (!b->device.mem.write_watch ||
                     (b->device.mem.write_watch == board_write_watch &&
                      b->device.mem.write_watch_user == b))) {
                    ran = vrd_board_jit_run_scalar(b, budget, &status);
                    if (ran) {
                        b->risc_tick_status = status;
                        b->risc_input_stall_valid = false;
                        if (status != RDV_OK && status != RDV_STALL_DEPENDENCY &&
                            status != RDV_STALL_MEMORY)
                            return status;
                    }
                }
                if (ran) {
                    budget -= ran;
                    poll_reads = 0u;
                    continue;
                }
            }
            if (b->software_graphics.active && board_draw_has_wait(&b->software_graphics)) {
                const rdv_result rc = board_run_blocked_draw(b, &budget);
                if (rc != RDV_OK)
                    return rc;
                if (!budget)
                    return RDV_OK;
            }
            const rdv_result rc = board_tick_impl(b);
            if (rc != RDV_OK)
                return rc;
            if (b->device.risc.faulted)
                return b->device.risc.last_error;
            --budget;
            poll_reads = 0u;
        }
        if (!budget)
            return RDV_OK;
        if (b->risc_input_stall_valid && board_batchable_input_stall(b)) {
            b->clock += budget;
            b->device.risc.cycles += budget;
            b->device.risc.stalls += budget;
            return RDV_OK;
        }
        /* Pump any host-staged FIFO words AND active PCI bus-master DMA words before
         * entering dynarec so streaming 2D/3D workloads (Win95 GDI / VQuake / Interstate '76)
         * stay in JIT at full programmed SClk! */
        if (b->host_fifo_count && b->device.risc.input.size < b->device.risc.input.limit) {
            rdv_result hrc = board_host_fifo_pump(b);
            if (hrc != RDV_OK)
                return hrc;
        }
        if (batch_dma && b->dma.busy && !b->dma.faulted &&
            b->device.risc.input.size < b->device.risc.input.limit) {
            rdv_result drc = board_dma_pump_to_fifo(b);
            if (drc != RDV_OK)
                return drc;
        } else if (paced_block_dma && b->dma.busy && !b->dma.faulted) {
            rdv_result drc = board_dma_pump_paced(b, b->clock);
            if (drc != RDV_OK)
                return drc;
        }
        if (b->dma.done && !(b->interrupt_status & 0x40u))
            b->interrupt_status |= 0x40u;
        /* Observe the busy side of short rendering transitions when input FIFO has data
         * before the current quantum can complete the work inside the dynarec. */
        board_update_idle_interrupt(b);
        /* Native blocks account for all clocks they execute, including an
         * overrun at the end of a slice. The hardware adapters repay that
         * excess. The clocked path handles per-cycle scheduling and operations
         * that require the five-stage pipeline. */
        rdv_risc *r = &b->device.risc;
        const bool jit_env_ok =
            live_hw && b->dynarec && !b->dynarec_force_interpreter && !scheduled_timing &&
            !b->dma.faulted && (batch_dma || paced_block_dma || !b->dma.busy) &&
            !(b->native[0x48] & 7u) && !b->risc_held && !b->risc_step_active && !r->host_hold &&
            !r->strict_hazards &&
            !r->halted && !r->faulted && !r->stopping && !r->log && !board_graphics_busy(r) &&
            !b->write_intr_armed[0] && !b->write_intr_armed[1] && b->clock == r->cycles &&
            board_jit_can_schedule(r);
        bool hold_for_jit_drain = false;
        if (jit_env_ok) {
            const uint8_t flag_now = (uint8_t)(r->flag & 0xf1u);
            const unsigned free_in =
                b->host_fifo_count ? 0u : (unsigned)(r->input.limit - r->input.size);
            const bool bus_quiet =
                b->flag_host_delay[0] == flag_now && b->flag_host_delay[1] == flag_now &&
                b->flag_host_delay[2] == flag_now &&
                (!(flag_now & 1u) || (b->interrupt_status & 4u)) &&
                b->fifo_low_above == (free_in > (b->native[0x49] & 31u));
            if (bus_quiet) {
                const bool exec_empty = !r->stage[RDV_X1]->valid && !r->stage[RDV_X2]->valid &&
                                        !r->stage[RDV_W]->valid && !r->delay_slot_pending &&
                                        !r->branch_redirect_pending && !r->host_delay_slot_valid;
                const bool pipe_empty = exec_empty && !r->stage[RDV_F]->valid &&
                                        !r->stage[RDV_D]->valid && !r->fetch_request_active;
                if (b->dynarec_fallback_active) {
                    /* Only reclaim back to dynarec AFTER the fallback instruction (and its
                     * delay slot, if a branch) has actually issued AND all in-flight X1/X2/W
                     * stages have retired! Never assert host_hold while a delayed branch/jump
                     * occupies X1 or while a delay-slot/redirect is pending. */
                    const bool x1_has_delayed_branch =
                        r->stage[RDV_X1]->valid &&
                        (r->stage[RDV_X1]->ir.desc->cls == RDV_IC_BRANCH ||
                         (r->stage[RDV_X1]->ir.desc->cls == RDV_IC_JUMP &&
                          r->stage[RDV_X1]->ir.opcode != 0x6bu &&
                          r->stage[RDV_X1]->ir.opcode != 0x6du));
                    if (r->issued >= b->dynarec_fallback_issued && !x1_has_delayed_branch &&
                        !r->delay_slot_pending && !r->branch_redirect_pending) {
                        if (exec_empty) {
                            const bool d_can_jit =
                                !r->stage[RDV_D]->valid ||
                                vrd_board_jit_can_exec_pc(b, r->stage[RDV_D]->pc);
                            const bool f_can_jit =
                                r->stage[RDV_D]->valid || !r->stage[RDV_F]->valid ||
                                vrd_board_jit_can_exec_pc(b, r->stage[RDV_F]->pc);
                            if (d_can_jit && f_can_jit) {
                                if (r->stage[RDV_D]->valid) {
                                    r->fetch_pc = r->stage[RDV_D]->pc;
                                    r->stage[RDV_D]->valid = false;
                                    r->stage[RDV_F]->valid = false;
                                    r->fetch_request_active = false;
                                } else if (r->stage[RDV_F]->valid) {
                                    r->fetch_pc = r->stage[RDV_F]->pc;
                                    r->stage[RDV_F]->valid = false;
                                    r->fetch_request_active = false;
                                } else if (r->fetch_request_active) {
                                    r->fetch_pc = r->fetch_request_pc;
                                    r->fetch_request_active = false;
                                }
                                b->dynarec_fallback_active = false;
                                continue;
                            } else {
                                /* Next instruction in D/F also requires 5-stage fallback */
                                const uint32_t next_pc =
                                    r->stage[RDV_D]->valid   ? r->stage[RDV_D]->pc
                                    : r->stage[RDV_F]->valid ? r->stage[RDV_F]->pc
                                    : r->fetch_request_active ? r->fetch_request_pc
                                                              : r->fetch_pc;
                                b->dynarec_fallback_issued =
                                    r->issued + vrd_board_jit_min_fallback_insns(b, next_pc);
                            }
                        } else if (r->stage[RDV_D]->valid) {
                            /* Pause younger D while X1/X2/W finish retiring fallback op */
                            hold_for_jit_drain = true;
                        }
                    }
                } else if (pipe_empty) {
                    if (vrd_board_jit_can_exec_pc(b, r->fetch_pc)) {
                        unsigned ran = 0u;
                        vrd_exit_reason ex = VRD_EXIT_NONE;
                        if (vrd_board_jit_run(b, budget, &ran, &ex)) {
                            b->clock += ran;
                            b->risc_input_stall_valid = false;
                            if (ran > 0u)
                                b->chip_idle_previous = false;
                            const unsigned in_after_jit = r->input.size;
                            if (b->host_fifo_count &&
                                r->input.size < r->input.limit) {
                                rdv_result hrc = board_host_fifo_pump(b);
                                if (hrc != RDV_OK)
                                    return hrc;
                            }
                            if (batch_dma && b->dma.busy && !b->dma.faulted &&
                                r->input.size < r->input.limit) {
                                rdv_result drc = board_dma_pump_to_fifo(b);
                                if (drc != RDV_OK)
                                    return drc;
                            } else if (paced_block_dma && b->dma.busy && !b->dma.faulted) {
                                rdv_result drc = board_dma_pump_paced(b, b->clock);
                                if (drc != RDV_OK)
                                    return drc;
                            }
                            if (b->dma.faulted)
                                return b->dma.error;
                            if (b->dma.done)
                                b->interrupt_status |= 0x40u;
                            if (ex == VRD_EXIT_HALT) {
                                b->risc_tick_status = RDV_HALT;
                                b->interrupt_status |= 8u;
                            } else if (ex == VRD_EXIT_STALL_INPUT && !r->input.size) {
                                b->risc_tick_status = RDV_STALL_INPUT;
                            } else if (ex == VRD_EXIT_STALL_OUTPUT) {
                                b->risc_tick_status = RDV_STALL_OUTPUT;
                            } else {
                                b->risc_tick_status = RDV_OK;
                            }
                            const uint8_t new_flag = (uint8_t)(r->flag & 0xf1u);
                            if (new_flag != flag_now) {
                                b->flag_host_delay[0] = new_flag;
                                b->flag_host_delay[1] = new_flag;
                                b->flag_host_delay[2] = new_flag;
                                if (new_flag & 1u)
                                    b->interrupt_status |= 4u;
                            }
                            board_update_fifo_low(b);
                            board_update_idle_interrupt(b);
                            if (ran >= budget)
                                return RDV_OK;
                            budget -= ran;
                            if (ex == VRD_EXIT_HALT)
                                return RDV_OK;
                            if (ex == VRD_EXIT_STALL_INPUT) {
                                if (r->input.size > in_after_jit)
                                    continue; /* Refilled at current clock! */
                                if (paced_block_dma && b->dma.busy && !b->dma.faulted &&
                                    b->host.read_dword && b->host.bus_master_enabled &&
                                    (b->pci_config[4] & 4u) && (b->native[0x72] & 8u)) {
                                    if (!b->dma_due_valid) {
                                        uint64_t due = 0u;
                                        rdv_result rrc = rdv_fabric_request_host(
                                            &b->fabric, b->clock + 1u, 1u, &due);
                                        if (rrc != RDV_OK)
                                            return rrc;
                                        b->dma_due = due;
                                        b->dma_due_valid = true;
                                    }
                                    if (b->dma_due > b->clock) {
                                        const uint64_t wait = b->dma_due - b->clock;
                                        if (wait <= budget) {
                                            b->clock += wait;
                                            r->cycles += wait;
                                            r->stalls += wait;
                                            budget -= (unsigned)wait;
                                            rdv_result drc = board_dma_pump_paced(b, b->clock);
                                            if (drc != RDV_OK)
                                                return drc;
                                            board_update_idle_interrupt(b);
                                            if (!budget)
                                                return RDV_OK;
                                            continue;
                                        }
                                        b->clock += budget;
                                        r->cycles += budget;
                                        r->stalls += budget;
                                        return RDV_OK;
                                    }
                                }
                                if (r->input.size > 0u) {
                                    if (ran > 0u)
                                        continue; /* Refilled from host_fifo_pump! */
                                    /* Prevent spin if JIT made zero progress with non-empty FIFO */
                                    b->dynarec_fallback_active = true;
                                    b->dynarec_fallback_issued =
                                        r->issued +
                                        vrd_board_jit_min_fallback_insns(b, r->fetch_pc);
                                    continue;
                                }
                                b->clock += budget;
                                r->cycles += budget;
                                r->stalls += budget;
                                return RDV_OK;
                            }
                            if (ex == VRD_EXIT_STALL_OUTPUT) {
                                b->clock += budget;
                                r->cycles += budget;
                                r->stalls += budget;
                                return RDV_OK;
                            }
                            if (ex == VRD_EXIT_BUDGET) {
                                if (!budget || !ran)
                                    return RDV_OK;
                                continue;
                            }
                            /* VRD_EXIT_GRAPHICS or VRD_EXIT_FAULT: hand off cleanly to accurate core */
                            b->dynarec_fallback_active = true;
                            b->dynarec_fallback_issued =
                                r->issued + (vrd_board_jit_min_fallback_insns(b, r->fetch_pc));
                        }
                    } else {
                        /* Instruction at fetch_pc requires accurate 5-stage execution */
                        b->dynarec_fallback_active = true;
                        b->dynarec_fallback_issued =
                            r->issued + (vrd_board_jit_min_fallback_insns(b, r->fetch_pc));
                    }
                } else {
                    /* Pipeline has pre-existing instructions (e.g. injected via StateData):
                     * let accurate 5-stage core drain them, then transition to dynarec. */
                    b->dynarec_fallback_active = true;
                    b->dynarec_fallback_issued = r->issued + 1u;
                }
            }
        }
        if (budget > 1u && !(scheduled_timing && b->dynarec && !b->dynarec_force_interpreter) &&
            !b->host_fifo_count && !b->dma.busy && !b->dma.done &&
            !b->dma_due_valid && !b->chip_idle_previous && !(b->native[0x48] & 7u) &&
            !b->risc_held && !b->risc_step_active && b->clock == b->device.risc.cycles &&
            !b->device.risc.strict_hazards && b->device.risc.graphics_tick_only_when_busy &&
            !b->dynarec_fallback_active) {
            const uint8_t flag_now = (uint8_t)(b->device.risc.flag & 0xf1u);
            const unsigned free_in =
                (unsigned)(b->device.risc.input.limit - b->device.risc.input.size);
            if (b->flag_host_delay[0] == flag_now && b->flag_host_delay[1] == flag_now &&
                b->flag_host_delay[2] == flag_now &&
                (!(flag_now & 1u) || (b->interrupt_status & 4u)) &&
                b->fifo_low_above == (free_in > (b->native[0x49] & 31u))) {
                rdv_result last_rc = RDV_OK;
                const unsigned ran = rdv_risc_run_steady(&b->device.risc, budget, &last_rc);
                if (ran) {
                    b->clock += ran;
                    b->risc_tick_status = last_rc;
                    b->risc_input_stall_valid = false;
                    if (ran >= 32u)
                        poll_reads = 0u;
                    if (b->device.risc.faulted)
                        return b->device.risc.last_error;
                    budget -= ran;
                    if (!budget)
                        return RDV_OK;
                    continue;
                }
            }
        }
        if (budget > 1u &&
            ((b->device.risc.stage[RDV_X2]->valid &&
              b->device.risc.stage[RDV_X2]->memory_requested &&
              b->device.risc.cycles + 1u < b->device.risc.stage[RDV_X2]->memory_ready_cycle) ||
             (b->device.risc.fetch_request_active &&
              b->device.risc.cycles + 1u < b->device.risc.fetch_ready_cycle))) {
            const unsigned skipped = board_batchable_memory_wait(b, budget);
            if (skipped) {
                budget -= skipped;
                if (!budget)
                    return RDV_OK;
            }
        }
        const uint64_t prev_gfx = b->device.risc.graphics_submissions;
        const unsigned prev_in = b->device.risc.input.size;
        const unsigned prev_out = b->device.risc.output.size;
        const rdv_latch *x2 = b->device.risc.stage[RDV_X2];
        const bool had_side_effect =
            live_hw && x2->valid &&
            (x2->ir.desc->cls == RDV_IC_STORE || x2->pixel_write ||
             (x2->writes_result && (x2->dest == 37u || x2->dest == 47u)));
        const bool had_poll =
            live_hw && x2->valid &&
            ((x2->ir.desc->cls == RDV_IC_LOAD && x2->address >= 0xffe00400u &&
              x2->address < 0xffe00700u) ||
             (x2->ir.desc->cls == RDV_IC_ALU &&
              (x2->ir.s1 == 37u || x2->ir.s2 == 37u || x2->ir.s1 == 47u || x2->ir.s2 == 47u)));
        if (hold_for_jit_drain)
            b->device.risc.host_hold = true;
        rdv_result rc = board_tick_impl(b);
        if (hold_for_jit_drain)
            b->device.risc.host_hold = false;
        if (rc != RDV_OK)
            return rc;
        /* A backend may latch a fault whose numeric result is a stall. */
        if (b->device.risc.faulted)
            return b->device.risc.last_error;
        --budget;
        if (live_hw) {
            if (had_side_effect || b->software_graphics.active || b->dma.busy ||
                b->host_fifo_count || b->device.risc.input.size != prev_in ||
                b->device.risc.output.size != prev_out ||
                b->device.risc.graphics_submissions != prev_gfx || b->risc_step_active ||
                b->risc_held || b->device.risc.halted) {
                poll_reads = 0u;
            } else if (had_poll && ++poll_reads >= 64u && budget) {
                /* Tight RISC poll loop waiting on FLAG/CRTC/RISCIntr with no
                 * memory/FIFO/graphics side effects: yield remainder of slice. */
                b->clock += budget;
                b->device.risc.cycles += budget;
                return RDV_OK;
            }
        }
    }
    return RDV_OK;
}
