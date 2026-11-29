/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-054, RDV-EVID-058, RDV-EVID-059, RDV-EVID-060, RDV-EVID-061, RDV-EVID-062, RDV-EVID-063,
 * RDV-EVID-064, RDV-EVID-065, RDV-EVID-066, RDV-EVID-067, RDV-EVID-068, RDV-EVID-069, RDV-EVID-070,
 * RDV-EVID-072, RDV-EVID-075: 86Box VGA/SVGA host integration. Requires a genuine V2x00 x86 option
 * ROM. It does not synthesize firmware, graphics/rasterization engines or any RISC internal boot
 * loader. Generic SVGA owns VGA; the native CRTC owns V2200 framebuffer scanout.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <86box/86box.h>
#include <86box/plat_unused.h>
#include <86box/bswap.h>
#include <86box/device.h>
#include <86box/i2c.h>
#include <86box/io.h>
#include <86box/mem.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/timer.h>
#ifdef USE_DYNAREC
#include "cpu.h"
#undef cycles
#endif
#ifdef RDV2X_DEBUG_MENU
#include <stdatomic.h>
#include <inttypes.h>
#include <86box/vid_rdv2x_debug.h>
#endif
/* These headers require the video types to be declared first. */
// clang-format off
#include <86box/video.h>
#include <86box/vid_ddc.h>
#include <86box/vid_svga.h>
#include <86box/vid_svga_render.h>
#include "../display/native_scanout.h"
#include <86box/vid_vga.h>
// clang-format on

#include "rdv2x/board_bus.h"
#include "rdv2x/boot_rom.h"
#include "rdv2x/clock_profile.h"
#include "rdv2x/native_crtc.h"
#include "rdv2x/seed_rom.h"
#include "rdv2x/vga_compat.h"
#include "rdv2x/vpx3225d.h"
#ifdef RDV2X_THREADED_PIXELS
#    include "../graphics/software_pixel_worker.h"
#endif
#ifdef RDV2X_HOST_VIDEO
#    include "../video_input/host_video.h"
#endif

#define RDV86_ROM_APERTURE 0x20000u
#define RDV86_MMIO_APERTURE 0x40000u
#define RDV86_LFB_APERTURE 0x1000000u
/* Board timing estimate: 1567 MClks gives about 15.7 us at 100 MHz. */
#define RDV86_REFRESH_FIELD 48u
#define RDV86_MEMCTL_RESET ((RDV86_REFRESH_FIELD << 16u) | (1u << 13u) | (3u << 11u) | (2u << 9u) | 0x03u)
#define RDV86_CRTC_DDC_OUTPUT_EN 0x00000020u
#define RDV86_CRTC_DDC_CLOCK     0x00000040u
#define RDV86_CRTC_DDC_DATA      0x00000080u
#define RDV86_CRTC_DDC_MASK      (RDV86_CRTC_DDC_OUTPUT_EN | RDV86_CRTC_DDC_CLOCK | RDV86_CRTC_DDC_DATA)
#define RDV86_THRILLER_4MB_ROM   "roms/video/rendition/thriller3d_4mb.bin"
#define RDV86_THRILLER_8MB_ROM   "roms/video/rendition/thriller3d_8mb.bin"

/* Experimental scheduler: the RISC is held at reset through legacy VGA
 * POST. One microsecond callbacks are needlessly expensive in that state.
 * Active V2200 clocks use the documented PLL equation with an explicitly
 * inferred reset row. */
#define RDV86_IDLE_QUANTUM_US 1000u
#define RDV86_ACTIVE_QUANTUM_US 50u
#define RDV86_MAX_CLOCKS_PER_SLICE 3500u
#define RDV86_MAX_X86_CLOCKS_PER_SLICE 6000u

enum {
    RDV86_GENERIC_V2200,
    RDV86_DIAMOND_S220,
    RDV86_HERCULES_4MB,
    RDV86_HERCULES_8MB,
};

typedef struct {
    const char *bios_path;
    rdv_chip chip;
    int memory_mb;
    bool vpx_fitted;
    uint32_t pci_subsystem;
} rdv86_board_model;

/* RDV-EVID-231: OEM firmware, fitted memory, and Diamond's display INF. */
static const rdv86_board_model rdv86_models[] = {
    [RDV86_GENERIC_V2200] = {
        .bios_path = "roms/video/rendition/v2200.bin",
        .chip = RDV_CHIP_V2200,
    },
    [RDV86_DIAMOND_S220] = {
        .bios_path = "roms/video/rendition/stealth_ii_s220.bin",
        .chip = RDV_CHIP_V2100,
        .memory_mb = 4,
        .pci_subsystem = 0x01001092u,
    },
    [RDV86_HERCULES_4MB] = {
        .bios_path = RDV86_THRILLER_4MB_ROM,
        .chip = RDV_CHIP_V2200,
        .memory_mb = 4,
    },
    [RDV86_HERCULES_8MB] = {
        .bios_path = RDV86_THRILLER_8MB_ROM,
        .chip = RDV_CHIP_V2200,
        .memory_mb = 8,
        .vpx_fitted = true,
    },
};

/* No guesses about V2x00 native pixel clock. This is a VGA compatibility
 * scaffold powered by 86Box's existing VGA logic. */
typedef struct rdv86 {
    vga_t vga;
    rdv_board_bus board;
    /* Host-endian lookup expanded from the captured V2200 halfwords. */
    uint32_t seed_rom[RDV_SEED_ROM_WORDS];
    rom_t bios;
    uint8_t *risc_rom;
    mem_mapping_t lfb, mmio;
    uint32_t lfb_base, mmio_base;
    uint16_t io_base;
    uint8_t pci_slot;
    pc_timer_t engine_timer;
    bool engine_timer_registered, engine_running;
    pc_timer_t native_timer;
    rdv_native_crtc native_crtc;
    bool allow_packed_palette_read;
    bool native_timer_registered;
    bool core_fault_reported;
#ifdef RDV2X_DEBUG_MENU
    unsigned debug_options_seen;
    unsigned debug_profile_seen;
    uint64_t debug_clock_seen;
#endif
    rdv_clock_profile guest_engine_clock, engine_clock;
    uint64_t engine_clock_phase;
    uint64_t engine_sclk_debt;
    unsigned engine_slice_accounted;
    uint32_t engine_clock_raw;
    unsigned engine_pll_settle_us;
    unsigned engine_active_us;
    unsigned engine_timer_us;
    bool native_display_active, native_buffer_owned;
#ifdef RDV2X_THREADED_PIXELS
    rdv_native_scanout *scanout;
#endif
    bool vga_io_active, native_io_active;
    rdv_legacy_window legacy_window;
    bool legacy_display;
    bool vga_fallback_active;
    rdv_native_dac_ramp dac_ramp;
#ifdef RDV2X_HOST_VIDEO
    rdv_host_video *video_input;
    uint8_t *vpx_field_pixels;
#endif
    pc_timer_t video_input_timer;
    bool video_input_timer_registered, video_input_odd, video_input_pal;
    uint8_t irq_asserted;
    void *i2c;
    void *ddc;
    rdv_vpx3225d vpx;
    bool vpx_present;
#ifdef RDV86_TRACE_LEGACY_VGA
    unsigned trace_elapsed_us;
    unsigned trace_risc_events;
    uint32_t trace_vga_writes;
    uint32_t trace_vram_writes;
    uint64_t trace_vesa_write_bytes;
    uint64_t trace_vesa_read_bytes;
    uint64_t trace_lfb_write_bytes;
    uint64_t trace_lfb_read_bytes;
    uint64_t trace_native_fifo_words;
    unsigned trace_vesa_logged;
    unsigned trace_lfb_logged;
    unsigned trace_fifo_logged;
    unsigned trace_bank_access_logged;
    unsigned trace_memory_control_logged;
    unsigned trace_control_logged;
    unsigned trace_status_read_logged;
    unsigned trace_fifo_status_logged;
    unsigned trace_fifo_read_logged;
    uint8_t *trace_native_written; /* exact positive evidence of host pixel writes */
    uint32_t trace_native_distinct_bytes;
    uint32_t trace_vesa_highest_offset;
    uint32_t trace_lfb_highest_offset;
#endif
} rdv86;
static void rdv86_update_legacy(rdv86 *d);
#ifdef RDV86_TRACE_LEGACY_VGA
static void rdv86_risc_trace(void *user, const char *message) {
    rdv86 *d = user;
    /* Repeated FIFO stalls are represented by counters/status snapshots;
     * retain the bounded instruction/control-flow trace for useful progress. */
    if (!strncmp(message, "RDV2X STALL ", 12u))
        return;
    if (strncmp(message, "RDV2X RETIRE ", 13u) && strncmp(message, "RDV2X REDIRECT ", 15u) &&
        strncmp(message, "RDV2X FAULT ", 12u))
        return;
    if (d->trace_risc_events < 65536u) {
        ++d->trace_risc_events;
        pclog("%s\n", message);
        if (!strncmp(message, "RDV2X RETIRE ", 13u)) {
            const rdv_risc *r = &d->board.device.risc;
            const rdv_latch *l = &r->stage[RDV_W];
            if (l->pc >= 0x2a00u && l->pc < 0x2d00u &&
                (l->ir.s1 == 32u || l->ir.s1 == 33u || l->ir.s2 == 32u || l->ir.s2 == 33u))
                pclog("RDV2X FIFO OPERAND pc=%08x a=%08x b=%08x result=%08x "
                      "odd=%08x c8=%08x c9=%08x\n",
                      l->pc, l->a, l->b, l->result, l->result_odd, r->gpr[200], r->gpr[201]);
        }
        if (!strncmp(message, "RDV2X REDIRECT ", 15u)) {
            const rdv_latch *l = &d->board.device.risc.stage[RDV_X1];
            pclog("RDV2X BRANCH TARGET pc=%08x target=%08x operand=%08x\n", l->pc, l->target, l->a);
        }
        if (d->trace_risc_events >= 65536u)
            d->board.device.risc.log = NULL;
    }
}
#endif

/* Diagnostic-only VRAM probe. It does not modify video state, remap any
 * guest address, or substitute fabricated framebuffer pixels. The goal is
 * to distinguish a stale VGA-organized buffer from a real native framebuffer.
 * Sampling is bounded to visible scanlines and authoritative local memory.
 */
#ifdef RDV86_TRACE_LEGACY_VGA
/* Only used for diagnostic provenance, not emulated memory access. Exact
 * canonical backing-byte destination for each documented MemEndian mode. */
static uint32_t rdv86_trace_backing_byte(const rdv86 *d, uint32_t host_off) {
    static const uint8_t lane_xor[4] = {3u, 0u, 2u, 1u};
    return host_off ^ lane_xor[d->board.native[0x43] & 3u];
}

static uint32_t rdv86_trace_vram_hash(const rdv86 *d, uint32_t row, uint32_t *nonzero) {
    const rdv_native_crtc *c = &d->native_crtc;
    const uint8_t *vram = d->board.device.mem.local;
    const size_t vram_bytes = d->board.device.mem.local_bytes;
    const uint64_t offset =
        (uint64_t)rdv_native_crtc_active_frame_base(c) + (uint64_t)c->pitch * row;
    const uint64_t span = (uint64_t)c->width * c->bytes_per_pixel;
    uint32_t hash = UINT32_C(2166136261);
    if (nonzero)
        *nonzero = 0u;
    if (!vram || !c->timing_valid || row >= c->height || !span || offset > vram_bytes ||
        span > vram_bytes - offset)
        return 0u;
    for (uint64_t i = 0u; i < span; ++i) {
        uint8_t value = vram[(size_t)(offset + i)];
        hash = (hash ^ value) * UINT32_C(16777619);
        if (nonzero && value)
            ++*nonzero;
    }
    return hash;
}

static void rdv86_trace_vram_status(rdv86 *d) {
    const rdv_native_crtc *c = &d->native_crtc;
    const size_t vram_bytes = d->board.device.mem.local_bytes;
    uint32_t nonzero_top = 0u, nonzero_mid = 0u;
    const uint32_t top = rdv86_trace_vram_hash(d, 0u, &nonzero_top);
    const uint32_t next = rdv86_trace_vram_hash(d, 1u, NULL);
    const uint32_t mid = rdv86_trace_vram_hash(d, 120u, &nonzero_mid);
    const uint32_t bottom = rdv86_trace_vram_hash(d, 400u, NULL);
    uint8_t first[16] = {0};
    const uint64_t base = rdv_native_crtc_active_frame_base(c);
    if (d->board.device.mem.local && base <= d->board.device.mem.local_bytes &&
        d->board.device.mem.local_bytes - base >= sizeof(first)) {
        memcpy(first, d->board.device.mem.local + (size_t)base, sizeof(first));
    }
    pclog("RDV2X VRAM PATH: bank=%08x endian=%02x mode=%02x "
          "vesa_rd=%llu vesa_wr=%llu lfb_rd=%llu lfb_wr=%llu "
          "fifo_words=%llu fb=%08x pitch=%u size=%ux%u bpp=%u "
          "row_hashes=%08x,%08x,%08x,%08x nonzero=%u,%u "
          "first16=%02x%02x%02x%02x%02x%02x%02x%02x-"
          "%02x%02x%02x%02x%02x%02x%02x%02x "
          "palette=%06x,%06x,%06x,%06x mask=%02x\n",
          d->board.bank_select, d->board.native[0x43], d->board.native[0x72],
          (unsigned long long)d->trace_vesa_read_bytes,
          (unsigned long long)d->trace_vesa_write_bytes,
          (unsigned long long)d->trace_lfb_read_bytes, (unsigned long long)d->trace_lfb_write_bytes,
          (unsigned long long)d->trace_native_fifo_words, rdv_native_crtc_active_frame_base(c),
          c->pitch, c->width, c->height, c->bytes_per_pixel, top, next, mid, bottom, nonzero_top,
          nonzero_mid, first[0], first[1], first[2], first[3], first[4], first[5], first[6],
          first[7], first[8], first[9], first[10], first[11], first[12], first[13], first[14],
          first[15], (unsigned)(d->vga.svga.pallook[0] & UINT32_C(0xffffff)),
          (unsigned)(d->vga.svga.pallook[1] & UINT32_C(0xffffff)),
          (unsigned)(d->vga.svga.pallook[2] & UINT32_C(0xffffff)),
          (unsigned)(d->vga.svga.pallook[3] & UINT32_C(0xffffff)), d->vga.svga.dac_mask);
    d->trace_vesa_read_bytes = d->trace_vesa_write_bytes = 0u;
    d->trace_lfb_read_bytes = d->trace_lfb_write_bytes = 0u;
    if (d->trace_native_written && c->timing_valid) {
        uint64_t seen = 0u;
        uint64_t row_seen[3] = {0u, 0u, 0u};
        const uint32_t rows[3] = {0u, 120u, 400u};
        const uint64_t frame = (uint64_t)c->width * c->height * c->bytes_per_pixel;
        for (uint32_t y = 0u; y < c->height; ++y) {
            const uint64_t addr = base + (uint64_t)y * c->pitch;
            const size_t span = (size_t)c->width * c->bytes_per_pixel;
            if (addr > vram_bytes || span > vram_bytes - (size_t)addr)
                continue;
            for (size_t x = 0u; x < span; ++x)
                seen += d->trace_native_written[(size_t)addr + x] != 0u;
        }
        for (unsigned i = 0u; i < 3u; ++i) {
            if (rows[i] >= c->height)
                continue;
            const uint64_t addr = base + (uint64_t)rows[i] * c->pitch;
            const size_t span = (size_t)c->width * c->bytes_per_pixel;
            if (addr > vram_bytes || span > vram_bytes - (size_t)addr)
                continue;
            for (size_t x = 0u; x < span; ++x)
                row_seen[i] += d->trace_native_written[(size_t)addr + x] != 0u;
        }
        pclog("RDV2X FRAME COVERAGE: frame_bytes=%llu native_written=%llu "
              "unknown=%llu row0=%llu row120=%llu row400=%llu "
              "distinct_native=%u vesa_hi=%08x lfb_hi=%08x bank=%08x "
              "(unknown may contain earlier VGA plane data)\n",
              (unsigned long long)frame, (unsigned long long)seen,
              (unsigned long long)(frame >= seen ? frame - seen : 0u),
              (unsigned long long)row_seen[0], (unsigned long long)row_seen[1],
              (unsigned long long)row_seen[2], d->trace_native_distinct_bytes,
              d->trace_vesa_highest_offset, d->trace_lfb_highest_offset, d->board.bank_select);
    }
    d->trace_native_fifo_words = 0u;
}
#endif

