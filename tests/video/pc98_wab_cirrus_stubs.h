/* Link stubs for pc98_wab_cirrus_test.c: the parts of 86Box vid_cl54xx.c
 * references outside the scope of the video tests. Included after the device
 * code, so its types are known. */
int         machine;
const machine_t machines[1];
int         machine_at_acera1g_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_advantage40xxd_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_dells333sl_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_sb486pv_init(const machine_t *m) { (void) m; return 0; }
CPU_DEFINE_TEST_STUB();
double      cpuclock;
int         disable_doubling;
int         xga_active;
uint32_t   *video_6to8, *video_8to32, *video_8togs;
monitor_t  *video_monitor_pending;
uint32_t    video_timing_generation;

void
fatal(const char *fmt, ...)
{
    (void) fmt;
    abort();
}

/* MinGW retains references to other boards in the device tables. */
const device_t pc9821a_e11_device         = { .internal_name = "pc9821a_e11" };
const device_t pc98_wab_b_device          = { .internal_name = "pc98_wab_b" };
const device_t pc98_iodata_ga1280a_device = { .internal_name = "pc98_iodata_ga1280a" };
const device_t pc98_melco_wsn_v2_device   = { .internal_name = "pc98_melco_wsn_v2" };
const device_t pc98_melco_wsn_v4_device   = { .internal_name = "pc98_melco_wsn_v4" };
int machine_get_machine_from_internal_name(const char *name) { (void) name; return -1; }
int rom_present(const char *name) { (void) name; return 0; }

const device_t pc98_wsn_sound_device = { 0 };
void       *device_add(const device_t *dev) { (void) dev; return NULL; }
void        pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm, uint8_t id, uint8_t pcm) { (void) priv, (void) fm, (void) id, (void) pcm; }

uint64_t    device_get_bios_flags(const device_t *d, const char *n) { (void) d, (void) n; return 0; }
uint32_t    device_get_bios_local(const device_t *d, const char *n) { (void) d, (void) n; return 0; }
const char *device_get_config_bios(const char *n) { (void) n; return ""; }
int         rom_init(rom_t *r, const char *fn, uint32_t a, int sz, int m, int o, uint32_t f) { (void) r, (void) fn, (void) a, (void) sz, (void) m, (void) o, (void) f; return 0; }
int         rom_init_interleaved(rom_t *r, const char *l, const char *h, uint32_t a, int sz, int m, int o, uint32_t f) { (void) r, (void) l, (void) h, (void) a, (void) sz, (void) m, (void) o, (void) f; return 0; }
uint8_t     mca_add(uint8_t (*r)(uint16_t, void *), void (*w)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rs)(void *), void *p) { (void) r, (void) w, (void) fb, (void) rs, (void) p; return 0; }
void        pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *slot) { (void) t, (void) r, (void) w, (void) p; *slot = 0; }
void        pci_irq(uint8_t s, uint8_t i, int l, int set, uint8_t *st) { (void) s, (void) i, (void) l, (void) set, (void) st; }
void        timer_disable(pc_timer_t *t) { (void) t; }
void        video_clamp_vram(uint64_t f, int *v) { (void) f, (void) v; }
void        video_inform_card(video_timing_t *t, const video_timings_t *d, int ty, monitor_t *m) { (void) t, (void) d, (void) ty, (void) m; }
void        video_timing_update(video_timing_t *t) { (void) t; }
uint8_t     xga_read_test(uint32_t a, void *p) { (void) a, (void) p; return 0; }
void        xga_write_test(uint32_t a, uint8_t v, void *p) { (void) a, (void) v, (void) p; }

