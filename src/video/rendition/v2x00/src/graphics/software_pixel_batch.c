/* SPDX-License-Identifier: GPL-2.0-or-later
 * RDV-EVID-086: host execution of independent triangle scanlines and draw spans.
 */
#include "rdv2x/pixel_registers.h"
#include "rdv2x/seed_rom.h"
#include "software_pixel_batch.h"
#include "software_pixel_jit.h"
#include "software_pixel_worker.h"
#include "software_triangle.h"
#include <limits.h>
#include <stdlib.h>

enum {
    AFFINE_BATCH_ROWS = 32,
    TEXTURED_MIN_PIXELS = 2048,
    POINT_MIN_PIXELS = 4096,
    BLENDED_MIN_PIXELS = 3072,
    BATCH_TARGET_PIXELS = 12288,
    WIDE_BATCH_PIXELS = 18432
};

typedef struct pixel_range {
    uint64_t start, end;
} pixel_range;

typedef struct rdv_pixel_render_lane {
    rdv_memory memory;
    rdv_risc risc;
    rdv_pixel_registers pixels;
    rdv_software_graphics renderer;
} rdv_pixel_render_lane;

struct rdv_pixel_render_scratch {
    rdv_pixel_render_lane lane[3];
};

struct rdv_pixel_render_scratch *rdv_pixel_render_scratch_create(void) {
    return calloc(1u, sizeof(struct rdv_pixel_render_scratch));
}

void rdv_pixel_render_scratch_destroy(struct rdv_pixel_render_scratch *scratch) {
    free(scratch);
}

static bool ranges_overlap(pixel_range a, pixel_range b) {
    return a.start < b.end && b.start < a.end;
}

static pixel_range target_range(uint32_t base, uint32_t stride, uint32_t x0, uint32_t x1,
                                 uint32_t y0, uint32_t y1, unsigned pixel_bytes) {
    return (pixel_range){(uint64_t)base + (uint64_t)y0 * stride + (uint64_t)x0 * pixel_bytes,
                         (uint64_t)base + (uint64_t)(y1 - 1u) * stride +
                             (uint64_t)x1 * pixel_bytes};
}

static pixel_range texture_range(const rdv_software_graphics *e) {
    const uint64_t texels = (uint64_t)e->uv_mask[0] + 1u;
    const unsigned texel_bytes = rdv_software_format_bytes(e->src_fmt);
    const bool indexed = e->src_fmt >= 8u && e->src_fmt <= 10u;
    const uint64_t row_bytes = indexed ? (texels + 1u) / 2u : texels * texel_bytes;
    return (pixel_range){e->pixel[0], e->pixel[0] + (uint64_t)e->uv_mask[1] * e->src_stride +
                                    row_bytes};
}

