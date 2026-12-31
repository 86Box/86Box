/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NEC uPD7220, uPD7220A and uPD72020 graphics display controllers.
 */
#ifndef EMU_86BOX_VID_UPD7220_H
#define EMU_86BOX_VID_UPD7220_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum upd7220_model_t {
    upd7220,
    upd7220a,
    upd72020
} upd7220_model_t;

enum {
    UPD7220_SR_DRDY   = 0x01,
    UPD7220_SR_FULL   = 0x02,
    UPD7220_SR_EMPTY  = 0x04,
    UPD7220_SR_DRAW   = 0x08,
    UPD7220_SR_DMA    = 0x10,
    UPD7220_SR_VSYNC  = 0x20,
    UPD7220_SR_HBLANK = 0x40,
    UPD7220_SR_LPEN   = 0x80
};

/* Per-instance board options. */
enum {
    /* DMA requests are not held off in the vertical front porch and VSYNC, so
     * flashless DMA runs in every vertical blank line. */
    UPD7220_OPT_DMA_ALL_VBLANK = 0x01,
    /* The unused high nibble of CURD byte 3 reads high on the PC-98 graphics GDC. */
    UPD7220_OPT_CURD_HIGH      = 0x02
};

typedef uint16_t (*upd7220_vram_read_cb)(void *opaque, uint32_t word_addr);
typedef void (*upd7220_vram_write_cb)(void *opaque, uint32_t word_addr, uint16_t value);
typedef void (*upd7220_timing_changed_cb)(void *opaque);
typedef void (*upd7220_signal_cb)(void *opaque, int level);

typedef struct upd7220_partition_t {
    uint32_t sad;
    uint16_t len;
    uint8_t  im;
    uint8_t  wd;
} upd7220_partition_t;

/* What the GDC puts out on one raster line of the active picture. */
typedef struct upd7220_display_line_t {
    uint32_t addr;      /* first display address */
    uint16_t words;     /* words fetched on this line, at consecutive addresses */
    uint8_t  step;      /* words in one display cycle: 1, or 2 for wide display */
    uint8_t  area;      /* display area number */
    uint8_t  row_line;  /* line in the row (0 to LR-1), for a character generator */
    uint8_t  character; /* coded character area: the cursor is put out here */
} upd7220_display_line_t;

typedef struct upd7220_figs_t {
    uint8_t  dir;
    uint8_t  type;
    uint8_t  gd;
    uint16_t dc;
    uint16_t d;
    uint16_t d1;
    uint16_t d2;
    uint16_t dm;
} upd7220_figs_t;

enum { UPD7220_ROM_SIZE = 256 };

typedef struct upd7220_sequencer_t {
    uint8_t roa;       /* control store address, zero when idle */
    uint8_t acc;
    uint8_t bus;
    uint8_t steps;     /* bound internal loops between external events */
    uint8_t dma;       /* DMOD has selected the DMA pins */
    uint8_t lanes;     /* PTNL/H loaded by FIFO strobes */
    uint8_t reading;
    uint8_t read_wait; /* wait for the memory arbiter to fill DBIN */
    uint8_t next_row;  /* character row continuation */
} upd7220_sequencer_t;

typedef struct upd7220_t {
    upd7220_model_t           model;
    void                     *opaque;
    upd7220_vram_read_cb      vram_read;
    upd7220_vram_write_cb     vram_write;
    upd7220_timing_changed_cb timing_changed;
    upd7220_signal_cb         drq_changed;
    uint32_t                  options;

    /* command/status path */
    uint8_t sr;
    uint8_t cr;
    uint8_t pr[17];
    uint8_t param_ptr;
    uint8_t command_active;

    /* 16-byte hardware FIFO, represented as a real ring */
    uint8_t fifo[16];
    int8_t  fifo_flag[16];
    uint8_t fifo_head;
    uint8_t fifo_tail;
    uint8_t fifo_count;
    uint8_t fifo_dir;
    uint8_t read_data;
    uint8_t read_ready;
    uint8_t read_clocks;

    /* parameter RAM and execution registers */
    uint8_t        ra[16];
    uint8_t        ra_display[16]; /* display areas as last latched */
    uint8_t        ra_addr;
    uint16_t       pattern;
    uint16_t       mask;
    uint16_t       wmask;         /* uPD72020 static write mask */
    uint8_t        wmask_control; /* WMASK P3 */
    uint8_t        curs_high;     /* 72020 CURS P3 bits outside the address bus */
    uint16_t       pitch;
    uint32_t       ead;
    uint32_t       lad;
    upd7220_figs_t figs;

    /* display/timing state decoded from RESET/SYNC */
    uint8_t  mode;
    uint8_t  de;
    uint8_t  master;
    uint8_t  vh;
    uint8_t  vl;
    uint8_t  field;
    uint8_t  ce;          /* accept external sync after START */
    uint8_t  resync;      /* RESET1 or BLANK1 in slave mode */
    uint8_t  draw_wait_enabled;
    uint8_t  vblank;
    uint16_t aw;
    uint16_t al;
    uint16_t hs;
    uint16_t hfp;
    uint16_t hbp;
    uint16_t vs;
    uint16_t vfp;
    uint16_t vbp;

    /* cursor/character state */
    uint8_t dc;
    uint8_t sc;
    uint8_t br;
    uint8_t ctop;
    uint8_t cbot;
    uint8_t lr;

    /* zoom */
    uint8_t disp;
    uint8_t gchr;

    /* current data-transfer mode */
    uint8_t  bitmap_mod;
    uint8_t  wg;
    uint8_t  transfer_type;
    uint32_t transfer_words_left;

    /* DMA */
    uint8_t  dma_type;
    uint8_t  dma_mod;
    uint8_t  dma_phase;
    uint8_t  dma_drq;
    uint16_t dma_data;
    uint16_t dma_row_bytes;
    uint16_t dma_row_left;
    uint32_t dma_row_ead;
    uint32_t dma_bytes_left;

    /* Light-pen qualification and uPD7220A drawing wait. */
    uint8_t  lpen_level;
    uint8_t  lpen_high_clocks;
    uint8_t  lpen_age;
    uint16_t lpen_line;
    uint32_t lpen_addr;
    uint32_t lpen_hclock;

    /* command processor busy time in 2xWCLK periods */
    uint32_t busy_clocks;
    uint8_t  pending_valid;
    uint8_t  pending_byte;
    uint8_t  pending_command;

    /* Display-memory arbiter clocked by the same 2xWCLK as execution.
     * Horizontal position starts at AW; vertical position starts at VBP.
     * Glue opts in after providing the board's sync source. */
    uint8_t  bus_timing_enabled;
    uint8_t  bus_waiting;
    uint8_t  row_waiting;
    uint8_t  host_bus_requested;
    uint32_t bus_hclock;
    uint16_t bus_line;

    /* Incremental memory execution. The command processor waits while this
     * engine runs, leaving the input FIFO available to the host. */
    uint8_t  work_kind;
    uint8_t  work_dir;
    uint16_t work_data;
    uint32_t work_index;
    uint32_t work_row;
    int32_t  work_error;
    uint16_t work_arc_d1;
    uint16_t work_arc_d2;

    uint16_t            dbin; /* VRAM input latch, retained between commands */
    upd7220_sequencer_t seq;
    /* Keep the control store across reset. A zero entry word selects the
     * high-level command processor. Must remain last. */
    uint16_t control[UPD7220_ROM_SIZE / 2];
} upd7220_t;

