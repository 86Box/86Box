/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording of a monitor and the machine's sound.
 *
 *          The emulator's threads only copy: frames, sound blocks and the
 *          time go into a queue. One thread of the recorder's own takes them
 *          out, mixes the sound (snd_loopback.c), decides which frames to
 *          keep, scales them and hands both to the output.
 */
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "vid_record_internal.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/sound.h>
}
#include <86box/plat.h>
#include <86box/snd_loopback.h>
#include <86box/video.h>

using namespace vidrec;

namespace {

/* A sound block is handed over when it is complete, and those of the disk and
   synthesizer threads a little later still, so the mix is made this far
   behind the clock. */
constexpr uint64_t AUDIO_DELAY_US = 400000;
/* Blocks that follow each other to within this are joined. Those made on the
   CPU thread are stamped exactly; a larger step means that a part is missing,
   as after a reset. Streams of other threads are stamped when they arrive,
   which wavers more. */
constexpr double JOIN_TOLERANCE        = 0.005;
constexpr double JOIN_TOLERANCE_JITTER = 0.150;
/* An unchanged picture is still repeated this often, for players to seek to. */
constexpr uint64_t REPEAT_US = 1000000;
constexpr uint64_t CLOCK_US  = 10000;
/* Pictures of a renderer come in this much after their time at most. */
constexpr uint64_t OUTPUT_DELAY_US = 100000;
/* A stamp holds the recording it belongs to above the time. */
constexpr int      STAMP_SHIFT = 48;
constexpr uint64_t STAMP_MASK  = (1ull << STAMP_SHIFT) - 1;
/* Frames waiting for the encoder. */
constexpr size_t QUEUE_BYTES = 256u << 20;
/* Cap buffered audio from before the first picture (60 s). */
constexpr size_t MAX_EARLY_CHUNKS = static_cast<size_t>(AUDIO_RATE / AUDIO_FRAMES) * 60;

struct Item {
    enum Kind {
        CLOCK,
        FRAME,
        AUDIO,
        END
    };

    Item(Kind k, uint64_t t)
        : kind(k)
        , us(t)
    {
    }

    Kind     kind;
    uint64_t us; /* When; the end of the block for AUDIO. */
    int      monitorId = 0;

    std::shared_ptr<const Picture> picture;
    double                         aspect = 0.0;