static rdv_result host_phys_read(void *opaque, uint32_t address, uint32_t *out) {
    (void)opaque;
    if (!out || address > UINT32_MAX - 3u)
        return RDV_ERR_MEMORY;
    /* Descriptors and payload bus reads use aligned dwords. The DMA engine
     * assembles optional unaligned payloads from two such reads. */
    *out = le32_to_cpu(mem_readl_phys(address));
    return RDV_OK;
}

static unsigned host_phys_read_dwords(void *opaque, uint32_t address, uint32_t *out,
                                      unsigned count) {
    (void)opaque;
    const unsigned copied = mem_read_phys_block(out, address, count * sizeof(*out)) / sizeof(*out);
    for (unsigned i = 0u; i < copied; ++i)
        out[i] = le32_to_cpu(out[i]);
    return copied;
}

static void rdv86_update_ddc_lines(rdv86 *d) {
    if (!d || !d->i2c)
        return;
    const uint32_t ctl = d->native_crtc.ctl;
    const uint8_t scl = (ctl & RDV86_CRTC_DDC_CLOCK) != 0u;
    const uint8_t sda =
        (ctl & RDV86_CRTC_DDC_OUTPUT_EN) ? ((ctl & RDV86_CRTC_DDC_DATA) != 0u) : 1u;
    i2c_gpio_set(d->i2c, scl, sda);
}

static uint8_t vpx_i2c_start(void *bus, uint8_t address, uint8_t read, void *opaque) {
    (void)bus;
    (void)address;
    rdv_vpx3225d_start(opaque, read != 0u);
    return 1u;
}

static uint8_t vpx_i2c_read(void *bus, uint8_t address, void *opaque) {
    (void)bus;
    (void)address;
    return rdv_vpx3225d_read(opaque);
}

static uint8_t vpx_i2c_write(void *bus, uint8_t address, uint8_t byte, void *opaque) {
    (void)bus;
    (void)address;
    return rdv_vpx3225d_write(opaque, byte);
}

static void vpx_i2c_stop(void *bus, uint8_t address, void *opaque) {
    (void)bus;
    (void)address;
    rdv_vpx3225d_stop(opaque);
}

/* Allow real 2D/3D microcode to execute through hardware-tolerated hazards
 * while keeping the full RISC pipeline and memory fabric active. */
static void rdv86_apply_hardware_mode(rdv86 *d) {
    d->board.device.risc.strict_hazards = false;
    /* Do NOT wrap unpopulated local addresses (>= local_bytes) modulo VRAM size;
     * unpopulated reads return 0 and writes drop cleanly so high offsets never
     * fold onto low VRAM and overwrite resident microcode (e.g. SPD3D.UC). */
    d->board.device.mem.wrap_local = false;
    d->board.device.mem.permissive_unpopulated = true;
    if (!d->board.write_intr_armed[0] && !d->board.write_intr_armed[1])
        d->board.device.mem.write_watch = NULL;
    if (d->board.dynarec) {
        /* Keep canonical VRAM directly coherent between the native RISC dynarec,
         * 5-stage Pixel/Triangle Engine, streaming cbltf microcode uploads, DMA,
         * and host LFB/VESA accesses via the SMC write observer. */
        rdv_board_jit_bind_hardware_mode(&d->board);
    }
    rdv_pixel_registers_apply_hardware_defaults(&d->board.pixel_state);
    rdv_software_graphics_apply_hardware_defaults(&d->board.software_graphics);
}

/* Compute live horizontal scan phase from the per-scanline native CRTC timer
 * so CRTCTest, CRTCStatus, and VGA 3DA report accurate HBlank without firing
 * 4 timer interrupts per scanline. */
static void rdv86_sync_native_hphase(rdv86 *d) {
    rdv_native_crtc *c = &d->native_crtc;
    if (!d->native_display_active || !c->timing_valid || c->line_us <= 0.0)
        return;
    double rem_us = (double)timer_get_remaining_u64(&d->native_timer) / (double)TIMER_USEC;
    double elapsed = c->line_us - rem_us;
    if (elapsed < 0.0)
        elapsed = 0.0;
    double accum = 0.0;
    for (unsigned phase = 0u; phase < 4u; ++phase) {
        accum += c->phase_us[phase];
        if (elapsed < accum) {
            c->hphase = phase;
            return;
        }
    }
    c->hphase = 3u;
}

/* Drain in-flight HoldRISC/StepRISC pipeline cycles synchronously before host
 * StateData/Status accesses so rapid microcode-loader JMP/NOP injections do
 * not race the 1us engine timer. */
static void rdv86_drain_hold_or_step(rdv86 *d) {
    for (unsigned step = 0u; step < 256u; ++step) {
        if (d->board.device.risc.faulted)
            break;
        if (!d->board.risc_step_active &&
            (!(d->board.native[0x48] & 2u) || d->board.risc_held))
            break;
        const rdv_result rc = rdv_board_tick(&d->board);
        if (rc != RDV_OK && rc != RDV_HALT && rc != RDV_STALL_DEPENDENCY &&
            rc != RDV_STALL_MEMORY)
            break;
    }
}

static const char *rdv86_result_name(rdv_result result) {
    switch (result) {
    case RDV_OK:
        return "ok";
    case RDV_HALT:
        return "halt";
    case RDV_STALL_INPUT:
        return "input-stall";
    case RDV_STALL_OUTPUT:
        return "output-stall";
    case RDV_STALL_DEPENDENCY:
        return "dependency-stall";
    case RDV_ERR_UNIMPLEMENTED:
        return "unimplemented";
    case RDV_ERR_UNDEFINED:
        return "undefined";
    case RDV_ERR_MEMORY:
        return "memory";
    case RDV_ERR_ALIGNMENT:
        return "alignment";
    case RDV_ERR_HAZARD:
        return "hazard";
    case RDV_ERR_CONFIG:
        return "configuration";
    case RDV_STALL_MEMORY:
        return "memory-stall";
    }
    return "unknown";
}

/* Keep the first non-recoverable core result visible at the 86Box boundary.
 * Expected HALT/backpressure results are handled by rdv_board_tick and never
 * reach this reporter. This is host diagnostics only; no guest exception is
 * synthesized from the research core's error model. */
static void rdv86_report_core_fault(rdv86 *d, rdv_result result) {
    rdv_risc *risc = &d->board.device.risc;
    const uint32_t pc = risc->faulted ? risc->fault_pc : risc->fetch_pc;
    const uint32_t ir = risc->faulted ? risc->fault_ir : 0u;
    if (d->core_fault_reported)
        return;
    d->core_fault_reported = true;
    pclog("RDV2X CORE FAULT: chip=%04x result=%s(%d) clock=%llu "
          "pc=%08x opcode=%02x ir=%08x risc_fault=%u risc_error=%s "
          "cycles=%llu retired=%llu halted=%u input=%u/%u output=%u/%u "
          "dma_busy=%u dma_done=%u dma_fault=%u dma_error=%s "
          "dma_ptr=%08x dma_words_left=%u dma_words_done=%llu "
          "graphics_busy=%u fill=%u triangle=%u draw=%u "
          "host_fifo_pending=%llu staged=%llu drained=%llu\n",
          (unsigned)d->board.device.chip, rdv86_result_name(result), (int)result,
          (unsigned long long)d->board.clock, pc, (unsigned)(ir >> 24), ir, (unsigned)risc->faulted,
          rdv86_result_name(risc->last_error), (unsigned long long)risc->cycles,
          (unsigned long long)risc->retired, (unsigned)risc->halted, risc->input.size,
          risc->input.limit, risc->output.size, risc->output.limit, (unsigned)d->board.dma.busy,
          (unsigned)d->board.dma.done, (unsigned)d->board.dma.faulted,
          rdv86_result_name(d->board.dma.error), d->board.dma.command_ptr, d->board.dma.words_left,
          (unsigned long long)d->board.dma.words_transferred,
          (unsigned)rdv_risc_graphics_busy(risc), (unsigned)risc->graphics_fill.valid,
          (unsigned)risc->graphics_tri.valid, (unsigned)risc->graphics_draw.valid,
          (unsigned long long)rdv_board_host_fifo_pending(&d->board),
          (unsigned long long)d->board.host_fifo_staged,
          (unsigned long long)d->board.host_fifo_drained);
    /* Even without verbose tracing, preserve enough graphics state to
     * distinguish an unsupported icon/blit command from a FIFO starvation
     * or genuine RISC pipeline fault. */
    if (d->board.software_graphics.active) {
        const rdv_software_graphics *g = &d->board.software_graphics;
        pclog("RDV2X CORE FAULT GRAPHICS: pc=%08x ir=%08x opcode=%02x "
              "kind=%u token=%llu completed=%llu progress=%u left=%u "
              "fifo_input=%u/%u source_bits=%u skip=%u startup=%u "
              "triangle_xy=%d,%d span=%u\n",
              g->packet.pc, g->packet.instruction, g->packet.opcode, (unsigned)g->packet.kind,
              (unsigned long long)g->active_token, (unsigned long long)g->completed_token,
              g->position, g->draw_remaining, risc->input.size, risc->input.limit,
              g->source_remaining, g->source_skip, g->fill_startup_remaining, g->tri_x, g->tri_y,
              (unsigned)g->tri_span);
    }
#ifdef RDV86_TRACE_LEGACY_VGA
    {
        const rdv_software_graphics *engine = &d->board.software_graphics;
        unsigned i, k;
        for (i = 128u; i < 256u; i += 4u)
            pclog("RDV2X FAULT GPR base=%u values=%08x,%08x,%08x,%08x\n", i, risc->gpr[i],
                  risc->gpr[i + 1u], risc->gpr[i + 2u], risc->gpr[i + 3u]);
        pclog("RDV2X FAULT GRAPHICS drawctl=%08x count=%08x shadow_valid=%08x "
              "uv_valid=%u fg_argb=%u fg_snapshot_argb=%u reset_assumptions=%u\n",
              risc->drawctl, risc->graphics_count, engine->shadow_valid, engine->uv_mask_valid,
              (unsigned)engine->foreground_argb, (unsigned)engine->foreground_snapshot_argb,
              (unsigned)d->board.pixel_state.reset_assumptions);
        for (i = 0; i < RDV_PIXEL_REGISTER_COUNT; ++i)
            if (d->board.pixel_state.known_bits[i])
                pclog("RDV2X FAULT PIXEL index=%u value=%08x known=%08x writes=%llu\n", i,
                      d->board.pixel_state.words[i], d->board.pixel_state.known_bits[i],
                      (unsigned long long)d->board.pixel_state.write_count[i]);
        for (i = 0; i < 11u; ++i)
            pclog("RDV2X FAULT SHADOW index=%u value=%08x\n", i, engine->shadow[i]);
        for (k = 0; k < RDV_PIPELINE_DEPTH; ++k) {
            const rdv_latch *l = &risc->stage[k];
            const rdv_graphics_packet *p = &l->graphics;
            if (!l->valid || l->pc != risc->fault_pc)
                continue;
            pclog("RDV2X FAULT PACKET stage=%u pc=%08x ir=%08x kind=%u drawctl=%08x "
                  "count=%08x operands=%u pairs=%u repeated=%u\n",
                  k, p->pc, p->instruction, (unsigned)p->kind, p->drawctl, p->count,
                  p->operand_count, p->parameter_pairs, p->repeated);
            for (i = 0; i < p->operand_count && i < RDV_GRAPHICS_OPERANDS; ++i)
                pclog("RDV2X FAULT OPERAND index=%u D=%08x S2=%08x S1=%08x "
                      "physical=%u,%u,%u\n",
                      i, p->operands[0][i], p->operands[1][i], p->operands[2][i], p->physical[0][i],
                      p->physical[1][i], p->physical[2][i]);
        }
    }
#endif
}

static void rdv86_update_irq(rdv86 *d) {
    const bool asserted = (d->board.interrupt_status & d->board.interrupt_enable) != 0u;
    if (asserted == (d->irq_asserted != 0u))
        return;
    if (asserted)
        pci_set_irq(d->pci_slot, PCI_INTA, &d->irq_asserted);
    else
        pci_clear_irq(d->pci_slot, PCI_INTA, &d->irq_asserted);
    d->irq_asserted = asserted;
}

/* RDV-EVID-216: host frames are progressive UYVY. Field order and base
 * selection belong to the VIn engine, independent of the output CRTC. */
static double rdv86_video_input_period(const rdv86 *d) {
    const bool pal = d->vpx_present ? rdv_vpx3225d_50hz(&d->vpx) : d->video_input_pal;
    return pal ? 20000.0 : 1000000.0 * 1001.0 / 60000.0;
}

#ifdef RDV2X_HOST_VIDEO
/* VPX-compatible 625-line timing has at most 313 lines in one field. */
#define RDV86_VPX_MAX_FIELD_LINES 313u

static unsigned rdv86_vpx_lines(rdv86 *d, bool odd, const uint8_t *frame,
                                unsigned field_rows, rdv_video_input_line *lines) {
    const unsigned active_start = d->video_input_pal ? 23u : 22u;
    const unsigned src_stride = RDV_VIDEO_INPUT_WIDTH * 2u;
    uint8_t *dst = d->vpx_field_pixels;
    bool blanked = false;
    const unsigned vbi_rows = rdv_vpx3225d_vbi_lines(&d->vpx, odd, active_start, &blanked);
    unsigned count = vbi_rows;
    /* Preserve positions for guests that expect sliced VBI ahead of the
     * picture. There are no analog VBI bytes in a decoded host frame. */
    for (unsigned y = 0; y < vbi_rows; ++y)
        lines[y] = (rdv_video_input_line){NULL, 0, blanked};
    const unsigned limit = vbi_rows + field_rows;
    const unsigned first_window = d->vpx.window[1].first_line < d->vpx.window[0].first_line ? 1u : 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        const unsigned w = first_window ^ i;
        const rdv_vpx_window *window = &d->vpx.window[w];
        if (!rdv_vpx3225d_window_active(&d->vpx, w, odd))
            continue;
        /* The digital source starts at the first active line. A programmed
         * window can omit lines or decimate them, but cannot read analog VBI. */
        const unsigned first = window->first_line > active_start ? window->first_line - active_start : 0u;
        if (first >= field_rows)
            continue;
        const unsigned available = field_rows - first;
        const unsigned input_rows = window->lines_in < available ? window->lines_in : available;
        const unsigned output_rows = window->lines_out < input_rows ? window->lines_out : input_rows;
        const unsigned bytes = window->width * 2u;
        for (unsigned y = 0; y < output_rows && count < limit; ++y) {
            const unsigned src_y = first + y * input_rows / output_rows;
            const uint8_t *src = frame + (2u * src_y + (unsigned)odd) * src_stride;
            rdv_vpx3225d_row(&d->vpx, w, src, RDV_VIDEO_INPUT_WIDTH, dst);
            lines[count++] = (rdv_video_input_line){dst, bytes, false};
            dst += bytes;
        }
    }
    return count;
}
#endif

static void rdv86_video_input_poll(void *opaque) {
    rdv86 *d = opaque;
    const bool odd = d->video_input_odd;
    const bool capture = (d->board.native[0xd7u] & 0xc0u) &&
                         (!d->vpx_present || rdv_vpx3225d_output(&d->vpx));
    bool signal = false;
#ifdef RDV2X_HOST_VIDEO
    const uint8_t *frame = NULL;
    if (d->video_input) {
        if (capture && (!d->vpx_present || !rdv_vpx3225d_scanning(&d->vpx)))
            frame = rdv_host_video_frame(d->video_input, odd);
        signal = frame != NULL || (d->vpx_present && rdv_host_video_has_signal(d->video_input));
    }
#endif
    if (d->vpx_present)
        rdv_vpx3225d_field(&d->vpx, signal, d->video_input_pal, odd);
    if (capture && d->vpx_present && rdv_vpx3225d_scanning(&d->vpx)) {
        /* Scan mode keeps sync running while suppressing the picture. */
        rdv_board_video_input_field(&d->board, odd, NULL, 0);
        rdv86_update_irq(d);
    }
#ifdef RDV2X_HOST_VIDEO
    else if (frame && (!d->vpx_present || d->vpx.signal)) {
        const unsigned height = d->video_input_pal ? RDV_VIDEO_INPUT_PAL_HEIGHT : RDV_VIDEO_INPUT_NTSC_HEIGHT;
        const unsigned stride = RDV_VIDEO_INPUT_WIDTH * 2u;
        rdv_video_input_line lines[RDV86_VPX_MAX_FIELD_LINES];
        unsigned count = height / 2u;
        if (d->vpx_present) {
            count = rdv86_vpx_lines(d, odd, frame, count, lines);
        } else {
            for (unsigned y = 0; y < count; ++y)
                lines[y] = (rdv_video_input_line){frame + (2u * y + (unsigned)odd) * stride, stride, false};
        }
        rdv_board_video_input_field(&d->board, odd, lines, count);
        rdv86_update_irq(d);
    }
#endif
    d->video_input_odd = !odd;
    timer_on_auto(&d->video_input_timer, rdv86_video_input_period(d));
}

