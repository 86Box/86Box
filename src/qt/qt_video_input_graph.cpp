/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_video_input_graph.hpp"
#include "qt_inputgraph.hpp"

#include <QDebug>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QSet>
#include <QSharedData>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <utility>

extern "C" {
#include <86box/input_routing.h>
}

using namespace InputGraph;

namespace {
int videoMode(Kind kind)
{
    switch (kind) {
        case Pattern: return VIDEO_INPUT_PATTERN;
        case Image:   return VIDEO_INPUT_IMAGE;
        case Video:   return VIDEO_INPUT_FILE;
        case Stream:  return VIDEO_INPUT_STREAM;
        case Raw:     return VIDEO_INPUT_RAW;
        case Screen:  return VIDEO_INPUT_SCREEN;
        case Camera:  return VIDEO_INPUT_CAMERA;
        default:      return VIDEO_INPUT_OFF;
    }
}

int
byte(int value)
{
    return std::clamp(value, 0, 255);
}

QImage
fromUyvy(const video_input_frame_t &frame, QSize target = {})
{
    if (!target.isValid())
        target = QSize(int(frame.width), int(frame.height));
    QImage image(target, QImage::Format_RGB32);
    if (image.isNull())
        return {};
    const bool nativeSize = !(frame.width & 1u) && target == QSize(int(frame.width), int(frame.height));
    QVector<unsigned> sampleX;
    if (!nativeSize) {
        sampleX.resize(target.width());
        for (int x = 0; x < target.width(); ++x)
            sampleX[x] = x * frame.width / target.width();
    }
    const auto rgb = [](int y, int r, int g, int b) {
        const int luma = std::max(0, y - 16) * 298;
        return qRgb(byte((luma + r) >> 8), byte((luma + g) >> 8), byte((luma + b) >> 8));
    };
    for (int y = 0; y < target.height(); ++y) {
        const unsigned sourceY = nativeSize ? unsigned(y) : y * frame.height / target.height();
        const auto *pixels = frame.data + frame.stride * sourceY;
        auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        if (nativeSize) {
            for (int x = 0; x < target.width(); x += 2, pixels += 4) {
                const int u = pixels[0] - 128;
                const int v = pixels[2] - 128;
                const int r = 409 * v + 128;
                const int g = 128 - 100 * u - 208 * v;
                const int b = 516 * u + 128;
                row[x] = rgb(pixels[1], r, g, b);
                row[x + 1] = rgb(pixels[3], r, g, b);
            }
            continue;
        }
        for (int x = 0; x < target.width(); ++x) {
            const auto sample = sampleX[x];
            const auto *pair = pixels + (sample & ~1u) * 2;
            const int u = pair[0] - 128;
            const int v = pair[2] - 128;
            row[x] = rgb(pair[1 + (sample % 2) * 2], 409 * v + 128, 128 - 100 * u - 208 * v, 516 * u + 128);
        }
    }
    return image;
}

QByteArray
toUyvy(const QImage &image)
{
    QByteArray packed(image.width() * image.height() * 2, Qt::Uninitialized);
    auto *out = reinterpret_cast<uint8_t *>(packed.data());
    for (int y = 0; y < image.height(); ++y) {
        const auto *pixels = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); x += 2) {
            const auto a = pixels[x];
            const auto b = pixels[x + 1];
            const int r = qRed(a) + qRed(b);
            const int g = qGreen(a) + qGreen(b);
            const int bl = qBlue(a) + qBlue(b);
            out[0] = byte(((-38 * r - 74 * g + 112 * bl + 256) >> 9) + 128);
            out[1] = byte(((66 * qRed(a) + 129 * qGreen(a) + 25 * qBlue(a) + 128) >> 8) + 16);
            out[2] = byte(((112 * r - 94 * g - 18 * bl + 256) >> 9) + 128);
            out[3] = byte(((66 * qRed(b) + 129 * qGreen(b) + 25 * qBlue(b) + 128) >> 8) + 16);
            out += 4;
        }
    }
    return packed;
}

QImage
onCanvas(const QImage &image, const QSize &size)
{
    if (image.size() == size && image.format() == QImage::Format_RGB32)
        return image;
    QImage canvas(size, QImage::Format_RGB32);
    canvas.fill(Qt::black);
    QPainter painter(&canvas);
    painter.drawImage(QPoint((size.width() - image.width()) / 2, (size.height() - image.height()) / 2), image);
    return canvas;
}

