/* PC-9801 planar graphics, GRCG, EGC and font-window core. */
#ifndef EMU_86BOX_VID_PC98_H
#define EMU_86BOX_VID_PC98_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <86box/vid_upd7220.h>
#include <86box/pc98_rom.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PC98_GVRAM_PAGES     2u
#define PC98_GVRAM_PLANES    4u
#define PC98_GVRAM_WORDS     0x4000u
#define PC98_IPL_WINDOW_SIZE 0x18000u
#define PC98_IPL_REGION_SIZE 0x30000u
/* Backward source compatibility: the visible CPU IPL window is 96 KiB. */
#define PC98_IPL_ROM_SIZE      PC98_IPL_WINDOW_SIZE
#define PC98_FONT_DUMP_SIZE    0x46800u
#define PC98_RAW_KANJI_SIZE    0x80000u
#define PC98_FONT_ADDRESS_SIZE 0x100000u
#define PC98_BACKUP_RAM_SIZE   0x2000u

enum pc98_plane {
    PC98_PLANE_B = 0,
    PC98_PLANE_R = 1,
    PC98_PLANE_G = 2,
    PC98_PLANE_E = 3
};

typedef struct pc98_grcg_t {
    uint8_t mode;
    uint8_t tile[4];
    uint8_t tile_index;
} pc98_grcg_t;

typedef struct pc98_egc_t {
    uint16_t regs[8]; /* 4A0,4A2,...4AE */
    uint16_t pat[4];
    uint16_t fg[4]; /* physical foreground latches, also GRCG tiles */
    uint16_t bg[4];
    uint16_t src[4];
    uint16_t leftover[4];
    uint16_t mask;
    uint16_t cpu_data; /* NEC CPU-source readback latch */
    int32_t  count;
    uint8_t  first;
    uint8_t  start;
    uint8_t  loaded;
} pc98_egc_t;

typedef struct pc98_video_t {
    upd7220_t text_gdc;
    upd7220_t graph_gdc;

    uint16_t gvram[PC98_GVRAM_PAGES][PC98_GVRAM_PLANES][PC98_GVRAM_WORDS];
    uint16_t tvram[0x2000];
    uint8_t  ext_gvram[0x80000];

    pc98_grcg_t grcg;
    pc98_egc_t  egc;
    uint8_t     egc_enabled;

    uint8_t cpu_page;
    uint8_t display_page;
    uint8_t graph_clock_fast; /* Board SW2-8 clock latch, retained on reset. */

    uint16_t font_addr;
    uint8_t  font_line;
    uint8_t  font_lr;
    uint8_t  kac;

    uint8_t palette[4]; /* packed digital palette registers A8h through AEh */
    uint8_t palette_index;
    uint8_t analog_palette[16][3]; /* indexed RGB, 4 bits per component */
    uint8_t pegc_palette_index;
    uint8_t pegc_palette[256][3]; /* indexed RGB, 8 bits per component */
    bool    has_pegc;
    bool    pegc_palette_active;
    bool    pegc_packed_mode;
    bool    pegc_linear_enabled;
    uint8_t pegc_bank[2];
    uint8_t pegc_regs[0x20];
    uint8_t pegc_pattern[32];
    uint8_t pegc_pattern_mask;
    uint16_t pegc_remain;
    bool    pegc_first_r;
    bool    pegc_first_w;
    uint8_t pegc_shift_cnt;
    uint8_t pegc_latch_width;
    uint8_t pegc_shift_buf[64];
    uint8_t ext2_ff;
    uint8_t display_freq;
    uint8_t txt_scroll[6];
    uint8_t memsw[16]; /* A3FE2-A3FFF memory-switch bytes */
    uint8_t video_ff[8];
    uint8_t ex_video_ff[0x80];
    uint8_t gfx_ff;
    uint8_t border_color;     /* 006Ch border/overscan color */
    uint8_t mon_freq_6e;      /* 006Eh 15/24 kHz select (VX/DA) */
    uint8_t ext_attr_ff[0x20];/* 006Eh extended attribute F/Fs (Ap2/BX4/Xe10) */
    uint8_t ruled_line_color; /* 00A7h ruled-line color (Ap2/BX4/Xe10) */
    uint8_t dpms_ctrl;        /* 09A2h DPMS HSYNC/VSYNC mask (Ap2/BX4/Xe10) */

    uint8_t *ipl_rom; /* optional, owned by caller unless load helper used */
    size_t   ipl_size;
    uint8_t *font_rom; /* allocated as 0x100000 Kanji/CG address space */
    size_t   font_dump_size;
    uint8_t *backup_ram; /* Optional battery-backed CG banks, owned by the board. */
    bool     backup_ram_dirty;
    bool     cg_backup_select; /* Board line: 56xx/57xx host accesses reach backup_ram. */
    uint8_t  owns_ipl;
    uint8_t  owns_font;
    int      ems_selected;

    pc98_model_t model;
} pc98_video_t;