static void rdv86_video_input_sync(rdv86 *d) {
    if (!d->video_input_timer_registered)
        return;
    bool capture = false;
#ifdef RDV2X_HOST_VIDEO
    capture = d->video_input && (d->board.native[0xd7u] & 0xc0u);
#endif
    if (!d->vpx_present && !capture) {
        timer_disable(&d->video_input_timer);
        d->video_input_odd = false;
    } else if (!timer_is_enabled(&d->video_input_timer)) {
        timer_on_auto(&d->video_input_timer, rdv86_video_input_period(d));
    }
}

#ifdef RDV2X_HOST_VIDEO
static void rdv86_video_input_select(rdv86 *d, int mode, const char *source, const char *ffmpeg, bool pal) {
    if (d->video_input_timer_registered)
        timer_disable(&d->video_input_timer);
    rdv_host_video_close(d->video_input);
    d->video_input = NULL;
    d->video_input_odd = false;
    d->video_input_pal = pal;
    d->vpx.signal = false;
    d->vpx.pal = pal;

    if (mode == 1 || mode == 2)
        d->video_input = rdv_host_video_open(ffmpeg, source, mode == 2, pal);
    if (d->video_input && d->vpx_present && !d->vpx_field_pixels) {
        d->vpx_field_pixels = malloc(RDV_VPX3225D_MAX_WIDTH * RDV_VIDEO_INPUT_PAL_HEIGHT);
        if (!d->vpx_field_pixels)
            fatal("V2200: could not allocate VPX field buffer\n");
    }
    if (!d->video_input_timer_registered && (d->vpx_present || d->video_input)) {
        timer_add(&d->video_input_timer, rdv86_video_input_poll, d, 0);
        d->video_input_timer_registered = true;
    }
    rdv86_video_input_sync(d);
}

bool rdv86_has_video_input(const device_t *device) {
    return device == &verite_v2200_research_device || device == &verite_hercules_thriller3d_device;
}

void rdv86_video_input_apply(const device_t *device, int instance, int mode, const char *source,
                             const char *ffmpeg, bool pal) {
    rdv86 *d = device_get_priv_inst(device, instance);
    if (d && (device == &verite_v2200_research_device || d->vpx_present))
        rdv86_video_input_select(d, mode, source, ffmpeg, pal);
}
#endif

static void rdv86_schedule_engine(rdv86 *d, bool active) {
    d->engine_timer_us = active ? d->engine_active_us : RDV86_IDLE_QUANTUM_US;
    d->engine_slice_accounted = 0u;
    timer_on_auto(&d->engine_timer, (double)d->engine_timer_us);
}

static unsigned rdv86_engine_slice_us(const rdv_clock_profile *clock) {
    const uint64_t risc_slice_us = UINT64_C(1000000) * RDV86_MAX_CLOCKS_PER_SLICE *
                                   clock->system_divisor / clock->numerator_hz;
    unsigned slice_us = risc_slice_us < RDV86_ACTIVE_QUANTUM_US ? (unsigned)risc_slice_us
                                                                  : RDV86_ACTIVE_QUANTUM_US;

    /* At 450 MHz, a 50 us batch leaves the CPU running for 22,500 clocks
     * before pending 2D work is serviced. Win95 can read a partially drawn
     * bitmap in that gap. Keep the maximum gap to the CPU clocks in a 50 us
     * slice at 120 MHz. The PLL still determines how many SClks are earned. */
    if (cpuclock * slice_us > RDV86_MAX_X86_CLOCKS_PER_SLICE * 1000000.0)
        slice_us = (unsigned)(RDV86_MAX_X86_CLOCKS_PER_SLICE * 1000000.0 / cpuclock);
    return slice_us ? slice_us : 1u;
}

#ifdef RDV2X_DEBUG_MENU
/* Three kHz fields fit in one publication, so the emulation thread always
 * sees a complete edit. The zero-initialized request follows the guest. */
#define RDV86_CLOCK_BITS 21u
#define RDV86_CLOCK_MASK ((UINT64_C(1) << RDV86_CLOCK_BITS) - 1u)
static atomic_uint_fast64_t debug_clocks;

static rdv86_debug_clocks rdv86_unpack_clocks(uint64_t value) {
    return (rdv86_debug_clocks){
        .system_khz = (unsigned)(value & RDV86_CLOCK_MASK),
        .memory_khz = (unsigned)((value >> RDV86_CLOCK_BITS) & RDV86_CLOCK_MASK),
        .pixel_khz = (unsigned)(value >> (2u * RDV86_CLOCK_BITS))
    };
}

rdv86_debug_clocks rdv86_debug_get_clocks(void) {
    return rdv86_unpack_clocks(atomic_load_explicit(&debug_clocks, memory_order_relaxed));
}

static bool rdv86_valid_clock_override(unsigned khz) {
    return !khz || (khz >= RDV86_CLOCK_MIN_KHZ && khz <= RDV86_CLOCK_MAX_KHZ);
}

void rdv86_debug_set_clocks(rdv86_debug_clocks clocks) {
    if (!rdv86_valid_clock_override(clocks.system_khz) ||
        !rdv86_valid_clock_override(clocks.memory_khz) ||
        !rdv86_valid_clock_override(clocks.pixel_khz))
        return;
    const uint64_t value = clocks.system_khz |
                           ((uint64_t)clocks.memory_khz << RDV86_CLOCK_BITS) |
                           ((uint64_t)clocks.pixel_khz << (2u * RDV86_CLOCK_BITS));
    atomic_store_explicit(&debug_clocks, value, memory_order_relaxed);
}
#endif

static void rdv86_update_scanout_timing(rdv86 *d) {
    rdv_fabric *fabric = &d->board.fabric;
    const rdv_native_crtc *c = &d->native_crtc;
    if (!d->native_display_active || !c->framebuffer_valid ||
        !fabric->cfg.pixel_burst_bytes || c->pixel_clock_hz <= 0.0) {
        rdv_fabric_set_scanout(fabric, NULL, 0u, 0u, false);
        return;
    }
    const unsigned fifo = (c->ctl & (1u << 23u)) ? 256u : (c->ctl & 16u) ? 128u : 64u;
    const bool interlace = (c->ctl & (1u << 19u)) != 0u;
    const double mclk_q8 = 256.0 * (double)rdv_clock_memory_hz(&d->engine_clock);
    const double line_q8 = mclk_q8 * c->line_us / 1.0e6;
    if (line_q8 > UINT32_MAX - 255u) {
        rdv_fabric_set_scanout(fabric, NULL, 0u, 0u, false);
        return;
    }
    const rdv_fabric_scanout mode = {
        .line_q8 = (uint32_t)(line_q8 + 0.5),
        .refill_q8 = (uint32_t)(mclk_q8 * fifo / (c->bytes_per_pixel * c->pixel_clock_hz) + 0.5),
        .base_a = c->scanout_base_a,
        .base_b = c->scanout_base_b,
        .pitch = c->pitch,
        .address_mask = (uint32_t)d->board.device.mem.local_bytes - 1u,
        .bytes = c->width * c->bytes_per_pixel,
        .fifo_bytes = fifo,
        .active_lines = c->height,
        .total_lines = c->total_lines - (interlace && c->even_frame),
        .line_double = (c->ctl & (1u << 17u)) && !interlace,
        .alternate = interlace || (c->ctl & (1u << 13u)),
        .interlace = interlace,
    };
    rdv_fabric_set_scanout(fabric, &mode, d->board.clock, c->line, c->even_frame);
}

static void rdv86_apply_engine_clock(rdv86 *d) {
    rdv_clock_profile clock = d->guest_engine_clock;
#ifdef RDV2X_DEBUG_MENU
    const rdv86_debug_clocks overrides = rdv86_unpack_clocks(d->debug_clock_seen);
    if (rdv_clock_override(&d->guest_engine_clock, overrides.system_khz * 1000u,
                           overrides.memory_khz * 1000u, &clock) != RDV_OK) {
        rdv86_report_core_fault(d, RDV_ERR_CONFIG);
        return;
    }
#endif
    if (rdv_fabric_reclock(&d->board.fabric, clock.memory_ratio_num,
                           clock.memory_ratio_den) != RDV_OK) {
        rdv86_report_core_fault(d, RDV_ERR_CONFIG);
        return;
    }
    if (clock.numerator_hz != d->engine_clock.numerator_hz ||
        clock.system_divisor != d->engine_clock.system_divisor)
        d->engine_clock_phase = 0u;
    d->engine_clock = clock;
    d->engine_active_us = rdv86_engine_slice_us(&clock);
    rdv86_update_scanout_timing(d);
    /* RDV-EVID-135: ideal throughput of the 64-bit interface. Accumulate
     * fractional throughput when MClk is slower than an engine clock. */
    rdv_software_graphics *graphics = &d->board.software_graphics;
    const uint64_t bus_bytes = UINT64_C(8) * clock.memory_ratio_num;
    if (graphics->memory_bytes_per_clock != bus_bytes ||
        graphics->memory_clock_divisor != clock.memory_ratio_den) {
        graphics->fill_clock_phase = 0u;
        graphics->span_bus_credit = 0u;
    }
    graphics->memory_bytes_per_clock = bus_bytes;
    graphics->memory_clock_divisor = clock.memory_ratio_den;
    /* Nominal 33.333MHz PCI, one dword per bus clock before overhead. */
    d->board.fabric.host_word_cycles =
        (unsigned)((rdv_clock_system_hz(&clock) + 33333332u) / 33333333u);
#ifdef RDV86_TRACE_LEGACY_VGA
    pclog("RDV2X inferred engine clock: raw=%08x sclk=%llu Hz mclk=%llu Hz reset_assumed=%u "
          "phase_out_of_range=%u vco_out_of_range=%u\n",
          d->engine_clock_raw, (unsigned long long)rdv_clock_system_hz(&clock),
          (unsigned long long)rdv_clock_memory_hz(&clock),
          (unsigned)clock.assumed_reset, (unsigned)clock.phase_out_of_range,
          (unsigned)clock.vco_out_of_range);
#endif
}

static void rdv86_update_engine_clock(rdv86 *d) {
    const uint32_t raw =
        (uint32_t)d->board.native[0x68] | ((uint32_t)d->board.native[0x69] << 8u) |
        ((uint32_t)d->board.native[0x6a] << 16u) | ((uint32_t)d->board.native[0x6b] << 24u);
    /* SClkStart is a strobe. Keep the preceding guest clock during settle. */
    if ((raw & ~(1u << 25u)) != d->engine_clock_raw) {
        d->engine_clock_raw = raw & ~(1u << 25u);
        d->engine_pll_settle_us = 200u;
        return;
    }
    if (!d->engine_pll_settle_us)
        return;
    if (d->engine_timer_us < d->engine_pll_settle_us) {
        d->engine_pll_settle_us -= d->engine_timer_us;
        return;
    }
    (void)rdv_clock_decode(raw, &d->guest_engine_clock);
    d->engine_pll_settle_us = 0u;
    rdv86_apply_engine_clock(d);
}

#ifdef RDV2X_DEBUG_MENU
static void rdv86_debug_clock_poll(rdv86 *d) {
    const uint64_t request = atomic_load_explicit(&debug_clocks, memory_order_relaxed);
    if (request != d->debug_clock_seen) {
        const uint64_t engine_mask = (UINT64_C(1) << (2u * RDV86_CLOCK_BITS)) - 1u;
        const bool engine_changed = ((request ^ d->debug_clock_seen) & engine_mask) != 0u;
        d->debug_clock_seen = request;
        if (engine_changed)
            rdv86_apply_engine_clock(d);
    }
    const uint32_t pixel_hz = rdv86_unpack_clocks(request).pixel_khz * 1000u;
    if (pixel_hz != d->native_crtc.pixel_clock_override_hz) {
        rdv_native_crtc_override_pixel_clock(&d->native_crtc, pixel_hz);
        rdv86_update_legacy(d);
        if (d->native_display_active && d->native_timer_registered)
            timer_set_delay_u64(&d->native_timer, (uint64_t)(d->native_crtc.line_us * TIMER_USEC));
#ifdef RDV86_TRACE_LEGACY_VGA
        pclog("RDV2X native pixel clock: effective=%.0f Hz override=%u Hz\n",
              d->native_crtc.pixel_clock_hz, pixel_hz);
#endif
    }
}

/* Qt publishes requests. The emulation thread owns the board and generated code. */
static atomic_uint debug_options = RDV86_DEBUG_DEFAULT;
static atomic_uint debug_profile_request;

unsigned rdv86_debug_get_options(void) {
    return atomic_load_explicit(&debug_options, memory_order_relaxed);
}

void rdv86_debug_set_options(unsigned options) {
    atomic_store_explicit(&debug_options, options, memory_order_relaxed);
}

void rdv86_debug_request_profile(void) {
    atomic_fetch_add_explicit(&debug_profile_request, 1u, memory_order_relaxed);
}

static void rdv86_debug_poll(rdv86 *d) {
    const unsigned options = rdv86_debug_get_options();
    if (options != d->debug_options_seen) {
        const unsigned changed = options ^ d->debug_options_seen;
        d->debug_options_seen = options;
        d->board.software_graphics.multipass_depth_tolerance = (options & RDV86_DEBUG_MULTIPASS_Z) != 0;
        if (changed & ~RDV86_DEBUG_MULTIPASS_Z)
            rdv_board_jit_configure(&d->board, options & RDV86_DEBUG_INTERPRET,
                                    options & RDV86_DEBUG_CHAIN, options & RDV86_DEBUG_LOOPS,
                                    options & RDV86_DEBUG_FOLD, options >> RDV86_DEBUG_SHIFT);
    }

    const unsigned request = atomic_load_explicit(&debug_profile_request, memory_order_relaxed);
    if (request != d->debug_profile_seen) {
        d->debug_profile_seen = request;
        rdv_board_jit_profile p;
        if (!rdv_board_jit_get_profile(&d->board, &p)) {
            always_log("RDV2X dynarec unavailable for the active card\n");
            return;
        }
        always_log("RDV2X dynarec (%s), PC=%08" PRIx32 ": retired=%" PRIu64
                   ", dispatches=%" PRIu64 ", cache_hits=%" PRIu64 ", compiled=%" PRIu64
                   ", failed_compiles=%" PRIu64 ", emitted_bytes=%" PRIu64 ", chains=%" PRIu64
                   ", invalidated=%" PRIu64 ", self_invalidations=%" PRIu64 ", flushes=%" PRIu64
                   ", input_stalls=%" PRIu64 ", output_stalls=%" PRIu64 ", interpreter_exits=%" PRIu64 "\n",
                   options & RDV86_DEBUG_INTERPRET ? "forced interpreter" : "enabled",
                   d->board.device.risc.fetch_pc, p.native_retired, p.dispatches, p.cache_hits,
                   p.compiled, p.compile_failures, p.emitted_bytes, p.chains, p.invalidated,
                   p.self_invalidations, p.cache_flushes, p.input_stalls, p.output_stalls,
                   p.interpreter_exits);
    }
}
#endif

static void rdv86_run_engine(rdv86 *d, unsigned budget) {
    if (d->engine_sclk_debt) {
        const uint64_t pay = d->engine_sclk_debt < budget ? d->engine_sclk_debt : budget;
        d->engine_sclk_debt -= pay;
        budget -= (unsigned)pay;
    }
    if (!budget || !rdv_board_work_pending(&d->board))
        return;
    const uint64_t clock_before = d->board.clock;
    d->engine_running = true;
    const rdv_result result = rdv_board_run_clocks(&d->board, budget);
    d->engine_running = false;
    const uint64_t spent = d->board.clock - clock_before;
    if (spent > budget)
        d->engine_sclk_debt += spent - budget;
    if (d->board.device.risc.faulted)
        rdv86_report_core_fault(d, d->board.device.risc.last_error);
    else if (result != RDV_OK && result != RDV_HALT && result != RDV_STALL_INPUT &&
             result != RDV_STALL_OUTPUT && result != RDV_STALL_DEPENDENCY &&
             result != RDV_STALL_MEMORY)
        rdv86_report_core_fault(d, result);
}

