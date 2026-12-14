/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-053, RDV-EVID-061: V2200 Â§Â§5.1-5.13, 6; PCI register/host-memory adapter.
 * Hardware timing E1: no VGA BIOS, reset-ROM, or rasterizer is synthesized.
 */
#ifndef RDV2X_BOARD_BUS_H
#define RDV2X_BOARD_BUS_H
#include "clock_profile.h"
#include "device.h"
#include "dma.h"
#include "memory_fabric.h"
#include "pci.h"
#include "pixel_registers.h"
#include "software_graphics.h"

/* Writes already issued by the x86 host but awaiting space in the 32-word
 * device input FIFO. This is a host-integration staging area, not extra
 * advertised hardware FIFO capacity. */
typedef struct rdv_host_fifo_word {
    uint32_t value;
    uint8_t offset;
} rdv_host_fifo_word;

/* RDV-EVID-216: one decoded scanline. A NULL data pointer denotes a line
 * with no active bytes. Data belongs to the caller and must not alias VRAM. */
typedef struct rdv_video_input_line {
    const uint8_t *data;
    size_t size;
    bool vertical_blank;
} rdv_video_input_line;

typedef struct rdv_board_bus {
    rdv_device device;
    rdv_fabric fabric;
    rdv_software_graphics software_graphics;
    rdv_pixel_registers pixel_state;
    rdv_dma dma;
    rdv_host_fifo_word *host_fifo;
    size_t host_fifo_head, host_fifo_count, host_fifo_capacity;
    uint64_t host_fifo_staged, host_fifo_drained;
    rdv_host_bus host;
    /* Optional host notification for successful RISC-side peripheral writes
     * and live peripheral reads (CRTC/Palette/Cursor). Bindings survive soft reset. */
    void *native_changed_user;
    void (*native_changed)(void *, unsigned, unsigned, uint32_t);
    bool (*native_read_hook)(void *, unsigned, unsigned, uint32_t *);
    /* Supply a fixed value only when repeated reads are equivalent throughout
     * the current board run, including any read side effects. */
    bool (*native_stable_read)(void *, unsigned, unsigned, uint32_t *);
    uint8_t pci_config[256];
    uint8_t native[256];
    uint32_t bars[3];
    uint32_t expansion_rom_bar;
    uint16_t interrupt_status, interrupt_enable;
    uint32_t write_intr_addr[2];
    bool write_intr_armed[2];
    bool fifo_low_above;
    /* Edge state for the V2200 IdleIntr (bit 10), including graphics drain. */
    bool chip_idle_previous;
    uint32_t memctl, memdiag, bank_select;
    /* Configurable V2200 board with all of its fitted VRAM on CS0. */
    bool v2200_fixed_vram_straps;
    bool fixed_sgram;
    bool preserve_dma_enable_on_soft_reset;
    bool strict_native_io_alignment;
    uint64_t clock;
    uint64_t dma_due;
    uint64_t dma_pace_floor;
    bool dma_due_valid;
    bool risc_reset_armed;
    bool risc_held;
    bool risc_step_active;
    uint64_t risc_step_issued;
    uint8_t flag_host_delay[3];
    rdv_result risc_tick_status;
    /* RDV-EVID-094: last observed mandatory input wait, never inferred
     * merely from an unchanged public Status register. */
    bool risc_input_stall_valid;
    uint32_t risc_input_stall_pc, risc_input_stall_ir;
    void *dynarec;
#ifdef RDV2X_THREADED_PIXELS
    struct rdv_pixel_worker *pixel_worker; /* owned by the 86Box emulation thread */
#endif
    bool dynarec_force_interpreter;
    bool dynarec_pace_dma;
    bool dynarec_paced_block_dma;
    bool dynarec_fallback_active;
    uint64_t dynarec_fallback_issued;
    bool initialized;
} rdv_board_bus;

typedef struct rdv_board_jit_profile {
    uint64_t native_retired, dispatches, cache_hits, compiled, compile_failures;
    uint64_t invalidated, self_invalidations, chains, cache_flushes, emitted_bytes;
    uint64_t input_stalls, output_stalls, interpreter_exits;
    uint64_t dma_poll_clocks, dma_scalar_clocks;
} rdv_board_jit_profile;

bool rdv_board_jit_get_profile(const rdv_board_bus *b, rdv_board_jit_profile *out);
void rdv_board_jit_configure(rdv_board_bus *b, bool force_interpreter, bool chaining,
                             bool self_loops, bool optimize_ir, unsigned block_limit);