void pc98_video_init(pc98_video_t *v);
void pc98_video_destroy(pc98_video_t *v);
void pc98_video_reset(pc98_video_t *v);

/* ROM hooks. These load user-supplied dumps; no ROM images are embedded. */
int pc98_video_load_ipl(pc98_video_t *v, const char *path);
int pc98_video_load_font(pc98_video_t *v, const char *path);
/* Install a T98Tools-style 0x46800-byte FONT.ROM dump into the native
 * 1 MiB PC-98 Kanji/CG address space used by the A4000h window. */
int pc98_video_install_font_dump(pc98_video_t *v, const uint8_t *dump, size_t size);
/* Install FONT.ROM together with MAME's assembled 0x80000-byte raw Kanji
 * region (24256c-x01.bin through x04).  The raw ROMs provide JIS symbol,
 * hiragana and katakana rows that are not present in FONT.ROM alone. */
int pc98_video_install_font_set(pc98_video_t *v, const uint8_t *dump, size_t size,
                                const uint8_t *raw_kanji, size_t raw_size);

/* PC-98 video I/O subset: 70-7f, a0-af and 4a0-4af. */
uint8_t  pc98_video_in8(pc98_video_t *v, uint16_t port);
void     pc98_video_out8(pc98_video_t *v, uint16_t port, uint8_t data);
uint16_t pc98_video_in16(pc98_video_t *v, uint16_t port);
void     pc98_video_out16(pc98_video_t *v, uint16_t port, uint16_t data);

static inline uint8_t
pc98_video_digital_color(const pc98_video_t *v, unsigned pen)
{
    /* A8h, AAh, ACh, AEh hold pens 3/7, 1/5, 2/6 and 0/4, respectively.
     * Pens 0-3 use the upper nibble and pens 4-7 use the lower nibble. */
    static const uint8_t reg_for_pen[4] = { 3, 1, 2, 0 };
    const unsigned shift = (pen & 4u) ? 0u : 4u;
    return (v->palette[reg_for_pen[pen & 3u]] >> shift) & 7u;
}

static inline uint16_t
pc98_text_kanji_code(uint16_t tw)
{
    return (uint16_t) (((tw & 0x7fu) << 8) | ((tw >> 8) & 0x7fu));
}

static inline uint8_t
pc98_text_glyph_row(const pc98_video_t *v, uint16_t tw, unsigned line, unsigned right, unsigned lr)
{
    if (tw & 0xff00u) {
        const uint16_t code = pc98_text_kanji_code(tw);
        /* Kanji row zero is blank. Its addresses overlap the ANK banks
         * in font_rom, so neither half may fetch an ANK glyph here. */
        if (code < 0x100u)
            return 0;
        return v->font_rom[((uint32_t) code << 5) + ((line & 15u) << 1) + (right & 1u)];
    }

    /* FONTSEL=0 doubles 8x8 scanlines vertically when LR >= 16. */
    if (v->video_ff[3])
        return v->font_rom[0x800u + tw * 16u + (line & 15u)];
    return v->font_rom[tw * 8u + ((lr >= 16u) ? ((line >> 1) & 7u) : (line & 7u))];
}

/* Planar GVRAM access through GRCG/EGC. word_off is 0..0x3fff. */
uint16_t pc98_gvram_read16(pc98_video_t *v, unsigned plane, uint16_t word_off, uint16_t mem_mask);
void     pc98_gvram_write16(pc98_video_t *v, unsigned plane, uint16_t word_off, uint16_t data, uint16_t mem_mask);
uint8_t  pc98_gvram_read8(pc98_video_t *v, unsigned plane, uint16_t byte_off);
void     pc98_gvram_write8(pc98_video_t *v, unsigned plane, uint16_t byte_off, uint8_t data);