/* Debug and Comm transactions can arrive between engine callbacks. Run the
 * elapsed part of the slice before exposing or changing the RISC state.
 * Win9x can otherwise hold the core again before its interrupt handler has
 * executed the first instruction, and save the handler as its own return PC. */
static void rdv86_sync_engine_control(rdv86 *d) {
    if (!d->engine_timer_registered || d->engine_running ||
        d->engine_timer_us == RDV86_IDLE_QUANTUM_US)
        return;
#ifdef USE_DYNAREC
    if (cpu_use_dynarec)
        update_tsc();
#endif
    if (d->engine_timer_us == RDV86_IDLE_QUANTUM_US || !timer_is_enabled(&d->engine_timer))
        return;
    const uint128_t remaining = timer_get_remaining_u64(&d->engine_timer);
    const uint64_t duration = TIMER_USEC * d->engine_timer_us;
    if (remaining >= duration)
        return;
    const uint64_t elapsed = duration - (uint64_t)remaining;
    const rdv_clock_profile *clock = &d->engine_clock;
    const uint128_t total = (uint128_t)d->engine_clock_phase * TIMER_USEC +
                            (uint128_t)elapsed * clock->numerator_hz;
    const uint128_t divisor = (uint128_t)clock->system_divisor * 1000000u * TIMER_USEC;
    const unsigned clocks = (unsigned)(total / divisor);
    if (clocks > d->engine_slice_accounted) {
        const unsigned budget = clocks - d->engine_slice_accounted;
        d->engine_slice_accounted = clocks;
        rdv86_run_engine(d, budget);
        rdv86_update_irq(d);
    }
}

static void rdv86_tick(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
#ifdef RDV2X_DEBUG_MENU
    rdv86_debug_poll(d);
#endif
    const bool have_work = d->engine_sclk_debt > 0u || rdv_board_work_pending(&d->board);
    if (have_work || d->engine_slice_accounted) {
        /* Work discovered on the idle tick receives a single active slice. */
        const unsigned elapsed = d->engine_timer_us == RDV86_IDLE_QUANTUM_US
                                     ? d->engine_active_us : d->engine_timer_us;
        unsigned budget;
        if (rdv_clock_budget(&d->engine_clock, elapsed, &d->engine_clock_phase, &budget) != RDV_OK)
            rdv86_report_core_fault(d, RDV_ERR_CONFIG);
        else if (budget > d->engine_slice_accounted)
            rdv86_run_engine(d, budget - d->engine_slice_accounted);
    }
    rdv86_update_irq(d);
#ifdef RDV86_TRACE_LEGACY_VGA
    /* RDV-EVID-078: diagnostics follow emulated time, not callback count. */
    d->trace_elapsed_us += d->engine_timer_us;
    if (d->trace_elapsed_us >= 1000000u) {
        d->trace_elapsed_us -= 1000000u;
        const rdv_risc *r = &d->board.device.risc;
        pclog("RDV2X ENGINE STATUS: pc=%08x ir=%08x tick=%u input=%u output=%u "
              "cycles=%llu retired=%llu flag=%08x graphics=%u count=%u "
              "host_fifo_pending=%llu staged=%llu drained=%llu\n",
              r->stage[RDV_D].pc, r->stage[RDV_D].ir.raw, (unsigned)d->board.risc_tick_status,
              r->input.size, r->output.size, (unsigned long long)r->cycles,
              (unsigned long long)r->retired, r->flag, (unsigned)rdv_risc_graphics_busy(r),
              r->graphics_count, (unsigned long long)rdv_board_host_fifo_pending(&d->board),
              (unsigned long long)d->board.host_fifo_staged,
              (unsigned long long)d->board.host_fifo_drained);
        if (d->board.software_graphics.active) {
            const rdv_software_graphics *g = &d->board.software_graphics;
            pclog("RDV2X GPU COMMAND: pc=%08x opcode=%02x kind=%u "
                  "token=%llu completed=%llu progress=%u remaining=%u "
                  "input=%u/%u source_remaining=%u skip=%u startup=%u "
                  "tri=%d,%d span=%u\n",
                  g->packet.pc, g->packet.opcode, (unsigned)g->packet.kind,
                  (unsigned long long)g->active_token, (unsigned long long)g->completed_token,
                  g->position, g->draw_remaining, r->input.size, r->input.limit,
                  g->source_remaining, g->source_skip, g->fill_startup_remaining, g->tri_x,
                  g->tri_y, (unsigned)g->tri_span);
        }
        pclog("RDV2X VGA STATUS: io=%u window=%u display=%u misc=%02x "
              "ram=%u vga_enabled=%u crtc17=%02x attr=%02x seq1=%02x "
              "render_blank=%u override=%u timer=%u on=%llu off=%llu "
              "vram_writes=%u port_writes=%u pci_cmd=%02x mode=%02x "
              "native_ctl=%08x hw_vga=%u fallback=%u\n",
              (unsigned)d->vga_io_active, (unsigned)d->legacy_window, (unsigned)d->legacy_display,
              d->vga.svga.miscout, !!(d->vga.svga.miscout & 2u), (unsigned)d->vga.svga.vga_enabled,
              d->vga.svga.crtc[0x17], d->vga.svga.attr_palette_enable, d->vga.svga.seqregs[1],
              d->vga.svga.render == svga_render_blank, (unsigned)d->vga.svga.override,
              (unsigned)timer_is_enabled(&d->vga.svga.timer),
              (unsigned long long)d->vga.svga.dispontime,
              (unsigned long long)d->vga.svga.dispofftime, d->trace_vram_writes,
              d->trace_vga_writes, rdv_board_pci_read(&d->board, 4), d->board.native[0x72],
              (unsigned)((uint32_t)d->board.native[0x84] | ((uint32_t)d->board.native[0x85] << 8) |
                         ((uint32_t)d->board.native[0x86] << 16) |
                         ((uint32_t)d->board.native[0x87] << 24)),
              (unsigned)rdv_vga_legacy_scanout(d->board.native[0x72],
                                               (uint32_t)d->board.native[0x84] |
                                                   ((uint32_t)d->board.native[0x85] << 8)),
              (unsigned)d->vga_fallback_active);
        rdv86_trace_vram_status(d);
        d->trace_vram_writes = d->trace_vga_writes = 0u;
    }
#endif
    rdv86_update_engine_clock(d);
#ifdef RDV2X_DEBUG_MENU
    rdv86_debug_clock_poll(d);
#endif
    rdv86_schedule_engine(d, have_work);
}
/* Finish all writes before publishing the monitor buffer or allowing VGA
 * to take ownership. No worker reads guest memory or drives CRTC timing. */
static void rdv86_native_drain_scanout(rdv86 *d) {
#ifdef RDV2X_THREADED_PIXELS
    rdv_native_scanout_flush(d->scanout);
#else
    (void)d;
#endif
}

#ifdef RDV2X_THREADED_PIXELS
static void rdv86_release_native_target(void *opaque) {
    rdv86 *d = opaque;
    rdv86_native_drain_scanout(d);
    d->native_buffer_owned = false;
}
#endif

/* Native video has its own scanline clock. The VGA core continues to run
 * but leaves the monitor buffer to the selected native CRTC. */
static void rdv86_native_draw_scanline(rdv86 *d) {
    rdv_native_crtc *c = &d->native_crtc;
    monitor_t *monitor = d->vga.svga.monitor;
    const uint32_t output_height = rdv_native_crtc_output_height(c);
    const bool interlace = (c->ctl & (1u << 19)) != 0u;
    const bool double_line = !interlace && (c->ctl & (1u << 17)) != 0u;
    const bool double_x = double_line && c->width <= 1024u;
    const uint32_t output_width = double_x ? c->width * 2u : c->width;
    const bool first_field = !interlace || c->even_frame;
    if (c->line == 0u && first_field) {
        if (monitor->mon_xsize != (int)output_width || monitor->mon_ysize != (int)output_height ||
            video_force_resize_get_monitor(d->vga.svga.monitor_index)) {
            monitor->mon_xsize = (int)output_width;
            monitor->mon_ysize = (int)output_height;
            set_screen_size_monitor((int)output_width, (int)output_height,
                                    d->vga.svga.monitor_index);
            video_force_resize_set_monitor(0, d->vga.svga.monitor_index);
        }
        monitor->mon_res_x = (double)output_width;
        monitor->mon_res_y = (double)output_height;
        monitor->mon_bpp = c->bytes_per_pixel == 1u ? 8 : (int)(c->bytes_per_pixel * 8u);
        rdv86_native_drain_scanout(d);
        video_wait_for_buffer_monitor(d->vga.svga.monitor_index);
        d->native_buffer_owned = true;
    }
    /* Interlaced fields weave into one host frame. Present only after
     * the second (odd) field. Stereo presents every independently scanned
     * frame. No second VGA renderer is involved. */
    if (c->line == c->height)
        rdv86_native_drain_scanout(d);
    if (c->line == c->height && (!interlace || !c->even_frame)) {
        video_blit_memtoscreen_monitor(0, 0, (int)output_width, (int)output_height,
                                       d->vga.svga.monitor_index);
        d->native_buffer_owned = false;
        monitor->mon_changeframecount = 2;
    }
    if (c->line < c->height && monitor->target_buffer &&
        monitor->target_buffer->w >= (int)output_width) {
        const uint32_t output_y = rdv_native_crtc_output_y(c, c->line);
        if (monitor->target_buffer->h <= (int)output_y)
            return;
        if (!d->native_buffer_owned) {
            video_wait_for_buffer_monitor(d->vga.svga.monitor_index);
            d->native_buffer_owned = true;
        }
        uint32_t *dst = monitor->target_buffer->line[output_y];
#ifdef RDV2X_THREADED_PIXELS
        if (rdv_native_scanout_queue(d->scanout, c, &d->dac_ramp, d->board.device.mem.local,
                                     d->board.device.mem.local_bytes, d->vga.svga.pallook,
                                     d->vga.svga.dac_mask, output_y, double_x, dst))
            return;
        rdv86_native_drain_scanout(d);
#endif
        if (!rdv_native_crtc_render_dac(c, &d->dac_ramp, d->board.device.mem.local,
                                        d->board.device.mem.local_bytes, d->vga.svga.pallook,
                                        d->vga.svga.dac_mask, c->line, dst,
                                        (size_t)monitor->target_buffer->w)) {
            memset(dst, 0, output_width * sizeof(*dst));
        } else if (double_x) {
            /* Expand horizontally right-to-left for low-res LineDouble modes
             * (320x200 -> 640x400, 320x240 -> 640x480). */
            rdv_native_double_pixels(dst, c->width);
        }
        if (!(c->cursor.command0 & 1u))
            (void)rdv_native_cursor_compose(&c->cursor, d->board.device.mem.local,
                                            d->board.device.mem.local_bytes, output_y, dst,
                                            output_width);
    }
}

static void rdv86_native_poll(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    rdv_native_crtc *c = &d->native_crtc;
    if (!d->native_display_active || !rdv_native_crtc_active(c, d->board.native[0x72])) {
        rdv86_native_drain_scanout(d);
        d->native_buffer_owned = false;
        timer_disable(&d->native_timer);
        return;
    }
    /* RDV-EVID-131: vertical retrace latches VertIntr independently of its
     * enable bit. The PCI line follows the current interrupt-enable mask. */
    const bool old_retrace = (rdv_native_crtc_vga_status(c) & 8u) != 0u;
    if (c->pll_settle_us > 0.0) {
        c->pll_settle_us -= c->line_us;
        if (c->pll_settle_us < 0.0)
            c->pll_settle_us = 0.0;
    }
    c->hphase = 0u;
    rdv_native_crtc_advance_line(c);
    if (d->board.fabric.cfg.pixel_burst_bytes && (c->line == 0u || c->line == c->height)) {
        rdv_fabric_set_blank(&d->board.fabric, c->line >= c->height);
        rdv86_update_scanout_timing(d);
    }
    if (!old_retrace && (rdv_native_crtc_vga_status(c) & 8u)) {
        d->board.interrupt_status |= 1u;
        d->board.device.risc.riscintr |= 1u;
        rdv86_update_irq(d);
    }
    rdv86_native_draw_scanline(d);
    timer_on_auto(&d->native_timer, c->line_us);
}

static const video_timings_t rdv86_timings = {.type = VIDEO_PCI,
                                              .write_b = 4,
                                              .write_w = 4,
                                              .write_l = 4,
                                              .read_b = 4,
                                              .read_w = 4,
                                              .read_l = 4};
/* RDV-EVID-060: teardown must first detach the live VGA scanout timer and
 * A0000 mapping; svga_close() only frees the SVGA allocation. */
static void rdv86_shutdown_svga(rdv86 *d) {
    timer_disable(&d->vga.svga.timer);
    mem_mapping_disable(&d->vga.svga.mapping);
    svga_close(&d->vga.svga);
}

static uint8_t rdv86_vga_in(uint16_t port, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    uint8_t extended = 0xffu;
    if (rdv_vga_extended_read(port, d->board.bars[0], d->board.bars[1], &extended))
        return extended;
    /* Native VESA BIOS reads 3DA for the native vertical-blank signal.
     * Still call the legacy handler to preserve the VGA attribute flip-flop. */
    if ((port == 0x3dau || port == 0x3bau) && (d->board.native[0x72] & 1u) != 0u &&
        (d->board.native[0x72] & 2u) == 0u) {
        const uint8_t legacy = vga_in(port, &d->vga);
        rdv86_sync_native_hphase(d);
        return (uint8_t)((legacy & (uint8_t)~9u) | rdv_native_crtc_vga_status(&d->native_crtc));
    }
    /* Unlike svga_in(), vga_in() handles indexed CRTC reads and VGA
     * mono/color aliases, which an option ROM requires to start scanout. */
    return vga_in(port, &d->vga);
}

