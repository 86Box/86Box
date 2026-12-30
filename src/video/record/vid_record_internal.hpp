/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording: parts shared by the recorder and its outputs.
 */
#ifndef VID_RECORD_INTERNAL_HPP
#define VID_RECORD_INTERNAL_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <86box/video_record.h>

namespace vidrec {

constexpr int AUDIO_RATE   = 48000;
constexpr int AUDIO_FRAMES = AUDIO_RATE / 50; /* Sound is mixed and encoded 20 ms at a time. */

/* 32-bit RGB, blue in the lowest byte and the top one unused; rows packed. */
struct Picture {
    int                   w = 0;
    int                   h = 0;
    std::vector<uint32_t> px;
};

struct Rect {
    int x, y, w, h;
};

/* Scales pictures onto a canvas. Keeps its tables for as long as the sizes
   stay the same. */
class Scaler {
public:
    void draw(const Picture &src, Picture &canvas, const Rect &dst, int filter);

private:
    struct Axis {
        int                  taps = 1;
        std::vector<int>     start;  /* First source pixel of each output pixel. */
        std::vector<int32_t> weight; /* taps for each, adding up to 1 << 14. */
    };

    static void makeAxis(Axis &axis, int src, int dst, int filter);
    void        scaleRow(const uint32_t *src, uint16_t *out) const;

    int                                sw = 0, sh = 0, dw = 0, dh = 0, kind = -1;
    Axis                               ax, ay;
    std::vector<std::vector<uint16_t>> rows; /* The last source rows, scaled horizontally. */
    std::vector<int>                   rowIndex;
    std::vector<int32_t>               sum;
};

/* Limited range Y'CbCr, with the matrix players assume for the size. */
inline bool
useBt709(int h)
{
    return h >= 720;
}
void toYuv(const Picture &src, bool bt709, bool fullChroma, uint8_t *const planes[3], const int strides[3]);

/* Where a recording goes. Used from the recorder's thread only, except for
   abort(). Every call that fails leaves the reason in error and detail. */
class Sink {
public:
    virtual ~Sink() = default;

    virtual bool open(const video_record_params_t &params, int w, int h)       = 0;
    virtual bool video(const Picture &canvas, uint64_t pts, uint64_t duration) = 0;
    /* AUDIO_FRAMES stereo frames, starting at the given one. */
    virtual bool audio(const int16_t *buf, uint64_t first) = 0;
    /* No more video before videoUs, nor sound before audioUs, will come. */
    virtual bool advance(uint64_t videoUs, uint64_t audioUs) = 0;
    virtual bool finish(uint64_t endUs)                      = 0;
    /* From another thread: get out of a call that hangs. */
    virtual void abort() { }

    video_record_error_t error = VIDEO_RECORD_OK;
    std::string          detail;

protected:
    bool fail(video_record_error_t code, const std::string &text)
    {
        if (error == VIDEO_RECORD_OK) {
            error  = code;
            detail = text;
        }
        return false;
    }
};

/* NULL if it isn't compiled in. */
std::unique_ptr<Sink> createWebmSink();
std::unique_ptr<Sink> createFfmpegSink();

}

#endif /*VID_RECORD_INTERNAL_HPP*/