/* PEGC MMIO (E0000h..E7FFFh, off = 0..0x7fff) and banked VRAM (A8000h..BFFFFh, off = 0..0x17fff). */
uint8_t  pc98_pegc_mmio_read8(pc98_video_t *v, uint32_t off);
uint16_t pc98_pegc_mmio_read16(pc98_video_t *v, uint32_t off);
uint32_t pc98_pegc_mmio_read32(pc98_video_t *v, uint32_t off);
void     pc98_pegc_mmio_write8(pc98_video_t *v, uint32_t off, uint8_t val);
void     pc98_pegc_mmio_write16(pc98_video_t *v, uint32_t off, uint16_t val);
void     pc98_pegc_mmio_write32(pc98_video_t *v, uint32_t off, uint32_t val);
uint8_t  pc98_pegc_vram_read8(pc98_video_t *v, uint32_t off);
uint16_t pc98_pegc_vram_read16(pc98_video_t *v, uint32_t off);
uint32_t pc98_pegc_vram_read32(pc98_video_t *v, uint32_t off);
void     pc98_pegc_vram_write8(pc98_video_t *v, uint32_t off, uint8_t val);
void     pc98_pegc_vram_write16(pc98_video_t *v, uint32_t off, uint16_t val);
void     pc98_pegc_vram_write32(pc98_video_t *v, uint32_t off, uint32_t val);
uint8_t  pc98_video_ext2_ff_in(const pc98_video_t *v);
void     pc98_video_ext2_ff_out(pc98_video_t *v, uint8_t data);

/* Helpers exposed for unit testing and a future 86Box memory-map wrapper. */
uint16_t pc98_egc_rop(uint8_t truth, uint16_t src, uint16_t pat, uint16_t dst);
enum { PC98_VRAM_READ  = 1,
       PC98_VRAM_WRITE = 2 };
unsigned pc98_gvram_access_phases(const pc98_video_t *v, int write);
void     pc98_gvram_capture(const pc98_video_t *v, uint16_t off, uint16_t before[4]);
void     pc98_gvram_write16_latched(pc98_video_t *v, unsigned plane, uint16_t off,
                                    uint16_t data, uint16_t mem_mask,
                                    const uint16_t before[4]);
uint32_t pc98_font_window_offset(const pc98_video_t *v);
uint8_t  pc98_cg_window_read(const pc98_video_t *v, uint32_t window_off);
void     pc98_cg_window_write(pc98_video_t *v, uint32_t window_off, uint8_t data);

/* The active display's text screen, for the automation socket: see vid_pc98.c.
   chars and attrs are max_rows rows of max_cols bytes. */
int pc98_video_text_screen(uint8_t *chars, uint8_t *attrs, int max_cols, int max_rows,
                           int *cols, int *rows, int *cur_row, int *cur_col);

#ifdef EMU_DEVICE_H
extern const device_t pc9801_video_device;
extern const device_t pc9821ap2_video_device;
extern const device_t pc9821an_video_device;
extern const device_t pc9801bx4_video_device;
extern const device_t pc9821xe10_video_device;
extern const device_t pc9801da_video_device;
extern int            pc9801_video_firmware_available(void);
/* The character generator as the PC-98 addresses it, for devices that print
   its characters, or NULL if its ROMs are not there. The caller frees it. */
extern uint8_t       *pc9801_video_load_font_rom(void);
extern int            pc9801_video_firmware_available_for_model(pc98_model_t model);
pc98_video_t         *pc9801_video_get_core(void *priv);
pc98_model_t          pc9801_video_get_model(void *priv);
/* Persist and apply Ap2 memory-switch changes after SETUP/reset. */
void pc9801_video_memsw_commit(void *priv);
/* Any write at motherboard port 64h rearms the next CRTV interrupt. */
void pc9801_video_vrtc_reset(void *priv);
/* Port 09A8h scan-rate select: bit 0 set for 31.47 kHz, clear for 24.83 kHz. */
void pc9801_video_set_display_freq(void *priv, uint8_t freq);
void pc9801_video_set_cg_backup(void *priv, int select);
#endif

#ifdef __cplusplus
}
#endif
#endif