    const void          *stream = nullptr;
    std::vector<int16_t> pcm;
    int                  rate   = 0;
    int                  jitter = 0;
};

/* Shared by all threads, under lock. */
std::mutex                            lock;
std::condition_variable               queued;   /* For the recorder's thread. */
std::condition_variable               released; /* For those waiting for room or for the end. */
std::vector<std::unique_ptr<Picture>> spare;
std::deque<Item>                      queue;
size_t                                queueBytes = 0;
bool                                  accepting  = false;
int                                   state      = VIDEO_RECORD_IDLE;
video_record_status_t                 status;
std::vector<Sink *>                   currentSinks;
std::thread                           worker;
/* Only changed while nothing is being recorded. */
video_record_params_t params;

std::atomic<bool>     active { false };
std::atomic<bool>     aborting { false };
std::atomic<int>      activeMonitorId { -1 };
std::atomic<int>      activeSource { VIDEO_RECORD_SOURCE_GUEST };
std::atomic<uint64_t> session { 0 }; /* 1 to 65535. */
std::atomic<bool>     restartClock { false };
std::atomic<uint64_t> nowUs { 0 };
std::atomic<uint64_t> framesEncoded { 0 };

/* The CPU thread's. */
struct LastCpuFrame {
    std::shared_ptr<const Picture> picture;
    double                         aspect = 0.0;
};
uint64_t                              lastTsc   = 0;
double                                clockUs   = 0.0;
uint64_t                              nextClock = 0;
bool                                  sentFirst = false;
std::unordered_map<int, LastCpuFrame> lastPictures;

/* The renderer's, which may draw on any thread and be replaced meanwhile. Not
   to be locked by a holder of the other lock. */
std::mutex                                               outputLock;
uint64_t                                                 outputSession = 0; /* The recording that lastOutputs/frameStamps belong to. */
std::unordered_map<int, std::shared_ptr<const Picture>>  lastOutputs;
std::unordered_map<int, uint64_t>                        frameStamps;

/* Emulated time since the recording started. Counted up from the cycles that
   have passed, as their rate changes with the CPU speed, and the counter
   starts over on a hard reset. */
void
updateClock()
{
    const uint64_t t = tsc;

    if (restartClock.exchange(false)) {
        lastTsc   = t;
        clockUs   = 0.0;
        nextClock = 0;
        sentFirst = false;
        lastPictures.clear();
    }
    if ((t > lastTsc) && (cpuclock > 0.0))
        clockUs += (static_cast<double>(t - lastTsc) * 1000000.0) / cpuclock;
    lastTsc = t;
    nowUs.store(static_cast<uint64_t>(clockUs));
}

void
push(Item &&item)
{
    const std::lock_guard<std::mutex> guard(lock);

    if (accepting) {
        queue.push_back(std::move(item));
        queued.notify_one();
    }
}

double
displayAspect(const video_record_params_t &p, const monitor_t *monitor, const int w, const int h)
{
    const double square = static_cast<double>(w) / h;

    if (p.source == VIDEO_RECORD_SOURCE_RENDERER)
        return square;

    switch (p.aspect) {
        case VIDEO_RECORD_ASPECT_FIXED:
            if ((p.aspect_x > 0) && (p.aspect_y > 0))
                return static_cast<double>(p.aspect_x) / p.aspect_y;
            return square;
        case VIDEO_RECORD_ASPECT_WINDOW:
            if (monitor && (monitor->mon_unscaled_size_x > 0) && (monitor->mon_unscaled_size_y > 0))
                return static_cast<double>(monitor->mon_unscaled_size_x) / monitor->mon_unscaled_size_y;
            return square;
        case VIDEO_RECORD_ASPECT_AUTO:
            /* A panel of known shape, or the 4:3 tubes the older modes were
               made for. From 640x480 up, modes have square pixels, except for
               the 720 pixel ones of the VGA. */
            if (monitor && (monitor->mon_device_aspect_x > 0) && (monitor->mon_device_aspect_y > 0))
                return static_cast<double>(monitor->mon_device_aspect_x) / monitor->mon_device_aspect_y;
            if ((w >= 640) && (h >= 480) && (w != 720))
                return square;
            return 4.0 / 3.0;
        default:
            return square;
    }
}

int
evenSize(const double v)
{
    return std::min(std::max(static_cast<int>(std::lround(v / 2.0)) * 2, 16), 8192);
}

void
canvasSize(const video_record_params_t &p, const double aspect, const int w, const int h, int &cw, int &ch)
{
    double fw;
    double fh;

    if (p.canvas == VIDEO_RECORD_CANVAS_FIXED) {
        fw = p.width;
        fh = p.height;
        if (p.shrink_to_aspect) {
            if (fw > (fh * aspect))
                fw = fh * aspect;
            else
                fh = fw / aspect;
        }
    } else {
        const int scale = std::max(p.scale, 1);

        /* Correct the shape by enlarging, so that no lines or columns are lost. */
        fw = std::max(static_cast<double>(w), h * aspect) * scale;
        fh = std::max(static_cast<double>(h), w / aspect) * scale;
        if (std::max(fw, fh) > 8192.0) {
            const double f = 8192.0 / std::max(fw, fh);

            fw *= f;
            fh *= f;
        }
    }

    cw = evenSize(fw);
    ch = evenSize(fh);
}

Rect
pictureRect(const int fit, const double aspect, const int srcH, const int cw, const int ch)
{
    double w     = cw;
    double h     = ch;
    bool   whole = false;

    if (fit != VIDEO_RECORD_FIT_STRETCH) {
        if (w > (h * aspect))
            w = h * aspect;
        else
            h = w / aspect;

        if (fit == VIDEO_RECORD_FIT_INTEGER) {
            /* Some slack, as the canvas had to be rounded as well. */
            const int times = static_cast<int>((h + 1.0) / srcH);

            if (times > 0) {
                h     = static_cast<double>(srcH) * times;
                w     = h * aspect;
                whole = true;
            }
        }
    }

    Rect r {};
    r.w = std::min(std::max(static_cast<int>(std::lround(w)), 1), cw);
    r.h = std::min(std::max(static_cast<int>(std::lround(h)), 1), ch);
    /* The canvas being rounded to even sizes is not worth a one pixel bar. */
    if ((cw - r.w) < 3)
        r.w = cw;
    if (((ch - r.h) < 3) && !whole)
        r.h = ch;
    r.x = (cw - r.w) / 2;
    r.y = (ch - r.h) / 2;
    return r;
}

/* Pictures come back here from whichever thread lets go of them last, never
   while it holds the lock. */
void
recyclePicture(const Picture *p)
{
    std::unique_ptr<Picture>          picture(const_cast<Picture *>(p));
    const std::lock_guard<std::mutex> guard(lock);

    if (accepting && (spare.size() < 8))
        spare.push_back(std::move(picture));
}

/* A picture to fill; what it holds is undefined. */
std::unique_ptr<Picture>
newPicture(const int w, const int h)
{
    std::unique_ptr<Picture> picture;

    {
        const std::lock_guard<std::mutex> guard(lock);

        if (!spare.empty()) {
            picture = std::move(spare.back());
            spare.pop_back();
        }
    }

    if (!picture)
        picture = std::make_unique<Picture>();
    picture->w = w;
    picture->h = h;
    picture->px.resize(static_cast<size_t>(w) * h);
    return picture;
}

bool
samePicture(const Picture &a, const Picture &b)
{
    return (a.w == b.w) && (a.h == b.h) && !std::memcmp(a.px.data(), b.px.data(), a.px.size() * sizeof(uint32_t));
}

void
pushFrame(const int monitorId, const std::shared_ptr<const Picture> &picture, const uint64_t us, const double aspect)
{
    Item item(Item::FRAME, us);
    item.monitorId = monitorId;
    item.picture   = picture;
    item.aspect    = aspect;

    const std::lock_guard<std::mutex> guard(lock);
    if (accepting) {
        queueBytes += picture->px.size() * sizeof(uint32_t);
        queue.push_back(std::move(item));
        queued.notify_one();
    }
}

/* Waits for room in the queue if the machine is to be slowed down. Returns
   false if the frame can't be taken. */
bool
roomForFrame(std::unique_lock<std::mutex> &guard)
{
    if (accepting && (queueBytes >= QUEUE_BYTES)) {
        if (!params.wait) {
            status.dropped++;
            return false;
        }
        released.wait(guard, [] { return !accepting || (queueBytes < QUEUE_BYTES); });
    }
    return accepting;
}

/* Copies a frame out of the emulated display and queues it if it differs
   from the one before. On the CPU thread. */
void
capture(const int x, const int y, int w, int h, monitor_t *monitor)
{
    const bitmap_t *target = monitor->target_buffer;

    if (!target || (x < 0) || (y < 0) || (x >= target->w) || (y >= target->h))
        return;
    /* A half programmed CRTC can describe a frame that runs off the bitmap. */
    w = std::min(w, target->w - x);
    h = std::min(h, target->h - y);
    if ((w <= 0) || (h <= 0))
        return;

    double aspect = 1.0;

    {
        std::unique_lock<std::mutex> guard(lock);

        if (!roomForFrame(guard))
            return;
        aspect = displayAspect(params, monitor, w, h);
    }

    std::unique_ptr<Picture> picture = newPicture(w, h);
    /* video_copy applies the display's colour settings, as for the window. */
    for (int row = 0; row < h; row++)
        video_copy(&picture->px[static_cast<size_t>(row) * w], &target->line[y + row][x], w * sizeof(uint32_t));

    const int monitorId = video_monitor_id(monitor);
    auto     &prev      = lastPictures[monitorId];

    if (prev.picture && (prev.aspect == aspect) && samePicture(*prev.picture, *picture)) {
        recyclePicture(picture.release());
        return;
    }

    prev.picture = std::shared_ptr<const Picture>(picture.release(), recyclePicture);
    prev.aspect  = aspect;
    pushFrame(monitorId, prev.picture, nowUs.load(), aspect);
}

bool
recordsMonitor(const monitor_t *monitor)
{
    if (!monitor || !monitor->mon_blit_data_ptr || !active.load(std::memory_order_acquire))
        return false;
    const int target = activeMonitorId.load(std::memory_order_relaxed);
    return (target == VIDEO_RECORD_MONITOR_ALL) || (video_monitor_id(monitor) == target);
}

bool
recordsRenderer()
{
    return activeSource.load(std::memory_order_relaxed) == VIDEO_RECORD_SOURCE_RENDERER;
}

/* A frame is about to go to the renderer, whose picture of it will be recorded.
   On the CPU thread, which is the one to wait if the encoder is behind: the
   renderer's may be that of the user interface. */
void
stampFrame(const int monitorId)
{
    {
        std::unique_lock<std::mutex> guard(lock);

        if (params.wait)
            roomForFrame(guard);
    }

    const std::lock_guard<std::mutex> guard(outputLock);
    const uint64_t                    current = session.load();
    if (outputSession != current) {
        outputSession = current;
        lastOutputs.clear();
        frameStamps.clear();
    }
    frameStamps[monitorId] = (current << STAMP_SHIFT) | (nowUs.load() & STAMP_MASK);
}

/* One recording (single monitor or all monitors), on the recorder's thread. */
class Recording {
public:
    explicit Recording(const video_record_params_t &p)
        : recParams(p)
    {
        constantFrame = (recParams.constant_fps > 0.0) ? (1000000.0 / recParams.constant_fps) : 0.0;
        /* Frames that come just a little too soon are let through. */
        minFrame = (recParams.max_fps > 0.0) ? static_cast<uint64_t>(950000.0 / recParams.max_fps) : 0;
        if (recParams.source == VIDEO_RECORD_SOURCE_RENDERER)
            videoDelay = OUTPUT_DELAY_US;
    }