bool rdv_pixel_batch_prepare(const rdv_software_graphics *e, rdv_pixel_batch *batch,
                             bool decreasing, unsigned max_pixels) {
    const rdv_memory *m = e->risc->memory;
    const bool textured = e->src_func != 0u;
    const bool affine_point = textured && !e->src_filter && !e->persp_en;
    const unsigned min_pixels = affine_point ? POINT_MIN_PIXELS
                                : textured   ? TEXTURED_MIN_PIXELS
                                             : BLENDED_MIN_PIXELS;
    const unsigned dst_bytes = rdv_software_format_bytes(e->dst_fmt);
    if (max_pixels < min_pixels || !dst_bytes || dst_bytes != e->bytes_per_pixel ||
        m->local_bytes > UINT32_MAX)
        return false;
    pixel_range texture = {0};
    if (textured) {
        const bool indexed = e->src_fmt >= 8u && e->src_fmt <= 10u;
        if ((!indexed && !rdv_software_format_bytes(e->src_fmt)) || e->src_func > 3u)
            return false;
        texture = texture_range(e);
        if (affine_point && !e->blend_en && !e->fog_en && !e->alpha_test_en && !e->dither_en &&
            !e->zmode && !e->zwrite)
            return false; /* cheap affine copies already have a serial fast path */
        /* The only data-dependent errors in the span kernel are from
         * perspective correction or from crossing VRAM bounds. Q=0 is
         * defined in permissive mode, and this immutable table guarantees a
         * nonzero reciprocal for every other Q in the exact same kernel. */
        if (e->persp_en &&
            (e->active_seed_rom_count != RDV_SEED_ROM_WORDS ||
             !rdv_pixel_worker_seed_valid(batch->worker, e->active_seed_rom)))
            return false;
    } else if (!e->blend_en && !e->fog_en) {
        return false; /* cheap solid fills and unblended shading stay in-line */
    }

    int64_t y0 = decreasing ? (int64_t)e->tri_end_y + 1 : e->tri_y;
    int64_t y1 = decreasing ? (int64_t)e->tri_y + 1 : e->tri_end_y;
    if (y0 < e->scissor_y0)
        y0 = e->scissor_y0;
    if (y1 > e->scissor_y1)
        y1 = e->scissor_y1;
    const int32_t x0 = e->scissor_x0, x1 = e->scissor_x1;
    if (x0 < 0 || x1 <= x0 || y0 < 0 || y1 - y0 < 2 ||
        (uint64_t)(x1 - x0) * (uint64_t)(y1 - y0) < min_pixels)
        return false;

    const uint64_t width_pixels = (uint64_t)(x1 - x0);
    const pixel_range dst = target_range(e->pixel[4], e->dst_stride, (uint32_t)x0, (uint32_t)x1,
                                         (uint32_t)y0, (uint32_t)y1, dst_bytes);
    /* Include the adjacent bilinear taps. Coordinate wrapping/clamping is
     * harmless inside this extent, but address wrapping would break isolation. */
    if (width_pixels * dst_bytes > e->dst_stride || dst.end > m->local_bytes ||
        (textured && (texture.end > m->local_bytes || ranges_overlap(dst, texture))))
        return false;

    bool skip_observer = false;
    if (m->write_observer && m->observer_min_addr) {
        const uint32_t lo = *m->observer_min_addr;
        const uint32_t hi = *m->observer_max_addr;
        const pixel_range obs = {lo, hi};
        skip_observer = !(lo < hi && ranges_overlap(dst, obs));
    }
    if (e->zmode || e->zwrite) {
        const pixel_range z = target_range(e->pixel[16], e->z_stride, (uint32_t)x0, (uint32_t)x1,
                                           (uint32_t)y0, (uint32_t)y1, 2u);
        if (width_pixels * 2u > e->z_stride || z.end > m->local_bytes || ranges_overlap(dst, z) ||
            (textured && e->zwrite && ranges_overlap(z, texture)))
            return false;
        if (skip_observer && e->zwrite) {
            const pixel_range obs = {*m->observer_min_addr, *m->observer_max_addr};
            if (obs.start < obs.end && ranges_overlap(z, obs))
                skip_observer = false;
        }
    }
    /* Avoid staging narrow triangles whose longest possible batch would
     * still be too small to hand off. Both dimensions are upper bounds. */
    const bool affine_texture = textured && !e->persp_en && !affine_point;
    const unsigned row_limit = affine_texture ? AFFINE_BATCH_ROWS : RDV_PIXEL_BATCH_ROWS;
    const uint64_t rows = (uint64_t)(y1 - y0);
    const uint64_t batch_rows = rows < row_limit ? rows : row_limit;
    const uint64_t width = rdv_triangle_batch_width(e->packet.triangle_registers, decreasing,
                                                    (uint32_t)y0, (uint32_t)(y1 - 1));
    if (batch_rows * width < min_pixels)
        return false;

    batch->min_pixels = min_pixels;
    batch->row_limit = row_limit;
    batch->pixel_limit = affine_texture ? UINT_MAX
                         : rdv_pixel_worker_helpers(batch->worker) == 2u ? WIDE_BATCH_PIXELS
                                                                         : BATCH_TARGET_PIXELS;
    batch->skip_observer = skip_observer;
    return true;
}

static void record_span_write(void *user, uint32_t address, unsigned bytes) {
    rdv_pixel_span_report *report = user;
    if (report->writes >= sizeof(report->address) / sizeof(report->address[0]))
        abort(); /* eligibility proves unwrapped color and depth ranges */
    report->address[report->writes] = address;
    report->bytes[report->writes] = bytes;
    ++report->writes;
}

static void render_prevalidated_span(rdv_software_graphics *e, rdv_span_args *span) {
    /* A failure would violate the preflight contract. Replaying a partly
     * committed command would double-apply blends and guest timing. */
    if (rdv_software_pixel_span_fast(e, span) != RDV_OK)
        abort();
}