static int  i2c_dummy;
void       *i2c_gpio_init(char *n) { (void) n; return &i2c_dummy; }
void        i2c_gpio_close(void *d) { (void) d; }
void       *i2c_gpio_get_bus(void *d) { return d; }
uint8_t     i2c_gpio_get_scl(void *d) { (void) d; return 1; }
uint8_t     i2c_gpio_get_sda(void *d) { (void) d; return 1; }
void        i2c_gpio_set(void *d, uint8_t c, uint8_t a) { (void) d, (void) c, (void) a; }
void        i2c_removehandler(void *b, uint8_t base, int sz, uint8_t (*st)(void *, uint8_t, uint8_t, void *), uint8_t (*rd)(void *, uint8_t, void *), uint8_t (*wr)(void *, uint8_t, uint8_t, void *), void (*sp)(void *, uint8_t, void *), void *p) { (void) b, (void) base, (void) sz, (void) st, (void) rd, (void) wr, (void) sp, (void) p; }
void       *ddc_init(void *i2c) { return i2c; }
void        ddc_close(void *p) { (void) p; }
void        philips_tuner_close(philips_tuner_t *t) { (void) t; }
void        philips_tuner_reset(philips_tuner_t *t) { (void) t; }
void        video_input_consumer_detach(video_input_consumer_t *c) { (void) c; }
void        vpx3225d_i2c_detach(void *b, uint8_t a, vpx3225d_t *v) { (void) b, (void) a, (void) v; }
void        vpx3225d_reset_model(vpx3225d_t *v, vpx_model_t m) { (void) v, (void) m; }
void        svga_render_15bpp_highres(svga_t *s) { (void) s; }
void        svga_render_15bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_15bpp_mix_highres(svga_t *s) { (void) s; }
void        svga_render_15bpp_mix_lowres(svga_t *s) { (void) s; }
void        svga_render_16bpp_highres(svga_t *s) { (void) s; }
void        svga_render_16bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_24bpp_highres(svga_t *s) { (void) s; }
void        svga_render_24bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_32bpp_highres(svga_t *s) { (void) s; }
void        svga_render_32bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_8bpp_highres(svga_t *s) { (void) s; }
void        svga_render_8bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_text_40(svga_t *s) { (void) s; }
void        svga_render_text_80(svga_t *s) { (void) s; }

/* Unoptimised builds keep the video capture paths too. */
int              video_input_standard;
void             timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int s) { (void) t, (void) cb, (void) p, (void) s; }
void             timer_on_auto(pc_timer_t *t, double p) { (void) t, (void) p; }
uint8_t         *svga_debug_ptr_common(uint32_t a, uint8_t l, int w, svga_t *s) { (void) a, (void) l, (void) w, (void) s; return NULL; }
void             i2c_sethandler(void *b, uint8_t base, int sz, uint8_t (*st)(void *, uint8_t, uint8_t, void *), uint8_t (*rd)(void *, uint8_t, void *), uint8_t (*wr)(void *, uint8_t, uint8_t, void *), void (*sp)(void *, uint8_t, void *), void *p) { (void) b, (void) base, (void) sz, (void) st, (void) rd, (void) wr, (void) sp, (void) p; }
philips_tuner_t *philips_tuner_init(void *b, uint8_t a, philips_tuner_model_t m, struct video_input_consumer_t *s, bool fm) { (void) b, (void) a, (void) m, (void) s, (void) fm; return NULL; }
bool             philips_tuner_select(const philips_tuner_t *t, bool rf) { (void) t, (void) rf; return false; }
video_input_consumer_t *video_input_consumer_attach(video_input_notify_cb_t cb, void *p) { (void) cb, (void) p; return NULL; }
bool             video_input_consumer_has_signal(video_input_consumer_t *c) { (void) c; return false; }
bool             video_input_consumer_acquire_frame(video_input_consumer_t *c, bool odd, video_input_frame_t *o) { (void) c, (void) odd, (void) o; return false; }
bool             vpx3225d_50hz(const vpx3225d_t *v) { (void) v; return false; }
bool             vpx3225d_output(const vpx3225d_t *v) { (void) v; return false; }
bool             vpx3225d_scanning(const vpx3225d_t *v) { (void) v; return false; }
unsigned         vpx3225d_luma_input(const vpx3225d_t *v) { (void) v; return 0; }
void             vpx3225d_field(vpx3225d_t *v, bool s, video_input_standard_t st, bool odd) { (void) v, (void) s, (void) st, (void) odd; }
void             vpx3225d_i2c_attach(void *b, uint8_t a, vpx3225d_t *v) { (void) b, (void) a, (void) v; }
unsigned         vpx3225d_build_field(vpx3225d_t *v, bool odd, const uint8_t *f, unsigned w, unsigned h, unsigned s, bool pal, uint8_t *sp, vpx3225d_field_line_t *l, unsigned m) { (void) v, (void) odd, (void) f, (void) w, (void) h, (void) s, (void) pal, (void) sp, (void) l, (void) m; return 0; }