static void rdv86_vga_out(uint16_t port, uint8_t value, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
#ifdef RDV86_TRACE_LEGACY_VGA
    ++d->trace_vga_writes;
#endif
    /* The real 86Box VGA wrapper owns CRTC 3D4/3D5 and 3B4/3B5;
     * svga_out() alone silently ignores those mandatory BIOS writes.
     * Keep only the Rendition-specific extension handling here. */
    /* V2200 VGA extended 0x3DE/0x3DF BAR registers are read-only. */
    if (port == 0x03deu || port == 0x03dfu)
        return;
    vga_out(port, value, &d->vga);
    if (port == 0x3c9u && d->vga.svga.dac_pos == 0)
        d->dac_ramp.valid = false;
#ifdef RDV86_TRACE_LEGACY_VGA
    /* Hardware investigation only: avoid logging every palette byte unless
     * explicitly enabled in a diagnostic build. */
    if (port == 0x3c2u || port == 0x3d4u || port == 0x3d5u || port == 0x3b4u || port == 0x3b5u ||
        (port == 0x3cfu && (d->vga.svga.gdcaddr & 15u) == 6u)) {
        pclog("RDV2X VGA OUT %04x=%02x CRTC[%02x]=%02x misc=%02x\n", port, value,
              d->vga.svga.crtcreg, d->vga.svga.crtc[d->vga.svga.crtcreg & 0x3fu],
              d->vga.svga.miscout);
    }
#endif
    /* The generic VGA core changes its banked mapping on GDC6 writes.
     * Restore the chip's native-VESA aperture, or the correct VGA mapping.
     */
    if (port == 0x03cfu && (d->vga.svga.gdcaddr & 15u) == 6u)
        rdv86_update_legacy(d);
}
static bool native_read_peripheral(rdv86 *d, unsigned offset, unsigned width, uint32_t *out) {
    if ((offset >= 0x80u && offset < 0x84u) || (offset >= 0x9cu && offset < 0xa0u))
        rdv86_sync_native_hphase(d);
    if (rdv_native_crtc_read(&d->native_crtc, offset, width, out)) {
        if (d->i2c && offset >= 0x84u && offset < 0x88u) {
            uint32_t ctl = d->native_crtc.ctl;
            ctl = (ctl & ~RDV86_CRTC_DDC_CLOCK) |
                  (i2c_gpio_get_scl(d->i2c) ? RDV86_CRTC_DDC_CLOCK : 0u);
            if (!(ctl & RDV86_CRTC_DDC_OUTPUT_EN)) {
                ctl = (ctl & ~RDV86_CRTC_DDC_DATA) |
                      (i2c_gpio_get_sda(d->i2c) ? RDV86_CRTC_DDC_DATA : 0u);
            }
            const unsigned shift = (offset - 0x84u) * 8u;
            const uint32_t mask = width == 4u ? UINT32_MAX : ((1u << (width * 8u)) - 1u);
            *out = (ctl >> shift) & mask;
        }
        return true;
    }
    if (offset >= 0xb0u && offset + width <= 0xc0u &&
        (width == 1u || width == 2u || width == 4u)) {
        if (width == 4u && offset == 0xb1u) {
            /* Compatibility with existing guests that use a packed read.
             * V2200 §7 documents byte reads and the packed write. */
            if (!d->allow_packed_palette_read) {
                *out = UINT32_MAX;
                return true;
            }
            const uint32_t r = vga_in(0x3c9u, &d->vga);
            const uint32_t g = vga_in(0x3c9u, &d->vga);
            const uint32_t b = vga_in(0x3c9u, &d->vga);
            *out = (r << 16u) | (g << 8u) | b;
            return true;
        }
        uint32_t combined = 0u;
        bool handled = true;
        for (unsigned lane = 0u; lane < width; ++lane) {
            const unsigned reg = offset + lane;
            uint8_t byte_val = 0u;
            if (rdv_native_cursor_read(&d->native_crtc.cursor, reg, &byte_val)) {
                combined |= (uint32_t)byte_val << (8u * lane);
            } else if (reg == 0xb0u || reg == 0xb1u || reg == 0xb2u || reg == 0xb3u) {
                static const uint16_t ports[3] = {0x3c8u, 0x3c9u, 0x3c6u};
                byte_val = reg == 0xb3u ? (uint8_t)d->vga.svga.dac_addr
                                        : vga_in(ports[reg - 0xb0u], &d->vga);
                combined |= (uint32_t)byte_val << (8u * lane);
            } else if (reg == 0xbau) {
                byte_val = (uint8_t)((3u << 4u) | (d->vga.svga.dac_status ? 4u : 0u) |
                                     ((uint32_t)d->vga.svga.dac_pos & 3u));
                combined |= (uint32_t)byte_val << (8u * lane);
            } else if (reg == 0xbbu) {
                byte_val = d->vga.svga.dac_status ? 1u : 0u;
                combined |= (uint32_t)byte_val << (8u * lane);
            } else {
                handled = false;
                break;
            }
        }
        if (handled) {
            *out = combined;
            return true;
        }
    }
    return false;
}
static bool risc_native_read(void *opaque, unsigned offset, unsigned width, uint32_t *out) {
    return native_read_peripheral((rdv86 *)opaque, offset, width, out);
}
static uint32_t native_read(rdv86 *d, unsigned offset, unsigned width) {
    /* DMACmdPtr polling only observes the current descriptor and busy bit. */
    if (offset == 0x50u && width == 4u && d->board.initialized)
        return rdv_dma_command_status(&d->board.dma);
    uint32_t value = 0xffffffffu;
    const bool can_drain = !d->board.strict_native_io_alignment || !(offset & (width - 1u));
    if (offset == 0x64u || (can_drain && offset <= 0x4au && offset + width > 0x4au))
        rdv86_drain_hold_or_step(d);
    if (native_read_peripheral(d, offset, width, &value))
        return value;
    if (rdv_board_native_read(&d->board, offset, width, &value) != RDV_OK)
        return 0xffffffffu;
    return value;
}
/* RDV-EVID-214: refresh the display palette when DAC precision changes.
 * The VGA core scales a programmed 6-bit entry with video_6to8, so do the
 * same for all existing entries on a precision switch to 6 bits. */
static void rdv86_set_native_dac_type(rdv86 *d, bool native) {
    svga_t *svga = &d->vga.svga;
    const int type = native && (d->native_crtc.cursor.command0 & 2u) ? RAMDAC_8BIT : RAMDAC_6BIT;
    svga_set_ramdac_type(svga, type);
    if (native && type == RAMDAC_6BIT) {
        for (unsigned i = 0; i < 256u; ++i) {
            svga->pallook[i] = makecol32(video_6to8[svga->vgapal[i].r & 63u],
                                        video_6to8[svga->vgapal[i].g & 63u],
                                        video_6to8[svga->vgapal[i].b & 63u]);
        }
    }
    d->dac_ramp.valid = false;
}

/* Apply one committed native register write from either the PCI host or
 * the RISC MMIO path. Never write the board register again from this hook. */
static void native_apply(rdv86 *d, unsigned offset, unsigned width, uint32_t value) {
    const uint32_t old_ctl = d->native_crtc.ctl;
    const bool touches_ctl = (offset < 0x88u && offset + width > 0x84u);
    const bool touches_mode = (offset <= 0x72u && offset + width > 0x72u);
    if ((offset <= 0xd7u && offset + width > 0xd7u) || (offset == 0x48u && (value & 1u)))
        rdv86_video_input_sync(d);
    if (offset == 0x48u && (value & 1u)) {
        const uint32_t control =
            (uint32_t)d->board.native[0x84] | ((uint32_t)d->board.native[0x85] << 8u) |
            ((uint32_t)d->board.native[0x86] << 16u) | ((uint32_t)d->board.native[0x87] << 24u);
        rdv86_apply_hardware_mode(d);
        (void)rdv_native_crtc_write(&d->native_crtc, 0x84u, 4u, control);
        rdv86_update_ddc_lines(d);
        rdv_native_cursor_init(&d->native_crtc.cursor);
        rdv86_set_native_dac_type(d, d->native_display_active);
        d->core_fault_reported = false;
        d->engine_sclk_debt = 0u;
#ifdef RDV86_TRACE_LEGACY_VGA
        d->trace_risc_events = 0u;
#endif
        rdv86_update_legacy(d);
    }
    /* The V2200 integrated cursor/palette DAC is byte-addressed (with a 32-bit
     * Palette Data extension at 0xb1 per §7 p52); forward all byte lanes. */
    if (rdv_native_crtc_write(&d->native_crtc, offset, width, value)) {
        if (touches_ctl)
            rdv86_update_ddc_lines(d);
#ifdef RDV86_TRACE_LEGACY_VGA
        pclog("RDV2X NATIVE CRTC WRITE offset=%02x width=%u value=%08x "
              "size=%ux%u pitch=%u frame=%08x pclk=%.0fHz valid=%u\n",
              offset, width, value, d->native_crtc.width, d->native_crtc.height,
              d->native_crtc.pitch, d->native_crtc.frame_a, d->native_crtc.pixel_clock_hz,
              (unsigned)d->native_crtc.timing_valid);
#endif
    }
    if (width == 4u && offset == 0xb1u) {
        /* §7 p52: 32-bit Palette Data word writes Red[23:16], Green[15:8], Blue[7:0]. */
        d->dac_ramp.valid = false;
        vga_out(0x3c9u, (uint8_t)(value >> 16u), &d->vga);
        vga_out(0x3c9u, (uint8_t)(value >> 8u), &d->vga);
        vga_out(0x3c9u, (uint8_t)value, &d->vga);
    } else if (offset >= 0xb0u && offset + width <= 0xc0u &&
               (width == 1u || width == 2u || width == 4u)) {
        static const uint16_t ports[4] = {0x3c8u, 0x3c9u, 0x3c6u, 0x3c7u};
        for (unsigned lane = 0u; lane < width; ++lane) {
            const unsigned reg = offset + lane;
            const uint8_t byte_val = (uint8_t)(value >> (8u * lane));
            (void)rdv_native_cursor_write(&d->native_crtc.cursor, reg, byte_val);
            if (reg >= 0xb0u && reg <= 0xb3u) {
                vga_out(ports[reg - 0xb0u], byte_val, &d->vga);
                if (reg == 0xb1u && d->vga.svga.dac_pos == 0)
                    d->dac_ramp.valid = false;
            }
            if (reg == 0xb6u)
                rdv86_set_native_dac_type(d, true);
        }
    }
    const bool non_ddc_ctl_change =
        touches_ctl && (((old_ctl ^ d->native_crtc.ctl) & ~RDV86_CRTC_DDC_MASK) != 0u);
    const bool other_crtc_reg =
        (offset < 0xa0u && offset + width > 0x80u && !(offset >= 0x84u && offset + width <= 0x88u)) ||
        (offset < 0xc4u && offset + width > 0xc0u);
    if (touches_mode || non_ddc_ctl_change || other_crtc_reg) {
        rdv86_update_legacy(d);
    }
    if (d->engine_timer_registered && d->engine_timer_us == RDV86_IDLE_QUANTUM_US &&
        rdv_board_work_pending(&d->board)) {
        /* Wake on newly accepted work, preserving an already earlier active
         * deadline when the host sends several consecutive register writes. */
        rdv86_schedule_engine(d, true);
    }
    /* W1C/IntrEn writes take effect at this host transaction, including when
     * no RISC work is scheduled for the next idle callback. */
    rdv86_update_irq(d);
}
static void risc_native_changed(void *opaque, unsigned offset, unsigned width, uint32_t value) {
    native_apply((rdv86 *)opaque, offset, width, value);
}
static void native_write(rdv86 *d, unsigned offset, unsigned width, uint32_t value) {
    /* RDV-EVID-134: custom native handlers must charge the PCI access
     * timing supplied by 86Box, just as its other PCI video adapters do.
     * Otherwise guest FIFO producers outrun the timer-driven processor. */
    const monitor_t *monitor = d->vga.svga.monitor;
    sub_cycles(width == 4u   ? monitor->mon_video_timing_write_l
               : width == 2u ? monitor->mon_video_timing_write_w
                             : monitor->mon_video_timing_write_b);
    if ((offset <= 0x42u && offset + width > 0x42u) ||
        (offset <= 0x48u && offset + width > 0x48u))
        rdv86_sync_engine_control(d);
#ifdef RDV86_TRACE_LEGACY_VGA
    const bool video_reg =
        (offset <= 0x72u && offset + width > 0x72u) || (offset < 0x88u && offset + width > 0x84u);
    uint32_t before = 0u;
    if (video_reg) {
        for (unsigned i = 0u; i < width && offset + i < sizeof(d->board.native); ++i)
            before |= (uint32_t)d->board.native[offset + i] << (8u * i);
    }
#endif
    {
#ifdef RDV86_TRACE_LEGACY_VGA
        const uint32_t old_bank = d->board.bank_select;
#endif
        /* 86Box cannot report a PCI retry to the x86 store. Stage an
         * overflowing FIFO word for later ordered admission rather than
         * silently dropping it when a bounded synchronous wait expires. */
        const bool can_drain = !d->board.strict_native_io_alignment || !(offset & (width - 1u));
        if (offset == 0x64u || (can_drain && offset <= 0x48u && offset + width > 0x48u))
            rdv86_drain_hold_or_step(d);
        const rdv_result result = offset <= 0x0cu && width == 4u
                                      ? rdv_board_host_fifo_write(&d->board, offset, width, value)
                                      : rdv_board_native_write(&d->board, offset, width, value);
        if (d->board.device.risc.faulted)
            rdv86_report_core_fault(d, d->board.device.risc.last_error);
        if (result != RDV_OK && offset <= 0x0cu)
            pclog("RDV2X FIFO WRITE FAILED: offset=%02x value=%08x "
                  "result=%d pending=%llu held=%u halted=%u faulted=%u "
                  "pc=%08x input=%u/%u\n",
                  offset, value, (int)result,
                  (unsigned long long)rdv_board_host_fifo_pending(&d->board),
                  (unsigned)d->board.risc_held, (unsigned)d->board.device.risc.halted,
                  (unsigned)d->board.device.risc.faulted, d->board.device.risc.fetch_pc,
                  d->board.device.risc.input.size, d->board.device.risc.input.limit);
#ifdef RDV86_TRACE_LEGACY_VGA
        if (offset == 0xa0u && width == 4u)
            pclog("RDV2X MemCtl write: requested=%08x effective=%08x fitted=%u MiB\n",
                  value, d->board.memctl, (unsigned)(d->board.device.mem.local_bytes >> 20));
        if (offset <= 0x0cu && rdv_board_host_fifo_pending(&d->board) &&
            d->trace_fifo_logged++ < 64u)
            pclog("RDV2X FIFO STAGED: offset=%02x word=%08x "
                  "pending=%llu total_staged=%llu total_drained=%llu\n",
                  offset, value, (unsigned long long)rdv_board_host_fifo_pending(&d->board),
                  (unsigned long long)d->board.host_fifo_staged,
                  (unsigned long long)d->board.host_fifo_drained);
#endif
#ifdef RDV86_TRACE_LEGACY_VGA
        /* A write to 0x75..77 may currently be accepted only as a shadow
         * register change, without modifying BankSelect. Trace *all* forms
         * so the BIOS's intended byte enables cannot vanish undetected. */
        if (offset >= 0x74u && offset < 0x78u && d->trace_bank_access_logged++ < 64u) {
            pclog("RDV2X BANK ACCESS: off=%02x width=%u value=%08x "
                  "old=%08x new=%08x result=%d effective=%u\n",
                  offset, width, value, old_bank, d->board.bank_select, result,
                  (unsigned)(old_bank != d->board.bank_select));
        }
#endif
        if (result != RDV_OK) {
            if (offset <= 0x0cu && result == RDV_ERR_MEMORY)
                fatal("V2200: unable to preserve an acknowledged PCI FIFO write; "
                      "host staging allocation or capacity exhausted.\n");
#ifdef RDV86_TRACE_LEGACY_VGA
            if (offset <= 0x0cu && d->trace_fifo_logged++ < 16384u)
                pclog("RDV2X FIFO REJECT offset=%02x word=%08x result=%u input=%u\n", offset, value,
                      (unsigned)result, d->board.device.risc.input.size);
#endif
            return;
        }
    }
#ifdef RDV86_TRACE_LEGACY_VGA
    if ((offset == 0x43u || offset == 0x48u || offset == 0x74u) &&
        d->trace_memory_control_logged < 256u) {
        ++d->trace_memory_control_logged;
        pclog("RDV2X MEMORY CONTROL WRITE offset=%02x width=%u value=%08x "
              "bank=%08x endian=%02x risc_control=%02x\n",
              offset, width, value, d->board.bank_select, d->board.native[0x43],
              d->board.native[0x48]);
    }
    if (offset <= 0x0cu && width == 4u) {
        ++d->trace_native_fifo_words;
        if (d->trace_fifo_logged++ < 16384u)
            pclog("RDV2X FIFO WRITE offset=%02x word=%08x\n", offset, value);
    }
#endif
    native_apply(d, offset, width, value);
#ifdef RDV86_TRACE_LEGACY_VGA
    if ((offset == 0x48u || offset == 0x64u) && d->trace_control_logged < 4096u) {
        ++d->trace_control_logged;
        const rdv_risc *r = &d->board.device.risc;
        pclog("RDV2X CONTROL TRACE off=%02x val=%08x issued=%llu retired=%llu "
              "D=%u:%08x:%08x F=%u:%08x:%08x X1=%u:%08x:%08x "
              "fetch=%08x slot=%u:%08x held=%u step=%u\n",
              offset, value, (unsigned long long)r->issued, (unsigned long long)r->retired,
              (unsigned)r->stage[RDV_D].valid, r->stage[RDV_D].pc, r->stage[RDV_D].ir.raw,
              (unsigned)r->stage[RDV_F].valid, r->stage[RDV_F].pc, r->stage[RDV_F].ir.raw,
              (unsigned)r->stage[RDV_X1].valid, r->stage[RDV_X1].pc, r->stage[RDV_X1].ir.raw,
              r->fetch_pc, (unsigned)r->delay_slot_pending, r->delay_slot_pc,
              (unsigned)d->board.risc_held, (unsigned)d->board.risc_step_active);
    }
    if ((offset == 0x42u || offset == 0x44u || offset == 0x46u) &&
        d->trace_control_logged < 4096u) {
        ++d->trace_control_logged;
        pclog("RDV2X COMM IRQ WRITE off=%02x width=%u value=%08x "
              "flag=%08x intr=%04x enable=%04x\n",
              offset, width, value, d->board.device.risc.flag, d->board.interrupt_status,
              d->board.interrupt_enable);
    }
    if (video_reg)
        pclog("RDV2X NATIVE DISPLAY WRITE offset=%02x width=%u old=%08x new=%08x "
              "mode=%02x crtcctl_lo=%02x%02x\n",
              offset, width, before, value, d->board.native[0x72], d->board.native[0x85],
              d->board.native[0x84]);
#endif
}
static uint32_t native_host_read(rdv86 *d, unsigned offset, unsigned width) {
    const monitor_t *monitor = d->vga.svga.monitor;
    sub_cycles(width == 4u   ? monitor->mon_video_timing_read_l
               : width == 2u ? monitor->mon_video_timing_read_w
                             : monitor->mon_video_timing_read_b);
    /* Context control reads observe elapsed time within the slice. FIFO
     * polling still uses the scheduled clock. */
    if (offset == 0x42u || offset == 0x48u || offset == 0x4au || offset == 0x64u)
        rdv86_sync_engine_control(d);
    const uint32_t value = native_read(d, offset, width);
#ifdef RDV86_TRACE_LEGACY_VGA
    const bool fifo_status = offset >= 0x40u && offset <= 0x42u;
    const bool fifo_data = offset <= 0x0cu && width == 4u;
    unsigned *count = fifo_status ? &d->trace_fifo_status_logged
                      : fifo_data ? &d->trace_fifo_read_logged
                                  : &d->trace_status_read_logged;
    const unsigned limit = fifo_data ? 128u : fifo_status ? 2048u : 4096u;
    if (((offset >= 0x40u && offset <= 0x4bu) || offset == 0x64u || fifo_data) && *count < limit) {
        ++*count;
        pclog("RDV2X HOST STATUS READ off=%02x width=%u value=%08x "
              "pc=%08x ir=%08x index=%u input=%u output=%u held=%u tick=%d\n",
              offset, width, value, d->board.device.risc.stage[RDV_D].pc,
              d->board.device.risc.stage[RDV_D].ir.raw, (unsigned)d->board.native[0x60],
              d->board.device.risc.input.size, d->board.device.risc.output.size,
              (unsigned)d->board.risc_held, (int)d->board.risc_tick_status);
    }
#endif
    return value;
}
static uint8_t native_inb(uint16_t port, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    return (uint8_t)native_host_read(d, (unsigned)(port - d->io_base), 1u);
}
static uint16_t native_inw(uint16_t port, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    return (uint16_t)native_host_read(d, (unsigned)(port - d->io_base), 2u);
}
static uint32_t native_inl(uint16_t port, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    return native_host_read(d, (unsigned)(port - d->io_base), 4u);
}
static void native_outb(uint16_t port, uint8_t value, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    native_write(d, (unsigned)(port - d->io_base), 1u, value);
}
static void native_outw(uint16_t port, uint16_t value, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    native_write(d, (unsigned)(port - d->io_base), 2u, value);
}
static void native_outl(uint16_t port, uint32_t value, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    native_write(d, (unsigned)(port - d->io_base), 4u, value);
}
/* PCI BAR0 byte access must keep its host byte order; MemEndian is applied
 * by the board bridge. Writes trigger cache invalidation. */