QImage
processVideoNode(const Node &node, QImage image, const QImage &other)
{
    switch (node.kind) {
        case Crop:
            if (!image.isNull()) {
                const auto size = image.size();
                const QRect region = image.rect().intersected(QRect(node.x, node.y, node.width, node.height));
                image = region.isEmpty() ? QImage() : image.copy(region);
                if (node.keepCanvas)
                    image = onCanvas(image, size);
            }
            break;
        case Resize:
        case Stretch:
            if (!image.isNull()) {
                const auto size = image.size();
                const bool percentage = node.kind == Resize && node.resizePercent > 0;
                QSize target(node.width, node.height);
                if (percentage) {
                    target = size * (node.resizePercent / 100.0);
                    if (target.width() > 2048 || target.height() > 2048)
                        target.scale(2048, 2048, Qt::KeepAspectRatio);
                    target = target.expandedTo(QSize(1, 1));
                }
                image = image.scaled(target, percentage || node.kind == Stretch ? Qt::IgnoreAspectRatio : Qt::KeepAspectRatio,
                                     Qt::SmoothTransformation);
                if (node.keepCanvas)
                    image = onCanvas(image, size);
            }
            break;
        case Overlay:
            if (!other.isNull()) {
                if (image.isNull())
                    image = onCanvas({}, other.size());
                image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                QPainter painter(&image);
                painter.setOpacity(std::clamp(node.amount, 0, 100) / 100.0);
                painter.drawImage(node.x, node.y, other);
            }
            break;
        case SideBySide:
            if (!image.isNull() && !other.isNull()) {
                const int cellWidth = std::min(1024, std::max(image.width(), other.width()));
                const int cellHeight = std::max(image.height(), other.height());
                const QSize cell(cellWidth, cellHeight);
                QImage combined(cellWidth * 2, cellHeight, QImage::Format_RGB32);
                combined.fill(Qt::black);
                QPainter painter(&combined);
                painter.drawImage(0, 0, onCanvas(image.scaled(cell, Qt::KeepAspectRatio), cell));
                painter.drawImage(cellWidth, 0, onCanvas(other.scaled(cell, Qt::KeepAspectRatio), cell));
                image = combined;
            } else if (image.isNull())
                image = other;
            break;
        default: break;
    }
    return image;
}

struct Source {
    const video_input_host_ops_t *ops = nullptr;
    void *context = nullptr;
    QImage still;
    uint64_t previewFrame = 0;
    ~Source()
    {
        if (context)
            ops->close(context);
    }
};

struct OutputFrame : QSharedData {
    ~OutputFrame()
    {
        if (held)
            source->ops->release_frame(source->context, held);
    }

    video_input_frame_t view{};
    QByteArray pixels;
    std::shared_ptr<Source> source;
    void *held = nullptr;
};

using Frame = QExplicitlySharedDataPointer<OutputFrame>;

const Node *
directVideoSource(const Nodes &nodes, int id)
{
    const auto *node = find(nodes, id);
    while (node && node->kind == Split)
        node = find(nodes, node->inputs[0]);
    return node && !ports(node->kind) ? node : nullptr;
}

class Graph {
public:
    Graph(const video_input_config_t &config, const char *encoded, const char *const *endpoints, size_t count)
        : nodes(decode(encoded, INPUT_ROUTE_VIDEO)), standard(static_cast<video_input_standard_t>(config.standard)),
          height(video_input_standard_is_50hz(standard) ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT)
    {
        for (const auto &node : std::as_const(nodes))
            nodeById.insert(node.id, &node);
        for (size_t i = 0; i < count; ++i) {
            const auto key = QString::fromUtf8(endpoints[i]);
            for (const auto &node : std::as_const(nodes)) {
                if (isOutput(node.kind) && !node.hidden && node.value == key && playable(node.inputs[0])) {
                    const int root = node.inputs[0];
                    openBranch(root, config);
                    RouteOutput output{ root, findAudio(root), 0, true, {} };
                    if (const auto *direct = directVideoSource(nodes, root))
                        output.direct = direct->id;
                    collectSources(root, output.sources);
                    for (int id : output.sources) {
                        const auto source = sources.find(id);
                        if (source != sources.end() && source->second->context)
                            output.still = false;
                    }
                    outputs.emplace(endpoints[i], std::move(output));
                    break;
                }
            }
        }
    }

