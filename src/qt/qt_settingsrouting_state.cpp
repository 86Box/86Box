/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_settingsinputrouting.hpp"
#include "qt_settingssound.hpp"
#include "qt_defs.hpp"
#include <algorithm>
#include <iterator>

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/device.h>
#include <86box/input_routing.h>
#include <86box/sound.h>
#include <86box/video.h>
#include <86box/vid_video_input.h>
}

using namespace InputGraph;

namespace InputGraph {
const int CdromRouteBase     = SOUND_PLAYBACK_COUNT;
const int SubSourceRouteBase = SOUND_PLAYBACK_COUNT + CDROM_NUM;
}

namespace {
QStringList
outputNames(const sound_output_list_t *outputs)
{
    QStringList names;
    if (outputs) {
        for (int i = 0; i < outputs->count; ++i)
            names.append(QString::fromUtf8(outputs->names[i]));
        names.removeDuplicates();
    }
    return names;
}

sound_output_list_t
outputList(const QStringList &names)
{
    sound_output_list_t outputs {};
    for (const auto &name : names) {
        if (outputs.count == SOUND_ROUTE_OUTPUTS)
            break;
        qstrncpy(outputs.names[outputs.count++], name.toUtf8().constData(), sizeof(outputs.names[0]));
    }
    return outputs;
}
}

void
SettingsInputRouting::loadRoutingState()
{
    if (domain == INPUT_ROUTE_VIDEO)
        std::copy_n(capture_cards, CAPTURE_CARD_MAX, captureCards);
    if (domain == AudioPlayback) {
        for (int source = 0; source < SOUND_PLAYBACK_COUNT; ++source) {
            auto names = outputNames(sound_playback_get_outputs(source));
            if (names.isEmpty())
                names.append(QString());
            playbackDevices.append(names);
        }
        for (int i = 0; i < CDROM_NUM; ++i)
            cdromSoundOn[i] = cdromSoundInitial[i] = cdrom[i].sound_on ? 1 : 0;
        const int liveCount = sound_source_get_card_count();
        for (int i = 0; i < liveCount; ++i) {
            const int route = sound_source_get_playback_route(i);
            if (route < 0 || route >= SOUND_CARD_MAX)
                continue;
            const QString what  = QString::fromUtf8(sound_source_get_what(i));
            const bool    muted = sound_source_get_muted(i) != 0;
            const auto    dev   = outputNames(sound_source_get_outputs(i));
            subSources.append({ i, route, what, muted, muted, dev, dev });
        }
    }
}

void
SettingsInputRouting::setCdromDrives(const QVector<QPair<int, QString>> &drives)
{
    cdromDrives = drives;
    // The old CD bus key represented every drive. Expand it for editing
    // without rewriting a saved route until the user actually changes it.
    if (domain == AudioPlayback && !drives.isEmpty()) {
        for (auto &file : files) {
            if (!file.sources.removeAll(QStringLiteral("slot:%1").arg(int(SOUND_PLAYBACK_CD))))
                continue;
            for (const auto &drive : drives) {
                const auto key = Recording::cdSource(drive.first);
                if (drive.first >= 0 && drive.first < CDROM_NUM && !file.sources.contains(key))
                    file.sources.append(key);
            }
        }
    }
}

QString
SettingsInputRouting::fileSource(const Node &src) const
{
    if (src.kind == Monitor)
        return QString::number(src.hardwareSlot);
    if (src.kind == GuestMidi)
        return "midi";
    if (src.kind == MainMix)
        return "mix";
    if (src.kind != AudioCard)
        return {};
    int slot = src.hardwareSlot;
    if (slot >= SubSourceRouteBase)
        return "key:" + QString::fromUtf8(sound_source_get_key(subSources.at(slot - SubSourceRouteBase).sourceIndex));
    if (slot >= CdromRouteBase)
        return Recording::cdSource(slot - CdromRouteBase);
    return QStringLiteral("slot:%1").arg(slot);
}

void
SettingsInputRouting::disconnectFile(int source, int destination)
{
    auto *src  = node(source);
    auto *sink = node(destination);
    if (src && sink && sink->kind == FileOutput) {
        auto &file = files[sink->hardwareSlot];
        file.sources.removeAll(fileSource(*src));
        if (file.sources.isEmpty())
            sink->secondary = tr("Disconnected");
        filesDirty = true;
        rebuildScene();
    }
}