/* VGA legacy writes are performed directly by 86Box's planar VGA core.
 * The precise affected VRAM byte range is mode-dependent, so invalidate
 * conservatively rather than allowing stale RISC cache lines. */
static uint8_t legacy_readb(uint32_t a, void *p) {
    rdv86 *d = (rdv86 *)p;
    return svga_read(a, &d->vga.svga);
}
static uint16_t legacy_readw(uint32_t a, void *p) {
    rdv86 *d = (rdv86 *)p;
    return svga_readw(a, &d->vga.svga);
}
static uint32_t legacy_readl(uint32_t a, void *p) {
    rdv86 *d = (rdv86 *)p;
    return svga_readl(a, &d->vga.svga);
}
static void legacy_writeb(uint32_t a, uint8_t v, void *p) {
    rdv86 *d = (rdv86 *)p;
    svga_write(a, v, &d->vga.svga);
#ifdef RDV86_TRACE_LEGACY_VGA
    ++d->trace_vram_writes;
#endif
    rdv_fabric_invalidate_all(&d->board.fabric);
    rdv_board_jit_flush_all(&d->board);
}
static void legacy_writew(uint32_t a, uint16_t v, void *p) {
    rdv86 *d = (rdv86 *)p;
    svga_writew(a, v, &d->vga.svga);
#ifdef RDV86_TRACE_LEGACY_VGA
    ++d->trace_vram_writes;
#endif
    rdv_fabric_invalidate_all(&d->board.fabric);
    rdv_board_jit_flush_all(&d->board);
}
static void legacy_writel(uint32_t a, uint32_t v, void *p) {
    rdv86 *d = (rdv86 *)p;
    svga_writel(a, v, &d->vga.svga);
#ifdef RDV86_TRACE_LEGACY_VGA
    ++d->trace_vram_writes;
#endif
    rdv_fabric_invalidate_all(&d->board.fabric);
    rdv_board_jit_flush_all(&d->board);
}

/* RDV-EVID-057: Native VESA window directly addresses board local memory;
 * it must never use the generic VGA planar latches. Option-ROM bank readback
 * uses only the real BIOS bytes supplied by 86Box, not synthetic contents.
 */
static uint8_t vesa_readb(uint32_t a, void *p) {
    rdv86 *d = (rdv86 *)p;
    uint32_t off, word = 0xffu;
    bool from_rom;
    if (!rdv_vga_vesa_address(d->board.bank_select, a, d->vga.svga.vram_max, (size_t)d->bios.sz,
                              &off, &from_rom))
        return 0xffu;
    if (from_rom)
        return d->bios.rom != NULL ? d->bios.rom[off] : 0xffu;
    if (rdv_board_host_vram_read(&d->board, off, 1u, &word) != RDV_OK)
        return 0xffu;
#ifdef RDV86_TRACE_LEGACY_VGA
    ++d->trace_vesa_read_bytes;
#endif
    return (uint8_t)word;
}
static void vesa_writeb(uint32_t a, uint8_t value, void *p) {
    rdv86 *d = (rdv86 *)p;
    uint32_t off;
    bool from_rom;
    if (!rdv_vga_vesa_address(d->board.bank_select, a, d->vga.svga.vram_max, (size_t)d->bios.sz,
                              &off, &from_rom) ||
        from_rom)
        return;
    if (rdv_board_host_vram_write(&d->board, off, 1u, value) == RDV_OK) {
#ifdef RDV86_TRACE_LEGACY_VGA
        ++d->trace_vesa_write_bytes;
        if (d->trace_native_written) {
            const uint32_t real_off = rdv86_trace_backing_byte(d, off);
            if (real_off < d->board.device.mem.local_bytes) {
                if (!d->trace_native_written[real_off]) {
                    d->trace_native_written[real_off] = 1u;
                    ++d->trace_native_distinct_bytes;
                }
                if (real_off > d->trace_vesa_highest_offset)
                    d->trace_vesa_highest_offset = real_off;
            }
        }
        if (d->trace_vesa_logged++ < 12u)
            pclog("RDV2X VESA WRITE guest=%08x bank=%08x "
                  "vram=%08x value=%02x\n",
                  a, d->board.bank_select, off, value);
#endif
        d->vga.svga.changedvram[off >> 12] = (uint8_t)d->vga.svga.monitor->mon_changeframecount;
        d->vga.svga.fullchange = d->vga.svga.monitor->mon_changeframecount;
    }
}
static uint16_t vesa_readw(uint32_t a, void *p) {
    return (uint16_t)((uint16_t)vesa_readb(a, p) | ((uint16_t)vesa_readb(a + 1u, p) << 8));
}
static uint32_t vesa_readl(uint32_t a, void *p) {
    return (uint32_t)vesa_readw(a, p) | (uint32_t)vesa_readw(a + 2u, p) << 16;
}
static void vesa_writew(uint32_t a, uint16_t v, void *p) {
    vesa_writeb(a, (uint8_t)v, p);
    vesa_writeb(a + 1u, (uint8_t)(v >> 8), p);
}
static void vesa_writel(uint32_t a, uint32_t v, void *p) {
    vesa_writew(a, (uint16_t)v, p);
    vesa_writew(a + 2u, (uint16_t)(v >> 16), p);
}

/* On VGA mode transitions preserve 86Box's registers, latches, palette and
 * planar memory logic. Do not create a second VGA controller.
 */
static void rdv86_update_legacy(rdv86 *d) {
    rdv_vga_decode dec =
        rdv_vga_decode_mode(d->board.native[0x72], rdv_board_pci_read(&d->board, 4u));
    bool old_display = d->legacy_display;
    const uint32_t crtc_ctl =
        (uint32_t)d->board.native[0x84] | ((uint32_t)d->board.native[0x85] << 8) |
        ((uint32_t)d->board.native[0x86] << 16) | ((uint32_t)d->board.native[0x87] << 24);
    const bool hw_vga = rdv_vga_legacy_scanout(d->board.native[0x72], crtc_ctl);
    /* Documented §5.14 video mux: native CRTC VideoEnable wins even if
     * VGA_Mode is still set; otherwise ordinary VGA owns the monitor. */
    const bool show_vga = hw_vga;
    const bool native_on =
        rdv_native_crtc_active(&d->native_crtc, d->board.native[0x72]) && !hw_vga;
#ifdef RDV86_TRACE_LEGACY_VGA
    if (show_vga != old_display || native_on != d->native_display_active) {
        pclog("RDV2X DISPLAY ROUTE mode=%02x crtcctl=%08x hardware_vga=%u "
              "effective_vga=%u native=%u %ux%u stride=%u fb=%08x "
              "line_us=%.3f valid=%u\n",
              d->board.native[0x72], crtc_ctl, (unsigned)hw_vga, (unsigned)show_vga,
              (unsigned)native_on, d->native_crtc.width, d->native_crtc.height,
              d->native_crtc.pitch, d->native_crtc.frame_a, d->native_crtc.line_us,
              (unsigned)d->native_crtc.timing_valid);
    }
#endif
    d->vga_fallback_active = false;
    if (d->native_display_active != native_on) {
        rdv86_native_drain_scanout(d);
        d->native_buffer_owned = false;
        d->native_display_active = native_on;
        if (d->native_timer_registered) {
            if (native_on) {
                d->native_crtc.line = 0u;
                d->native_crtc.hphase = 0u;
                rdv_native_cursor_begin_frame(&d->native_crtc.cursor);
                rdv86_native_draw_scanline(d);
                timer_on_auto(&d->native_timer, d->native_crtc.line_us);
            } else {
                timer_disable(&d->native_timer);
                video_force_resize_set_monitor(1, d->vga.svga.monitor_index);
            }
        }
    }
    d->legacy_window = dec.window;
    d->legacy_display = show_vga;
    if (d->board.fabric.cfg.pixel_burst_bytes)
        rdv_fabric_set_blank(&d->board.fabric, !native_on || d->native_crtc.line >= d->native_crtc.height);
    rdv86_update_scanout_timing(d);
    /* svga_init() leaves vga_enabled zero; the standard 86Box vga_init()
     * explicitly sets it. Keep the generic core's VGA-decode state in sync
     * with the PCI/VGA mode switches of this experimental adapter. */
    d->vga.svga.vga_enabled = dec.port_decode && dec.window == RDV_LEGACY_PLANAR_VGA;

    if (d->vga_io_active != dec.port_decode) {
        if (dec.port_decode) {
            io_sethandler(0x03c0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL, d);
            /* svga_out(3C2) manages mono 3A0..3BF while VGA is active.
             * Restore its current decode state on native -> VGA transitions. */
            if (!(d->vga.svga.miscout & 1u))
                io_sethandler(0x03a0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL,
                              d);
        } else {
            io_removehandler(0x03c0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL, d);
            /* The generic VGA core may have installed this mono window.
             * Prevent stale VGA I/O during a native-mode handoff. */
            io_removehandler(0x03a0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL, d);
        }
        d->vga_io_active = dec.port_decode;
    }

    if (dec.window == RDV_LEGACY_PLANAR_VGA) {
        uint8_t map = (d->vga.svga.gdcreg[6] >> 2) & 3u;
        static const uint32_t addr[4] = {0xa0000u, 0xa0000u, 0xb0000u, 0xb8000u};
        static const uint32_t size[4] = {0x20000u, 0x10000u, 0x8000u, 0x8000u};
        d->vga.svga.banked_mask = map < 2u ? 0xffffu : 0x7fffu;
        mem_mapping_set_handler(&d->vga.svga.mapping, legacy_readb, legacy_readw, legacy_readl,
                                legacy_writeb, legacy_writew, legacy_writel);
        mem_mapping_set_addr(&d->vga.svga.mapping, addr[map], size[map]);
    } else if (dec.window == RDV_LEGACY_LINEAR_VESA) {
        mem_mapping_set_handler(&d->vga.svga.mapping, vesa_readb, vesa_readw, vesa_readl,
                                vesa_writeb, vesa_writew, vesa_writel);
        mem_mapping_set_addr(&d->vga.svga.mapping, 0xa0000u, RDV_VGA_APERTURE);
    } else {
        mem_mapping_disable(&d->vga.svga.mapping);
    }
    if (old_display != show_vga) {
        /* Restore 6-bit VGA DAC width when returning to legacy VGA text/graphics
         * modes so 6-bit palette entries are not rendered 4x too dark in 8-bit
         * RAMDAC mode. */
        rdv86_set_native_dac_type(d, !show_vga);
        /* The 86Box VGA renderer must not race the native CRTC for the same
         * monitor target buffer. Its register state remains intact. */
        svga_set_override(&d->vga.svga, !show_vga);
        if (show_vga)
            video_force_resize_set_monitor(1, d->vga.svga.monitor_index);
        svga_recalctimings(&d->vga.svga);
        d->vga.svga.fullchange = d->vga.svga.monitor->mon_changeframecount;
    }
}

static uint32_t lfb_read_n(uint32_t addr, rdv86 *d, unsigned width) {
    uint32_t value = 0xffffffffu;
    const uint32_t offset = addr - d->lfb_base;
    if (offset >= RDV86_LFB_APERTURE || !d->vga.svga.vram_max)
        return value;
    const uint32_t wrapped = offset & d->vga.svga.vram_mask;
    if (d->board.device.risc.timing_callback) {
        uint64_t complete;
        if (rdv_fabric_request(&d->board.fabric, RDV_MASTER_PCI, RDV_ACCESS_READ, wrapped, width,
                               d->board.clock, &complete) != RDV_OK)
            return value;
        d->board.clock = complete;
    }
    if (rdv_board_host_lfb_read(&d->board, offset, width, &value) == RDV_OK) {
#ifdef RDV86_TRACE_LEGACY_VGA
        d->trace_lfb_read_bytes += width;
#endif
    }
    return value;
}
static void lfb_write_n(uint32_t addr, uint32_t value, rdv86 *d, unsigned width) {
    const uint32_t offset = addr - d->lfb_base;
    if (offset >= RDV86_LFB_APERTURE || !d->vga.svga.vram_max)
        return;
    const uint32_t wrapped = offset & d->vga.svga.vram_mask;
    if (d->board.device.risc.timing_callback) {
        uint64_t complete;
        if (rdv_fabric_request(&d->board.fabric, RDV_MASTER_PCI, RDV_ACCESS_WRITE, wrapped, width,
                               d->board.clock, &complete) != RDV_OK)
            return;
        d->board.clock = complete;
    }
    if (rdv_board_host_lfb_write(&d->board, offset, width, value) != RDV_OK)
        return;
#ifdef RDV86_TRACE_LEGACY_VGA
    d->trace_lfb_write_bytes += width;
    if (d->trace_native_written) {
        for (unsigned i = 0u; i < width; ++i) {
            const uint32_t wrapped_off = (offset + i) & d->vga.svga.vram_mask;
            if ((uint64_t)wrapped_off >= d->board.device.mem.local_bytes)
                break;
            const uint32_t real_off = rdv86_trace_backing_byte(d, wrapped_off);
            if (!d->trace_native_written[real_off]) {
                d->trace_native_written[real_off] = 1u;
                ++d->trace_native_distinct_bytes;
            }
            if (real_off > d->trace_lfb_highest_offset)
                d->trace_lfb_highest_offset = real_off;
        }
    }
    if (d->trace_lfb_logged++ < 12u)
        pclog("RDV2X LFB WRITE guest=%08x vram=%08x width=%u "
              "value=%08x endian=%02x\n",
              addr, wrapped, width, value, d->board.native[0x43]);
#endif
    d->vga.svga.fullchange = d->vga.svga.monitor->mon_changeframecount;
}
static uint8_t lfb_readb(uint32_t addr, void *p) {
    return (uint8_t)lfb_read_n(addr, (rdv86 *)p, 1u);
}
static uint16_t lfb_readw(uint32_t addr, void *p) {
    return (uint16_t)lfb_read_n(addr, (rdv86 *)p, 2u);
}
static uint32_t lfb_readl(uint32_t addr, void *p) {
    return lfb_read_n(addr, (rdv86 *)p, 4u);
}
static void lfb_writeb(uint32_t addr, uint8_t v, void *p) {
    lfb_write_n(addr, v, (rdv86 *)p, 1u);
}
static void lfb_writew(uint32_t addr, uint16_t v, void *p) {
    lfb_write_n(addr, v, (rdv86 *)p, 2u);
}
static void lfb_writel(uint32_t addr, uint32_t v, void *p) {
    lfb_write_n(addr, v, (rdv86 *)p, 4u);
}
static unsigned mmio_to_io(uint32_t off) {
    if (off < 0x20000u)
        return ((off >> 15u) & 3u) * 4u;
    return (unsigned)(off - 0x20000u);
}
static uint32_t mmio_read_n(uint32_t addr, rdv86 *d, unsigned width) {
    uint32_t off = addr - d->mmio_base;
    return native_host_read(d, mmio_to_io(off), width);
}
static void mmio_write_n(uint32_t addr, uint32_t value, rdv86 *d, unsigned width) {
    uint32_t off = addr - d->mmio_base;
    native_write(d, mmio_to_io(off), width, value);
}
static uint8_t mmio_readb(uint32_t a, void *p) {
    return (uint8_t)mmio_read_n(a, (rdv86 *)p, 1u);
}
static uint16_t mmio_readw(uint32_t a, void *p) {
    return (uint16_t)mmio_read_n(a, (rdv86 *)p, 2u);
}
static uint32_t mmio_readl(uint32_t a, void *p) {
    return mmio_read_n(a, (rdv86 *)p, 4u);
}
static void mmio_writeb(uint32_t a, uint8_t v, void *p) {
    mmio_write_n(a, v, (rdv86 *)p, 1u);
}
static void mmio_writew(uint32_t a, uint16_t v, void *p) {
    mmio_write_n(a, v, (rdv86 *)p, 2u);
}
static void mmio_writel(uint32_t a, uint32_t v, void *p) {
    mmio_write_n(a, v, (rdv86 *)p, 4u);
}