    bool connected(const char *endpoint) const
    {
        return outputs.find(endpoint) != outputs.end();
    }

    bool hasSignal(const char *endpoint) const
    {
        const auto output = outputs.find(endpoint);
        if (output == outputs.end())
            return false;
        for (int id : output->second.sources) {
            const auto it = sources.find(id);
            if (it == sources.end())
                continue;
            const auto &source = *it->second;
            if (!source.still.isNull() ||
                (source.context && source.ops->has_signal && source.ops->has_signal(source.context)))
                return true;
        }
        return false;
    }

    void pause(bool paused)
    {
        for (const auto &item : sources)
            if (item.second->context && item.second->ops->set_paused)
                item.second->ops->set_paused(item.second->context, paused);
    }

    bool acquire(const char *endpoint, uint64_t time, video_input_frame_t *out, void **ref)
    {
        const auto output = outputs.find(endpoint);
        if (output == outputs.end())
            return false;
        const auto &route = output->second;
        const uint64_t frame = height == VIDEO_INPUT_PAL_HEIGHT ? time / 40000 : time / 100100 * 3 +
                                                                  (time % 100100) * 3 / 100100;
        if (frame != tick || time < lastTime) {
            images.clear();
            packed.clear();
            captured.clear();
            tick = frame;
        }
        lastTime = time;
        auto &cache = route.still ? stillFrames : packed;
        auto cached = cache.constFind(route.root);
        if (cached == cache.cend()) {
            Frame pixels;
            if (route.direct)
                pixels = capture(route.direct, time);
            if (!pixels) {
                const auto image = render(route.root, time);
                if (!image.isNull()) {
                    const QSize signalSize(VIDEO_INPUT_WIDTH, height);
                    pixels = Frame(new OutputFrame);
                    pixels->pixels = toUyvy(onCanvas(image.scaled(signalSize, Qt::KeepAspectRatio,
                                                                  Qt::SmoothTransformation), signalSize));
                    pixels->view = { reinterpret_cast<const uint8_t *>(pixels->pixels.constData()),
                                     VIDEO_INPUT_WIDTH, height, VIDEO_INPUT_WIDTH * 2, standard, true, 0 };
                }
            }
            cached = cache.insert(route.root, std::move(pixels));
        }
        auto *result = cached.value().data();
        if (!result)
            return false;
        // A consumer can hold an even field after another output advances the graph.
        result->ref.ref();
        *out = result->view;
        out->standard = standard;
        out->sequence = tick;
        *ref = result;
        return true;
    }

    int audioSource(const char *endpoint) const
    {
        const auto output = outputs.find(endpoint);
        return output != outputs.end() ? output->second.audio : 0;
    }

    uint64_t audioClock(int id, uint64_t timeUs)
    {
        const auto it = sources.find(id);
        if (it == sources.end() || !it->second->context || !it->second->ops->audio_clock)
            return 0;
        return it->second->ops->audio_clock(it->second->context, timeUs);
    }

    size_t readAudio(int id, int16_t *buffer, size_t frames, uint64_t first)
    {
        const auto it = sources.find(id);
        if (it == sources.end() || !it->second->context || !it->second->ops->read_audio)
            return 0;
        return it->second->ops->read_audio(it->second->context, buffer, frames, first);
    }

    bool visitSource(int id, int mode, const char *value, video_input_frame_visit_t visit, void *arg)
    {
        const auto it = sources.find(id);
        const auto *node = nodeById.value(id);
        if (it == sources.end() || !node || videoMode(node->kind) != mode || node->value != QString::fromUtf8(value))
            return false;
        const auto &source = *it->second;
        if (source.context && source.ops->peek_frame) {
            video_input_frame_t frame{};
            void *ref = nullptr;
            if (source.ops->peek_frame(source.context, &frame, &ref))
                visit(&frame, arg);
            if (ref && source.ops->release_frame)
                source.ops->release_frame(source.context, ref);
        }
        return true;
    }

private:
    struct RouteOutput {
        int root, audio, direct;
        bool still;
        QSet<int> sources;
    };