    ~Recording()
    {
        sound_loopback_close(loopback);
    }

    bool begin()
    {
        if ((recParams.backend != VIDEO_RECORD_FFMPEG) && !video_record_has_webm()) {
            error = VIDEO_RECORD_ERROR_UNSUPPORTED;
            return false;
        }
        if (recParams.audio) {
            loopback = sound_loopback_open(AUDIO_RATE);
            if (!loopback) {
                error = VIDEO_RECORD_ERROR_LOOPBACK;
                return false;
            }
        }
        if (recParams.monitor_id == VIDEO_RECORD_MONITOR_ALL) {
            int count = 0;
            video_monitor_for_each([](monitor_t *, void *priv) { (*static_cast<int *>(priv))++; }, &count);
            expectedMonitors = std::max(count, 1);
        } else {
            expectedMonitors = 1;
        }
        return true;
    }

    bool handle(const Item &item)
    {
        switch (item.kind) {
            case Item::CLOCK:
                return advance((item.us > videoDelay) ? (item.us - videoDelay) : 0) &&
                    mixUntil((item.us > AUDIO_DELAY_US) ? (item.us - AUDIO_DELAY_US) : 0) &&
                    progress();
            case Item::FRAME:
                return newFrame(item);
            case Item::AUDIO:
                if (loopback) {
                    const int    frames = static_cast<int>(item.pcm.size() / 2);
                    const double start  = (static_cast<double>(item.us) / 1000000.0) - (static_cast<double>(frames) / item.rate);

                    sound_loopback_feed(loopback, item.stream, item.pcm.data(), frames, item.rate, start,
                                        item.jitter ? JOIN_TOLERANCE_JITTER : JOIN_TOLERANCE);
                }
                return true;
            default:
                return end(item.us);
        }
    }