static void render_rows(void *context, unsigned begin, unsigned end) {
    rdv_pixel_batch_job *job = context;
    const unsigned partition = begin == 0u ? 0u : begin == job->first_split ? 1u : 2u;
    rdv_pixel_render_lane *lane = &job->scratch->lane[partition];
    lane->memory = (rdv_memory){.local = job->local, .local_bytes = job->local_bytes,
                                .wrap_local = job->wrap,
                                .write_observer = job->observe_writes ? record_span_write : NULL};
    lane->risc.memory = &lane->memory;
    lane->risc.profile.pixel = *job->pixel_profile;
    lane->pixels.permissive_hardware = true;
    lane->pixels.dst_color_valid = true;
    lane->pixels.pick_hit = false;
    lane->pixels.words[RDV_PIXEL_PICK] = 0u;
    lane->pixels.generation = 0u;

    rdv_software_graphics *renderer = &lane->renderer;
    const uint64_t key = renderer->last_pjit_key;
    const uint64_t generation = renderer->last_pjit_gen;
    void *const function = renderer->last_pjit_fn;
    *renderer = job->renderer;
    renderer->risc = &lane->risc;
    renderer->pixel_state = &lane->pixels;
    /* A fresh pin still validates the cached function's arena generation. */
    renderer->last_pjit_key = key;
    renderer->last_pjit_gen = generation;
    renderer->last_pjit_fn = function;
    rdv_pixel_jit_pin_begin(&renderer->pjit_pinned, &renderer->pjit_pin_idx,
                            &renderer->pjit_pin_stripe, &renderer->pjit_pin_gen);
    for (unsigned i = begin; i < end; ++i) {
        rdv_pixel_span_report *report = &job->reports[i];
        rdv_span_args span = job->spans[i];
        lane->memory.write_observer_user = report;
        report->writes = 0u;
        render_prevalidated_span(renderer, &span);
    }
    rdv_pixel_jit_pin_end(&renderer->pjit_pinned, renderer->pjit_pin_idx, renderer->pjit_pin_stripe);
    job->partition[partition].pick_hit = lane->pixels.pick_hit;
    job->partition[partition].destination_read = !lane->pixels.dst_color_valid;
}

static void finish_job(rdv_software_graphics *e, rdv_pixel_batch_job *job,
                       struct rdv_pixel_worker *worker) {
    if (!job->rows)
        return;
    rdv_pixel_worker_wait(worker, job->helpers);
    for (unsigned i = 0u; i <= job->helpers; ++i) {
        if (!e->pixel_state->pick_hit && job->partition[i].pick_hit)
            rdv_pixel_registers_set_pick_hit(e->pixel_state, true);
        if (job->partition[i].destination_read)
            rdv_pixel_registers_note_destination_read(e->pixel_state);
    }

    /* Commit observers between batches, in raster order. The timing work
     * that can overlap the worker never reads VRAM or changes cache tags. */
    const rdv_memory *m = e->risc->memory;
    if (job->observe_writes) {
        for (unsigned i = 0u; i < job->rows; ++i) {
            const rdv_pixel_span_report *report = &job->reports[i];
            for (unsigned j = 0u; j < report->writes; ++j)
                m->write_observer(m->write_observer_user, report->address[j], report->bytes[j]);
        }
    }
    job->rows = 0u;
}

static void init_job(rdv_pixel_batch_job *job, const rdv_software_graphics *e,
                     const rdv_span_args *spans, unsigned rows, bool observe_writes,
                     struct rdv_pixel_worker *worker) {
    const rdv_memory *m = e->risc->memory;
    job->renderer = *e;
    job->renderer.pjit_pinned = false;
    job->pixel_profile = &e->risc->profile.pixel;
    job->scratch = rdv_pixel_worker_render_scratch(worker);
    job->renderer.risc = NULL;
    job->renderer.pixel_state = NULL;
    job->renderer.fabric = NULL;
    job->renderer.active = true; /* the queued spans still belong to this command */
    if (!e->persp_en || !e->src_func)
        job->renderer.active_seed_rom = NULL;
    job->spans = spans;
    job->rows = rows;
    job->local = m->local;
    job->local_bytes = m->local_bytes;
    job->wrap = m->wrap_local;
    job->observe_writes = observe_writes;
}

static void dispatch_batch(rdv_software_graphics *e, rdv_pixel_batch *batch) {
    finish_job(e, &batch->job, batch->worker);
    const unsigned rows = batch->rows;
    const unsigned pixels = batch->pixels;
    rdv_span_args *spans = batch->spans[batch->staging];
    batch->rows = batch->pixels = 0u;
    if (rows < 2u || pixels < batch->min_pixels) {
        for (unsigned i = 0u; i < rows; ++i)
            render_prevalidated_span(e, &spans[i]);
        return;
    }

    const bool observe_writes = e->risc->memory->write_observer && !batch->skip_observer;
    rdv_pixel_batch_job *job = &batch->job;
    init_job(job, e, spans, rows, observe_writes, batch->worker);
    batch->staging ^= 1u;

    const bool wide = rows >= 3u && pixels >= WIDE_BATCH_PIXELS &&
                      batch->pixel_limit == WIDE_BATCH_PIXELS;
    job->helpers = wide ? 2u : 1u;
    const unsigned share = pixels / (job->helpers + 1u);
    unsigned split = 1u, assigned = spans[0].count;
    while (split + job->helpers < rows && assigned < share)
        assigned += spans[split++].count;
    job->first_split = split;
    unsigned second = rows;
    if (wide) {
        second = split + 1u;
        assigned += spans[split].count;
        while (second + 1u < rows && assigned < share * 2u)
            assigned += spans[second++].count;
        rdv_pixel_worker_submit(batch->worker, 1u, render_rows, job, second, rows);
    }
    rdv_pixel_worker_submit(batch->worker, 0u, render_rows, job, split, second);
    render_rows(job, 0u, split);
    /* The caller can set up the next rows while the helper finishes. It
     * cannot reuse this job's storage or leave the triangle before joining. */
}