    bool playable(int id)
    {
        if (playableNodes.contains(id))
            return playableNodes.value(id);
        const auto *node = nodeById.value(id);
        const bool result = node && (!ports(node->kind) || playable(node->inputs[0]) ||
                                    (ports(node->kind) == 2 && playable(node->inputs[1])));
        playableNodes.insert(id, result);
        return result;
    }

    void collectSources(int id, QSet<int> &result) const
    {
        QSet<int> seen;
        QVector<int> pending { id };
        while (!pending.isEmpty()) {
            const int next = pending.takeLast();
            const auto *node = nodeById.value(next);
            if (!node || seen.contains(next))
                continue;
            seen.insert(next);
            const int count = ports(node->kind);
            if (!count)
                result.insert(next);
            else
                for (int i = 0; i < count; ++i)
                    pending.append(node->inputs[i]);
        }
    }

    int findAudio(int id)
    {
        if (audioNodes.contains(id))
            return audioNodes.value(id);
        const auto *node = nodeById.value(id);
        int result = 0;
        if (node && (node->kind == Video || node->kind == Stream)) {
            const auto it = sources.find(id);
            if (it != sources.end() && it->second->context)
                result = id;
        } else if (node && ports(node->kind)) {
            result = findAudio(node->inputs[0]);
            if (!result && ports(node->kind) == 2)
                result = findAudio(node->inputs[1]);
        }
        audioNodes.insert(id, result);
        return result;
    }

    void openBranch(int id, const video_input_config_t &config)
    {
        const auto *node = nodeById.value(id);
        if (!node || opened.contains(id))
            return;
        opened.insert(id);
        if (ports(node->kind)) {
            for (int i = 0; i < ports(node->kind); ++i)
                openBranch(node->inputs[i], config);
            return;
        }

        auto source = std::make_shared<Source>();
        const QByteArray value = node->value.toUtf8();
        video_input_config_t cfg = config;
        cfg.mode = videoMode(node->kind);
        if (cfg.mode == VIDEO_INPUT_OFF)
            return;
        if (node->kind == Image) {
            cfg.image_path = value.constData();
            QImageReader reader(node->value);
            reader.setAutoTransform(true);
            if (reader.imageCount() == 1 || !reader.supportsAnimation()) {
                auto size = reader.size();
                if (size.width() > 2048 || size.height() > 2048) {
                    size.scale(2048, 2048, Qt::KeepAspectRatio);
                    reader.setScaledSize(size);
                }
                source->still = reader.read();
                if (!source->still.isNull()) {
                    sources.emplace(id, std::move(source));
                    return;
                }
            }
        }
        cfg.file_path = value.constData();
        cfg.stream_url = value.constData();
        source->ops = video_input_native_ops(cfg.mode);
        if (!source->ops)
            source->ops = &qtVideoInputSourceOps;
        char error[256] = {};
        source->context = source->ops->open(&cfg, error, sizeof(error));
        if (!source->context)
            qWarning("Video input: %s", error);
        sources.emplace(id, std::move(source));
    }

    Frame capture(int id, uint64_t time)
    {
        const auto cached = captured.constFind(id);
        if (cached != captured.cend())
            return cached.value();
        Frame result;
        const auto it = sources.find(id);
        if (it != sources.end() && it->second->context) {
            const auto &source = *it->second;
            video_input_frame_t frame{};
            void *ref = nullptr;
            if (source.ops->acquire_frame(source.context, time, &frame, &ref) && frame.has_signal && frame.data) {
                result = Frame(new OutputFrame);
                result->view = frame;
                if (ref && source.ops->release_frame) {
                    result->source = it->second;
                    result->held = ref;
                    ref = nullptr;
                } else {
                    result->pixels = QByteArray(reinterpret_cast<const char *>(frame.data),
                                                static_cast<int>(frame.stride * frame.height));
                    result->view.data = reinterpret_cast<const uint8_t *>(result->pixels.constData());
                }
            }
            if (ref && source.ops->release_frame)
                source.ops->release_frame(source.context, ref);
        }
        captured.insert(id, result);
        return result;
    }

