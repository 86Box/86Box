/*
 * The reference copies in this directory: the SVGA renderers and memory
 * access functions as they were before the optimisation work. The tests
 * compare the current functions with them.
 */
#ifndef SVGA_REF_H
#define SVGA_REF_H

/* Every exported renderer of vid_svga_render.c. */
#define SVGA_RENDERERS(X)                \
    X(svga_render_null)                  \
    X(svga_render_blank)                 \
    X(svga_render_overscan_left)         \
    X(svga_render_overscan_right)        \
    X(svga_render_text_40)               \
    X(svga_render_text_80)               \
    X(svga_render_text_80_ksc5601)       \
    X(svga_render_2bpp_lowres)           \
    X(svga_render_2bpp_highres)          \
    X(svga_render_2bpp_s3_lowres)        \
    X(svga_render_2bpp_s3_highres)       \
    X(svga_render_2bpp_headland_highres) \
    X(svga_render_4bpp_lowres)           \
    X(svga_render_4bpp_highres)          \
    X(svga_render_8bpp_lowres)           \
    X(svga_render_8bpp_highres)          \
    X(svga_render_4bpp_tseng_highres)    \
    X(svga_render_8bpp_clone_highres)    \
    X(svga_render_8bpp_clone_lowres)     \
    X(svga_render_8bpp_tseng_lowres)     \
    X(svga_render_8bpp_tseng_highres)    \
    X(svga_render_15bpp_lowres)          \
    X(svga_render_15bpp_highres)         \
    X(svga_render_15bpp_mix_lowres)      \
    X(svga_render_15bpp_mix_highres)     \
    X(svga_render_16bpp_lowres)          \
    X(svga_render_16bpp_highres)         \
    X(svga_render_24bpp_lowres)          \
    X(svga_render_24bpp_highres)         \
    X(svga_render_32bpp_lowres)          \
    X(svga_render_32bpp_highres)         \
    X(svga_render_ABGR8888_highres)      \
    X(svga_render_RGBA8888_highres)

#define SVGA_REF_RENDERER(name) extern void ref_##name(svga_t *svga);
SVGA_RENDERERS(SVGA_REF_RENDERER)
#undef SVGA_REF_RENDERER

extern void     ref_svga_recalc_remap_func(svga_t *svga);
extern uint32_t ref_svga_lookup_lut_ram(svga_t *svga, uint32_t val);

extern uint8_t  ref_svga_read(uint32_t addr, void *priv);
extern uint16_t ref_svga_readw(uint32_t addr, void *priv);
extern uint32_t ref_svga_readl(uint32_t addr, void *priv);
extern void     ref_svga_write(uint32_t addr, uint8_t val, void *priv);
extern void     ref_svga_writew(uint32_t addr, uint16_t val, void *priv);
extern void     ref_svga_writel(uint32_t addr, uint32_t val, void *priv);
extern uint8_t  ref_svga_read_linear(uint32_t addr, void *priv);
extern uint8_t  ref_svga_readb_linear(uint32_t addr, void *priv);
extern uint16_t ref_svga_readw_linear(uint32_t addr, void *priv);
extern uint32_t ref_svga_readl_linear(uint32_t addr, void *priv);
extern void     ref_svga_write_linear(uint32_t addr, uint8_t val, void *priv);
extern void     ref_svga_writeb_linear(uint32_t addr, uint8_t val, void *priv);
extern void     ref_svga_writew_linear(uint32_t addr, uint16_t val, void *priv);
extern void     ref_svga_writel_linear(uint32_t addr, uint32_t val, void *priv);

#endif /*SVGA_REF_H*/
