#pragma once

#include <QDialog>
#include <QEvent>
#include <QImage>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QWidget>

#include <array>
#include <atomic>
#include <memory>
#include <tuple>
#include <vector>

class QWidget;
struct monitor_t;

class RendererCommon {
public:
    explicit RendererCommon(monitor_t *monitor);

    void         onResize(int width, int height);
    float        osdLayoutScaleHint() const;
    virtual void finalize() { }

    virtual uint32_t getBytesPerRow() { return 2048 * 4; }

    virtual std::vector<std::tuple<uint8_t *, std::atomic_flag *>> getBuffers()
    {
        std::vector<std::tuple<uint8_t *, std::atomic_flag *>> buffers;
        return buffers;
    }

    /* Does renderer implement options dialog */
    virtual bool hasOptions() const { return false; }
    /* Returns options dialog for renderer */
    virtual QDialog *getOptions(QWidget *parent) { return nullptr; }
    /* Reloads options of renderer */
    virtual void reloadOptions() { }
    /* Make the renderer reload itself */
    virtual bool reloadRendererOption() { return false; }
    /* Should the renderer take screenshots itself? */
    virtual bool rendererTakeScreenshot() { return false; }

    /* Which frame the buffer holds, for the video recorder. Set by the blitter
       thread while it owns the buffer. */
    void setFrameStamp(int buf_idx, uint64_t stamp) { buf_stamp[buf_idx] = stamp; }
    /* The size in device pixels of the part of the picture that is in the window. */
    QSize pictureSize() const;

    monitor_t *const r_monitor;
    QRectF destinationF    = QRectF(0, 0, 1, 1); /* normalized to 0.0-1.0 range. */

protected:
    bool eventDelegate(QEvent *event, bool &result);
    void drawStatusBarIcons(QPainter *painter);

    /* Clips the destination to an output of the given size and crops the source to match. */
    void visibleRects(int out_w, int out_h, QRect &visible_source, QRect &visible_destination) const;

    /* Hands what was drawn to the video recorder. Rows are stride bytes apart,
       which is negative if they go from the bottom up; pixels is the top one. */
    void recordOutput(const void *pixels, int w, int h, int stride);

    /* The frame being drawn. It is recorded at its own time when it is first
       drawn; drawn again, by a timer for instance, at the time of that. */
    uint64_t                draw_stamp = 0;
    std::array<uint64_t, 2> buf_stamp {};

    QRect    source { 0, 0, 0, 0 };
    QRect    destination;
    QSize    output_size;
    QWidget *parentWidget { nullptr };

    double pixelRatio = 1.0;
    bool   unscaled   = false;

    std::vector<std::atomic_flag> buf_usage;
};