    QImage render(int id, uint64_t time)
    {
        const auto cached = images.constFind(id);
        if (cached != images.cend())
            return cached.value();
        const auto *node = nodeById.value(id);
        if (!node)
            return {};
        QImage image;
        if (const auto it = sources.find(id); it != sources.end()) {
            const auto &source = *it->second;
            image = source.still;
            const auto frame = capture(id, time);
            if (frame)
                image = fromUyvy(frame->view);
        } else {
            image = render(node->inputs[0], time);
            const auto other = ports(node->kind) == 2 ? render(node->inputs[1], time) : QImage();
            image = processVideoNode(*node, std::move(image), other);
        }
        images.insert(id, image);
        return image;
    }

    Nodes nodes;
    video_input_standard_t standard;
    uint32_t height;
    std::map<std::string, RouteOutput, std::less<>> outputs;
    QHash<int, const Node *> nodeById;
    QHash<int, bool> playableNodes;
    QHash<int, int> audioNodes;
    QSet<int> opened;
    std::map<int, std::shared_ptr<Source>> sources;
    QHash<int, QImage> images;
    QHash<int, Frame> stillFrames, packed, captured;
    uint64_t tick = UINT64_MAX;
    uint64_t lastTime = 0;
};
}

const video_input_route_ops_t qtVideoInputRouteOps {
    [](const video_input_config_t *cfg, const char *encoded, const char *const *endpoints, size_t count) -> void * {
        return new Graph(*cfg, encoded, endpoints, count);
    },
    [](void *ctx) { delete static_cast<Graph *>(ctx); },
    [](void *ctx, bool paused) { static_cast<Graph *>(ctx)->pause(paused); },
    [](void *ctx, const char *key) { return static_cast<Graph *>(ctx)->connected(key); },
    [](void *ctx, const char *key) { return static_cast<Graph *>(ctx)->hasSignal(key); },
    [](void *ctx, const char *key, uint64_t time, video_input_frame_t *out, void **ref) {
        return static_cast<Graph *>(ctx)->acquire(key, time, out, ref);
    },
    [](void *ref) {
        auto *frame = static_cast<OutputFrame *>(ref);
        if (!frame->ref.deref())
            delete frame;
    },
    [](void *ctx, const char *key) { return static_cast<Graph *>(ctx)->audioSource(key); },
    [](void *ctx, int source, int16_t *buf, size_t frames, uint64_t first) {
        return static_cast<Graph *>(ctx)->readAudio(source, buf, frames, first);
    },
    [](void *ctx, int source, uint64_t timeUs) {
        return static_cast<Graph *>(ctx)->audioClock(source, timeUs);
    },
    [](void *ctx, int id, int mode, const char *value, video_input_frame_visit_t visit, void *arg) {
        return static_cast<Graph *>(ctx)->visitSource(id, mode, value, visit, arg);
    }
};

static QImage
previewSource(const Node &node, const QSize &size, bool *applied)
{
    struct {
        QSize size;
        QImage image;
    } result{ size, {} };
    const auto value = node.value.toUtf8();
    *applied = video_input_preview_source(node.id, videoMode(node.kind), value.constData(),
                                         [](const video_input_frame_t *frame, void *arg) {
        auto &preview = *static_cast<decltype(result) *>(arg);
        /* Composite uses 4:3 display pixels regardless of the stored line width. */
        preview.image = fromUyvy(*frame, preview.size.isValid() ? QSize(4, 3).scaled(preview.size, Qt::KeepAspectRatio) : QSize());
    }, &result);
    return result.image;
}

QImage
qtVideoInputThumbnail(const Node &node, const QSize &size, bool *applied)
{
    return previewSource(node, size, applied);
}

