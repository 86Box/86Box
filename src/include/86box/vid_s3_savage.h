/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          S3 Savage4 emulation: shared definitions between the core
 *          (vid_s3_savage.c), the 2D/3D engine (vid_s3_savage_engine.c)
 *          and the streams processor.
 *
 * Authors: Felipe Andrade Allemand Borges
 *
 *          Copyright 2026 Felipe Andrade Allemand Borges.
 */
#ifndef VIDEO_S3_SAVAGE_H
#define VIDEO_S3_SAVAGE_H

#define SAVAGE_BCI_QUEUE 0x40000 /* dwords */

/* Savage4 tiled surfaces (16 and 32 bpp): 2 KB tiles of 64x16 (16 bpp) or
   32x16 (32 bpp) pixels, each made of 4x8-pixel subtiles stored row-major,
   with the tiles of a surface stored row after row. The same layout serves
   the screen, the 3D destination and Z buffers and textures (Mesa
   savagetex.c, tileInfo_s3d_s4), so every unit addresses it the same way. */
/* Reference form, for depths without tiles and negative coordinates. */
static inline uint32_t
savage_tile_offset_slow(int x, int y, int bpb, uint32_t tiles_per_row)
{
    int      tw   = 128 / bpb;
    int      win  = tw >> 2;
    int      xx   = x % tw;
    int      yy   = y & 15;
    uint32_t tile = ((uint32_t) (y >> 4) * tiles_per_row) + (uint32_t) (x / tw);
    uint32_t sub  = (uint32_t) ((yy >> 3) * win + (xx >> 2));

    return (tile << 11) + sub * (uint32_t) (32 * bpb) + (uint32_t) ((yy & 7) * 4 * bpb) + (uint32_t) ((xx & 3) * bpb);
}

/* The tiled depths have power-of-two tile widths (64 or 32 pixels), so the
   tile, subtile and pixel positions come from shifts and masks. This runs
   for every pixel that the display, the engines and the tiled apertures
   touch. */
static inline uint32_t
savage_tile_offset(int x, int y, int bpb, uint32_t tiles_per_row)
{
    if (((bpb == 2) || (bpb == 4)) && (x >= 0) && (y >= 0)) {
        int      sh   = (bpb == 4) ? 2 : 1; /* log2 bytes per pixel */
        int      tws  = 7 - sh;             /* log2 tile width */
        uint32_t ux   = (uint32_t) x;
        uint32_t uy   = (uint32_t) y;
        uint32_t xx   = ux & ((1u << tws) - 1);
        uint32_t yy   = uy & 15;
        uint32_t tile = ((uy >> 4) * tiles_per_row) + (ux >> tws);
        uint32_t sub  = ((yy >> 3) << (tws - 2)) + (xx >> 2);

        return (tile << 11) + (sub << (5 + sh)) + ((yy & 7) << (2 + sh)) + ((xx & 3) << sh);
    }

    return savage_tile_offset_slow(x, y, bpb, tiles_per_row);
}

/* Tiles per row of a surface pitch_px pixels wide. */
static inline uint32_t
savage_tiles_per_row(uint32_t pitch_px, int bpb)
{
    if (bpb == 2)
        return (pitch_px + 63) >> 6;
    if (bpb == 4)
        return (pitch_px + 31) >> 5;
    return (pitch_px + (128 / bpb) - 1) / (128 / bpb);
}

/* Layout of a tiled surface aperture, worked out when MM48C40-MM48C50 or
   MM850C change (s3_savage_aperture_update()). */
typedef struct savage_aperture_t {
    int      bpb;         /* 2 or 4; 0 = the aperture is linear */
    int      pitch_shift; /* log2 of the aperture pitch in bytes */
    uint32_t base;
    uint32_t tpr;         /* tiles per row */
} savage_aperture_t;

typedef struct savage_bd_t {
    uint32_t offset;
    uint32_t stride; /* pixels */
    int      bpp;    /* bits */
    int      tile;   /* 0 linear, 2 16bpp tiles, 3 32bpp tiles */
    /* Derived by bd_decode(). */
    int      bpb;    /* address step per pixel, in bytes */
    int      acc;    /* bytes read or written per pixel */
    int      tiled;  /* tiled addressing in use */
    uint32_t tpr;    /* tiles per row */
} savage_bd_t;

