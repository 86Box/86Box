/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_inputgraph.hpp"

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRectF>
#include <QSet>

#include <algorithm>
#include <functional>

extern "C" {
#include <86box/input_routing.h>
}

namespace InputGraph {
QString
name(Kind kind)
{
    switch (kind) {
        case Output:
        case AudioSlot:
        case MidiSlot:
        case VideoSlot: return QCoreApplication::translate("InputGraph", "Output");
        case DisplayCard: return QCoreApplication::translate("InputGraph", "Video card");
        case Monitor: return QCoreApplication::translate("InputGraph", "Monitor");
        case MainMix: return QCoreApplication::translate("InputGraph", "Main mix");
        case FileOutput: return QCoreApplication::translate("InputGraph", "File output");
        case MonitorWindow: return QCoreApplication::translate("InputGraph", "Monitor window");
        case NetworkCard: return QCoreApplication::translate("InputGraph", "Network card");
        case NetworkHost: return QCoreApplication::translate("InputGraph", "Host network");
        case AudioCard: return QCoreApplication::translate("InputGraph", "Sound card");
        case HostPlayback: return QCoreApplication::translate("InputGraph", "Host audio output");
        case GuestMidi: return QCoreApplication::translate("InputGraph", "Guest MIDI output");
        case MidiPlaybackDevice: return QCoreApplication::translate("InputGraph", "MIDI destination");
        case Pattern: return QCoreApplication::translate("InputGraph", "Test pattern");
        case Image: return QCoreApplication::translate("InputGraph", "Image");
        case Video: return QCoreApplication::translate("InputGraph", "Video file");
        case Stream: return QCoreApplication::translate("InputGraph", "Network stream");
        case Raw: return QCoreApplication::translate("InputGraph", "Raw YUYV file");
        case Screen: return QCoreApplication::translate("InputGraph", "Screen capture");
        case Camera: return QCoreApplication::translate("InputGraph", "Webcam");
        case Crop: return QCoreApplication::translate("InputGraph", "Crop");
        case Resize: return QCoreApplication::translate("InputGraph", "Resize");
        case Stretch: return QCoreApplication::translate("InputGraph", "Stretch");
        case Split: return QCoreApplication::translate("InputGraph", "Splitter");
        case Overlay: return QCoreApplication::translate("InputGraph", "Overlay");
        case SideBySide: return QCoreApplication::translate("InputGraph", "Side by side");
        case HostAudio: return QCoreApplication::translate("InputGraph", "Host audio input");
        case VideoAudio: return QCoreApplication::translate("InputGraph", "TV and capture audio");
        case Gain: return QCoreApplication::translate("InputGraph", "Gain");
        case Mix: return QCoreApplication::translate("InputGraph", "Mixer");
        case HostMidi: return QCoreApplication::translate("InputGraph", "Host MIDI input");
        case MidiChannel: return QCoreApplication::translate("InputGraph", "Channel filter");
        case Merge: return QCoreApplication::translate("InputGraph", "Merge");
    }
    return {};
}

int
ports(Kind kind)
{
    switch (kind) {
        case Output:
        case AudioSlot:
        case VideoSlot:
        case Monitor:
        case FileOutput:
        case MonitorWindow:
        case HostPlayback:
        case MidiPlaybackDevice:
        case NetworkHost:
        case Crop:
        case Resize:
        case Stretch:
        case Split:
        case Gain:
        case MidiChannel:
            return 1;
        case Overlay:
        case SideBySide:
        case Mix:
        case Merge:
        case MidiSlot:
            return 2;
        default:
            return 0;
    }
}

QString
portName(Kind kind, int port)
{
    if (kind == MidiSlot)
        return port == 0 ? QCoreApplication::translate("InputGraph", "MIDI")
                         : QCoreApplication::translate("InputGraph", "MPU-401");
    if (kind == Overlay)
        return port == 0 ? QCoreApplication::translate("InputGraph", "Background")
                         : QCoreApplication::translate("InputGraph", "Foreground");
    if (ports(kind) == 2)
        return QCoreApplication::translate("InputGraph", "Input %1").arg(port + 1);
    return QCoreApplication::translate("InputGraph", "Input");
}

bool
isHardwareSlot(Kind kind)
{
    return kind == AudioSlot || kind == MidiSlot || kind == VideoSlot;
}

bool
isOutput(Kind kind)
{
    return kind == Output || kind == FileOutput || kind == Monitor || kind == MonitorWindow || kind == HostPlayback ||
           kind == MidiPlaybackDevice || kind == NetworkHost || isHardwareSlot(kind);
}

bool
isFixed(Kind kind)
{
    return isHardwareSlot(kind) || kind == DisplayCard || kind == Monitor || kind == AudioCard ||
           kind == MainMix || kind == HostPlayback || kind == GuestMidi || kind == MidiPlaybackDevice ||
           kind == NetworkCard || kind == NetworkHost;
}

Nodes
displayOutputNodes(const QString &primary, const QString &secondary)
{
    Nodes nodes;
    for (const auto &cardName : { primary, secondary }) {
        const int slot = nodes.size() / 2;
        const int row = 16 + slot * 90;
        Node card;
        card.id = 1 + slot * 2;
        card.kind = DisplayCard;
        card.hardwareSlot = slot;
        card.value = cardName;
        card.position = QPointF(16, row);
        nodes.append(card);

        Node monitor;
        monitor.id = card.id + 1;
        monitor.kind = Monitor;
        monitor.hardwareSlot = slot;
        monitor.inputs[0] = card.id;
        monitor.position = QPointF(263, row);
        nodes.append(monitor);
    }
    return nodes;
}

QRect
monitorCrop(const Node &window, const QSize &frameSize)
{
    if (frameSize.isEmpty())
        return {};
    const int left = std::clamp(window.x, 0, 99);
    const int top = std::clamp(window.y, 0, 99);
    const int right = left + std::clamp(window.width, 1, 100 - left);
    const int bottom = top + std::clamp(window.height, 1, 100 - top);
    const int x = frameSize.width() * left / 100;
    const int y = frameSize.height() * top / 100;
    return QRect(x, y, std::max(1, frameSize.width() * right / 100 - x),
                 std::max(1, frameSize.height() * bottom / 100 - y));
}

int
endpointSlot(const Endpoint &endpoint, int domain)
{
    if (domain != INPUT_ROUTE_VIDEO)
        return endpoint.soundSlot;
    return endpoint.captureSlot >= 0 ? CaptureSlotBase + endpoint.captureSlot : endpoint.displaySlot;
}

bool
available(Kind kind, int domain)
{
    if (domain == VideoPlayback)
        return kind == DisplayCard || kind == Monitor || kind == MonitorWindow;
    if (domain == AudioPlayback)
        return kind == AudioCard || kind == HostPlayback;
    if (domain == MidiPlayback)
        return kind == GuestMidi || kind == MidiPlaybackDevice;
    if (domain == Network)
        return kind == NetworkCard || kind == NetworkHost;
    if (kind == Output || kind == Split)
        return true;
    switch (domain) {
        case INPUT_ROUTE_VIDEO: return kind == VideoSlot || (kind >= Pattern && kind <= SideBySide);
        case INPUT_ROUTE_AUDIO: return kind == AudioSlot || (kind >= HostAudio && kind <= Mix);
        case INPUT_ROUTE_MIDI:  return kind == MidiSlot || (kind >= HostMidi && kind <= Merge);
    }
    return false;
}

const Node *
find(const Nodes &nodes, int id)
{
    auto it = std::find_if(nodes.cbegin(), nodes.cend(), [id](const Node &node) { return node.id == id; });
    return it == nodes.cend() ? nullptr : &*it;
}

bool
canConnect(const Nodes &nodes, int source, int destination, int port)
{
    const Node *sink = find(nodes, destination);
    if (!sink || sink->kind == Monitor || port < 0 || port >= ports(sink->kind))
        return false;
    if (source == 0)
        return true;
    const Node *start = find(nodes, source);
    if (sink->kind == FileOutput)
        return start && (start->kind == MainMix || start->kind == Monitor || start->kind == AudioCard || start->kind == GuestMidi);
    if (sink->kind == MonitorWindow)
        return start && start->kind == Monitor;
    if (!start || start->kind == MainMix || isOutput(start->kind))
        return false;

    QSet<int> seen;
    QVector<int> pending { source };
    while (!pending.isEmpty()) {
        const int id = pending.takeLast();
        if (id == destination)
            return false;
        if (seen.contains(id))
            continue;
        seen.insert(id);
        if (const Node *node = find(nodes, id)) {
            for (int i = 0; i < ports(node->kind); ++i) {
                if (node->inputs[i])
                    pending.append(node->inputs[i]);
            }
        }
    }
    return true;
}

Nodes
decode(const QByteArray &encoded, int domain)
{
    const bool playback = domain == VideoPlayback;
    Nodes nodes = playback ? displayOutputNodes({}, {}) : Nodes{};
    const auto root = QJsonDocument::fromJson(QByteArray::fromBase64(encoded)).object();
    if (root.value(QStringLiteral("version")).toInt() != 1)
        return nodes;
    const auto array = root.value(QStringLiteral("nodes")).toArray();
    QSet<QString> outputs;
    QSet<int> hardwareSlots;
    int ordinaryNodes = 0;
    for (const auto &entry : array) {
        const QJsonObject data = entry.toObject();
        const int id = data.value(QStringLiteral("id")).toInt();
        const auto kind = static_cast<Kind>(data.value(QStringLiteral("kind")).toInt(-1));
        if (id < 1 || id > 1000000 || find(nodes, id) || !available(kind, domain) ||
            (playback && (kind != MonitorWindow || ordinaryNodes >= MaxMonitorWindows)))
            continue;
        Node node;
        node.id = id;
        node.kind = kind;
        node.value = data.value(QStringLiteral("value")).toString().left(1024);
        node.label = data.value(QStringLiteral("label")).toString().simplified().left(80);
        node.hidden = kind == Output && data.value(QStringLiteral("hidden")).toBool();
        if (isHardwareSlot(kind)) {
            node.hardwareSlot = data.value(QStringLiteral("slot")).toInt(-1);
            if (node.hardwareSlot < 0 || node.hardwareSlot >= HardwareSlotLimit || hardwareSlots.contains(node.hardwareSlot))
                continue;
            hardwareSlots.insert(node.hardwareSlot);
            if (kind == MidiSlot)
                node.secondary = data.value(QStringLiteral("secondary")).toString().left(1024);
        } else if (ordinaryNodes >= INPUT_ROUTE_LIMIT)
            continue;
        if (kind == Output) {
            if (node.value.isEmpty() || outputs.contains(node.value))
                continue;
            outputs.insert(node.value);
        }
        node.position = QPointF(std::clamp(data.value(QStringLiteral("px")).toDouble(), -8000.0, 8000.0),
                                std::clamp(data.value(QStringLiteral("py")).toDouble(), -8000.0, 8000.0));
        node.x = std::clamp(data.value(QStringLiteral("x")).toInt(), -4096, 4096);
        node.y = std::clamp(data.value(QStringLiteral("y")).toInt(), -4096, 4096);
        node.width = std::clamp(data.value(QStringLiteral("width")).toInt(320), 1, 2048);
        node.height = std::clamp(data.value(QStringLiteral("height")).toInt(240), 1, 2048);
        if (kind == MonitorWindow) {
            node.x = std::clamp(node.x, 0, 99);
            node.y = std::clamp(node.y, 0, 99);
            node.width = std::min(node.width, 100 - node.x);
            node.height = std::min(node.height, 100 - node.y);
        }
        node.amount = std::clamp(data.value(QStringLiteral("amount")).toInt(100), 0, 400);
        node.keepCanvas = data.value(QStringLiteral("keep")).toBool();
        if (kind == Resize)
            node.resizePercent = std::clamp(data.value(QStringLiteral("resizePercent")).toInt(), 0, MaxResizePercent);
        nodes.append(node);
        ordinaryNodes += !isHardwareSlot(kind);
    }
    for (const auto &entry : array) {
        const auto data = entry.toObject();
        const int id = data.value(QStringLiteral("id")).toInt();
        const auto inputs = data.value(QStringLiteral("in")).toArray();
        auto it = std::find_if(nodes.begin(), nodes.end(), [id](const Node &node) { return node.id == id; });
        if (it == nodes.end() || (playback && it->kind != MonitorWindow))
            continue;
        for (int port = 0; port < std::min(int(inputs.size()), ports(it->kind)); ++port) {
            const int source = inputs.at(port).toInt();
            if (canConnect(nodes, source, id, port))
                it->inputs[port] = source;
        }
    }
    return nodes;
}

QByteArray
encode(const Nodes &nodes)
{
    QJsonArray array;
    for (const Node &node : nodes) {
        QJsonObject data {
            { QStringLiteral("id"), node.id }, { QStringLiteral("kind"), node.kind },
            { QStringLiteral("in"), QJsonArray{ node.inputs[0], node.inputs[1] } },
            { QStringLiteral("px"), node.position.x() }, { QStringLiteral("py"), node.position.y() },
            { QStringLiteral("value"), node.value }, { QStringLiteral("x"), node.x },
            { QStringLiteral("y"), node.y }, { QStringLiteral("width"), node.width },
            { QStringLiteral("height"), node.height }, { QStringLiteral("amount"), node.amount },
            { QStringLiteral("keep"), node.keepCanvas }
        };
        if (!node.label.isEmpty())
            data.insert(QStringLiteral("label"), node.label);
        if (node.hidden)
            data.insert(QStringLiteral("hidden"), true);
        if (node.kind == Resize && node.resizePercent > 0)
            data.insert(QStringLiteral("resizePercent"), node.resizePercent);
        if (isHardwareSlot(node.kind)) {
            data.insert(QStringLiteral("slot"), node.hardwareSlot);
            if (node.kind == MidiSlot && !node.secondary.isEmpty())
                data.insert(QStringLiteral("secondary"), node.secondary);
        }
        array.append(data);
    }
    return QJsonDocument(QJsonObject{ { QStringLiteral("version"), 1 },
                                      { QStringLiteral("nodes"), array } })
        .toJson(QJsonDocument::Compact).toBase64();
}

bool
bindHardwareSlots(Nodes &nodes, int domain, const Endpoints &endpoints,
                  const QVector<int> &requestedSlots, int legacySource)
{
    const Kind kind = domain == INPUT_ROUTE_VIDEO ? VideoSlot : domain == INPUT_ROUTE_AUDIO ? AudioSlot : MidiSlot;
    bool changed = false;
    QSet<int> usedIds;
    for (const auto &node : nodes)
        usedIds.insert(node.id);
    int nextId = 1;
    int row = 0;
    for (int slot : requestedSlots) {
        const Endpoint *bindings[2] = {};
        for (const auto &endpoint : endpoints)
            if (endpointSlot(endpoint, domain) == slot)
                bindings[domain == INPUT_ROUTE_MIDI && endpoint.key.endsWith(QStringLiteral("/mpu")) ? 1 : 0] = &endpoint;

        auto existing = std::find_if(nodes.begin(), nodes.end(), [slot, kind](const Node &node) {
            return node.kind == kind && node.hardwareSlot == slot;
        });
        const bool present = existing != nodes.end();
        Node slotNode;
        if (present)
            slotNode = *existing;
        else
            slotNode.position = QPointF(354, 16 + row * 84);
        ++row;

        int migrated[2] = {};
        const Node *anchor = nullptr;
        for (int port = 0; port < ports(kind); ++port) {
            if (!bindings[port])
                continue;
            const auto prior = std::find_if(nodes.cbegin(), nodes.cend(), [&](const Node &node) {
                return node.kind == Output && node.value == bindings[port]->key;
            });
            if (prior != nodes.cend()) {
                migrated[port] = prior->id;
                if (!present) {
                    if (!anchor || ((!anchor->inputs[0] || anchor->hidden) && prior->inputs[0] && !prior->hidden))
                        anchor = &*prior;
                    if (slotNode.label.isEmpty())
                        slotNode.label = prior->label;
                    slotNode.inputs[port] = prior->hidden ? 0 : prior->inputs[0];
                }
            } else if (!present && bindings[port]->legacy)
                slotNode.inputs[port] = legacySource;
        }
        if (anchor) {
            slotNode.id = anchor->id;
            slotNode.position = anchor->position;
        }

        const QString key = bindings[0] ? bindings[0]->key : QString();
        const QString secondary = bindings[1] ? bindings[1]->key : QString();
        changed |= migrated[0] || migrated[1] || (present && (slotNode.value != key || slotNode.secondary != secondary));
        slotNode.kind = kind;
        slotNode.hardwareSlot = slot;
        slotNode.value = key;
        slotNode.secondary = secondary;
        if (present)
            *existing = slotNode;
        else if (!slotNode.id) {
            while (usedIds.contains(nextId))
                ++nextId;
            slotNode.id = nextId++;
            const QSizeF spacing(160, 84);
            while (std::any_of(nodes.cbegin(), nodes.cend(), [&](const Node &node) {
                return !node.hidden && QRectF(node.position, spacing).intersects(QRectF(slotNode.position, spacing));
            }))
                slotNode.position.ry() += spacing.height();
        }
        nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const Node &node) {
            return node.kind == Output && (node.id == migrated[0] || node.id == migrated[1]);
        }), nodes.end());
        if (!present)
            nodes.append(slotNode);
    }
    return changed;
}

