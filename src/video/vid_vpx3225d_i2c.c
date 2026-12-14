/* SPDX-License-Identifier: GPL-2.0-or-later
 * 86Box I2C adapter and field-assembly helpers for the shared VPX 3225D model.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <86box/86box.h>
#include <86box/i2c.h>
#include <86box/vid_vpx3225d.h>

static uint8_t
vpx3225d_i2c_start(void *bus, uint8_t addr, uint8_t read, void *priv)
{
    (void) bus;
    (void) addr;
    vpx3225d_start((vpx3225d_t *) priv, read != 0u);
    return 1;
}

static uint8_t
vpx3225d_i2c_read(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    return vpx3225d_read((vpx3225d_t *) priv);
}

static uint8_t
vpx3225d_i2c_write(void *bus, uint8_t addr, uint8_t byte, void *priv)
{
    (void) bus;
    (void) addr;
    return vpx3225d_write((vpx3225d_t *) priv, byte) ? 1u : 0u;
}

static void
vpx3225d_i2c_stop(void *bus, uint8_t addr, void *priv)
{
    (void) bus;
    (void) addr;
    vpx3225d_stop((vpx3225d_t *) priv);
}

void
vpx3225d_i2c_attach(void *i2c_bus, uint8_t addr7, vpx3225d_t *vpx)
{
    if (!i2c_bus || !vpx)
        return;
    i2c_sethandler(i2c_bus, addr7, 1,
                   vpx3225d_i2c_start, vpx3225d_i2c_read,
                   vpx3225d_i2c_write, vpx3225d_i2c_stop, vpx);
}

void
vpx3225d_i2c_detach(void *i2c_bus, uint8_t addr7, vpx3225d_t *vpx)
{
    if (!i2c_bus || !vpx)
        return;
    i2c_removehandler(i2c_bus, addr7, 1,
                      vpx3225d_i2c_start, vpx3225d_i2c_read,
                      vpx3225d_i2c_write, vpx3225d_i2c_stop, vpx);
}

unsigned
vpx3225d_build_field(vpx3225d_t *vpx, bool odd,
                     const uint8_t *frame, unsigned frame_width,
                     unsigned frame_height, unsigned frame_stride,
                     bool pal, uint8_t *scratch_pixels,
                     vpx3225d_field_line_t *lines, unsigned max_lines)
{
    if (!vpx || !frame || !scratch_pixels || !lines || max_lines == 0u ||
        frame_width < 2u || frame_height < 2u)
        return 0u;

    const unsigned active_start = pal ? 23u : 22u;
    const unsigned field_rows   = frame_height / 2u;
    uint8_t       *dst          = scratch_pixels;
    bool           blanked      = false;
    const unsigned vbi_rows     = vpx3225d_vbi_lines(vpx, odd, active_start, &blanked);
    unsigned       count        = vbi_rows < max_lines ? vbi_rows : max_lines;

    /* Preserve positions for guests that expect sliced VBI ahead of the
     * picture. There are no analog VBI bytes in a decoded host frame. */
    for (unsigned y = 0; y < count; ++y)
        lines[y] = (vpx3225d_field_line_t) { NULL, 0, blanked };

    /* Active lines a window can reach in one field: NTSC lines 22..262,
     * PAL lines 23..310. The host picture covers the first field_rows of
     * them; a window reaching past it gets black lines. */
    const unsigned field_lines  = field_rows > (pal ? 288u : 241u) ? field_rows : (pal ? 288u : 241u);
    const unsigned limit        = (vbi_rows + field_lines) < max_lines ? (vbi_rows + field_lines) : max_lines;
    const unsigned first_window = vpx->window[1].first_line < vpx->window[0].first_line ? 1u : 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        const unsigned           w      = first_window ^ i;
        const vpx3225d_window_t *window = &vpx->window[w];
        if (!vpx3225d_window_active(vpx, w, odd))
            continue;
        /* The digital source starts at the first active line. A programmed
         * window can omit lines or decimate them, but cannot read analog VBI. */
        const unsigned first = window->first_line > active_start ? window->first_line - active_start : 0u;
        if (first >= field_lines)
            continue;
        const unsigned available   = field_lines - first;
        const unsigned input_rows  = window->lines_in < available ? window->lines_in : available;
        const unsigned output_rows = window->lines_out < input_rows ? window->lines_out : input_rows;
        const unsigned bytes       = (unsigned) window->width * 2u;
        for (unsigned y = 0; y < output_rows && count < limit; ++y) {
            const unsigned src_y = first + y * input_rows / output_rows;
            if (src_y >= field_rows) {
                /* Black in the output byte order: FP 150h bit 2 sends luma first (3225D). */
                const unsigned luma = (vpx->model == VPX_MODEL_3220A) ? 1u : ((vpx->fp[0x150] & 4u) ? 0u : 1u);
                for (unsigned x = 0; x + 1u < bytes; x += 2u) {
                    dst[x + (luma ^ 1u)] = 0x80u;
                    dst[x + luma]        = 0x10u;
                }
            } else {
                const uint8_t *src = frame + (2u * src_y + (unsigned) odd) * frame_stride;
                vpx3225d_row(vpx, w, src, frame_width, dst);
            }
            lines[count++] = (vpx3225d_field_line_t) { dst, bytes, false };
            dst += bytes;
        }
    }
    return count;
}