typedef struct savage_s3d_t {
    uint32_t regs[256];   /* BCI register file (3D state, indices 0x00-0xff) */
    uint32_t vtx_buf;     /* vertex buffer base (reg 0x3e) */
    float    vtx[3][16];  /* triangle setup: x y z w b g r a sb sg sr fog u0 v0 u1 v1 */
    int      nverts;
    int      prim_type;
    int      prim_first;
    int      prim_count;
    uint32_t prim_cmd;
    int      prim_skip;
    int      vtx_size;    /* dwords per vertex of the current primitive */
    int      prim_idx;    /* vertices received for the current primitive */
    int      vtx_dw;      /* dwords received for the current vertex */
    uint32_t vtx_raw[16];
    int      indexed;
    float    strip[3][16];
    int      strip_i[3];
    uint32_t vb_page;
    const uint8_t *vb_ptr;
    void    *raster;       /* render context: decoded 3D state slots, triangle queue, thread */
    int      raster_valid;
    uint16_t pal_raw[256]; /* on-chip 256-entry texture palette SRAM */
    int      pal_loaded;
    int      pal_dirty;
} savage_s3d_t;

typedef struct savage_engine_t {
    /* Bitmap descriptors (MM8168-MM817C). */
    uint32_t gbd_lo, gbd_hi;
    uint32_t pbd_lo, pbd_hi;
    uint32_t sbd_lo, sbd_hi;

    uint32_t write_mask;
    uint32_t read_mask;

    /* Current clip rectangle (BCI_CMD_CLIP_NEW). */
    int clip_l, clip_t, clip_r, clip_b;

    uint32_t event_tag;   /* 3D tag (low 16 bits of status word 1) */
    uint32_t event_tag2d; /* 2D tag, UPDATE_EVENT_TAG with bit 22 (high 16 bits) */

    /* BCI parser. */
    int      state;
    uint32_t cmd;
    uint32_t hdr[24];
    int      hdr_n;
    int      hdr_need;
    uint32_t data_left;  /* host data dwords still expected */
    int      setreg_idx;
    int      setreg_left;
    int      cont;     /* continuation of the last rectangle command */
    int      cont_ok;
    uint32_t last_cmd;

    /* Decoded rectangle in progress (host data). */
    savage_bd_t dst, src, pat;
    uint32_t    fg, bg;
    int         cl, ct, cr, cb; /* effective clip */
    int         dx, dy, w, h, sx, sy, px, py;
    int         cur_x, cur_y; /* host data position */
    int         row_bits;     /* bits consumed in current row */
    int         row_px;
    uint32_t    mono_pat[2];
    uint32_t    color_pat[64];
    int         color_pat_n;
    uint32_t    pending_bytes; /* color host data byte accumulator */
    int         pending_n;
    uint8_t     pending[8];

    /* Per-command pixel pipeline state, set by engine_prepare(). */
    int      rop;
    int      pat_kind;   /* PK_* in the engine */
    int      pat_transp; /* transparent mono pattern */
    uint32_t pmask;      /* destination pixel mask */
    uint32_t wmask;      /* write mask within the pixel */
    int      need_d;     /* the ROP or the write mask keeps destination bits */

    uint64_t ops; /* statistics */

    /* Commands held back behind a page flip until the next vertical blank. */
    uint32_t *queue;
    uint32_t  q_head, q_tail;
    int       draining;
} savage_engine_t;

/* Legacy 8514/Trio-compatible graphics engine (packed MMIO 8100h-816Fh,
   I/O ports 82E8h-EEE8h, pixel transfer at MMIO 0000h-7FFFh / E2E8h). */
typedef struct savage_legacy_t {
    uint16_t cur_x, cur_y, cur_x2, cur_y2;
    int32_t  poly_x1, poly_x2; /* polygon edge positions, 16.16 */
    int16_t  desty_axstp, destx_distp, desty_axstp2, destx_distp2;
    int16_t  err_term, err_term2;
    uint16_t maj_axis_pcnt, maj_axis_pcnt2;
    uint16_t cmd, cmd2;
    uint16_t short_stroke;
    uint32_t bkgd_color, frgd_color;
    uint32_t wrt_mask, rd_mask, color_cmp;
    uint8_t  bkgd_mix, frgd_mix;
    uint16_t multifunc[16];
    uint16_t ropmix;
    uint16_t pat_x, pat_y;
    uint32_t pat_bg, pat_fg;

    /* Operation in progress (waiting for CPU data). */
    int      busy;
    int      cx, cy, dx, dy, sx, sy;
    int      err;
    uint32_t pattern_base;

    uint64_t ops;
} savage_legacy_t;