void upd7220_init(upd7220_t *gdc, upd7220_model_t model, void *opaque,
                  upd7220_vram_read_cb rd, upd7220_vram_write_cb wr);
void upd7220_reset(upd7220_t *gdc);
/* UPD7220_OPT_* bits. They survive upd7220_reset(). */
void upd7220_set_options(upd7220_t *gdc, unsigned options);

/* Install the verified 128 x 14-bit ROM after init/reset. Failure leaves
 * the control store intact. Pass NULL and zero for high-level emulation. */
bool upd7220_set_microcode(upd7220_t *gdc, const uint8_t *rom, size_t size);

/* offset 0 = parameter/status; offset 1 = command/FIFO data */
void    upd7220_write(upd7220_t *gdc, unsigned offset, uint8_t data);
uint8_t upd7220_read(upd7220_t *gdc, unsigned offset);

/* DMA acknowledge side of DMAW/DMAR. */
void    upd7220_dack_write(upd7220_t *gdc, uint8_t data);
uint8_t upd7220_dack_read(upd7220_t *gdc);

void upd7220_lpen(upd7220_t *gdc, int level, uint32_t current_word_addr);
void upd7220_set_retrace(upd7220_t *gdc, int hblank, int vsync, int vblank);
/* BLANK output pin, independent of the status register's HBLANK bit. */
int  upd7220_blank_active(const upd7220_t *gdc);
void upd7220_advance(upd7220_t *gdc, uint32_t two_x_wclk_periods);
/* Zero when idle, waiting for the host to drain read data, or suspended by
 * LPEN/DW. Includes data-register refills and active DMA gating edges. */
uint32_t upd7220_next_event(const upd7220_t *gdc);
void     upd7220_enable_bus_timing(upd7220_t *gdc, int enabled);
void     upd7220_set_bus_position(upd7220_t *gdc, uint32_t hclock,
                                  uint16_t line);
/* External memory arbiter: finish a granted GDC RMW, hold subsequent
 * memory work, then find a host cycle outside refresh. The board, rather
 * than the GDC's flashless bit, owns CPU/display fetch arbitration. */
uint32_t upd7220_host_bus_begin(upd7220_t *gdc);
uint32_t upd7220_host_bus_wait(const upd7220_t *gdc, uint32_t clocks);
void     upd7220_host_bus_end(upd7220_t *gdc);

void upd7220_get_graphics_partition(const upd7220_t *gdc, unsigned index,
                                    upd7220_partition_t *out);
void upd7220_get_text_partition(const upd7220_t *gdc, unsigned index,
                                upd7220_partition_t *out);

/* The chip reads a display area's parameters from PRAM once, shortly before it
 * needs them: area 0 before the vertical back porch, a later area when the one
 * above it ends (Design Manual 4.24.16). A front end that wants this calls
 * upd7220_latch_partitions() with the areas (bit n = area n) at those times,
 * after advancing the GDC, and then uses the functions below. */
void upd7220_latch_partitions(upd7220_t *gdc, unsigned areas);
void upd7220_get_latched_graphics_partition(const upd7220_t *gdc, unsigned index,
                                            upd7220_partition_t *out);
void upd7220_get_latched_text_partition(const upd7220_t *gdc, unsigned index,
                                        upd7220_partition_t *out);
/* Resolve a non-interlaced raster line, counted from the first active line,
 * with the latched areas. Returns 0 when no area covers it. addr keeps bit 0
 * of SAD in wide display; whether it is decoded is up to the board. */
int upd7220_get_display_line(const upd7220_t *gdc, unsigned line,
                             upd7220_display_line_t *out);
/* Cursor signal for the word at addr on that line; frame counts vertical
 * syncs. In wide display ask for both words of a display cycle. */
int upd7220_cursor_visible(const upd7220_t *gdc, const upd7220_display_line_t *line,
                           uint32_t addr, uint32_t frame);

#ifdef __cplusplus
}
#endif
#endif