AudioRoutes
audioRoutes(const Nodes &nodes)
{
    AudioRoutes routes;
    std::function<input_audio_route_t(int)> audio = [&](int id) -> input_audio_route_t {
        if (routes.gains.contains(id))
            return routes.gains.value(id);
        const Node *node = find(nodes, id);
        if (!node)
            return {};
        auto gain = audio(node->inputs[0]);
        switch (node->kind) {
            case HostAudio: {
                int slot = routes.devices.indexOf(node->value);
                if (slot < 0 && routes.devices.size() < INPUT_ROUTE_HOSTS && !node->value.contains(QChar::Null)) {
                    slot = routes.devices.size();
                    routes.devices.append(node->value);
                }
                if (slot >= 0)
                    gain.host[slot] = 1;
                break;
            }
            case VideoAudio: gain.video = 1; break;
            case Gain:
                for (auto &level : gain.host)
                    level *= node->amount / 100.0f;
                gain.video *= node->amount / 100.0f;
                break;
            case Mix: {
                const auto second = audio(node->inputs[1]);
                for (int i = 0; i < INPUT_ROUTE_HOSTS; ++i)
                    gain.host[i] += second.host[i];
                gain.video += second.video;
                break;
            }
            default: break;
        }
        for (auto &level : gain.host)
            level = std::min(level, 64.0f);
        gain.video = std::min(gain.video, 64.0f);
        routes.gains.insert(id, gain);
        return gain;
    };
    /* Prioritize connected devices when importing an oversized graph. */
    for (const auto &node : nodes)
        if (isOutput(node.kind) && !node.hidden && !node.value.isEmpty())
            audio(node.id);
    for (const auto &node : nodes)
        audio(node.id);
    return routes;
}