typedef struct savage_streams_t {
    /* Working registers (active on the current scanout). */
    uint32_t pri_ctrl;       /* MM8180 */
    uint32_t chroma_ctrl;    /* MM8184 */
    uint32_t genlock_ctrl;   /* MM8188 */
    uint32_t sec_ctrl;       /* MM8190 */
    uint32_t chroma_upper;   /* MM8194 */
    uint32_t sec_hscale;     /* MM8198 */
    uint32_t color_adjust;   /* MM819C */
    uint32_t blend_ctrl;     /* MM81A0 */
    uint32_t pri_fb0;        /* MM81C0 */
    uint32_t pri_fb1;        /* MM81C4 */
    uint32_t pri_stride;     /* MM81C8 */
    uint32_t buffer_ctrl;    /* MM81CC */
    uint32_t sec_fb0;        /* MM81D0 */
    uint32_t sec_fb1;        /* MM81D4 */
    uint32_t sec_stride;     /* MM81D8 */
    uint32_t sec_vscale;     /* MM81E0 */
    uint32_t sec_vinit;      /* MM81E4 */
    uint32_t sec_src_lines;  /* MM81E8 */
    uint32_t fifo_ctrl;      /* MM81EC */
    uint32_t pri_start;      /* MM81F0 */
    uint32_t pri_size;       /* MM81F4 */
    uint32_t sec_start;      /* MM81F8 */
    uint32_t sec_size;       /* MM81FC */
    uint32_t pri_fifo_mon0;  /* MM8200 */
    uint32_t sec_fifo_mon0;  /* MM8204 */
    uint32_t sec_cb_addr;    /* MM8208 */
    uint32_t sec_cr_addr;    /* MM820C */
    uint32_t pri_fifo_mon1;  /* MM8210 */
    uint32_t sec_fifo_mon1;  /* MM8214 */
    uint32_t sec_cbcr_stride;/* MM8218 */
    uint32_t pri_fbsize;     /* MM8300 */
    uint32_t sec_fbsize;     /* MM8304 */
    uint32_t sec_fb2;        /* MM8308 */

    /* Shadow registers latched at VSYNC (gated by CR66 bits 4/5 and CR51 bit 7). */
    uint32_t sh_pri_fb0, sh_pri_fb1;
    uint32_t sh_sec_ctrl, sh_sec_hscale, sh_blend_ctrl;
    uint32_t sh_sec_fb0, sh_sec_fb1, sh_sec_fb2, sh_sec_stride;
    uint32_t sh_sec_vscale, sh_sec_vinit, sh_sec_src_lines;
    uint32_t sh_sec_cb_addr, sh_sec_cr_addr, sh_sec_cbcr_stride, sh_sec_fbsize;
    int      pri_dirty, sec_dirty, blend_mode_dirty;
    int      erl_pri_pending, erl_sec_pending;

    uint32_t regs[0x30]; /* raw 0x8180-0x8218 (0x00..0x26), 0x8300-0x830c (0x28..0x2b) */

    int sec_x, sec_y, sec_w, sec_h;
    int sec_src_w;
    int sdif;

    int      flip_pending;
    uint32_t flip_pri_fb0, flip_pri_fb1;
} savage_streams_t;

/* Progress of the 3D render thread: triangles queued (tail) and drawn
   (head), each on its own cache line, written by one thread and read by the
   other. Kept out of savage_s3d_t (which a 3D reset clears) and shared so
   the CPU paths can tell, without a call, whether any 3D work is pending. */
typedef struct savage_rq_t {
    ATOMIC_INT head;
    char       pad0[128 - sizeof(ATOMIC_INT)];
    ATOMIC_INT tail;
    char       pad1[128 - sizeof(ATOMIC_INT)];
} savage_rq_t;