bool
SettingsInputRouting::canDisconnect(int source, int destination) const
{
    const auto *sink = InputGraph::find(nodes, destination);
    if (!sink)
        return false;
    if (domain == Network)
        return std::any_of(networkWires.cbegin(), networkWires.cend(),
                           [source](const auto &wire) { return wire.card == source && !wire.fixed; });
    /* A video card is always on its monitor. */
    return domain != VideoPlayback || sink->kind != Monitor;
}

void
SettingsInputRouting::disconnectNodes(int source, int destination, int port)
{
    const auto *src  = node(source);
    const auto *sink = node(destination);
    if (!src || !sink || !canDisconnect(source, destination))
        return;
    if (sink->kind == FileOutput)
        disconnectFile(source, destination);
    else if (domain == Network)
        disconnectNetwork(source);
    else if (domain == AudioPlayback) {
        auto targets = playbackTargets(src->hardwareSlot);
        targets.removeAll(sink->value);
        setPlaybackTargets(src->hardwareSlot, targets);
        setStatus();
        rebuildScene();
    } else if (domain == MidiPlayback) {
        soundSettings->selectMidiOutput(0);
        refreshSoundOutput();
    } else
        connectNodes(0, destination, port);
}

QStringList
SettingsInputRouting::playbackTargets(int slot) const
{
    if (slot >= SubSourceRouteBase) {
        const auto &sub = subSources[slot - SubSourceRouteBase];
        if (sub.muted || !(playbackRoutes & (1u << sub.cardSlot)))
            return {};
        return sub.devices.isEmpty() ? playbackDevices[sub.cardSlot] : sub.devices;
    }
    if (slot >= CdromRouteBase) {
        if (!cdromSoundOn[slot - CdromRouteBase])
            return {};
        slot = SOUND_PLAYBACK_CD;
    }
    return (playbackRoutes & (1u << slot)) ? playbackDevices[slot] : QStringList {};
}

void
SettingsInputRouting::setPlaybackTargets(int slot, const QStringList &targets)
{
    const bool connected = !targets.isEmpty();
    if (slot >= SubSourceRouteBase) {
        auto &sub = subSources[slot - SubSourceRouteBase];
        sub.muted = !connected;
        if (connected) {
            if (!(playbackRoutes & (1u << sub.cardSlot))) {
                for (auto &other : subSources)
                    if (&other != &sub && other.cardSlot == sub.cardSlot)
                        other.muted = true;
            }
            sub.devices = targets == playbackDevices[sub.cardSlot] ? QStringList {} : targets;
            playbackRoutes |= 1u << sub.cardSlot;
        }
        return;
    }
    if (slot >= CdromRouteBase) {
        if (connected && !(playbackRoutes & (1u << SOUND_PLAYBACK_CD)))
            std::fill(std::begin(cdromSoundOn), std::end(cdromSoundOn), 0);
        cdromSoundOn[slot - CdromRouteBase] = connected;
        if (!connected)
            return;
        slot = SOUND_PLAYBACK_CD;
    }
    if (connected) {
        playbackDevices[slot] = targets;
        playbackRoutes |= 1u << slot;
    } else {
        playbackRoutes &= ~(1u << slot);
    }
}