static void recalc_maps(rdv86 *d) {
    uint8_t command = rdv_board_pci_read(&d->board, 4u);
    uint32_t new_lfb = d->board.bars[0], new_mmio = d->board.bars[2];
    uint16_t new_io = (uint16_t)(d->board.bars[1] & 0xff00u);
    if (d->native_io_active) {
        io_removehandler(d->io_base, 0x100u, native_inb, native_inw, native_inl, native_outb,
                         native_outw, native_outl, d);
        d->native_io_active = false;
    }
    d->lfb_base = new_lfb;
    d->mmio_base = new_mmio;
    d->io_base = new_io;
    if (command & 2u) {
        if (new_lfb)
            mem_mapping_set_addr(&d->lfb, new_lfb, RDV86_LFB_APERTURE);
        else
            mem_mapping_disable(&d->lfb);
        if (new_mmio)
            mem_mapping_set_addr(&d->mmio, new_mmio, RDV86_MMIO_APERTURE);
        else
            mem_mapping_disable(&d->mmio);
        /* Once PCI firmware assigns an address, the ROM BAR enable controls
         * decode. Leaving a ROM at C0000 while the assigned BAR is disabled
         * makes Award BIOS detect a legacy ROM and skip PCI VGA initialization. */
        if (d->board.expansion_rom_bar & 1u)
            mem_mapping_set_addr(&d->bios.mapping, d->board.expansion_rom_bar & 0xfffe0000u,
                                 RDV86_ROM_APERTURE);
        else if (!d->board.expansion_rom_bar)
            mem_mapping_set_addr(&d->bios.mapping, 0xc0000u, (uint32_t)d->bios.sz);
        else
            mem_mapping_disable(&d->bios.mapping);
    } else {
        mem_mapping_disable(&d->lfb);
        mem_mapping_disable(&d->mmio);
        mem_mapping_disable(&d->bios.mapping);
    }
    if ((command & 1u) && new_io) {
        io_sethandler(new_io, 0x100u, native_inb, native_inw, native_inl, native_outb, native_outw,
                      native_outl, d);
        d->native_io_active = true;
    }
    rdv86_update_legacy(d);
}
static uint8_t rdv86_pci_read(int function, int address, int len, void *opaque) {
    (void)len;
    if (function)
        return 0xffu;
    return rdv_board_pci_read(&((rdv86 *)opaque)->board, (unsigned)address);
}
static void rdv86_pci_write(int function, int address, int len, uint8_t value, void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    (void)len;
    if (function)
        return;
    if (rdv_board_pci_write(&d->board, (unsigned)address, value) == RDV_OK &&
        (address == 4 || (address >= 0x10 && address < 0x1c) ||
         (address >= 0x30 && address < 0x34))) {
#ifdef RDV86_TRACE_LEGACY_VGA
        if (address == 4 || (address >= 0x30 && address < 0x34))
            pclog("RDV2X PCI config[%02x]=%02x cmd=%02x rombar=%08x\n", address, value,
                  rdv_board_pci_read(&d->board, 4), d->board.expansion_rom_bar);
#endif
        recalc_maps(d);
    }
}
static rdv_fabric_profile profile(void) {
    rdv_fabric_profile p = {0};
    /* E1 illustrative latency values, NOT chip measurements. */
    p.line_bytes = 16u;
    p.shared_line_bytes = 16u;
    /* RDV-EVID-211: 64 modeled sets x 32 bytes; the data path stays at 16 bytes. */
    p.i_line_bytes = RDV_V2K_ICACHE_LINE_BYTES;
    p.i_sets = RDV_V2K_ICACHE_BYTES / RDV_V2K_ICACHE_LINE_BYTES;
    /* RDV-EVID-225: effective RUN0018 completion costs at MClk/SClk=1.
     * The modeled DRAM component is eight MClks for a line and four for
     * a bypass read. Clock scaling follows the memory timing profile. */
    p.i_refill_mclks = 16u;
    p.i_bypass_mclks = 20u;
    /* RDV-EVID-226: RUN0017 data-line miss penalty at the 1:1 clock ratio. */
    p.d_read_miss_mclks = 14u;
    /* RDV-EVID-228: additional completion delay under sustained ICacheOff. */
    p.d_read_bypass_mclks = 10u;
    p.d_sets = 64u;
    p.banks = 4u;
    p.bank_bit = 4u;
    p.row_bit = 11u; /* RDV-EVID-229: observed row-boundary step at 2 KiB. */
    /* Table 5.15b first row: an inferred reset profile, not observed straps. */
    p.mclk_numerator = 4u;
    p.mclk_denominator = 3u;
    p.hit_cycles = 1u;
    p.row_hit_mclks = 2u;
    p.row_miss_mclks = 5u;
    p.precharge_mclks = 3u;
    p.burst_mclks = 2u;
    p.pixel_burst_bytes = 64u;
    p.sgram_block_fill = true;
    p.refresh_interval_mclks = RDV86_REFRESH_FIELD * 32u + 31u;
    p.refresh_duration_mclks = 7u; /* Nominal 70 ns at 100 MHz, F2 board estimate. */
    return p;
}
static void rdv86_log_compatibility_overrides(const device_t *info) {
    bool advanced = false;
    bool announced = false;
    for (const device_config_t *cfg = info->config; cfg->type != CONFIG_END; ++cfg) {
        if (cfg->type == CONFIG_ADVANCED)
            advanced = true;
        if (!advanced || cfg->type != CONFIG_BINARY)
            continue;
        const bool enabled = device_get_config_int(cfg->name) > 0;
        const bool default_enabled = cfg->default_int > 0;
        if (enabled == default_enabled)
            continue;
        if (!announced) {
            always_log("RDV2X WARNING: COMPATIBILITY OVERRIDES ARE ENABLED\n"
                       "  Card: %s\n", info->name);
            announced = true;
        }
        always_log("  %s (%s): %s (default: %s)\n", cfg->description, cfg->name,
                   enabled ? "Enabled" : "Disabled", default_enabled ? "Enabled" : "Disabled");
    }
}