    video_record_error_t error = VIDEO_RECORD_OK;
    std::string          detail;

private:
    struct MonitorTrack {
        int                            monitorId = 0;
        std::unique_ptr<Sink>          sink;
        Scaler                         scaler;
        Picture                        canvas;
        Rect                           shown { -1, -1, -1, -1 };
        bool                           opened = false;
        bool                           drawn  = false;
        std::shared_ptr<const Picture> current;
        double                         currentAspect = 1.0;
        uint64_t                       currentUs     = 0;
        uint64_t                       constantCount = 0;
        uint64_t                       nextConstant  = 0;
        uint64_t                       firstUs       = 0;
    };

    bool failFrom(const MonitorTrack &t)
    {
        if ((error == VIDEO_RECORD_OK) && t.sink) {
            error  = t.sink->error;
            detail = t.sink->detail;
        }
        return false;
    }

    bool openTrack(MonitorTrack &track, const Item &item)
    {
        video_record_params_t trackParams = recParams;
        if (recParams.monitor_id == VIDEO_RECORD_MONITOR_ALL)
            video_record_monitor_path(recParams.path, item.monitorId, trackParams.path, sizeof(trackParams.path));

        track.sink = (trackParams.backend == VIDEO_RECORD_FFMPEG) ? createFfmpegSink() : createWebmSink();
        if (!track.sink) {
            error = VIDEO_RECORD_ERROR_UNSUPPORTED;
            return false;
        }
        {
            const std::lock_guard<std::mutex> guard(lock);
            currentSinks.push_back(track.sink.get());
        }

        canvasSize(trackParams, item.aspect, item.picture->w, item.picture->h, track.canvas.w, track.canvas.h);
        track.canvas.px.assign(static_cast<size_t>(track.canvas.w) * track.canvas.h, 0);
        if (!track.sink->open(trackParams, track.canvas.w, track.canvas.h))
            return failFrom(track);

        track.opened = true;
        openedTracks++;
        {
            const std::lock_guard<std::mutex> guard(lock);
            status.monitors = openedTracks;
            if (openedTracks == 1) {
                status.width  = track.canvas.w;
                status.height = track.canvas.h;
            } else {
                status.width  = 0;
                status.height = 0;
            }
        }

        for (size_t i = 0; i < early.size(); i++) {
            if (!track.sink->audio(early[i].data(), earlyFirst + (static_cast<uint64_t>(i) * AUDIO_FRAMES)))
                return failFrom(track);
        }
        if (openedTracks >= expectedMonitors)
            early.clear();

        track.nextConstant = item.us;
        track.firstUs      = item.us;
        return true;
    }

