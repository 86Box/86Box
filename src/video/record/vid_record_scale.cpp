/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording: scaling and colour conversion.
 */
#include <algorithm>
#include <cmath>
#include <cstring>

#include "vid_record_internal.hpp"

namespace vidrec {

void
Scaler::makeAxis(Axis &axis, const int src, const int dst, const int filter)
{
    const double ratio  = static_cast<double>(src) / dst;
    const bool   linear = (filter == VIDEO_RECORD_FILTER_SMOOTH);
    /* Half the width of the linear filter's triangle. */
    const double radius = std::max(1.0, ratio);

    std::vector<std::vector<int32_t>> weights(dst);

    axis.start.assign(dst, 0);
    axis.taps = 1;

    for (int i = 0; i < dst; i++) {
        const double center = (i + 0.5) * ratio;

        if (filter == VIDEO_RECORD_FILTER_NEAREST) {
            axis.start[i] = std::min(static_cast<int>(center), src - 1);
            weights[i].assign(1, 1 << 14);
            continue;
        }

        /* The stretch of the source this pixel is made from: what it covers,
           or for the linear filter, the triangle around its middle. */
        const double left  = linear ? (center - radius) : (i * ratio);
        const double right = linear ? (center + radius) : ((i + 1) * ratio);
        const int    first = static_cast<int>(std::floor(left));
        const int    last  = static_cast<int>(std::ceil(right)) - 1;
        const int    lo    = std::min(std::max(first, 0), src - 1);
        const int    hi    = std::max(std::min(last, src - 1), lo);

        std::vector<double> exact(hi - lo + 1, 0.0);
        double              total = 0.0;

        for (int s = first; s <= last; s++) {
            const double v = linear ? std::max(0.0, 1.0 - (std::fabs((s + 0.5) - center) / radius))
                                    : std::max(0.0, std::min(right, s + 1.0) - std::max(left, static_cast<double>(s)));

            /* Past the edge, the outermost pixel goes on. */
            exact[std::min(std::max(s, lo), hi) - lo] += v;
            total += v;
        }

        std::vector<int32_t>                    fixed(exact.size());
        std::vector<std::pair<double, size_t>>  frac(exact.size());
        int32_t                                 sum = 0;
        for (size_t k = 0; k < exact.size(); k++) {
            const double scaled = (exact[k] / total) * 16384.0;

            fixed[k] = static_cast<int32_t>(std::floor(scaled));
            frac[k]  = { scaled - fixed[k], k };
            sum += fixed[k];
        }
        const int32_t rem = 16384 - sum;
        if (rem > 0) {
            std::sort(frac.begin(), frac.end(), [](const auto &a, const auto &b) {
                return a.first > b.first;
            });
            for (int32_t j = 0; (j < rem) && (static_cast<size_t>(j) < frac.size()); j++)
                fixed[frac[static_cast<size_t>(j)].second]++;
        }

        size_t lead = 0;
        while ((lead + 1 < fixed.size()) && !fixed[lead])
            lead++;
        fixed.erase(fixed.begin(), fixed.begin() + static_cast<ptrdiff_t>(lead));
        while ((fixed.size() > 1) && !fixed.back())
            fixed.pop_back();

        axis.start[i] = lo + static_cast<int>(lead);
        axis.taps     = std::max(axis.taps, static_cast<int>(fixed.size()));
        weights[i]    = std::move(fixed);
    }

    axis.weight.assign(static_cast<size_t>(dst) * axis.taps, 0);
    for (int i = 0; i < dst; i++) {
        /* Keep the unused ones inside the source. */
        const int over = std::max(0, axis.start[i] + axis.taps - src);

        std::copy(weights[i].begin(), weights[i].end(), axis.weight.begin() + (static_cast<ptrdiff_t>(i) * axis.taps) + over);
        axis.start[i] -= over;
    }
}

/* Four channels of 15 bits for each output pixel. */
void
Scaler::scaleRow(const uint32_t *src, uint16_t *out) const
{
    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(src);

    if (ax.taps == 1) {
        for (int i = 0; i < dw; i++) {
            const uint8_t *p = &bytes[static_cast<size_t>(ax.start[i]) * 4];

            for (int c = 0; c < 4; c++)
                out[i * 4 + c] = static_cast<uint16_t>(p[c] << 7);
        }
        return;
    }

    for (int i = 0; i < dw; i++) {
        const uint8_t *p      = &bytes[static_cast<size_t>(ax.start[i]) * 4];
        const int32_t *weight = &ax.weight[static_cast<size_t>(i) * ax.taps];
        int32_t        acc[4] = { 64, 64, 64, 64 };

        for (int k = 0; k < ax.taps; k++) {
            for (int c = 0; c < 4; c++)
                acc[c] += p[k * 4 + c] * weight[k];
        }
        for (int c = 0; c < 4; c++)
            out[i * 4 + c] = static_cast<uint16_t>(std::clamp(acc[c] >> 7, 0, 32767));
    }
}

void
Scaler::draw(const Picture &src, Picture &canvas, const Rect &dst, const int filter)
{
    if ((dst.w <= 0) || (dst.h <= 0) || (src.w <= 0) || (src.h <= 0))
        return;

    if ((src.w == dst.w) && (src.h == dst.h)) {
        for (int y = 0; y < src.h; y++)
            std::memcpy(&canvas.px[static_cast<size_t>(dst.y + y) * canvas.w + dst.x],
                        &src.px[static_cast<size_t>(y) * src.w], src.w * sizeof(uint32_t));
        return;
    }

    if ((src.w != sw) || (src.h != sh) || (dst.w != dw) || (dst.h != dh) || (filter != kind)) {
        sw   = src.w;
        sh   = src.h;
        dw   = dst.w;
        dh   = dst.h;
        kind = filter;
        makeAxis(ax, sw, dw, filter);
        makeAxis(ay, sh, dh, filter);
        rows.assign(ay.taps, std::vector<uint16_t>(static_cast<size_t>(dw) * 4));
        sum.resize(static_cast<size_t>(dw) * 4);
    }
    rowIndex.assign(ay.taps, -1);

    const size_t values = static_cast<size_t>(dw) * 4;
    int32_t     *acc    = sum.data();

    for (int y = 0; y < dh; y++) {
        const int32_t *weight = &ay.weight[static_cast<size_t>(y) * ay.taps];
        uint32_t      *out    = &canvas.px[static_cast<size_t>(dst.y + y) * canvas.w + dst.x];

        if (y && (ay.start[y] == ay.start[y - 1]) && std::equal(weight, weight + ay.taps, weight - ay.taps)) {
            std::memcpy(out, out - canvas.w, dw * sizeof(uint32_t));
            continue;
        }

        std::fill(sum.begin(), sum.end(), 1 << 20);
        for (int k = 0; k < ay.taps; k++) {
            const int     line = ay.start[y] + k;
            const int     slot = line % ay.taps;
            const int32_t w    = weight[k];

            if (!w)
                continue;
            if (rowIndex[slot] != line) {
                scaleRow(&src.px[static_cast<size_t>(line) * sw], rows[slot].data());
                rowIndex[slot] = line;
            }

            const uint16_t *row = rows[slot].data();
            for (size_t i = 0; i < values; i++)
                acc[i] += row[i] * w;
        }

        uint8_t *bytes = reinterpret_cast<uint8_t *>(out);
        for (size_t i = 0; i < values; i++)
            bytes[i] = static_cast<uint8_t>(std::clamp(acc[i] >> 21, 0, 255));
    }
}

void
toYuv(const Picture &src, const bool bt709, const bool fullChroma, uint8_t *const planes[3], const int strides[3])
{
    /* 16 fraction bits. The green factors are what is left of the sums, so
       that grays stay exactly gray. */
    const auto   fx = [](double v) { return static_cast<int32_t>(std::lround(v * 65536.0)); };
    const double kr = bt709 ? 0.2126 : 0.299;
    const double kb = bt709 ? 0.0722 : 0.114;

    const int32_t yr = fx((kr * 219.0) / 255.0);
    const int32_t yb = fx((kb * 219.0) / 255.0);
    const int32_t yg = fx(219.0 / 255.0) - yr - yb;
    const int32_t ub = fx(112.0 / 255.0);
    const int32_t ur = fx((-kr / (1.0 - kb)) * (112.0 / 255.0));
    const int32_t ug = -ub - ur;
    const int32_t vr = ub;
    const int32_t vb = fx((-kb / (1.0 - kr)) * (112.0 / 255.0));
    const int32_t vg = -vr - vb;

    for (int y = 0; y < src.h; y++) {
        const uint32_t *in  = &src.px[static_cast<size_t>(y) * src.w];
        uint8_t        *out = planes[0] + static_cast<ptrdiff_t>(y) * strides[0];

        for (int x = 0; x < src.w; x++) {
            const int32_t r = (in[x] >> 16) & 0xff;
            const int32_t g = (in[x] >> 8) & 0xff;
            const int32_t b = in[x] & 0xff;

            out[x] = static_cast<uint8_t>(((yr * r) + (yg * g) + (yb * b) + (16 << 16) + 32768) >> 16);
        }

        if (fullChroma) {
            uint8_t *u = planes[1] + static_cast<ptrdiff_t>(y) * strides[1];
            uint8_t *v = planes[2] + static_cast<ptrdiff_t>(y) * strides[2];

            for (int x = 0; x < src.w; x++) {
                const int32_t r = (in[x] >> 16) & 0xff;
                const int32_t g = (in[x] >> 8) & 0xff;
                const int32_t b = in[x] & 0xff;

                u[x] = static_cast<uint8_t>(((ur * r) + (ug * g) + (ub * b) + (128 << 16) + 32768) >> 16);
                v[x] = static_cast<uint8_t>(((vr * r) + (vg * g) + (vb * b) + (128 << 16) + 32768) >> 16);
            }
        } else if (y & 1) {
            /* The average of each two by two pixels. */
            const uint32_t *up = in - src.w;
            uint8_t        *u  = planes[1] + static_cast<ptrdiff_t>(y >> 1) * strides[1];
            uint8_t        *v  = planes[2] + static_cast<ptrdiff_t>(y >> 1) * strides[2];

            for (int x = 0; x < (src.w >> 1); x++) {
                const uint32_t p0 = up[x * 2];
                const uint32_t p1 = up[x * 2 + 1];
                const uint32_t p2 = in[x * 2];
                const uint32_t p3 = in[x * 2 + 1];
                const int32_t  r  = ((p0 >> 16) & 0xff) + ((p1 >> 16) & 0xff) + ((p2 >> 16) & 0xff) + ((p3 >> 16) & 0xff);
                const int32_t  g  = ((p0 >> 8) & 0xff) + ((p1 >> 8) & 0xff) + ((p2 >> 8) & 0xff) + ((p3 >> 8) & 0xff);
                const int32_t  b  = (p0 & 0xff) + (p1 & 0xff) + (p2 & 0xff) + (p3 & 0xff);

                u[x] = static_cast<uint8_t>(((ur * r) + (ug * g) + (ub * b) + (128 << 18) + (1 << 17)) >> 18);
                v[x] = static_cast<uint8_t>(((vr * r) + (vg * g) + (vb * b) + (128 << 18) + (1 << 17)) >> 18);
            }
        }
    }
}

}