static void *rdv86_init(const device_t *info) {
    uintptr_t model_id = info->local;
    if (model_id == RDV86_HERCULES_4MB) {
        model_id = device_get_bios_local(info, device_get_config_string("bios"));
        if (!rom_present(rdv86_models[model_id].bios_path))
            model_id = model_id == RDV86_HERCULES_8MB ? RDV86_HERCULES_4MB : RDV86_HERCULES_8MB;
    }
    const rdv86_board_model *model = &rdv86_models[model_id];
    const char *path = model->bios_path;
    rdv86 *d;
    rdv_fabric_profile cfg = profile();
    if (!device_get_config_int("experimental_vram_timing")) {
        cfg.pixel_burst_bytes = 0u;
        cfg.refresh_interval_mclks = 0u;
        cfg.refresh_duration_mclks = 0u;
    }
    cfg.native_cache_timing = device_get_config_int("experimental_native_cache_timing") != 0;
    int memory_mb = model->memory_mb;
    if (memory_mb == 0) {
        memory_mb = device_get_config_int("memory");
        if (memory_mb != 2 && memory_mb != 4 && memory_mb != 8 && memory_mb != 16)
            memory_mb = 4;
    }
    if (!rom_present(path))
        return NULL;
    d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    (void)rdv_clock_decode(0u, &d->guest_engine_clock);
    d->engine_clock = d->guest_engine_clock;
    d->engine_active_us = rdv86_engine_slice_us(&d->engine_clock);
    video_inform(VIDEO_FLAG_TYPE_SPECIAL, &rdv86_timings);
    if (svga_init(info, &d->vga.svga, d, memory_mb << 20, NULL, rdv86_vga_in, rdv86_vga_out, NULL,
                  NULL) < 0) {
        free(d);
        return NULL;
    }
    d->vga.svga.decode_mask = RDV86_LFB_APERTURE - 1u;
    rdv_native_crtc_init(&d->native_crtc);
#ifdef RDV86_TRACE_LEGACY_VGA
    d->trace_native_written = (uint8_t *)calloc((size_t)memory_mb << 20, 1u);
    /* A missing optional trace buffer never prevents normal emulation. */
#endif
    if (rdv_board_bus_init(&d->board, model->chip, d->vga.svga.vram,
                           d->vga.svga.vram_max, NULL, 0, &cfg) != RDV_OK) {
        rdv86_shutdown_svga(d);
#ifdef RDV86_TRACE_LEGACY_VGA
        free(d->trace_native_written);
#endif
        free(d);
        return NULL;
    }
    if (!device_get_config_int("risc_dynarec"))
        rdv_board_jit_disable(&d->board);
    d->board.preserve_dma_enable_on_soft_reset = device_get_config_int("compat_dma_reset") > 0;
    d->board.strict_native_io_alignment = device_get_config_int("compat_unaligned_io") <= 0;
    d->board.device.risc.strict_triangle_step = device_get_config_int("compat_triangle_z_clear") <= 0;
    d->allow_packed_palette_read = device_get_config_int("compat_packed_palette_read") > 0;
    d->board.software_graphics.multipass_depth_tolerance =
        device_get_config_int("experimental_multipass_z_tolerance") > 0;
#ifdef RDV2X_DEBUG_MENU
    if (d->board.software_graphics.multipass_depth_tolerance)
        atomic_fetch_or_explicit(&debug_options, RDV86_DEBUG_MULTIPASS_Z, memory_order_relaxed);
    else
        atomic_fetch_and_explicit(&debug_options, ~RDV86_DEBUG_MULTIPASS_Z, memory_order_relaxed);
#endif
    rdv86_log_compatibility_overrides(info);
    for (unsigned lane = 0u; lane < 4u; ++lane)
        d->board.pci_config[0x2cu + lane] = (uint8_t)(model->pci_subsystem >> (8u * lane));
    rdv86_apply_hardware_mode(d);
    pclog("RDV2X RISC execution: %s\n", d->board.dynarec ? "dynamic recompiler" : "interpreter");
    /* Program MemCtl with the fitted VRAM size code (MemSizeCS0) and SGRAM strap,
     * and seed BIOS Scratch[1] (0x71) with the configured megabytes so a pre-POST
     * reader never interprets 0x00 as 16 MB. */
    d->board.v2200_fixed_vram_straps = true;
    d->board.fixed_sgram = model->memory_mb != 0;
    (void)rdv_board_native_write(&d->board, 0xa0u, 4u, RDV86_MEMCTL_RESET);
    d->board.native[0x71] = (uint8_t)(d->vga.svga.vram_max >> 20u);
    /* Wire 86Box DDC/EDID over CRTCCtl bits 5-7 so Windows enumerates full monitor modes. */
    d->i2c = i2c_gpio_init("ddc_v2200");
    if (d->i2c) {
        void *bus = i2c_gpio_get_bus(d->i2c);
        d->ddc = ddc_init(bus);
        d->vpx_present = model->vpx_fitted ||
                         (info->local == RDV86_GENERIC_V2200 && device_get_config_int("vin_vpx") != 0);
        if (d->vpx_present) {
            rdv_vpx3225d_reset(&d->vpx);
            i2c_sethandler(bus, RDV_VPX3225D_ADDRESS, 1, vpx_i2c_start, vpx_i2c_read,
                           vpx_i2c_write, vpx_i2c_stop, &d->vpx);
        }
        rdv86_update_ddc_lines(d);
    }
    /* RDV-EVID-223: use the V2200's measured reciprocal values unless
     * the caller opts into exact mathematical reference division. */
    if (rdv_risc_bind_v2200_seed_rom(&d->board.device.risc, d->seed_rom, RDV_SEED_ROM_WORDS) != RDV_OK)
        fatal("V2200: reciprocal ROM initialization failed.\n");
    {
        const rdv_perspective_profile pprofile =
            device_get_config_int("experimental_math_perspective")
                ? RDV_PERSPECTIVE_MATH_REFERENCE
                : RDV_PERSPECTIVE_SEED_ROM;
        if (rdv_software_graphics_set_perspective_profile(&d->board.software_graphics, pprofile) !=
            RDV_OK)
            pclog("RDV2X: experimental perspective math configuration rejected\n");
    }
    d->board.native_changed_user = d;
    rdv86_apply_engine_clock(d);
    d->board.native_changed = risc_native_changed;
    d->board.native_read_hook = risc_native_read;
#ifdef RDV86_TRACE_LEGACY_VGA
    /* Per-instruction interpreter tracing suppresses native dispatch. Keep
     * VGA and board diagnostics in dynarec mode without enabling that hook. */
    if (!d->board.dynarec) {
        d->board.device.risc.log_user = d;
        d->board.device.risc.log = rdv86_risc_trace;
    }
#endif
    /* Mirror the documented video-control hard-reset bits into the shared
     * native register bank. The PClk M/N/P strap values are not guessed. */
    d->board.native[0x85] |= 0x03u; /* CRTCCtl: VSyncHi, HSyncHi */
    d->board.native[0xc2] |= 0x38u; /* PClkPLL: VOut/VGAClk/ExtraDiv2 */
    rdv_board_bind_host_dma(&d->board, (rdv_host_bus){
        .user = d,
        .read_dword = host_phys_read,
        .bus_master_enabled = true,
        .read_dwords = host_phys_read_dwords,
        .allow_unaligned_payload = device_get_config_int("compat_unaligned_dma") > 0,
        .allow_zero_terminator = device_get_config_int("compat_zero_dma_terminator") > 0,
    });
    /* The SVGA core can restore its default mapping handlers in response
     * to GDC6 changes: point both its saved handler table AND the mapping
     * at coherent wrappers, otherwise later VGA writes bypass invalidation.
     */
    d->vga.svga.read = legacy_readb;
    d->vga.svga.readw = legacy_readw;
    d->vga.svga.readl = legacy_readl;
    d->vga.svga.write = legacy_writeb;
    d->vga.svga.writew = legacy_writew;
    d->vga.svga.writel = legacy_writel;
    mem_mapping_set_handler(&d->vga.svga.mapping, legacy_readb, legacy_readw, legacy_readl,
                            legacy_writeb, legacy_writew, legacy_writel);
    mem_mapping_set_p(&d->vga.svga.mapping, d);
    d->legacy_display = true;    /* reset contract, §12: VGA strap selected */
    d->vga.svga.miscout = 0x01u; /* VGA MiscOut reset: color mode, spec §11 */
    /* Initial svga_init() uses a blank renderer. Establish the VGA timing
     * scheduler immediately; subsequent option-ROM CRTC/attribute writes
     * select the actual renderer. Never synthesize a VGA BIOS text mode. */
    svga_recalctimings(&d->vga.svga);
    if (rom_init(&d->bios, path, 0xc0000u, RDV86_ROM_APERTURE, RDV86_ROM_APERTURE - 1u, 0,
                 MEM_MAPPING_EXTERNAL) != 0) {
        rdv_board_bus_destroy(&d->board);
        rdv86_shutdown_svga(d);
#ifdef RDV86_TRACE_LEGACY_VGA
        free(d->trace_native_written);
#endif
        free(d);
        return NULL;
    }
#ifdef RDV86_TRACE_LEGACY_VGA
    pclog("RDV2X ROM %s signature=%02x%02x blocks=%u (loaded aperture=%u)\n", path, d->bios.rom[0],
          d->bios.rom[1], d->bios.rom[2], (unsigned)d->bios.sz);
#endif
    /* The x86 BIOS advertises its own size in 512-byte units. Do not
     * occupy C8000..DFFFF with a 128 KiB generic mapping for a 32 KiB
     * option ROM. The PCI expansion BAR aperture is separate. */
    d->bios.sz = (int)rdv_vga_x86_rom_length(d->bios.rom, (size_t)d->bios.sz);
    d->bios.mask = (uint32_t)d->bios.sz - 1u;
    {
        d->risc_rom = malloc(RDV_ROM_BYTES);
        if (d->risc_rom && rdv_boot_rom_expand_v2200(d->bios.rom, (size_t)d->bios.sz, d->risc_rom,
                                                     RDV_ROM_BYTES) == RDV_OK) {
            d->board.device.mem.rom = d->risc_rom;
            d->board.device.mem.rom_bytes = RDV_ROM_BYTES;
            d->board.risc_reset_armed = true;
#ifdef RDV86_TRACE_LEGACY_VGA
            pclog("RDV2X V2200 EPROM profile: source=%u bytes aperture=%u "
                  "word-lane reversal and mirroring inferred from genuine reset code\n",
                  (unsigned)d->bios.sz, (unsigned)RDV_ROM_BYTES);
#endif
        } else {
            free(d->risc_rom);
            d->risc_rom = NULL;
#ifdef RDV86_TRACE_LEGACY_VGA
            pclog("RDV2X V2200 EPROM view unavailable; RISC release will report a fetch fault\n");
#endif
        }
    }
    mem_mapping_set_addr(&d->bios.mapping, 0xc0000u, (uint32_t)d->bios.sz);
    /* Legacy C0000 initialization is supplied by the actual ROM; PCI
     * expansion ROM BAR remains disabled until configured by the host. */
    mem_mapping_add(&d->lfb, 0, 0, lfb_readb, lfb_readw, lfb_readl, lfb_writeb, lfb_writew,
                    lfb_writel, NULL, MEM_MAPPING_EXTERNAL, d);
    mem_mapping_disable(&d->lfb);
    mem_mapping_add(&d->mmio, 0, 0, mmio_readb, mmio_readw, mmio_readl, mmio_writeb, mmio_writew,
                    mmio_writel, NULL, MEM_MAPPING_EXTERNAL, d);
    mem_mapping_disable(&d->mmio);
    pci_add_card(PCI_ADD_NORMAL, rdv86_pci_read, rdv86_pci_write, d, &d->pci_slot);
    /* PCI BIOS will reconfigure BAR0..BAR2. VGA decode is enabled here
     * so an unconfigured PC BIOS can execute the option ROM. */
    (void)rdv_board_pci_write(&d->board, 4, 3u);
    d->vga_io_active = false;
    recalc_maps(d);
    timer_add(&d->engine_timer, rdv86_tick, d, 0);
    d->engine_timer_registered = true;
    timer_add(&d->native_timer, rdv86_native_poll, d, 0);
    d->native_timer_registered = true;
#ifdef RDV2X_HOST_VIDEO
    if (info->local == RDV86_GENERIC_V2200 || model->vpx_fitted) {
        const int mode = device_get_config_int("vin_source_mode");
        rdv86_video_input_select(d, mode, device_get_config_string(mode == 2 ? "vin_url" : "vin_file"),
                                 device_get_config_string("vin_ffmpeg"), device_get_config_int("vin_standard") == 1);
    }
#else
    if (d->vpx_present) {
        timer_add(&d->video_input_timer, rdv86_video_input_poll, d, 0);
        d->video_input_timer_registered = true;
        rdv86_video_input_sync(d);
    }
#endif
#ifdef RDV2X_THREADED_PIXELS
    d->board.pixel_worker = rdv_pixel_worker_create(d->seed_rom, RDV_SEED_ROM_WORDS);
    d->scanout = rdv_native_scanout_create();
    if (d->scanout)
        video_set_target_release_monitor(d->vga.svga.monitor_index, rdv86_release_native_target, d);
#endif
    rdv86_schedule_engine(d, false);
    return d;
}
static int rdv86_v2200_available(void) {
    return rom_present(rdv86_models[RDV86_GENERIC_V2200].bios_path);
}
static int rdv86_diamond_s220_available(void) {
    return rom_present(rdv86_models[RDV86_DIAMOND_S220].bios_path);
}
static void rdv86_close(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    if (!d)
        return;
    if (d->native_io_active)
        io_removehandler(d->io_base, 0x100u, native_inb, native_inw, native_inl, native_outb,
                         native_outw, native_outl, d);
    if (d->vga_io_active) {
        io_removehandler(0x03c0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL, d);
        io_removehandler(0x03a0, 0x20u, rdv86_vga_in, NULL, NULL, rdv86_vga_out, NULL, NULL, d);
    }
    timer_disable(&d->engine_timer);
    timer_disable(&d->native_timer);
    if (d->video_input_timer_registered)
        timer_disable(&d->video_input_timer);
#ifdef RDV2X_HOST_VIDEO
    if (d->video_input)
        rdv_host_video_close(d->video_input);
    free(d->vpx_field_pixels);
#endif
    /* The registered memory windows and scanout timer must not retain
     * pointers into this card after device removal. */
    mem_mapping_disable(&d->lfb);
    mem_mapping_disable(&d->mmio);
    mem_mapping_disable(&d->bios.mapping);
    if (d->irq_asserted)
        pci_clear_irq(d->pci_slot, PCI_INTA, &d->irq_asserted);
    if (d->ddc)
        ddc_close(d->ddc);
    if (d->i2c)
        i2c_gpio_close(d->i2c);
#ifdef RDV2X_THREADED_PIXELS
    if (d->scanout)
        video_set_target_release_monitor(d->vga.svga.monitor_index, NULL, NULL);
    rdv_native_scanout_destroy(d->scanout);
    rdv_pixel_worker_destroy(d->board.pixel_worker);
#endif
    rdv_board_bus_destroy(&d->board);
    rdv86_shutdown_svga(d);
    free(d->bios.rom);
    free(d->risc_rom);
#ifdef RDV86_TRACE_LEGACY_VGA
    free(d->trace_native_written);
#endif
    free(d);
}
static void rdv86_reset(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    if (!d)
        return;
    /* Clear PCI INTA before resetting state so warm resets / Ctrl-Alt-Del never
     * hang inside an orphaned interrupt storm. */
    if (d->irq_asserted) {
        pci_clear_irq(d->pci_slot, PCI_INTA, &d->irq_asserted);
        d->irq_asserted = 0u;
    }
    if (d->engine_timer_registered)
        timer_disable(&d->engine_timer);
    if (d->native_timer_registered)
        timer_disable(&d->native_timer);
    rdv86_native_drain_scanout(d);
    d->native_buffer_owned = false;
    /* Pulse SoftReset and hold RISC cleanly, flushing FIFOs, DMA, and JIT cache. */
    (void)rdv_board_native_write(&d->board, 0x48u, 1u, 1u);
    (void)rdv_board_native_write(&d->board, 0x48u, 1u, 2u);
    d->video_input_odd = false;
    rdv86_video_input_sync(d);
    (void)rdv_board_native_write(&d->board, 0x72u, 1u, 2u);
    (void)rdv_board_native_write(&d->board, 0x5cu, 1u, 4u);
    (void)rdv_board_native_write(&d->board, 0xa0u, 4u, RDV86_MEMCTL_RESET);
    d->board.native[0x71] = (uint8_t)(d->vga.svga.vram_max >> 20u);
    rdv_native_crtc_init(&d->native_crtc);
    d->board.native[0x84] = 0u;
    d->board.native[0x85] = 0x03u;
    d->board.native[0x86] = 0u;
    d->board.native[0x87] = 0u;
    d->board.native[0xc0] = 0u;
    d->board.native[0xc1] = 0u;
    d->board.native[0xc2] = 0x38u;
    d->board.native[0xc3] = 0u;
    rdv86_apply_hardware_mode(d);
    if (d->vpx_present)
        rdv_vpx3225d_reset(&d->vpx);
    rdv86_update_ddc_lines(d);
    d->dac_ramp.valid = false;
    d->core_fault_reported = false;
    d->engine_sclk_debt = 0u;
    d->native_display_active = false;
    d->legacy_display = true;
    d->vga.svga.miscout = 0x01u;
    svga_set_ramdac_type(&d->vga.svga, RAMDAC_6BIT);
    svga_set_override(&d->vga.svga, 0);
    recalc_maps(d);
    svga_recalctimings(&d->vga.svga);
    if (d->engine_timer_registered)
        rdv86_schedule_engine(d, false);
}
static void rdv86_speed_changed(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    d->engine_active_us = rdv86_engine_slice_us(&d->engine_clock);
    svga_recalctimings(&d->vga.svga);
}
static void rdv86_force_redraw(void *opaque) {
    rdv86 *d = (rdv86 *)opaque;
    /* Native scanout refreshes every frame. A host UI redraw must not move
     * the emulated beam or interrupt an in-flight line capture. */
    d->vga.svga.fullchange = d->vga.svga.monitor->mon_changeframecount;
}
#define RDV86_TIMING_CONFIG \
    {.name = "risc_dynarec", .description = "Enable RISC dynamic recompiler", .type = CONFIG_BINARY, \
     .default_int = 1}, \
    {.name = "experimental_vram_timing", .description = "Model shared VRAM timing", .type = CONFIG_BINARY, \
     .default_int = 1}, \
    {.name = "experimental_native_cache_timing", .description = "Model native RISC cache timing", \
     .type = CONFIG_BINARY | CONFIG_WARN_PERFORMANCE, .default_int = 0},

#ifdef RDV2X_HOST_VIDEO
#    ifdef _WIN32
#        define RDV86_EXEC_FILTER "Executables (*.exe)"
#    else
#        define RDV86_EXEC_FILTER "All files (*)"
#    endif
#    define RDV86_MEDIA_CONFIG \
    {.name = "vin_source_mode", .description = "Source", .type = CONFIG_SELECTION, .default_int = 0, \
     .selection = {{.description = "Disabled", .value = 0}, \
                   {.description = "Video, GIF, or still image", .value = 1}, \
                   {.description = "Network stream", .value = 2}, {.description = ""}}}, \
    {.name = "vin_file", .description = "Media file", .type = CONFIG_FNAME, .default_string = "", \
     .file_filter = "Media files (*.mp4 *.mkv *.avi *.mov *.webm *.mpg *.mpeg *.m4v *.wmv *.ts " \
                    "*.gif *.png *.jpg *.jpeg *.bmp *.webp *.tif *.tiff)"}, \
    {.name = "vin_url", .description = "Stream URL", .type = CONFIG_STRING, .default_string = ""}, \
    {.name = "vin_ffmpeg", .description = "FFmpeg executable (blank to use PATH)", \
     .type = CONFIG_FNAME, .default_string = "", .file_filter = RDV86_EXEC_FILTER}, \
    {.name = "vin_standard", .description = "Field rate", .type = CONFIG_SELECTION, .default_int = 0, \
     .selection = {{.description = "NTSC (59.94 fields/s)", .value = 0}, \
                   {.description = "PAL (50 fields/s)", .value = 1}, {.description = ""}}},
#endif

#define RDV86_COMPATIBILITY_CONFIG \
    {.name = "", .type = CONFIG_ADVANCED}, \
    {.name = "compat_unaligned_dma", .description = "Allow unaligned DMA data addresses", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_dma_reset", .description = "Keep DMA enabled across card soft reset", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_zero_dma_terminator", .description = "Accept legacy zero DMA list terminator", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_triangle_z_clear", .description = "Allow STEP Z clear in triangle mode", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_unaligned_io", .description = "Allow unaligned native control register access", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "compat_packed_palette_read", .description = "Allow packed RGB palette reads", \
     .type = CONFIG_BINARY, .default_int = 1}, \
    {.name = "experimental_multipass_z_tolerance", \
     .description = "Allow one depth step in read-only multiplicative passes", \
     .type = CONFIG_BINARY, .default_int = 1},

#define RDV86_RENDERING_CONFIG \
    {.name = "", .description = "Experimental rendering", .type = CONFIG_GROUP}, \
    {.name = "experimental_math_perspective", .description = "Mathematical perspective correction", \
     .type = CONFIG_BINARY, .default_int = 0},
static const device_config_t rdv86_v2200_config[] = {
    {.name = "", .description = "Graphics card and timing", .type = CONFIG_GROUP},
    {.name = "memory", .description = "Memory size", .type = CONFIG_SELECTION, .default_int = 4,
     .selection = {{.description = "2 MB", .value = 2}, {.description = "4 MB", .value = 4},
                   {.description = "8 MB", .value = 8}, {.description = "16 MB", .value = 16},
                   {.description = ""}}},
    RDV86_TIMING_CONFIG
    {.name = "", .description = "Video input", .type = CONFIG_GROUP},
    {.name = "vin_vpx", .description = "Enable VPX 3225D video pixel decoder",
     .type = CONFIG_BINARY, .default_int = 0},
#ifdef RDV2X_HOST_VIDEO
    RDV86_MEDIA_CONFIG
#endif
    RDV86_RENDERING_CONFIG
    RDV86_COMPATIBILITY_CONFIG
    {.name = "", .description = "", .type = CONFIG_END}};

static const device_config_t rdv86_fixed_memory_config[] = {
    {.name = "", .description = "Graphics card and timing", .type = CONFIG_GROUP},
    RDV86_TIMING_CONFIG
    RDV86_RENDERING_CONFIG
    RDV86_COMPATIBILITY_CONFIG
    {.name = "", .description = "", .type = CONFIG_END}};

static const device_config_t rdv86_thriller_config[] = {
    {.name = "bios", .description = "Memory size", .type = CONFIG_BIOS, .default_string = "4mb",
     .bios = {{.name = "4 MB", .internal_name = "4mb", .files_no = 1,
               .local = RDV86_HERCULES_4MB, .files = {RDV86_THRILLER_4MB_ROM}},
              {.name = "8 MB", .internal_name = "8mb", .files_no = 1,
               .local = RDV86_HERCULES_8MB, .files = {RDV86_THRILLER_8MB_ROM}},
              {0}}},
    {.name = "", .description = "Graphics card and timing", .type = CONFIG_GROUP},
    RDV86_TIMING_CONFIG
#ifdef RDV2X_HOST_VIDEO
    {.name = "", .description = "Video input (8 MB)", .type = CONFIG_GROUP},
    RDV86_MEDIA_CONFIG
#endif
    RDV86_RENDERING_CONFIG
    RDV86_COMPATIBILITY_CONFIG
    {.name = "", .description = "", .type = CONFIG_END}};

const device_t verite_v2200_research_device = {.name = "Rendition Verite V2200",
                                               .internal_name = "rdv2x_v2200_experimental",
                                               .flags = DEVICE_PCI | DEVICE_SOFTRESET,
                                               .local = RDV86_GENERIC_V2200,
                                               .init = rdv86_init,
                                               .close = rdv86_close,
                                               .reset = rdv86_reset,
                                               .available = rdv86_v2200_available,
                                               .speed_changed = rdv86_speed_changed,
                                               .force_redraw = rdv86_force_redraw,
                                               .config = rdv86_v2200_config};

const device_t verite_diamond_s220_device = {
    .name = "Diamond Stealth II S220",
    .internal_name = "rdv2x_stealth_ii_s220",
    .flags = DEVICE_PCI | DEVICE_SOFTRESET,
    .local = RDV86_DIAMOND_S220,
    .init = rdv86_init,
    .close = rdv86_close,
    .reset = rdv86_reset,
    .available = rdv86_diamond_s220_available,
    .speed_changed = rdv86_speed_changed,
    .force_redraw = rdv86_force_redraw,
    .config = rdv86_fixed_memory_config};

const device_t verite_hercules_thriller3d_device = {
    .name = "Hercules Thriller 3D",
    .internal_name = "rdv2x_thriller3d",
    .flags = DEVICE_PCI | DEVICE_SOFTRESET,
    .local = RDV86_HERCULES_4MB,
    .init = rdv86_init,
    .close = rdv86_close,
    .reset = rdv86_reset,
    .speed_changed = rdv86_speed_changed,
    .force_redraw = rdv86_force_redraw,
    .config = rdv86_thriller_config};