    bool newFrame(const Item &item)
    {
        MonitorTrack &track = tracks[item.monitorId];
        track.monitorId     = item.monitorId;

        bool replace = false;

        if (!track.opened) {
            if (!openTrack(track, item))
                return false;
        } else if (constantFrame > 0.0) {
            if (!constantUntilTrack(track, item.us))
                return false;
        } else if (item.us < (track.currentUs + std::max<uint64_t>(minFrame, 1))) {
            /* Too soon: it takes the place of the one before, so that the
               last picture of a burst is the one that stays. */
            replace = true;
        } else if (!emitTrack(track, track.currentUs, item.us - track.currentUs))
            return false;

        track.current       = item.picture;
        track.currentAspect = item.aspect;
        track.drawn         = false;
        if (!replace)
            track.currentUs = item.us;
        return true;
    }

    /* Constant frame rate: the frames due before the given time. */
    bool constantUntilTrack(MonitorTrack &track, const uint64_t us)
    {
        while (track.nextConstant < us) {
            if (aborting.load(std::memory_order_relaxed))
                return false;
            if (!emitTrack(track, track.nextConstant, static_cast<uint64_t>(constantFrame)))
                return false;
            track.constantCount++;
            track.nextConstant = track.firstUs + static_cast<uint64_t>(static_cast<double>(track.constantCount) * constantFrame);
        }
        return true;
    }

    bool advanceTrack(MonitorTrack &track, const uint64_t us)
    {
        if (!track.opened)
            return true;
        if (constantFrame > 0.0)
            return constantUntilTrack(track, us);
        while (us >= (track.currentUs + REPEAT_US)) {
            if (aborting.load(std::memory_order_relaxed))
                return false;
            if (!emitTrack(track, track.currentUs, REPEAT_US))
                return false;
            track.currentUs += REPEAT_US;
        }
        return true;
    }

    bool advance(const uint64_t us)
    {
        for (auto &kv : tracks) {
            if (!advanceTrack(kv.second, us))
                return false;
        }
        return true;
    }

    /* Encodes the track's current picture. */
    bool emitTrack(MonitorTrack &track, const uint64_t us, const uint64_t duration)
    {
        if (!track.drawn) {
            const Rect r = pictureRect(recParams.fit, track.currentAspect, track.current->h, track.canvas.w, track.canvas.h);

            if ((r.x != track.shown.x) || (r.y != track.shown.y) || (r.w != track.shown.w) || (r.h != track.shown.h)) {
                std::fill(track.canvas.px.begin(), track.canvas.px.end(), 0);
                track.shown = r;
            }
            track.scaler.draw(*track.current, track.canvas, r, recParams.filter);
            track.drawn = true;
        }
        framesEncoded++;
        if (!track.sink->video(track.canvas, us, duration))
            return failFrom(track);
        return true;
    }