typedef struct savage_t {
    svga_t        svga;
    rom_t         bios_rom;
    mem_mapping_t linear_mapping; /* BAR 1, first 32 MB: linear frame buffer */
    mem_mapping_t tiled_mapping;  /* BAR 1, the next 80 MB: tiled apertures */
    mem_mapping_t mmio_mapping;

    uint8_t pci_regs[256];
    uint8_t pci_slot;
    uint8_t irq_state;
    int     is_agp;

    uint8_t id_high, id_low, revision;
    int     memory_size;
    uint32_t vram_mask;

    uint32_t mmio_base;
    uint32_t linear_base;

    uint8_t vga_enable;

    uint32_t hwc_fg_col, hwc_bg_col;
    int      hwc_fg_pos, hwc_bg_pos;
    int      hwc_fg_n, hwc_bg_n;

    uint8_t serialport;     /* CRA0 / MMFF20: flat panel I2C bus */
    uint8_t serialport2;    /* CRB1: DDC2 monitor bus */
    void   *i2c, *ddc;
    void   *i2c_fp;

    uint32_t subsys_stat, subsys_cntl;
    uint32_t advfunc_cntl;
    uint32_t reg_8134;
    uint8_t  vblank_count;
    uint32_t old2d[16];
    uint32_t shadow_status, bci_threshold, cob_ctrl, bci_ctrl;
    /* Refreshes the shadow status while queued 3D work retires event tags. */
    pc_timer_t shadow_timer;
    uint32_t   shadow_last[2];
    /* Screen-sourced rectangles queued behind the triangles, run by the
       first render thread (see s3_savage_engine_exec_deferred()): a ring
       of engine state snapshots, each in use until its job is done. */
#define SAVAGE_DEF_MAX 64
    savage_engine_t def_eng[SAVAGE_DEF_MAX];
    int             def_job[SAVAGE_DEF_MAX];
    uint8_t         def_used[SAVAGE_DEF_MAX];
    int             def_wr; /* queued, monotonic */
    /* A page flip to a tiled surface: the triangles queued before it are
       waited for when its scanout starts, not at vertical blank. */
    int             flip_sync_pending;
    int             flip_sync_job;
    uint32_t tiled_surf[5];
    savage_aperture_t aper[5];
    uint32_t gx_regs[0x400];

    int      disp_tile_bpb;   /* tiled scanout: bytes per pixel (2/4), 0 = linear */
    uint32_t disp_tile_width; /* tiled scanout: tiles per row */
    int      disp_tile_dblx;  /* tiled scanout: each pixel drawn twice */

    /* Display geometry last passed to the monitor (forced resizes). */
    int      last_hdisp, last_dispend, last_ovx, last_ovy;

    savage_rq_t *rq; /* 3D queue progress, NULL without a render thread */

    int      legacy_io;

    uint32_t bci_word;
    uint8_t  bci_byte[4];

    savage_engine_t  eng;
    savage_legacy_t  leg;
    savage_s3d_t     s3d;
    savage_streams_t streams;
} savage_t;

/* Core. */
extern void s3_savage_update_irqs(savage_t *dev);
extern void s3_savage_update_display_start(savage_t *dev);

/* Engine (vid_s3_savage_engine.c). */
extern void     s3_savage_engine_init(savage_t *dev);
extern void     s3_savage_engine_close(savage_t *dev);
extern void     s3_savage_engine_reset(savage_t *dev);
extern void     s3_savage_bci_write(savage_t *dev, uint32_t val);
extern void     s3_savage_engine_vblank(savage_t *dev);
extern int      s3_savage_engine_busy(savage_t *dev);
extern void     s3_savage_update_shadow(savage_t *dev);
extern uint32_t s3_savage_status_word1(savage_t *dev);
extern void     s3_savage_aperture_update(savage_t *dev);

/* Legacy engine (vid_s3_savage_legacy.c). */
extern void     s3_savage_legacy_reset(savage_t *dev);
extern void     s3_savage_legacy_write(savage_t *dev, uint32_t addr, uint32_t val, int len);
extern uint32_t s3_savage_legacy_read(savage_t *dev, uint32_t addr, int len);
extern void     s3_savage_legacy_pixtrans(savage_t *dev, uint32_t val, int len);
extern uint32_t s3_savage_legacy_pixtrans_read(savage_t *dev, int len);
extern void     s3_savage_legacy_io_set(savage_t *dev, int enable);