void
SettingsInputRouting::setEndpoints(const Endpoints &current)
{
    endpoints              = current;
    const auto hasEndpoint = [&](int slot) {
        return std::any_of(endpoints.cbegin(), endpoints.cend(), [this, slot](const Endpoint &ep) {
            return endpointSlot(ep, domain) == slot;
        });
    };
    const auto isWired = [&](int slot) {
        return std::any_of(nodes.cbegin(), nodes.cend(), [slot](const Node &item) {
            return isHardwareSlot(item.kind) && item.hardwareSlot == slot && (item.inputs[0] || item.inputs[1]);
        });
    };
    QVector<int> slotsToBind;
    if (domain == INPUT_ROUTE_VIDEO) {
        for (int slot = 0; slot < GFXCARD_MAX; ++slot)
            if (hasEndpoint(slot) || isWired(slot))
                slotsToBind.append(slot);
        for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot) {
            const int key = CaptureSlotBase + slot;
            if (captureCards[slot] != CAPTURE_CARD_NONE || hasEndpoint(key) || isWired(key))
                slotsToBind.append(key);
        }
    } else {
        for (int slot = 0; slot < SOUND_CARD_MAX; ++slot) {
            const bool installed = soundSettings && !soundSettings->soundCardName(slot).isEmpty();
            if (installed || hasEndpoint(slot) || isWired(slot))
                slotsToBind.append(slot);
        }
    }
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const Node &item) {
                    return isHardwareSlot(item.kind) && !slotsToBind.contains(item.hardwareSlot) && !item.inputs[0] && !item.inputs[1];
                }),
                nodes.end());
    modified |= bindHardwareSlots(nodes, domain, endpoints, slotsToBind, legacy ? legacySource : 0);

    int row = slotsToBind.size();
    for (const auto &endpoint : endpoints) {
        if (endpointSlot(endpoint, domain) >= 0)
            continue;
        auto existing = std::find_if(nodes.begin(), nodes.end(), [&endpoint](const Node &node) {
            return node.kind == Output && node.value == endpoint.key;
        });
        if (existing == nodes.end()) {
            const int id = addNode(Output, QPointF(354, 16 + row * 78), endpoint.key);
            if (id && legacy && endpoint.legacy)
                node(id)->inputs[0] = legacySource;
        }
        ++row;
    }

    if (const auto *active = node(selected); !active || !visibleNode(*active))
        selected = 0;
    setStatus();
    rebuildScene();
}

void
SettingsInputRouting::connectNodes(int source, int destination, int port, bool replace)
{
    if (auto *sink = node(destination); sink && sink->kind == FileOutput) {
        const auto *src = node(source);
        if (!src || fileSource(*src).isEmpty())
            return;
        auto      &list = files[sink->hardwareSlot].sources;
        const auto key  = fileSource(*src);
        if (replace || domain != AudioPlayback || key == "mix" || list.contains("mix"))
            list.clear();
        if (!list.contains(key))
            list.append(key);
        sink->secondary = Recording::summary(files[sink->hardwareSlot]);
        filesDirty      = true;
        rebuildScene();
        return;
    }
    if (domain == Network) {
        connectNetwork(source, destination, port);
        return;
    }
    if (domain == AudioPlayback) {
        const auto *card = node(source);
        const auto *sink = node(destination);
        if (card && card->kind == AudioCard && sink && sink->kind == HostPlayback) {
            const int slot    = card->hardwareSlot;
            auto      targets = replace ? QStringList {} : playbackTargets(slot);
            if (targets.contains(sink->value))
                return;
            if (targets.size() >= SOUND_ROUTE_OUTPUTS) {
                setStatus(tr("A source can use up to %1 outputs.").arg(SOUND_ROUTE_OUTPUTS));
                return;
            }
            if (sink->value.isEmpty())
                targets.prepend(sink->value);
            else
                targets.append(sink->value);
            setPlaybackTargets(slot, targets);
            setStatus();
            rebuildScene();
        }
        return;
    }
    if (domain == MidiPlayback) {
        editProperties(destination);
        return;
    }
    if (!canConnect(nodes, source, destination, port)) {
        setStatus(tr("This connection would create a loop."));
        return;
    }
    auto &input = node(destination)->inputs[port];
    if (input != source) {
        input          = source;
        routingChanged = modified = true;
    }
    selected = destination;
    setStatus();
    rebuildScene();
}