    bool mixUntil(const uint64_t us)
    {
        int16_t buf[AUDIO_FRAMES * 2];

        if (!loopback)
            return true;

        while ((((mixed + AUDIO_FRAMES) * 1000000) / AUDIO_RATE) <= us) {
            if (aborting.load(std::memory_order_relaxed))
                return false;

            double gain = 1.0;

            if (recParams.apply_volume)
                gain = sound_muted ? 0.0 : std::pow(10.0, static_cast<double>(sound_gain) / 20.0);

            sound_loopback_set_gain(loopback, static_cast<float>(gain));
            sound_loopback_render(loopback, buf, AUDIO_FRAMES);
            if (openedTracks < expectedMonitors) {
                if (early.size() >= MAX_EARLY_CHUNKS) {
                    early.pop_front();
                    earlyFirst += AUDIO_FRAMES;
                }
                early.emplace_back(buf, buf + (AUDIO_FRAMES * 2));
            }
            for (auto &kv : tracks) {
                if (kv.second.opened && !kv.second.sink->audio(buf, mixed))
                    return failFrom(kv.second);
            }
            mixed += AUDIO_FRAMES;
        }
        return true;
    }

    bool progress()
    {
        const uint64_t audioUs = loopback ? ((mixed * 1000000) / AUDIO_RATE) : UINT64_MAX;
        for (auto &kv : tracks) {
            MonitorTrack &track = kv.second;
            if (!track.opened)
                continue;
            if (!track.sink->advance((constantFrame > 0.0) ? track.nextConstant : track.currentUs, audioUs))
                return failFrom(track);
        }
        return true;
    }

    bool end(const uint64_t us)
    {
        if (openedTracks == 0) {
            error = VIDEO_RECORD_ERROR_NO_PICTURE;
            return false;
        }

        bool ok = true;
        for (auto &kv : tracks) {
            MonitorTrack &track = kv.second;
            if (!track.opened)
                continue;
            if (!advanceTrack(track, us)) {
                ok = false;
                continue;
            }
            if (constantFrame > 0.0) {
                if (track.constantCount == 0) {
                    if (!emitTrack(track, track.nextConstant, static_cast<uint64_t>(constantFrame))) {
                        ok = false;
                        continue;
                    }
                    track.constantCount++;
                }
            } else if (!emitTrack(track, track.currentUs, (us > track.currentUs) ? (us - track.currentUs) : 1000)) {
                ok = false;
                continue;
            }
        }
        if (!mixUntil(us))
            ok = false;
        for (auto &kv : tracks) {
            MonitorTrack &track = kv.second;
            if (!track.opened)
                continue;
            if (!track.sink->advance(UINT64_MAX, UINT64_MAX) || !track.sink->finish(us)) {
                failFrom(track);
                ok = false;
            }
        }
        return ok;
    }

    video_record_params_t            recParams;
    sound_loopback_t                *loopback         = nullptr;
    uint64_t                         mixed            = 0; /* Frames. */
    std::deque<std::vector<int16_t>> early;                /* Sound from before all monitors have opened. */
    uint64_t                         earlyFirst       = 0;
    int                              expectedMonitors = 1;
    int                              openedTracks     = 0;
    std::map<int, MonitorTrack>      tracks;
    uint64_t                         minFrame         = 0;
    uint64_t                         videoDelay       = 0; /* How late a frame may come in. */
    double                           constantFrame    = 0.0; /* In us; 0 with a variable rate. */
};

void
recordThread()
{
    plat_set_thread_name(nullptr, "video_record");

    {
        video_record_params_t localParams;
        {
            const std::lock_guard<std::mutex> guard(lock);
            localParams = params;
        }

        Recording        rec(localParams);
        std::deque<Item> leftover;
        bool             ok   = rec.begin();
        bool             done = false;

        while (ok && !done && !aborting.load(std::memory_order_relaxed)) {
            std::unique_lock<std::mutex> guard(lock);
            queued.wait(guard, [] { return !queue.empty() || aborting.load(std::memory_order_relaxed); });
            if (aborting.load(std::memory_order_relaxed))
                break;
            const Item item(std::move(queue.front()));
            queue.pop_front();
            if (item.kind == Item::FRAME) {
                queueBytes -= item.picture->px.size() * sizeof(uint32_t);
                released.notify_all();
            }
            guard.unlock();

            ok   = rec.handle(item);
            done = (item.kind == Item::END);
        }

        {
            const std::lock_guard<std::mutex> guard(lock);

            if (!ok) {
                status.error = rec.error;
                std::snprintf(status.detail, sizeof(status.detail), "%s", rec.detail.c_str());
            }
            status.time_us = nowUs.load();
            active         = false;
            accepting      = false;
            currentSinks.clear();
            queueBytes     = 0;
            state          = VIDEO_RECORD_FINISHING;
            leftover.swap(queue);
            released.notify_all();
        }
        /* The recording and what was left over let go of their pictures here,
           without the lock. */
    }

    {
        const std::lock_guard<std::mutex> guard(outputLock);
        lastOutputs.clear();
        frameStamps.clear();
    }

    const std::lock_guard<std::mutex> guard(lock);
    spare.clear();
    state = VIDEO_RECORD_IDLE;
    released.notify_all();
}

}