void rdv_board_jit_flush_all(rdv_board_bus *b);
void rdv_board_jit_bind_hardware_mode(rdv_board_bus *b);
/* Select interpreter-only execution before the guest starts. */
void rdv_board_jit_disable(rdv_board_bus *b);

rdv_result rdv_board_bus_init(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes,
                              const uint8_t *risc_rom, size_t rom_bytes,
                              const rdv_fabric_profile *profile);
rdv_result rdv_board_bus_init_profile(rdv_board_bus *b, rdv_chip chip, uint8_t *vram, size_t bytes,
                                      const uint8_t *risc_rom, size_t rom_bytes,
                                      const rvux_profile *profile);
/* Bind an immutable Creative CT6240 flash image to a V1000 before its first
 * tick. The caller retains the image until the board is destroyed. This
 * mapping is independent from the separate RISC reset-vector ROM. */
rdv_result rdv_board_bind_creative_flash(rdv_board_bus *b, const uint8_t *flash, size_t flash_bytes);
void rdv_board_bus_destroy(rdv_board_bus *b);
/* Board-owned clock providers pass effective frequencies and bus geometry.
 * The scheduler does not depend on the encoding or location of the PLL. */
rdv_result rdv_board_bus_set_clocks(rdv_board_bus *b, const rdv_clock_profile *clocks,
                                    unsigned memory_bus_bytes, unsigned pci_hz);
/* Inject a complete field at a board scheduling boundary. Blanking and field
 * parity have already been decoded. Returns bytes stored and latches the
 * field-completion interrupts independently of their enable bits. */
size_t rdv_board_video_input_field(rdv_board_bus *b, bool odd,
                                   const rdv_video_input_line *lines, size_t line_count);
uint8_t rdv_board_pci_read(const rdv_board_bus *b, unsigned offset);
rdv_result rdv_board_pci_write(rdv_board_bus *b, unsigned offset, uint8_t value);
rdv_result rdv_board_native_read(rdv_board_bus *b, unsigned offset, unsigned width, uint32_t *out);
rdv_result rdv_board_native_write(rdv_board_bus *b, unsigned offset, unsigned width,
                                  uint32_t value);
/* Host bus backpressure for the input FIFO. An incoming PCI write must
 * not disappear merely because the 32-entry hardware FIFO is temporarily
 * full. Advances bounded simulated clocks and retries the same transaction;
 * reports an explicit stall rather than claiming an unaccepted write worked.
 * This is an integration scheduling policy, not measured PCI wait-state timing.
 */
rdv_result rdv_board_native_write_wait(rdv_board_bus *b, unsigned offset, unsigned width,
                                       uint32_t value, unsigned wait_clocks, unsigned *clocks_used);
/* 86Box's I/O/MMIO callbacks cannot return PCI RETRY. Stage host-issued
 * FIFO dwords in order without discarding them when device input is full.
 * While staging exists, InputFree reads zero to apply guest backpressure.
 * SoftReset discards outstanding commands as a real reset would. */
rdv_result rdv_board_host_fifo_write(rdv_board_bus *b, unsigned offset, unsigned width,
                                     uint32_t value);
size_t rdv_board_host_fifo_pending(const rdv_board_bus *b);
rdv_result rdv_board_host_vram_read(rdv_board_bus *b, uint32_t offset, unsigned width,
                                    uint32_t *out);
rdv_result rdv_board_host_vram_write(rdv_board_bus *b, uint32_t offset, unsigned width,
                                     uint32_t value);
/* PCI BAR0 16 MiB linear framebuffer aperture: unpopulated upper address bits
 * wrap modulo installed VRAM size (mirroring real V2200 SDRAM/SGRAM address
 * decoding for Windows NT/9x VRAM sizing probes), while keeping RISC/engine
 * local memory wrap_local policy independent. */
rdv_result rdv_board_host_lfb_read(rdv_board_bus *b, uint32_t offset, unsigned width,
                                   uint32_t *out);
rdv_result rdv_board_host_lfb_write(rdv_board_bus *b, uint32_t offset, unsigned width,
                                    uint32_t value);
void rdv_board_bind_host_dma(rdv_board_bus *b, rdv_host_bus bus);
/* Host scheduling hint; the VGA-only reset state has no work to execute. */
bool rdv_board_work_pending(const rdv_board_bus *b);
rdv_result rdv_board_tick(rdv_board_bus *b);
/* Equivalent to budget successive ticks, stopping at the first error.
 * Only a proven immutable empty-input ALU wait may be advanced analytically.
 * Repetitive diagnostic STALL callbacks are omitted during that wait. */
rdv_result rdv_board_run_clocks(rdv_board_bus *b, unsigned budget);
#endif