int
SettingsInputRouting::changed() const
{
    if (filesDirty)
        return SETTINGS_ROUTING_CHANGED;
    if (domain == AudioPlayback) {
        for (int source = 0; source < SOUND_PLAYBACK_COUNT; ++source)
            if (playbackDevices[source] != outputNames(sound_playback_get_outputs(source)))
                return SETTINGS_ROUTING_CHANGED;
        for (int i = 0; i < CDROM_NUM; ++i)
            if (cdromSoundOn[i] != cdromSoundInitial[i])
                return SETTINGS_ROUTING_CHANGED;
        for (const auto &sub : subSources)
            if (sub.muted != sub.initialMuted || sub.devices != sub.initialDevices)
                return SETTINGS_ROUTING_CHANGED;
        return playbackRoutes != sound_playback_get_routes() ? SETTINGS_ROUTING_CHANGED : 0;
    }
    if (domain == MidiPlayback)
        return 0; /* The staged selection belongs to SettingsSound. */
    if (domain == VideoPlayback)
        return modified || showSecondaryMonitor != bool(show_second_monitors) ? SETTINGS_ROUTING_CHANGED : 0;
    if (domain == INPUT_ROUTE_VIDEO) {
        for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot)
            if (capture_cards[slot] != (captureSupported ? captureCards[slot] : CAPTURE_CARD_NONE))
                return SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET;
        return (modified || signalStandard != video_input_standard || signalRfChannel != video_input_rf_channel_for(video_input_standard, video_input_rf_channel))
            ? SETTINGS_ROUTING_CHANGED
            : 0;
    }
    if (routingChanged && domain == INPUT_ROUTE_MIDI)
        return SETTINGS_REQUIRE_HARD_RESET;
    return modified ? SETTINGS_ROUTING_CHANGED : 0;
}

void
SettingsInputRouting::save(int soft)
{
    if (audioFilePage) {
        for (auto &file : files) {
            if (!file.audio.isEmpty() && std::none_of(audioFilePage->files.cbegin(), audioFilePage->files.cend(), [&](const auto &t) { return t.id == file.audio; })) {
                file.audio.clear();
                filesDirty = true;
            }
        }
    }
    if (filesDirty) {
        Recording::save(domain - VideoPlayback, files);
        filesDirty = false;
    }
    if (!changed())
        return;
    if (domain == VideoPlayback) {
        if (modified) {
            Nodes windows;
            std::copy_if(nodes.cbegin(), nodes.cend(), std::back_inserter(windows), [](const Node &node) {
                return node.kind == MonitorWindow;
            });
            const auto encoded = windows.isEmpty() ? QByteArray {} : encode(windows);
            input_route_set_graph(ROUTE_VIDEO_OUTPUT, encoded.constData());
            emit videoOutputRoutesChanged();
        }
        emit nonPrimaryMonitorsChanged(showSecondaryMonitor);
        return;
    }
    if (domain == AudioPlayback) {
        bool moved = false;
        for (int source = 0; source < SOUND_PLAYBACK_COUNT; ++source) {
            if (playbackDevices[source] == outputNames(sound_playback_get_outputs(source)))
                continue;
            const auto outputs = outputList(playbackDevices[source]);
            sound_playback_set_outputs(source, &outputs);
            moved = true;
        }
        bool cdChanged = false;
        for (int i = 0; i < CDROM_NUM; ++i) {
            if (cdromSoundOn[i] != cdromSoundInitial[i]) {
                cdrom[i].sound_on    = cdromSoundOn[i];
                cdromSoundInitial[i] = cdromSoundOn[i];
                cdChanged            = true;
            }
        }
        for (auto &sub : subSources) {
            if (sub.muted != sub.initialMuted) {
                sound_source_set_muted(sub.sourceIndex, sub.muted ? 1 : 0);
                sub.initialMuted = sub.muted;
            }
            if (sub.devices != sub.initialDevices) {
                const auto outputs = outputList(sub.devices);
                sound_source_set_outputs(sub.sourceIndex, &outputs);
                sub.initialDevices = sub.devices;
                moved              = true;
            }
        }
        sound_playback_set_routes(playbackRoutes);
        if (soft && moved)
            sound_playback_apply();
        if (soft && cdChanged)
            sound_cd_thread_reset();
        return;
    }
    if (modified) {
        const auto encoded = encode(nodes);
        input_route_set_graph(domain, encoded.constData());
    }
    if (domain == INPUT_ROUTE_VIDEO) {
        if (!soft)
            for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot)
                capture_cards[slot] = captureSupported ? captureCards[slot] : CAPTURE_CARD_NONE;
        const bool updateSource = routingChanged || signalStandard != video_input_standard;
        video_input_standard    = signalStandard;
        video_input_rf_channel  = signalRfChannel;
        if (soft && updateSource)
            video_input_apply();
    } else if (routingChanged)
        applyAudioMidi(domain);
}