void rdv_pixel_batch_flush(rdv_software_graphics *e, rdv_pixel_batch *batch) {
    if (batch->rows)
        dispatch_batch(e, batch);
    finish_job(e, &batch->job, batch->worker);
}

static void advance_span(rdv_span_args *span, unsigned count) {
    /* The owner retains DDA and shadow state. Queued spans advance by the
     * same amount even when individual pixels fail their visibility tests. */
    span->x += span->x_step * (int32_t)count;
    span->z += span->dz * count;
    span->q += span->dq * count;
    span->u += span->du * count;
    span->v += span->dv * count;
    if (span->iter_d) {
        span->cr += span->dcr * (int64_t)count;
        span->cg += span->dcg * (int64_t)count;
        span->cb += span->dcb * (int64_t)count;
    }
    if (span->iter_a)
        span->ca += span->dca * (int64_t)count;
    if (span->iter_f)
        span->cf += span->dcf * (int64_t)count;
}

void rdv_pixel_batch_add(rdv_software_graphics *e, rdv_pixel_batch *batch, rdv_span_args *span) {
    batch->spans[batch->staging][batch->rows++] = *span;
    batch->pixels += span->count;
    advance_span(span, span->count);
    if (batch->rows == batch->row_limit || batch->pixels >= batch->pixel_limit)
        dispatch_batch(e, batch);
}

bool rdv_pixel_batch_draw_span(rdv_software_graphics *e, const rdv_span_args *span,
                               struct rdv_pixel_worker *worker) {
    const rdv_memory *m = e->risc->memory;
    const unsigned dst_bytes = rdv_software_format_bytes(e->dst_fmt);
    if (span->count < RDV_PIXEL_DRAW_MIN_PIXELS || !e->src_filter || !e->src_func ||
        e->src_func > 3u || !dst_bytes || dst_bytes != e->bytes_per_pixel || m->write_watch ||
        m->local_bytes > UINT32_MAX || span->y < 0 ||
        (e->persp_en && (e->active_seed_rom_count != RDV_SEED_ROM_WORDS ||
                        !rdv_pixel_worker_seed_valid(worker, e->active_seed_rom))))
        return false;

    const int64_t last = span->x + (int64_t)(span->count - 1u) * span->x_step;
    const int64_t lo = last < span->x ? last : span->x;
    const int64_t hi = last > span->x ? last + 1 : (int64_t)span->x + 1;
    if (lo < 0 || hi * dst_bytes > e->dst_stride)
        return false;
    const uint32_t y = (uint32_t)span->y;
    const pixel_range dst = target_range(e->pixel[4], e->dst_stride, (uint32_t)lo,
                                         (uint32_t)hi, y, y + 1u, dst_bytes);
    const pixel_range texture = texture_range(e);
    if (dst.end > m->local_bytes || texture.end > m->local_bytes || ranges_overlap(dst, texture))
        return false;
    if (e->zmode || e->zwrite) {
        const pixel_range z = target_range(e->pixel[16], e->z_stride, (uint32_t)lo,
                                           (uint32_t)hi, y, y + 1u, 2u);
        if (hi * 2 > e->z_stride || z.end > m->local_bytes || ranges_overlap(z, dst) ||
            (e->zwrite && ranges_overlap(z, texture)))
            return false;
    }

    rdv_span_args spans[2] = {*span, *span};
    spans[0].count = span->count / 2u;
    advance_span(&spans[1], spans[0].count);
    spans[1].count -= spans[0].count;

    /* Each half writes distinct pixels and reads unchanged texture data.
     * Join before the draw's timing and RISC writeback become visible. */
    rdv_pixel_batch_job job;
    init_job(&job, e, spans, 2u, m->write_observer != NULL, worker);
    job.helpers = 1u;
    job.first_split = 1u;
    rdv_pixel_worker_submit(worker, 0u, render_rows, &job, 1u, 2u);
    render_rows(&job, 0u, 1u);
    finish_job(e, &job, worker);
    return true;
}