QImage
qtVideoInputStillThumbnail(const Node &node, int standard, const QSize &size)
{
    const auto target = size.isValid() ? QSize(4, 3).scaled(size, Qt::KeepAspectRatio) : QSize();
    if (node.kind == Image && !node.value.isEmpty()) {
        QImageReader reader(node.value);
        reader.setAutoTransform(true);
        const QSize original = reader.size();
        if (!original.isValid())
            return {};
        const auto limit = size.isValid() ? size : QSize(2048, 2048);
        if (original.width() > limit.width() || original.height() > limit.height())
            reader.setScaledSize(original.scaled(limit, Qt::KeepAspectRatio));
        return reader.read();
    }
    if (node.kind == Pattern) {
        const auto *ops = video_input_native_ops(VIDEO_INPUT_PATTERN);
        video_input_config_t cfg{};
        cfg.mode = VIDEO_INPUT_PATTERN;
        cfg.standard = standard;
        if (void *source = ops->open(&cfg, nullptr, 0)) {
            video_input_frame_t frame{};
            void *ref = nullptr;
            QImage image;
            if (ops->peek_frame(source, &frame, &ref))
                image = fromUyvy(frame, target);
            ops->release_frame(source, ref);
            ops->close(source);
            return image;
        }
    }
    if (node.kind == Raw && !node.value.isEmpty()) {
        QFile file(node.value);
        const unsigned height = video_input_standard_is_50hz(standard) ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT;
        const unsigned stride = VIDEO_INPUT_WIDTH * 2;
        if (!file.open(QIODevice::ReadOnly) || file.size() % (height * stride))
            return {};
        auto rowData = file.read(height * stride);
        if (rowData.size() != int(height * stride))
            return {};
        auto *data = reinterpret_cast<uint8_t *>(rowData.data());
        for (int i = 0; i < rowData.size(); i += 2)
            std::swap(data[i], data[i + 1]);
        return fromUyvy({ data, VIDEO_INPUT_WIDTH, height, stride, static_cast<video_input_standard_t>(standard), true, 0 },
                        target);
    }
    return {};
}

struct RoutingVideoPreview::Sources {
    using Clock = std::chrono::steady_clock;
    struct Entry {
        Clock::time_point lastUsed;
        Source source;
    };
    std::map<QString, Entry> entries;
    Nodes audioInputs;
    QVector<int16_t> audioScratch;

    static QString key(const Node &node, int standard)
    {
        return QStringLiteral("%1/%2/%3").arg(standard).arg(node.kind).arg(node.value);
    }

    Source &open(const Node &node, int standard, const QSize &size, int mode)
    {
        const bool still = node.kind == Pattern || node.kind == Raw || node.kind == Image;
        const QSize sampleSize = still ? size : QSize();
        const auto id = key(node, standard) +
            QStringLiteral("\n%1/%2/%3").arg(mode).arg(sampleSize.width()).arg(sampleSize.height());
        auto [it, fresh] = entries.try_emplace(id);
        auto &entry = it->second;
        entry.lastUsed = Clock::now();
        if (!fresh)
            return entry.source;
        if (still) {
            entry.source.still = qtVideoInputStillThumbnail(node, standard, size);
        } else {
            const auto value = node.value.toUtf8();
            const video_input_config_t config{ videoMode(node.kind), standard, value.constData(), value.constData(),
                                               value.constData(), video_input_ffmpeg, video_input_aspect, mode };
            char error[256]{};
            entry.source.ops = &qtVideoInputSourceOps;
            entry.source.context = entry.source.ops->open(&config, error, sizeof(error));
        }
        return entry.source;
    }
};

RoutingVideoPreview::RoutingVideoPreview() : sources(std::make_unique<Sources>()) {}
RoutingVideoPreview::~RoutingVideoPreview() = default;

void
RoutingVideoPreview::clear()
{
    sources->entries.clear();
}

void
RoutingVideoPreview::expireSources()
{
    const auto now = Sources::Clock::now();
    for (auto it = sources->entries.begin(); it != sources->entries.end();) {
        if (now - it->second.lastUsed > std::chrono::seconds(2))
            it = sources->entries.erase(it);
        else
            ++it;
    }
}

QImage
RoutingVideoPreview::frame(const Node &node, int standard, const QSize &size, bool *waiting)
{
    if (waiting)
        *waiting = false;
    if (node.kind != Video && ((node.kind != Pattern && node.kind != Raw) || standard == video_input_standard)) {
        bool applied = false;
        auto image = previewSource(node, size, &applied);
        if (waiting)
            *waiting = applied;
        if (!image.isNull() || (applied && node.kind != Image))
            return image;
    }
    if (node.value.isEmpty() && node.kind != Screen && node.kind != Pattern)
        return {};
    auto &source = sources->open(node, standard, size, VIDEO_INPUT_PREVIEW_VIDEO);
    if (!source.still.isNull() || !source.context)
        return source.still;
    video_input_frame_t pixels{};
    void *ref = nullptr;
    QImage image;
    if (waiting)
        *waiting = true;
    /* Standalone preview decoders need a clock even with the VM paused.
       The shared live graph is sampled separately, without advancing it. */
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const auto timeUs = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    if (source.ops->acquire_frame(source.context, uint64_t(timeUs), &pixels, &ref))
        image = fromUyvy(pixels, size.isValid() ? QSize(4, 3).scaled(size, Qt::KeepAspectRatio) : QSize());
    if (ref)
        source.ops->release_frame(source.context, ref);
    return image;
}