int
video_record_start(const video_record_params_t *p)
{
    std::unique_lock<std::mutex> guard(lock);

    if (state != VIDEO_RECORD_IDLE)
        return 0;

    std::thread prev = std::move(worker);

    params          = *p;
    activeMonitorId.store(p->monitor_id, std::memory_order_relaxed);
    activeSource.store(p->source, std::memory_order_relaxed);
    session    = (session.load() % 0xffff) + 1;
    status     = {};
    framesEncoded   = 0;
    nowUs           = 0;
    restartClock    = true;
    aborting        = false;
    accepting       = true;
    state           = VIDEO_RECORD_RUNNING;
    active.store(true, std::memory_order_release);
    guard.unlock();

    if (prev.joinable())
        prev.join();

    guard.lock();
    worker = std::thread(recordThread);
    return 1;
}

void
video_record_stop(const int wait)
{
    std::unique_lock<std::mutex> guard(lock);

    if (state == VIDEO_RECORD_RUNNING) {
        active    = false;
        accepting = false;
        state     = VIDEO_RECORD_FINISHING;
        queue.emplace_back(Item::END, nowUs.load());
        queued.notify_one();
        released.notify_all();
    }

    if (!wait)
        return;

    const auto idle = [] { return state == VIDEO_RECORD_IDLE; };
    if (!released.wait_for(guard, std::chrono::seconds(60), idle)) {
        aborting = true;
        for (Sink *s : currentSinks)
            s->abort();
        queued.notify_all();
        released.wait(guard, idle);
    }

    std::thread t = std::move(worker);
    guard.unlock();
    if (t.joinable())
        t.join();
}

void
video_record_get_status(video_record_status_t *out)
{
    const std::lock_guard<std::mutex> guard(lock);

    *out        = status;
    out->state  = state;
    out->frames = framesEncoded.load();
    if (state == VIDEO_RECORD_RUNNING)
        out->time_us = nowUs.load();
}

void
video_record_canvas_size(const video_record_params_t *p, const monitor_t *monitor, int w, int h, int *cw, int *ch)
{
    if (p->source == VIDEO_RECORD_SOURCE_RENDERER) {
        /* As in video_record_output(). */
        w = std::max(w & ~1, 1);
        h = std::max(h & ~1, 1);
    }
    canvasSize(*p, displayAspect(*p, monitor, w, h), w, h, *cw, *ch);
}

void
video_record_monitor_path(const char *base_path, const int monitor_id, char *out, const size_t out_size)
{
    if (!out || !out_size)
        return;
    if (!base_path || !base_path[0]) {
        out[0] = '\0';
        return;
    }

    const std::string path(base_path);
    const size_t      sep   = path.find_last_of("/\\");
    const size_t      start = (sep == std::string::npos) ? 0 : (sep + 1);
    const size_t      dot   = path.find_last_of('.');
    const std::string tag   = "_monitor" + std::to_string(monitor_id + 1);

    std::string result;
    if ((dot != std::string::npos) && (dot > start))
        result = path.substr(0, dot) + tag + path.substr(dot);
    else
        result = path + tag;

    std::snprintf(out, out_size, "%s", result.c_str());
}