QHash<int, uint32_t>
midiRoutes(const Nodes &nodes)
{
    QHash<int, uint32_t> midiCache;
    std::function<uint32_t(int)> midi = [&](int id) -> uint32_t {
        if (midiCache.contains(id))
            return midiCache.value(id);
        const Node *node = find(nodes, id);
        if (!node)
            return 0;
        uint32_t mask = midi(node->inputs[0]);
        if (node->kind == HostMidi)
            mask = 0x1ffff;
        else if (node->kind == MidiChannel)
            mask &= 0x10000 | (1u << (std::clamp(node->amount, 1, 16) - 1));
        else if (node->kind == Merge)
            mask |= midi(node->inputs[1]);
        midiCache.insert(id, mask);
        return mask;
    };
    for (const auto &node : nodes)
        midi(node.id);
    return midiCache;
}

void
applyAudioMidi(int domain)
{
    input_route_compile(domain);
    const auto nodes = decode(input_route_graph(domain), domain);
    if (domain == INPUT_ROUTE_AUDIO) {
        const auto routes = audioRoutes(nodes);
        for (int i = 1; i < routes.devices.size(); ++i)
            input_route_set_host(i, routes.devices[i].toUtf8().constData());
        for (const auto &node : nodes)
            if (isOutput(node.kind) && !node.hidden && !node.value.isEmpty())
                input_route_add_audio(node.value.toUtf8().constData(), routes.gains.value(node.id));
    } else {
        const auto routes = midiRoutes(nodes);
        for (const auto &node : nodes) {
            if (!isOutput(node.kind) || node.hidden)
                continue;
            if (!node.value.isEmpty())
                input_route_add_midi(node.value.toUtf8().constData(), routes.value(node.inputs[0]));
            if (node.kind == MidiSlot && !node.secondary.isEmpty())
                input_route_add_midi(node.secondary.toUtf8().constData(), routes.value(node.inputs[1]));
        }
    }
}
}