/* 3D engine (vid_s3_savage_3d.c). */
extern void s3_savage_3d_init(savage_t *dev);
extern void s3_savage_3d_close(savage_t *dev);
extern void s3_savage_3d_reset(savage_t *dev);
extern void s3_savage_3d_reg_write(savage_t *dev, int idx, uint32_t old, uint32_t val);
extern void s3_savage_3d_wait_idle(savage_t *dev);
extern int  s3_savage_3d_busy(savage_t *dev);
extern int  s3_savage_3d_queue_tag(savage_t *dev, uint32_t tag, int is_2d);
extern int  s3_savage_3d_queue_marker(savage_t *dev, int idx, const uint32_t *lo, const uint32_t *hi, const int *wr, int n);
extern void s3_savage_engine_exec_deferred(savage_t *dev, int idx);
extern int  s3_savage_3d_tail(savage_t *dev);
extern void s3_savage_3d_wait_job(savage_t *dev, int job);
extern void s3_savage_3d_invalidate_tex(savage_t *dev);
extern void s3_savage_3d_prim_begin(savage_t *dev, uint32_t cmd);
extern int  s3_savage_3d_vertex_dword(savage_t *dev, uint32_t val);
extern void s3_savage_3d_index(savage_t *dev, uint32_t idx);

/* Streams processor. */
extern uint32_t s3_savage_streams_read(savage_t *dev, uint32_t addr);
extern void     s3_savage_streams_write(savage_t *dev, uint32_t addr, uint32_t val);
extern void     s3_savage_streams_write_ex(savage_t *dev, uint32_t addr, uint32_t val, int from_bci);
extern void     s3_savage_streams_vblank(savage_t *dev);
extern void     s3_savage_streams_reset(savage_t *dev);
extern uint32_t s3_savage_primary_addr(const savage_t *dev);
extern void     s3_savage_overlay_recalc(savage_t *dev);
extern void     s3_savage_overlay_draw(svga_t *svga, int displine);

/* Whether the render thread still has triangles to draw. */
static inline int
s3_savage_3d_pending(const savage_t *dev)
{
    const savage_rq_t *rq = dev->rq;

    return rq && (rq->head != rq->tail);
}

/* CPU access to video memory: finish queued 3D work first (the 2D engine
   runs synchronously with the BCI writes). Without pending work this costs
   a compare, no call. */
static inline void
s3_savage_engine_sync(savage_t *dev)
{
    if (s3_savage_3d_pending(dev))
        s3_savage_3d_wait_idle(dev);
}

/* The latest queued job, not yet done, that may write video memory
   [a, a + len) or, for a write, also read it: returns 0 if there is none. */
extern int  s3_savage_3d_range_job(savage_t *dev, uint32_t a, uint32_t len, int write, int *job);
/* Wait for the queued jobs that touch [a, a + len) as above (only up to the
   latest of them, not the whole queue). */
extern void s3_savage_3d_sync_range(savage_t *dev, uint32_t a, uint32_t len, int write);

/* CPU access to video memory [a, a + len): finish queued 3D work first
   when it may read or write that memory. */
static inline void
s3_savage_engine_sync_vram(savage_t *dev, uint32_t a, uint32_t len, int write)
{
    if (s3_savage_3d_pending(dev))
        s3_savage_3d_sync_range(dev, a, len, write);
}

/* Video memory address of offset off (from the start of the 32 MB at the
   start of the tiled apertures) in tiled aperture off >> 24. */
static inline uint32_t
s3_savage_tiled_addr(const savage_t *dev, uint32_t off)
{
    const savage_aperture_t *a;
    uint32_t                 x;
    uint32_t                 y;
    int                      sh;

    if ((off >> 24) > 4)
        return off & dev->vram_mask;
    a = &dev->aper[off >> 24];
    off &= 0xffffff;
    if (!a->bpb)
        return off & dev->vram_mask;

    sh = (a->bpb == 4) ? 2 : 1;
    y  = off >> a->pitch_shift;
    x  = (off & ((1u << a->pitch_shift) - 1)) >> sh;
    {
        int      tws  = 7 - sh;
        uint32_t xx   = x & ((1u << tws) - 1);
        uint32_t yy   = y & 15;
        uint32_t tile = ((y >> 4) * a->tpr) + (x >> tws);
        uint32_t sub  = ((yy >> 3) << (tws - 2)) + (xx >> 2);
        uint32_t toff = (tile << 11) + (sub << (5 + sh)) + ((yy & 7) << (2 + sh)) + ((xx & 3) << sh);

        return (a->base + toff + (off & (a->bpb - 1))) & dev->vram_mask;
    }
}

#endif /* VIDEO_S3_SAVAGE_H */