void
video_record_tick(void)
{
    if (!active.load(std::memory_order_acquire))
        return;

    updateClock();

    if (!sentFirst) {
        /* What is on the screen already; it may not change for a while. */
        const int target = activeMonitorId.load(std::memory_order_relaxed);

        sentFirst = true;
        if (target == VIDEO_RECORD_MONITOR_ALL) {
            std::vector<monitor_t *> monitors;
            video_monitor_for_each([](monitor_t *monitor, void *priv) {
                static_cast<std::vector<monitor_t *> *>(priv)->push_back(monitor);
            }, &monitors);
            for (monitor_t *monitor : monitors) {
                int x, y, w, h;

                if (recordsRenderer())
                    video_reblit_monitor(monitor);
                else if (!lastPictures.count(video_monitor_id(monitor)) &&
                         video_get_last_blit_monitor(monitor, &x, &y, &w, &h))
                    capture(x, y, w, h, monitor);
            }
        } else {
            monitor_t *monitor = video_monitor_by_id(target);
            int        x, y, w, h;

            if (monitor && recordsRenderer())
                video_reblit_monitor(monitor);
            else if (monitor && !lastPictures.count(target) && video_get_last_blit_monitor(monitor, &x, &y, &w, &h))
                capture(x, y, w, h, monitor);
        }
    }

    const uint64_t us = nowUs.load();
    if (us >= nextClock) {
        nextClock = us + CLOCK_US;
        push(Item(Item::CLOCK, us));
    }
}

void
video_record_frame(const int x, const int y, const int w, const int h, monitor_t *monitor)
{
    if (!recordsMonitor(monitor))
        return;

    updateClock();
    if (recordsRenderer())
        stampFrame(video_monitor_id(monitor));
    else
        capture(x, y, w, h, monitor);
}

int
video_record_wants_output(const monitor_t *monitor)
{
    if (!recordsMonitor(monitor) || !recordsRenderer())
        return 0;

    const std::lock_guard<std::mutex> guard(outputLock);
    if (outputSession != session.load())
        return 2;
    return lastOutputs.count(video_monitor_id(monitor)) ? 1 : 2;
}

uint64_t
video_record_frame_stamp(const monitor_t *monitor)
{
    if (!recordsMonitor(monitor) || !recordsRenderer())
        return 0;

    const std::lock_guard<std::mutex> guard(outputLock);
    if (outputSession != session.load())
        return 0;
    const auto it = frameStamps.find(video_monitor_id(monitor));
    return (it != frameStamps.end()) ? it->second : 0;
}

void
video_record_output(const monitor_t *monitor, const void *pixels, int w, int h, const int stride, const uint64_t stamp)
{
    if (!recordsMonitor(monitor) || !recordsRenderer())
        return;

    /* Encoders want even sizes. Better to lose an edge than to have all of a
       picture that was drawn for these very pixels scaled by one. */
    if (w > 1)
        w &= ~1;
    if (h > 1)
        h &= ~1;
    if ((w <= 0) || (h <= 0))
        return;

    {
        const std::lock_guard<std::mutex> guard(lock);

        if (!accepting)
            return;
        if ((queueBytes >= QUEUE_BYTES) && !params.wait) {
            status.dropped++;
            return;
        }
    }

    const std::lock_guard<std::mutex> guard(outputLock);
    const uint64_t                    current   = session.load();
    const int                         monitorId = video_monitor_id(monitor);
    std::unique_ptr<Picture>          picture   = newPicture(w, h);

    for (int row = 0; row < h; row++)
        std::memcpy(&picture->px[static_cast<size_t>(row) * w],
                    static_cast<const uint8_t *>(pixels) + (static_cast<ptrdiff_t>(row) * stride), w * sizeof(uint32_t));

    if (outputSession != current) {
        outputSession = current;
        lastOutputs.clear();
        frameStamps.clear();
    }
    auto &prev = lastOutputs[monitorId];
    if (prev && samePicture(*prev, *picture)) {
        recyclePicture(picture.release());
        return;
    }

    prev = std::shared_ptr<const Picture>(picture.release(), recyclePicture);
    pushFrame(monitorId, prev, ((stamp >> STAMP_SHIFT) == current) ? (stamp & STAMP_MASK) : nowUs.load(), static_cast<double>(w) / h);
}

void
video_record_tsc_changed(const uint64_t new_tsc)
{
    if (!active.load(std::memory_order_acquire))
        return;

    updateClock();
    lastTsc = new_tsc;
}

void
video_record_audio(const void *stream, const int16_t *buf, const int frames, const int rate, const int jitter)
{
    if (!active || (frames <= 0) || (rate <= 0))
        return;

    /* The streams without jitter come from timers on the CPU thread. */
    if (!jitter)
        updateClock();
    else if (restartClock)
        return;

    Item item(Item::AUDIO, nowUs.load());
    item.stream = stream;
    item.pcm.assign(buf, buf + (static_cast<size_t>(frames) * 2));
    item.rate   = rate;
    item.jitter = jitter;
    push(std::move(item));
}