QImage
RoutingVideoPreview::blockFrame(const Node &draft, const Nodes &nodes, int standard)
{
    QHash<int, QImage> rendered;
    const auto render = [&](auto &&self, int id) -> QImage {
        if (rendered.contains(id))
            return rendered.value(id);
        const Node *node = id == draft.id ? &draft : find(nodes, id);
        if (!node)
            return {};
        QImage image;
        if (ports(node->kind)) {
            image = processVideoNode(*node, self(self, node->inputs[0]),
                                     ports(node->kind) == 2 ? self(self, node->inputs[1]) : QImage());
        } else {
            image = frame(*node, standard, {});
        }
        rendered.insert(id, image);
        return image;
    };
    auto image = render(render, draft.id);
    if (!image.isNull() && isOutput(draft.kind)) {
        const auto *direct = directVideoSource(nodes, draft.inputs[0]);
        if (!direct || (direct->kind != Pattern && direct->kind != Raw)) {
            const QSize signalSize(VIDEO_INPUT_WIDTH, video_input_standard_is_50hz(standard) ? VIDEO_INPUT_PAL_HEIGHT : VIDEO_INPUT_NTSC_HEIGHT);
            image = onCanvas(image.scaled(signalSize, Qt::KeepAspectRatio, Qt::SmoothTransformation), signalSize);
        }
    }
    return image;
}

void
RoutingVideoPreview::setAudioRoutes(const Nodes &nodes)
{
    sources->audioInputs.clear();
    QHash<int, int> branchSources;
    const auto sourceId = [&](auto &&self, int id) -> int {
        if (branchSources.contains(id))
            return branchSources.value(id);
        const auto *node = find(nodes, id);
        if (!node)
            return 0;
        int source = node->kind == Video || node->kind == Stream ? id : 0;
        if (!source && ports(node->kind)) {
            source = self(self, node->inputs[0]);
            if (!source && ports(node->kind) == 2)
                source = self(self, node->inputs[1]);
        }
        branchSources.insert(id, source);
        return source;
    };

    QSet<QPair<int, QString>> decoded;
    for (const auto &node : nodes) {
        if (!isOutput(node.kind) || node.hidden)
            continue;
        const auto *input = find(nodes, sourceId(sourceId, node.id));
        if (!input || input->value.isEmpty())
            continue;
        const auto key = qMakePair(int(input->kind), input->value);
        if (decoded.contains(key))
            continue;
        decoded.insert(key);
        sources->audioInputs.append(*input);
    }
}

size_t
RoutingVideoPreview::readAudio(int standard, int16_t *buffer, size_t frames)
{
    if (sources->audioInputs.isEmpty() || !frames)
        return 0;
    auto &pcm = sources->audioScratch;
    if (size_t(pcm.size()) < frames * 2)
        pcm.resize(int(frames * 2));
    size_t available = 0;
    for (const auto &input : std::as_const(sources->audioInputs)) {
        auto &source = sources->open(input, standard, {}, VIDEO_INPUT_PREVIEW_AUDIO);
        if (!source.context)
            continue;
        const uint64_t timeUs = source.previewFrame * 1000000 / VIDEO_INPUT_AUDIO_RATE;
        /* A file decoder produces both streams. Consume the picture as well
           so a pending frame cannot hold back the requested audio. */
        video_input_frame_t discarded{};
        void *ref = nullptr;
        source.ops->acquire_frame(source.context, timeUs, &discarded, &ref);
        if (ref)
            source.ops->release_frame(source.context, ref);
        const uint64_t first = source.ops->audio_clock(source.context, timeUs);
        const size_t count = source.ops->read_audio(source.context, pcm.data(), frames, first);
        source.previewFrame += frames;
        for (size_t sample = 0; sample < count * 2; ++sample)
            buffer[sample] = int16_t(std::clamp(int(buffer[sample]) + pcm[int(sample)], int(INT16_MIN), int(INT16_MAX)));
        available = std::max(available, count);
    }
    return available;
}
