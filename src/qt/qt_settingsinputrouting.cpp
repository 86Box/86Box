/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_settingsinputrouting.hpp"
#include <QUuid>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFormLayout>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneHelpEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QKeyEvent>
#include <QLineF>
#include <QLineEdit>
#include <QListWidget>
#include <QSignalBlocker>
#include <QMenu>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPushButton>
#include <QShortcut>
#include <QSpinBox>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <iterator>
#include <limits>
#include "qt_defs.hpp"
#include "qt_deviceconfig.hpp"
#include "qt_settingssound.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/device.h>
#include <86box/input_routing.h>
#include <86box/midi.h>
#include <86box/midi_rtmidi.h>
#include <86box/renderdefs.h>
#include <86box/sound.h>
#include <86box/video.h>
#include <86box/vid_video_input.h>
}
#include "qt_video_input.hpp"
#include "qt_video_input_graph.hpp"

using namespace InputGraph;

namespace {
constexpr int cardWidth = 146;
constexpr int cardHeight = 62;
constexpr int portRadius = 5;
constexpr int grabRadius = 17;
constexpr int dropMargin = 18;
const QSize thumbnailSize(120, 76);

bool videoSource(Kind kind, int domain)
{
    return domain == INPUT_ROUTE_VIDEO && kind != Output && ports(kind) == 0;
}

bool audioEndpoint(Kind kind, int domain)
{
    return domain == INPUT_ROUTE_AUDIO && (isOutput(kind) || kind == HostAudio || kind == VideoAudio);
}

bool hasOutputSocket(Kind kind)
{
    return kind == Monitor || !isOutput(kind);
}

QStringList audioDevices(const char *devices)
{
    QStringList names;
    for (auto *dev = devices; dev && *dev;) {
        const auto size = std::strlen(dev);
        const auto name = QString::fromUtf8(dev);
        if (size < sizeof(sound_output_device) && !names.contains(name))
            names.append(name);
        dev += size + 1;
    }
    return names;
}

constexpr int CdromRouteBase = SOUND_PLAYBACK_COUNT;
constexpr int SubSourceRouteBase = SOUND_PLAYBACK_COUNT + CDROM_NUM;

QString soundCardQuirkNote(int card)
{
    if (card <= SOUND_INTERNAL)
        return {};
    const auto *dev = sound_card_getdevice(card);
    if (!dev || !dev->internal_name)
        return {};
    const QLatin1String key(dev->internal_name);
    if (key.startsWith(QLatin1String("es1371")) || key.startsWith(QLatin1String("audiopci")) || key.startsWith(QLatin1String("sbpci")))
        return SettingsInputRouting::tr("Dual DAC (DAC1 + DAC2)");
    if (key.startsWith(QLatin1String("cmi8")))
        return SettingsInputRouting::tr("Dual channel (Channel 0 + Channel 1)");
    if (key.startsWith(QLatin1String("sbawe")) || key.startsWith(QLatin1String("sb32")))
        return SettingsInputRouting::tr("SB DSP + FM + EMU8000 wavetable");
    if (key.startsWith(QLatin1String("ess_")))
        return SettingsInputRouting::tr("SB DSP + Audio 2 DAC + ESFM");
    if (key.startsWith(QLatin1String("gus")))
        return SettingsInputRouting::tr("GF1/InterWave + Codec / SB emulation");
    if (key.startsWith(QLatin1String("pas16")))
        return SettingsInputRouting::tr("MVD101 16-bit PCM + 8-bit SB + FM");
    if (key.startsWith(QLatin1String("azt")) || key.startsWith(QLatin1String("opti")) ||
        key.startsWith(QLatin1String("ad1816")) || key.startsWith(QLatin1String("ymf701")) ||
        key.startsWith(QLatin1String("ymf71")) || key.startsWith(QLatin1String("mozart")))
        return SettingsInputRouting::tr("WSS codec + SB DSP + FM");
    if (key.startsWith(QLatin1String("sb1")) || key.startsWith(QLatin1String("sb2")))
        return SettingsInputRouting::tr("SB DSP + FM + C/MS");
    if (key.startsWith(QLatin1String("smwave")))
        return SettingsInputRouting::tr("SB DSP + OPL4");
    if (key.startsWith(QLatin1String("sscape")))
        return SettingsInputRouting::tr("Codec + OTTO wavetable");
    if (key.startsWith(QLatin1String("adlibgold")))
        return SettingsInputRouting::tr("OPL3 FM + PCM + surround");
    if (key.startsWith(QLatin1String("mmb")))
        return SettingsInputRouting::tr("Dual AY-3-8910");
    return {};
}

QStringList outputNames(const sound_output_list_t *outputs)
{
    QStringList names;
    if (outputs) {
        for (int i = 0; i < outputs->count; ++i)
            names.append(QString::fromUtf8(outputs->names[i]));
        names.removeDuplicates();
    }
    return names;
}

sound_output_list_t outputList(const QStringList &names)
{
    sound_output_list_t outputs{};
    for (const auto &name : names) {
        if (outputs.count == SOUND_ROUTE_OUTPUTS)
            break;
        qstrncpy(outputs.names[outputs.count++], name.toUtf8().constData(), sizeof(outputs.names[0]));
    }
    return outputs;
}

QString playbackName(int source)
{
    if (source >= CdromRouteBase && source < CdromRouteBase + CDROM_NUM)
        return SettingsInputRouting::tr("CD-ROM %1").arg(source - CdromRouteBase + 1);
    switch (source) {
        case SOUND_PLAYBACK_SPEAKER: return SettingsInputRouting::tr("PC speaker");
        case SOUND_PLAYBACK_CD: return SettingsInputRouting::tr("CD audio");
#ifdef PHYSICAL_STORAGE
        case SOUND_PLAYBACK_HDD: return SettingsInputRouting::tr("Physical storage");
#else
        case SOUND_PLAYBACK_FDD: return SettingsInputRouting::tr("Floppy drives");
        case SOUND_PLAYBACK_HDD: return SettingsInputRouting::tr("Hard disks");
#endif
        case SOUND_PLAYBACK_MIDI: return SettingsInputRouting::tr("MIDI synth");
        case SOUND_PLAYBACK_OTHER: return SettingsInputRouting::tr("Other system audio");
        default: return SettingsInputRouting::tr("Sound card %1").arg(source + 1);
    }
}

const QColor unresolvedColor(186, 114, 20);
const QColor midiInputColors[] = { QColor(42, 116, 188), QColor(141, 80, 175) };

void drawWarning(QPainter *painter, QPointF center)
{
    QPainterPath triangle;
    triangle.moveTo(center + QPointF(0, -6));
    triangle.lineTo(center + QPointF(6, 5));
    triangle.lineTo(center + QPointF(-6, 5));
    triangle.closeSubpath();
    painter->setPen(QPen(QColor(84, 55, 18), 1));
    painter->setBrush(QColor(255, 192, 65));
    painter->drawPath(triangle);
    painter->drawLine(center + QPointF(0, -2), center + QPointF(0, 1));
    painter->drawPoint(center + QPointF(0, 3));
}

int blockHeight(Kind kind, int domain)
{
    return videoSource(kind, domain) ? 136 : audioEndpoint(kind, domain) ? 71 : cardHeight;
}

QString soundCardGroup(int card)
{
    if (card == SOUND_INTERNAL)
        return {};
    const auto *dev = sound_card_getdevice(card);
    const QLatin1String key(dev->internal_name);
    if (dev->flags & DEVICE_AC97)
        return SettingsInputRouting::tr("AC’97");
    if (dev->flags & DEVICE_PCI)
        return SettingsInputRouting::tr("PCI");
    if (dev->flags & (DEVICE_MCA | DEVICE_MCA32))
        return SettingsInputRouting::tr("MCA");
    if (dev->flags & DEVICE_CBUS)
        return SettingsInputRouting::tr("C-BUS");
    if (dev->flags & DEVICE_USB)
        return SettingsInputRouting::tr("USB");
    if (key.startsWith(QLatin1String("sbawe")) || key.startsWith(QLatin1String("sb32")) ||
        key.startsWith(QLatin1String("sb_goldfinch")))
        return SettingsInputRouting::tr("Sound Blaster AWE");
    if (key.startsWith(QLatin1String("sb_vibra")))
        return SettingsInputRouting::tr("Sound Blaster ViBRA");
    if (key.startsWith(QLatin1String("sb")))
        return SettingsInputRouting::tr("Sound Blaster");
    if (key.startsWith(QLatin1String("ess_")))
        return SettingsInputRouting::tr("ESS AudioDrive");
    if (key.startsWith(QLatin1String("gus")))
        return SettingsInputRouting::tr("Gravis UltraSound");
    return SettingsInputRouting::tr("Other sound cards");
}

QColor tint(const QColor &base, const QColor &accent, qreal weight)
{
    return QColor::fromRgbF(base.redF() * (1 - weight) + accent.redF() * weight,
                            base.greenF() * (1 - weight) + accent.greenF() * weight,
                            base.blueF() * (1 - weight) + accent.blueF() * weight);
}

QPointF portPosition(int port, int count)
{
    return QPointF(0, cardHeight * (port + 1.0) / (count + 1.0));
}

QPainterPath wirePath(QPointF from, QPointF to)
{
    const qreal distance = to.x() - from.x();
    const qreal bend = distance >= 0 ? qMin(100.0, distance * 0.55) : qMax(36.0, -distance / 2.0);
    QPainterPath path(from);
    path.cubicTo(from + QPointF(bend, 0), to - QPointF(bend, 0), to);
    return path;
}

void
populateRfChannels(QComboBox *rfChannel, int signal, int channel)
{
    const int count = video_input_rf_channel_count(signal);
    rfChannel->clear();
    for (int index = 0; index < count; ++index) {
        const int i = video_input_rf_channel_at(signal, index);
        const double mhz = video_input_rf_channel_hz(signal, i) / 1000000.0;
        if (mhz > 0)
            rfChannel->addItem(SettingsInputRouting::tr("%1 (%L2 MHz)").arg(i).arg(mhz, 0, 'f', 2), i);
    }
    rfChannel->setCurrentIndex(rfChannel->findData(video_input_rf_channel_for(signal, channel)));
}

class RoutingBlock : public QGraphicsItem {
public:
    RoutingBlock(int id, Kind kind, int domain, QString title, QString subtitle,
                 std::function<void(const RoutingBlock &)> moved, std::function<void()> released)
        : id(id), kind(kind), domain(domain), title(std::move(title)), subtitle(std::move(subtitle)),
          moved(std::move(moved)), released(std::move(released))
    {
        setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
        setCursor(Qt::PointingHandCursor);
    }

    QRectF boundingRect() const override
    {
        return QRectF(-11, -2, cardWidth + 22, blockHeight(kind, domain) + 4);
    }

    QPointF socket(int port) const
    {
        return port < 0 ? QPointF(cardWidth, cardHeight / 2) : portPosition(port, ports(kind));
    }

    void highlightSocket(int port, bool allowed = true)
    {
        if (hotPort == port && valid == allowed)
            return;
        hotPort = port;
        valid = allowed;
        update();
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *, QWidget *widget) override
    {
        const auto palette = widget ? widget->palette() : QApplication::palette();
        const auto highlight = palette.color(QPalette::Active, QPalette::Highlight);
        const auto base = palette.color(QPalette::Base);
        const auto mid = palette.color(QPalette::Mid);
        const bool endpoint = isOutput(kind) || ports(kind) == 0;
        QColor accent;
        if (domain == INPUT_ROUTE_VIDEO || domain == VideoPlayback)
            accent = isOutput(kind) ? QColor(27, 128, 104) : QColor(50, 106, 182);
        else if (domain == INPUT_ROUTE_MIDI || domain == MidiPlayback)
            accent = isOutput(kind) ? QColor(27, 128, 104) : QColor(127, 76, 182);
        else
            accent = isOutput(kind) ? QColor(27, 128, 104) : QColor(127, 76, 182);
        const auto fill = endpoint ? tint(base, accent, 0.14) : base;
        const auto border = endpoint ? tint(mid, accent, 0.55) : mid;
        painter->setRenderHint(QPainter::Antialiasing);
        const bool hot = hotPort != NoSocket;
        const QColor focus = valid ? highlight : unresolvedColor;
        painter->setPen(QPen(hot ? focus : isSelected() ? highlight : border, hot || isSelected() ? 2 : 1));
        painter->setBrush(fill);
        painter->drawRoundedRect(QRectF(0, 0, cardWidth, blockHeight(kind, domain)), 6, 6);
        painter->setPen(palette.color(QPalette::Text));
        auto font = painter->font();
        font.setBold(true);
        painter->setFont(font);
        const int detail = isOutput(kind) && subtitle.isEmpty() ? title.lastIndexOf(QStringLiteral(" (")) : -1;
        const QString heading = detail < 0 ? title : title.left(detail);
        const QString subheading = detail < 0 ? subtitle : title.mid(detail + 2, title.size() - detail - 3);
        const bool midi = domain == INPUT_ROUTE_MIDI && endpoint;
        const bool media = audioEndpoint(kind, domain) || videoSource(kind, domain);
        const int labelWidth = cardWidth - (midi && subheading.isEmpty() ? 43 : 26);
        const auto label = painter->fontMetrics().elidedText(heading, Qt::ElideRight, labelWidth);
        painter->drawText(QRectF(13, 0, labelWidth, subheading.isEmpty() ? (media ? 50 : cardHeight) : 33),
                          Qt::AlignVCenter, label);
        if (!subheading.isEmpty()) {
            font.setBold(false);
            painter->setFont(font);
            const int detailWidth = cardWidth - (midi ? 43 : 26);
            const auto description = painter->fontMetrics().elidedText(subheading, Qt::ElideRight, detailWidth);
            painter->drawText(QRectF(13, 25, detailWidth, 19), Qt::AlignVCenter, description);
        }
        if (videoSource(kind, domain)) {
            const QRectF screen(13, 48, thumbnailSize.width(), thumbnailSize.height());
            painter->setPen(border);
            painter->setBrush(tint(base, palette.color(QPalette::Text), .09));
            painter->drawRoundedRect(screen, 3, 3);
            if (!previewImage.isNull()) {
                const QSize size = previewImage.size().scaled(thumbnailSize - QSize(2, 2), Qt::KeepAspectRatio);
                painter->setRenderHint(QPainter::SmoothPixmapTransform);
                painter->drawImage(QRectF(screen.center() - QPointF(size.width() / 2.0, size.height() / 2.0), size), previewImage);
            } else {
                font.setBold(false);
                painter->setFont(font);
                painter->setPen(palette.color(QPalette::Text));
                painter->drawText(screen.adjusted(6, 3, -6, -3), Qt::AlignCenter | Qt::TextWordWrap, previewStatus);
            }
        }
        if (audioEndpoint(kind, domain)) {
            painter->setPen(Qt::NoPen);
            const QColor track = tint(fill, palette.color(QPalette::Text), .22);
            const QColor colors[] = { QColor(27, 154, 111), QColor(224, 152, 26), QColor(220, 74, 69) };
            const int ends[] = { 92, 109, thumbnailSize.width() };
            for (int channel = 0; channel < 2; ++channel) {
                const int y = 47 + channel * 10;
                const qreal level = (60 + peak[channel]) * thumbnailSize.width() / 60;
                painter->setBrush(track);
                painter->drawRoundedRect(QRectF(13, y, thumbnailSize.width(), 6), 2, 2);
                for (int segment = 0, start = 0; segment < 3 && level > start; ++segment) {
                    painter->setBrush(colors[segment]);
                    painter->drawRoundedRect(QRectF(13 + start, y, qMin(level, qreal(ends[segment])) - start, 6), 1, 1);
                    start = ends[segment] + 1;
                }
            }
        }
        if (midi) {
            const QColor light(42, 185, 128);
            painter->setPen(QPen(midiActive ? light : tint(mid, accent, .4), 1));
            painter->setBrush(midiActive ? light : tint(fill, mid, .32));
            painter->drawEllipse(QPointF(128, subheading.isEmpty() ? cardHeight / 2 : 35),
                                 midiActive ? 5 : 4, midiActive ? 5 : 4);
        }
        painter->setBrush(endpoint ? accent : highlight);
        painter->setPen(QPen(fill, 1));
        for (int port = 0; port < ports(kind); ++port) {
            if (kind == MidiSlot)
                painter->setBrush(midiInputColors[port]);
            painter->drawEllipse(portPosition(port, ports(kind)), portRadius, portRadius);
        }
        if (hasOutputSocket(kind))
            painter->drawEllipse(QPointF(cardWidth, cardHeight / 2), portRadius, portRadius);
        if (hot) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(focus, 2));
            painter->drawEllipse(socket(hotPort), 9, 9);
        }
        for (int port = 0; port < ports(kind); ++port)
            if (warningInputs & (1u << port))
                drawWarning(painter, portPosition(port, ports(kind)) + QPointF(2, -11));
        if (warningOutput)
            drawWarning(painter, QPointF(cardWidth - 2, cardHeight / 2 - 11));
    }

    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override
    {
        if (change == ItemPositionHasChanged)
            moved(*this);
        return QGraphicsItem::itemChange(change, value);
    }

    bool sceneEvent(QEvent *event) override
    {
        if (event->type() == QEvent::UngrabMouse)
            released();
        return QGraphicsItem::sceneEvent(event);
    }

    static constexpr int NoSocket = -2;
    int hotPort = NoSocket; // -1 is the output, nonnegative ports are inputs.
    bool valid = true;
    int id;
    Kind kind;
    int domain;
    QString title;
    QString subtitle;
    QString previewStatus;
    QImage previewImage;
    qreal peak[2] = { -60, -60 };
    bool midiActive = false;
    qint64 midiUntil = 0;
    unsigned warningInputs = 0;
    bool warningOutput = false;

private:
    std::function<void(const RoutingBlock &)> moved;
    std::function<void()> released;
};

struct RoutingWire {
    const RoutingBlock *source;
    const RoutingBlock *destination;
    int port;
    QGraphicsPathItem *path;

    void updatePath() const
    {
        const auto from = source->pos() + QPointF(cardWidth, cardHeight / 2);
        const auto to = destination->pos() + portPosition(port, ports(destination->kind));
        path->setPath(wirePath(from, to));
    }
};
}

class RoutingScene : public QGraphicsScene {
public:
    explicit RoutingScene(SettingsInputRouting *page) : QGraphicsScene(page), page(page)
    {
        setSceneRect(-10, -10, 512, 240);
        connect(this, &QGraphicsScene::selectionChanged, page, [this] {
            if (!rebuilding) {
                const auto selection = selectedItems();
                this->page->selected = selection.isEmpty() ? 0 : static_cast<RoutingBlock *>(selection.first())->id;
            }
        });
        clock.start();
        feedback.setInterval(page->domain == INPUT_ROUTE_VIDEO ? 125 : 40);
        connect(&feedback, &QTimer::timeout, this, &RoutingScene::refreshFeedback);
        fitScene.setSingleShot(true);
        connect(&fitScene, &QTimer::timeout, this, [this] {
            if (!mouseGrabberItem())
                updateExtent();
        });
    }

    ~RoutingScene() override
    {
        rebuilding = true;
        clear();
    }

    void rebuild()
    {
        rebuilding = true;
        fitScene.stop();
        cancelWire();
        hoveredWire = nullptr;
        hoveredSocket = nullptr;
        blocks.clear();
        wires.clear();
        clear();
        for (const Node &node : page->nodes) {
            if (!page->visibleNode(node))
                continue;
            const int id = node.id;
            QString subtitle = node.label.isEmpty() ? QString() : page->defaultNodeName(node);
            if (node.kind == DisplayCard)
                subtitle = node.value.isEmpty() ? SettingsInputRouting::tr("Empty") : node.value;
            else if (node.kind == Monitor && node.hardwareSlot == 1 && !page->showSecondaryMonitor)
                subtitle = SettingsInputRouting::tr("Hidden");
            else if (node.kind == AudioCard && (node.hardwareSlot < SOUND_CARD_MAX || node.hardwareSlot >= CdromRouteBase))
                subtitle = node.value.isEmpty() ? SettingsInputRouting::tr("Empty") : node.value;
            else if (node.kind == HostAudio)
                subtitle = node.value.isEmpty() ? SettingsInputRouting::tr("Follow Sound settings") : node.value;
            else if (node.kind == FileOutput || node.kind == HostPlayback)
                subtitle = node.secondary;
            else if (node.kind == MidiPlaybackDevice)
                subtitle = node.value;
            else if (node.kind == MonitorWindow) {
                if (!page->monitorWindowsAllowed())
                    subtitle = SettingsInputRouting::tr("OpenGL or Vulkan required");
                else if (node.inputs[0] == 0)
                    subtitle = SettingsInputRouting::tr("Disconnected");
                else
                    subtitle = node.width == 100 && node.height == 100 ? SettingsInputRouting::tr("Full monitor") :
                        SettingsInputRouting::tr("%1% × %2%").arg(node.width).arg(node.height);
            }
            auto *block = new RoutingBlock(id, node.kind, page->domain, page->nodeName(node), subtitle,
                                           [this](const RoutingBlock &item) { blockMoved(item); },
                                           [this] { queueExtentUpdate(); });
            auto tooltip = subtitle.isEmpty() ? page->nodeName(node) : page->nodeName(node) + '\n' + subtitle;
            if (audioEndpoint(node.kind, page->domain))
                tooltip += '\n' + SettingsInputRouting::tr("Previewed stereo peak level (left and right, dBFS)");
            if (page->domain == INPUT_ROUTE_MIDI && (node.kind == HostMidi || isOutput(node.kind)))
                tooltip += '\n' + SettingsInputRouting::tr("MIDI activity");
            if (node.kind == AudioCard && node.hardwareSlot >= 0 && node.hardwareSlot < SOUND_CARD_MAX && page->soundSettings) {
                const QString quirk = soundCardQuirkNote(page->soundSettings->soundCard(node.hardwareSlot));
                if (!quirk.isEmpty())
                    tooltip += '\n' + quirk;
            }
            if (node.kind == MidiSlot)
                tooltip += '\n' + SettingsInputRouting::tr("MIDI (top), MPU-401 (bottom)");
            block->setToolTip(tooltip);
            block->setPos(node.position);
            addItem(block);
            blocks.insert(id, block);
            block->setSelected(id == page->selected);
        }
        buildWires();
        updateExtent();
        rebuilding = false;
        if (page->domain == INPUT_ROUTE_AUDIO) {
            audioRoutes = InputGraph::audioRoutes(page->nodes);
            if (feedback.isActive())
                updateAudioPreviewRoutes();
        } else if (page->domain == INPUT_ROUTE_MIDI)
            midiRoutes = InputGraph::midiRoutes(page->nodes);
        for (const auto &node : page->nodes) {
            if (node.kind == MidiSlot)
                midiRoutes[node.id] = (node.value.isEmpty() ? 0u : midiRoutes.value(node.inputs[0])) |
                                      (node.secondary.isEmpty() ? 0u : midiRoutes.value(node.inputs[1]));
            if (node.kind == AudioSlot && node.value.isEmpty())
                audioRoutes.gains.remove(node.id);
        }
        refreshFeedback();
    }

    void setFeedbackVisible(bool visible)
    {
        if (!visible) {
            clearHover();
            cancelWire();
        }
        if (feedback.isActive() == visible)
            return;
        if (visible) {
            if (page->domain == INPUT_ROUTE_AUDIO) {
                updateAudioPreviewRoutes();
            } else if (page->domain == INPUT_ROUTE_MIDI) {
                input_route_monitor_midi_enable(true);
#ifdef USE_RTMIDI
                if (page->soundSettings && page->soundSettings->midiInputSelected())
                    rtmidi_in_preview_start();
#endif
            }
            feedback.start();
            refreshFeedback();
            return;
        }
        feedback.stop();
        midiFeedbackUntil = 0;
        videoPreview.clear();
        if (page->domain == INPUT_ROUTE_AUDIO) {
            for (auto *handle : previews)
                sound_backend_input_preview_close(handle);
            previews.clear();
        } else if (page->domain == INPUT_ROUTE_MIDI) {
#ifdef USE_RTMIDI
            rtmidi_in_preview_stop();
#endif
            input_route_monitor_midi_enable(false);
        }
        for (auto *block : blocks) {
            block->peak[0] = block->peak[1] = -60;
            block->midiActive = false;
            block->midiUntil = 0;
            block->update();
        }
    }

    QImage videoBlockPreview(const Node &draft, int standard)
    {
        return videoPreview.blockFrame(draft, page->nodes, standard);
    }

    void buildWires()
    {
        const QPen pen(page->palette().color(QPalette::Active, QPalette::Highlight), 2);
        const auto muted = page->palette().color(QPalette::Disabled, QPalette::Text);
        const auto addWire = [this, &pen, &muted](RoutingBlock *source, RoutingBlock *destination, int port,
                                                  bool pending, bool hidden, const QString &warning) {
            const auto wirePen = destination->kind == MidiSlot ? QPen(midiInputColors[port], 2) : pen;
            auto *path = addPath(QPainterPath(), pending ? QPen(unresolvedColor, 2, Qt::DashLine) :
                                 hidden ? QPen(muted, 2, Qt::DashLine) : wirePen);
            if (pending) {
                source->warningOutput = true;
                destination->warningInputs |= 1u << port;
                path->setToolTip(warning);
            }
            if (!pending)
                path->setToolTip(source->title + QStringLiteral(" → ") + destination->title);
            path->setZValue(-1);
            path->setAcceptedMouseButtons(Qt::NoButton);
            wires.append({ source, destination, port, path });
            wires.last().updatePath();
        };
        for (const auto &sink : page->nodes) {
            if (sink.kind != FileOutput)
                continue;
            const auto &sources = page->files.at(sink.hardwareSlot).sources;
            for (const auto &src : page->nodes) {
                if (blocks.contains(src.id) && sources.contains(page->fileSource(src)))
                    addWire(blocks.value(src.id), blocks.value(sink.id), 0, false, false, {});
            }
        }
        if (page->domain == AudioPlayback && !page->nodes.isEmpty()) {
            QHash<QString, RoutingBlock *> destinations;
            for (const auto &node : page->nodes)
                if (node.kind == HostPlayback)
                    destinations.insert(node.value, blocks.value(node.id));
            for (const auto &node : page->nodes) {
                if (node.kind != AudioCard)
                    continue;
                const int slot = node.hardwareSlot;
                for (const auto &name : page->playbackTargets(slot)) {
                    if (auto *destination = destinations.value(name))
                        addWire(blocks.value(node.id), destination, 0, slot < SOUND_CARD_MAX && node.value.isEmpty(),
                                false, SettingsInputRouting::tr("This sound card slot is empty."));
                }
            }
            return;
        }
        for (const Node &node : page->nodes) {
            auto *destination = blocks.value(node.id);
            if (!destination)
                continue;
            for (int port = 0; port < ports(node.kind); ++port) {
                if (auto *source = blocks.value(node.inputs[port])) {
                    const bool nativeMonitor = node.kind == Monitor;
                    const bool monitorWindow = node.kind == MonitorWindow;
                    const auto *display = nativeMonitor || monitorWindow ? InputGraph::find(page->nodes,
                        monitorWindow ? InputGraph::find(page->nodes, source->id)->inputs[0] : source->id) : nullptr;
                    const bool pending = nativeMonitor || monitorWindow ? !display || display->value.isEmpty() :
                                         isHardwareSlot(node.kind) && (port == 0 ? node.value : node.secondary).isEmpty();
                    const bool hidden = (nativeMonitor && node.hardwareSlot == 1 && !page->showSecondaryMonitor) ||
                                        (monitorWindow && !page->monitorWindowsAllowed());
                    addWire(source, destination, port, pending, hidden,
                            nativeMonitor || monitorWindow ? SettingsInputRouting::tr("This video card slot is empty.") :
                            SettingsInputRouting::tr("The destination has no compatible input."));
                }
            }
        }
    }

protected:
    void helpEvent(QGraphicsSceneHelpEvent *event) override
    {
        if (preview) {
            event->accept();
            return;
        }
        for (const auto *block : blocks) {
            const auto local = event->scenePos() - block->pos();
            for (int port = 0; port < ports(block->kind); ++port) {
                if (QLineF(local, portPosition(port, ports(block->kind))).length() > portRadius + 3)
                    continue;
                QString name = portName(block->kind, port);
                if (block->kind == MidiSlot) {
                    name = SettingsInputRouting::tr("%1 input").arg(name);
                    const auto *node = InputGraph::find(page->nodes, block->id);
                    if ((port == 0 ? node->value : node->secondary).isEmpty())
                        name += '\n' + SettingsInputRouting::tr("Unavailable on this card");
                }
                QToolTip::showText(event->screenPos(), name, page->view);
                event->accept();
                return;
            }
            if (hasOutputSocket(block->kind) &&
                QLineF(local, QPointF(cardWidth, cardHeight / 2)).length() <= portRadius + 3) {
                QToolTip::showText(event->screenPos(), page->domain == AudioPlayback ?
                        SettingsInputRouting::tr("Drag to add an output. Shift-drag to replace all outputs.") :
                        SettingsInputRouting::tr("%1 output").arg(block->title), page->view);
                event->accept();
                return;
            }
        }
        QGraphicsScene::helpEvent(event);
    }

    void drawBackground(QPainter *painter, const QRectF &rect) override
    {
        const auto palette = page->palette();
        painter->fillRect(rect, palette.brush(QPalette::Base));
        auto dot = palette.color(QPalette::Text);
        dot.setAlpha(32);
        painter->setPen(dot);
        constexpr int step = 18;
        for (int y = int(std::floor(rect.top() / step)) * step; y <= rect.bottom(); y += step)
            for (int x = int(std::floor(rect.left() / step)) * step; x <= rect.right(); x += step)
                painter->drawPoint(x, y);
    }

    void contextMenuEvent(QGraphicsSceneContextMenuEvent *event) override
    {
        if (preview) {
            cancelWire();
            event->accept();
            return;
        }
        auto *block = event->reason() == QGraphicsSceneContextMenuEvent::Keyboard
                          ? blocks.value(page->selected) : blockAt(event->scenePos());
        QMenu menu(page);
        const auto *cable = block ? nullptr : wireAt(event->scenePos());
        if (block && block->kind == FileOutput) {
            const int id = block->id;
            menu.addAction(SettingsInputRouting::tr("Properties…"), page, [this, id] { page->editProperties(id); });
            menu.addAction(SettingsInputRouting::tr("Delete"), page, [this, id] { page->removeBlock(id); });
        } else if (cable && cable->destination->kind == FileOutput) {
            menu.addAction(SettingsInputRouting::tr("Disconnect"), page,
                           [this, src = cable->source->id, dst = cable->destination->id] { page->disconnectFile(src, dst); });
        }
        if (!menu.isEmpty()) {
            event->accept();
            menu.exec(event->screenPos());
            return;
        }
        if (page->domain == VideoPlayback) {
            menu.setToolTipsVisible(true);
            if (block) {
                clearSelection();
                block->setSelected(true);
                const int id = block->id;
                auto *properties = menu.addAction(SettingsInputRouting::tr("Properties…"), page, [this, id] { page->editProperties(id); });
                menu.setDefaultAction(properties);
                if (block->kind == MonitorWindow) {
                    menu.addAction(SettingsInputRouting::tr("Rename…"), page, [this, id] { page->renameBlock(id); });
                    menu.addAction(SettingsInputRouting::tr("Duplicate"), page, [this, id] { page->duplicateBlock(id); })
                        ->setEnabled(page->canAddMonitorWindows(1));
                    menu.addAction(SettingsInputRouting::tr("Delete"), page, [this, id] { page->removeBlock(id); });
                } else {
                    const auto *node = page->node(id);
                    const int source = node->kind == DisplayCard ? id + 1 : id;
                    addMonitorMenu(menu, source, QPointF(455, node->position.y()));
                }
            } else if (const auto *wire = wireAt(event->scenePos())) {
                if (wire->destination->kind == MonitorWindow)
                    menu.addAction(SettingsInputRouting::tr("Disconnect"), page, [this, id = wire->destination->id] {
                        page->connectNodes(0, id, 0);
                    });
            } else {
                auto *add = menu.addAction(SettingsInputRouting::tr("Add monitor window"), page, [this, position = event->scenePos()] {
                    page->addMonitorWindows(0, position, { QRect(0, 0, 100, 100) });
                });
                add->setEnabled(page->canAddMonitorWindows(1));
                if (!page->monitorWindowsAllowed())
                    add->setToolTip(SettingsInputRouting::tr("Select OpenGL or Vulkan in the View menu."));
            }
            event->accept();
            if (!menu.isEmpty())
                menu.exec(event->screenPos());
            return;
        }
        if (!isInputPage(page->domain)) {
            if (block) {
                const int id = block->id;
                menu.addAction(SettingsInputRouting::tr("Properties…"), page, [this, id] { page->editProperties(id); });
            } else if (const auto *wire = wireAt(event->scenePos())) {
                if (page->domain == AudioPlayback) {
                    const int slot = page->node(wire->source->id)->hardwareSlot;
                    const QString name = page->node(wire->destination->id)->value;
                    menu.addAction(SettingsInputRouting::tr("Disconnect"), page, [this, slot, name] {
                        auto targets = page->playbackTargets(slot);
                        targets.removeAll(name);
                        page->setPlaybackTargets(slot, targets);
                        page->setStatus();
                        rebuild();
                    });
                } else if (page->domain == MidiPlayback) {
                    menu.addAction(SettingsInputRouting::tr("Disconnect"), page, [this] {
                        page->soundSettings->selectMidiOutput(0);
                        page->refreshSoundOutput();
                    });
                }
            }
            event->accept();
            if (!menu.isEmpty())
                menu.exec(event->screenPos());
            return;
        }
        const QPointF position = event->scenePos();
        if (block) {
            clearSelection();
            block->setSelected(true);
            const int id = block->id;
            auto *properties = menu.addAction(SettingsInputRouting::tr("Properties…"));
            menu.setDefaultAction(properties);
            connect(properties, &QAction::triggered, page, [this, id] { page->editProperties(id); });
            menu.addAction(SettingsInputRouting::tr("Rename…"), page, [this, id] { page->renameBlock(id); });
            if (!isOutput(block->kind))
                menu.addAction(SettingsInputRouting::tr("Duplicate"), page, [this, id] { page->duplicateBlock(id); });
            const int soundSlot = page->soundSlot(id);
            if (soundSlot >= 0) {
                const bool installed = page->soundSettings->soundCard(soundSlot) != SOUND_NONE;
                if (page->soundSettings->canConfigureSoundCard(soundSlot))
                    menu.addAction(SettingsInputRouting::tr("Configure sound card…"), page, [this, soundSlot] {
                        page->soundSettings->configureSoundCard(soundSlot);
                    });
                auto *swap = menu.addMenu(installed ? SettingsInputRouting::tr("Swap to…")
                                                    : SettingsInputRouting::tr("Add sound card"));
                populateSoundCardMenu(swap, soundSlot, [this, soundSlot](int card) {
                    page->selectSoundCard(soundSlot, card);
                });
                if (installed)
                    menu.addAction(SettingsInputRouting::tr("Remove sound card"), page, [this, soundSlot] {
                        page->selectSoundCard(soundSlot, SOUND_NONE);
                    });
            } else if (block->kind == VideoSlot) {
                const int slot = page->captureSlot(id);
                if (slot < 0)
                    menu.addAction(SettingsInputRouting::tr("Display settings…"), page, &SettingsInputRouting::displaySettingsRequested);
                else if (page->captureSupported) {
                    const bool installed = page->captureCards[slot] != CAPTURE_CARD_NONE;
                    auto *swap = menu.addMenu(installed ? SettingsInputRouting::tr("Swap to…")
                                                       : SettingsInputRouting::tr("Add capture card"));
                    populateCaptureMenu(swap, slot);
                    if (installed)
                        menu.addAction(SettingsInputRouting::tr("Remove capture card"), page, [this, slot] {
                            page->selectCaptureCard(slot, CAPTURE_CARD_NONE);
                        });
                }
            }
            if (!isFixed(block->kind)) {
                menu.addSeparator();
                menu.addAction(SettingsInputRouting::tr("Delete"), page, [this, id] { page->removeBlock(id); });
            }
        } else if (const auto *wire = wireAt(position)) {
            menu.addAction(SettingsInputRouting::tr("Disconnect"), page, [this, id = wire->destination->id, port = wire->port] {
                page->connectNodes(0, id, port);
            });
        } else {
            auto *add = menu.addMenu(SettingsInputRouting::tr("Add block"));
            add->addSection(SettingsInputRouting::tr("Sources"));
            for (int i = Pattern; i <= Merge; ++i) {
                const auto kind = static_cast<Kind>(i);
                if (available(kind, page->domain) && ports(kind) == 0)
                    add->addAction(name(kind), page, [this, kind, position] { page->addBlock(kind, position); });
            }
            add->addSection(SettingsInputRouting::tr("Processing"));
            for (int i = Pattern; i <= Merge; ++i) {
                const auto kind = static_cast<Kind>(i);
                if (available(kind, page->domain) && ports(kind) != 0)
                    add->addAction(name(kind), page, [this, kind, position] { page->addBlock(kind, position); });
            }
            if (page->domain == INPUT_ROUTE_VIDEO && page->captureSupported) {
                auto *capture = menu.addMenu(SettingsInputRouting::tr("Add capture card"));
                const auto *free = std::find(std::begin(page->captureCards), std::end(page->captureCards), CAPTURE_CARD_NONE);
                populateCaptureMenu(capture, free == std::end(page->captureCards) ? -1 : int(free - page->captureCards));
            }
            if (page->soundSettings) {
                const int slot = page->soundSettings->firstVacantSoundSlot();
                auto *sound = menu.addMenu(SettingsInputRouting::tr("Add sound card"));
                populateSoundCardMenu(sound, slot, [this, slot](int card) {
                    page->selectSoundCard(slot, card);
                });
            }

            QMenu *outputs = nullptr;
            for (const auto &node : page->nodes) {
                if (node.kind != Output || !node.hidden)
                    continue;
                if (std::none_of(page->endpoints.cbegin(), page->endpoints.cend(),
                                 [&node](const Endpoint &endpoint) { return endpoint.key == node.value; }))
                    continue;
                if (!outputs)
                    outputs = menu.addMenu(SettingsInputRouting::tr("Add output"));
                const int id = node.id;
                outputs->addAction(page->nodeName(node), page, [this, id, position] { page->restoreOutput(id, position); });
            }
        }
        event->accept();
        menu.exec(event->screenPos());
    }

    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override
    {
        cancelWire();
        if (event->button() == Qt::LeftButton) {
            if (const auto *block = blockAt(event->scenePos())) {
                event->accept();
                page->editProperties(block->id);
                return;
            }
        }
        QGraphicsScene::mouseDoubleClickEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (preview && event->key() == Qt::Key_Escape) {
            cancelWire();
            event->accept();
            return;
        }
        QGraphicsScene::keyPressEvent(event);
    }

    void mousePressEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (preview) {
            if (clickConnect && event->button() == Qt::LeftButton)
                finishWire(event);
            else
                cancelWire();
            event->accept();
            return;
        }
        clearHover();
        if (event->button() == Qt::LeftButton) {
            anchor = socketAt(event->scenePos(), false);
            if (anchor.block) {
                pressPosition = event->scenePos();
                anchor.block->highlightSocket(anchor.port);
                preview = addPath(QPainterPath());
                preview->setZValue(1);
                preview->setAcceptedMouseButtons(Qt::NoButton);
                updateWire(event->scenePos());
                event->accept();
                return;
            }
        }
        QGraphicsScene::mousePressEvent(event);
    }

    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (preview) {
            dragged |= (event->scenePos() - pressPosition).manhattanLength() >= QApplication::startDragDistance();
            updateWire(event->scenePos());
            event->accept();
            return;
        }
        if (!event->buttons()) {
            const auto socket = socketAt(event->scenePos(), false);
            if (hoveredSocket && socket.block != hoveredSocket)
                hoveredSocket->highlightSocket(RoutingBlock::NoSocket);
            hoveredSocket = socket.block;
            if (hoveredSocket)
                hoveredSocket->highlightSocket(socket.port);
            const auto *wire = hoveredSocket || blockAt(event->scenePos()) ? nullptr : wireAt(event->scenePos());
            highlightWire(wire ? wire->path : nullptr);
        }
        QGraphicsScene::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override
    {
        if (!preview) {
            QGraphicsScene::mouseReleaseEvent(event);
            return;
        }
        if (!dragged && (event->scenePos() - pressPosition).manhattanLength() < QApplication::startDragDistance())
            clickConnect = true;
        else
            finishWire(event);
        event->accept();
    }

private:
    struct Socket {
        RoutingBlock *block = nullptr;
        int port = -1;
        QPointF position() const { return block->pos() + block->socket(port); }
    };

    Socket socketAt(const QPointF &position, bool drop) const
    {
        // Prefer the topmost block under the pointer. In the gap between
        // blocks use distance to the actual connector, not hash iteration order.
        Socket best;
        qreal nearest = drop ? std::numeric_limits<qreal>::max() : grabRadius;
        const int radius = drop ? dropMargin : grabRadius;
        for (auto *item : items(QRectF(position - QPointF(radius, radius), QSizeF(radius * 2, radius * 2)))) {
            auto *block = dynamic_cast<RoutingBlock *>(item);
            if (!block || (drop && block == anchor.block))
                continue;
            const auto local = position - block->pos();
            const QRectF body(0, 0, cardWidth, blockHeight(block->kind, block->domain));
            const bool inside = drop && body.contains(local);
            if (drop && !body.adjusted(-radius, -radius, radius, radius).contains(local))
                continue;

            const bool monitor = page->domain == VideoPlayback;
            const bool output = (!drop || anchor.port >= 0) && hasOutputSocket(block->kind) &&
                                (!monitor || block->kind == Monitor);
            const bool input = (!drop || anchor.port < 0) && (!monitor || block->kind == MonitorWindow || block->kind == FileOutput);
            const int count = input ? ports(block->kind) : 0;
            if (!output && !count)
                continue;
            if (inside)
                nearest = std::numeric_limits<qreal>::max();
            // Near the middle of a two-input block prefer the free socket.
            // Dropping directly on a socket still selects that specific port.
            const auto *node = inside && count == 2 && local.x() > grabRadius &&
                               qAbs(local.y() - cardHeight / 2) <= 6 ? page->node(block->id) : nullptr;
            for (int port = output ? -1 : 0; port < count; ++port) {
                if (node && node->inputs[port] && !node->inputs[1 - port])
                    continue;
                const qreal distance = QLineF(local, block->socket(port)).length();
                if (distance < nearest) {
                    nearest = distance;
                    best = { block, port };
                }
            }
            if (inside)
                break;
        }
        return best;
    }

    void updateWire(const QPointF &position)
    {
        const auto next = socketAt(position, true);
        if (target.block && target.block != next.block)
            target.block->highlightSocket(RoutingBlock::NoSocket);
        target = next;
        const bool reverse = anchor.port >= 0;
        const Socket out = reverse ? target : anchor;
        const Socket in = reverse ? anchor : target;
        const bool valid = !target.block || canConnect(page->nodes, out.block->id, in.block->id, in.port);
        if (target.block)
            target.block->highlightSocket(target.port, valid);
        auto color = page->palette().color(QPalette::Active, QPalette::Highlight);
        if (in.block && in.block->kind == MidiSlot)
            color = midiInputColors[in.port];
        preview->setPen(QPen(valid ? color : unresolvedColor, 2, target.block && valid ? Qt::SolidLine : Qt::DashLine));
        preview->setPath(wirePath(out.block ? out.position() : position, in.block ? in.position() : position));
    }

    void cancelWire()
    {
        if (anchor.block)
            anchor.block->highlightSocket(RoutingBlock::NoSocket);
        if (target.block)
            target.block->highlightSocket(RoutingBlock::NoSocket);
        anchor = {};
        target = {};
        dragged = clickConnect = false;
        delete preview;
        preview = nullptr;
    }

    void finishWire(QGraphicsSceneMouseEvent *event)
    {
        const auto other = socketAt(event->scenePos(), true);
        const Socket out = anchor.port < 0 ? anchor : other;
        const Socket in = anchor.port < 0 ? other : anchor;
        cancelWire();
        if (out.block && in.block)
            page->connectNodes(out.block->id, in.block->id, in.port, event->modifiers() & Qt::ShiftModifier);
    }

    void clearHover()
    {
        if (hoveredSocket)
            hoveredSocket->highlightSocket(RoutingBlock::NoSocket);
        hoveredSocket = nullptr;
        highlightWire(nullptr);
    }

    void highlightWire(QGraphicsPathItem *path)
    {
        if (path == hoveredWire)
            return;
        const auto emphasize = [](QGraphicsPathItem *item, bool on) {
            if (!item)
                return;
            auto pen = item->pen();
            pen.setWidth(on ? 4 : 2);
            item->setPen(pen);
            item->setZValue(on ? -0.5 : -1);
        };
        emphasize(hoveredWire, false);
        hoveredWire = path;
        emphasize(hoveredWire, true);
    }

    const RoutingWire *wireAt(const QPointF &position) const
    {
        QPainterPathStroker hitArea;
        for (int width : { 4, 10, 16 }) {
            hitArea.setWidth(width);
            for (auto wire = wires.crbegin(); wire != wires.crend(); ++wire)
                if (wire->path->boundingRect().adjusted(-8, -8, 8, 8).contains(position) &&
                    hitArea.createStroke(wire->path->path()).contains(position))
                    return &*wire;
        }
        return nullptr;
    }

    void populateCaptureMenu(QMenu *menu, int slot)
    {
        if (slot >= 0) {
            for (int card = CAPTURE_CARD_NONE + 1; card < CAPTURE_CARD_COUNT; ++card) {
                const auto *dev = capture_card_get_device(card);
                if (card != page->captureCards[slot] && device_available(dev)) {
                    const auto label = DeviceConfig::DeviceName(dev, dev->internal_name, 0);
                    menu->addAction(label, page, [this, slot, card] { page->selectCaptureCard(slot, card); });
                }
            }
        }
        if (menu->actions().isEmpty())
            menu->addAction(SettingsInputRouting::tr("No available capture cards"))->setEnabled(false);
    }

    void updateAudioPreviewRoutes()
    {
        /* Collapse a fixed and a following block when both use the same device. */
        audioRoutes.devices[0] = QString::fromUtf8(sound_input_dev_name);
        auto devices = audioRoutes.devices;
        if (std::none_of(page->nodes.cbegin(), page->nodes.cend(), [](const Node &node) {
                return node.kind == HostAudio && node.value.isEmpty();
            }))
            devices.removeFirst();
        for (auto it = previews.begin(); it != previews.end();) {
            if (devices.contains(it.key())) {
                ++it;
            } else {
                sound_backend_input_preview_close(it.value());
                it = previews.erase(it);
            }
        }
        for (const auto &device : devices)
            if (!previews.contains(device))
                previews.insert(device, sound_backend_input_preview_open(device.toUtf8().constData()));

        if (!page->videoSettings)
            return;
        auto nodes = page->videoSettings->nodes;
        for (auto &node : nodes)
            if (isOutput(node.kind))
                node.hidden = node.value.isEmpty() || !page->videoSettings->visibleNode(node);
        videoPreview.setAudioRoutes(nodes);
    }

    void populateSoundCardMenu(QMenu *menu, int slot, const std::function<void(int)> &choose)
    {
        QHash<QString, QMenu *> groups;
        const int installed = page->soundSettings->soundCard(slot);
        auto choices = page->soundSettings->inputCardChoices(slot, page->domain == INPUT_ROUTE_AUDIO);
        choices.erase(std::remove_if(choices.begin(), choices.end(), [installed](const auto &card) {
            return card.first == installed;
        }), choices.end());
        for (const auto &card : choices) {
            const auto group = choices.size() > 8 ? soundCardGroup(card.first) : QString();
            QMenu *target = menu;
            if (!group.isEmpty()) {
                auto &submenu = groups[group];
                if (!submenu)
                    submenu = menu->addMenu(group);
                target = submenu;
            }
            target->addAction(card.second, page, [choose, model = card.first] { choose(model); });
        }
        if (menu->actions().isEmpty())
            menu->addAction(slot < 0 ? SettingsInputRouting::tr("All sound card slots are in use") :
                                       SettingsInputRouting::tr("No compatible sound cards"))->setEnabled(false);
    }

    void blockMoved(const RoutingBlock &item)
    {
        if (rebuilding)
            return;
        page->node(item.id)->position = item.pos();
        if (item.kind == FileOutput) {
            page->files[page->node(item.id)->hardwareSlot].position = item.pos();
            page->filesDirty = true;
        }
        page->modified |= isInputPage(page->domain) || item.kind == MonitorWindow;
        for (const auto &wire : wires)
            if (wire.source == &item || wire.destination == &item)
                wire.updatePath();
        if (!mouseGrabberItem())
            queueExtentUpdate();
    }

    void addMonitorMenu(QMenu &menu, int source, const QPointF &position)
    {
        const auto add = [this, source, position](QMenu *target, const QString &label, const QVector<QRect> &regions) {
            auto *action = target->addAction(label, page, [this, source, position, regions] {
                page->addMonitorWindows(source, position, regions);
            });
            action->setEnabled(page->canAddMonitorWindows(regions.size()));
            if (!page->monitorWindowsAllowed())
                action->setToolTip(SettingsInputRouting::tr("Select OpenGL or Vulkan in the View menu."));
        };
        menu.addSeparator();
        add(&menu, SettingsInputRouting::tr("Clone into a window"), { QRect(0, 0, 100, 100) });
        auto *split = menu.addMenu(SettingsInputRouting::tr("Split into windows"));
        split->setToolTipsVisible(true);
        add(split, SettingsInputRouting::tr("Left and right"), { QRect(0, 0, 50, 100), QRect(50, 0, 50, 100) });
        add(split, SettingsInputRouting::tr("Top and bottom"), { QRect(0, 0, 100, 50), QRect(0, 50, 100, 50) });
    }

    void queueExtentUpdate()
    {
        // Changing the scrollbars can deliver another mouse move. Fit the scene
        // outside itemChange(), once the block has released the mouse.
        if (!rebuilding && !fitScene.isActive())
            fitScene.start(0);
    }

    void refreshFeedback()
    {
        if (!feedback.isActive())
            return;
        if (page->domain != INPUT_ROUTE_MIDI)
            videoPreview.expireSources();
        if (page->domain == INPUT_ROUTE_VIDEO) {
            const QRectF viewport = page->view->mapToScene(page->view->viewport()->rect()).boundingRect();
            for (const auto &node : page->nodes) {
                auto *block = blocks.value(node.id);
                if (!block || !videoSource(node.kind, page->domain) || !block->sceneBoundingRect().intersects(viewport))
                    continue;
                bool waiting = false;
                auto image = videoPreview.frame(node, page->signalStandard, thumbnailSize, &waiting);
                const auto message = waiting ? SettingsInputRouting::tr("Waiting for video") :
                    node.value.isEmpty() && node.kind != Pattern && node.kind != Screen ?
                        SettingsInputRouting::tr("Set up in Properties") : SettingsInputRouting::tr("Preview unavailable");
                if (image != block->previewImage || message != block->previewStatus) {
                    block->previewImage = std::move(image);
                    block->previewStatus = message;
                    block->update();
                }
            }
            return;
        }
        const qint64 now = clock.elapsed();
        if (page->domain == INPUT_ROUTE_MIDI) {
            const uint32_t messages = input_route_monitor_midi_read();
            if (!messages && !midiFeedbackUntil)
                return;
            if (messages)
                midiFeedbackUntil = now + 240;
            else if (now >= midiFeedbackUntil)
                midiFeedbackUntil = 0;
            for (auto *block : blocks) {
                if (!isOutput(block->kind) && block->kind != HostMidi)
                    continue;
                if (midiRoutes.value(block->id) & messages)
                    block->midiUntil = now + 240;
                const bool lit = now < block->midiUntil;
                if (lit != block->midiActive) {
                    block->midiActive = lit;
                    block->update();
                }
            }
            return;
        }
        const qint64 elapsed = now - lastUpdate;
        const qreal decay = qMin<qint64>(elapsed, 500) * .060;
        lastUpdate = now;
        constexpr size_t maxFrames = 2400;
        using Samples = std::array<int16_t, maxFrames * 2>;
        std::array<Samples, INPUT_ROUTE_HOSTS> host{};
        Samples capture{};
        size_t hostFrames = 0;
        for (int i = 0; i < audioRoutes.devices.size(); ++i) {
            if (i && audioRoutes.devices[i] == audioRoutes.devices[0]) {
                host[i] = host[0];
                continue;
            }
            const auto it = previews.constFind(audioRoutes.devices[i]);
            if (it != previews.cend())
                hostFrames = std::max(hostFrames, sound_in_preview_read(it.value(), host[i].data(), maxFrames));
        }
        const size_t previewFrames = std::clamp<qint64>(elapsed, 20, 50) * VIDEO_INPUT_AUDIO_RATE / 1000;
        const size_t captureFrames = page->videoSettings
            ? videoPreview.readAudio(page->videoSettings->signalStandard, capture.data(), previewFrames) : 0;
        const size_t frames = std::max(hostFrames, captureFrames);
        for (auto *block : blocks) {
            if (!audioEndpoint(block->kind, page->domain))
                continue;
            const auto gain = audioRoutes.gains.value(block->id);
            unsigned stereo[2]{};
            for (size_t sample = 0; sample < frames * 2; ++sample) {
                float value = gain.video * capture[sample];
                for (int i = 0; i < audioRoutes.devices.size(); ++i)
                    value += gain.host[i] * host[i][sample];
                const unsigned peak = std::abs(std::clamp(int(value), int(INT16_MIN), int(INT16_MAX)));
                stereo[sample % 2] = qMax(peak, stereo[sample % 2]);
            }
            bool changed = false;
            for (int channel = 0; channel < 2; ++channel) {
                const unsigned peak = stereo[channel];
                const qreal db = peak ? 20 * std::log10(peak / 32768.0) : -60;
                const qreal level = qMax(db, qMax<qreal>(-60, block->peak[channel] - decay));
                changed |= level != block->peak[channel];
                block->peak[channel] = level;
            }
            if (changed)
                block->update();
        }
    }

    RoutingBlock *blockAt(const QPointF &position) const
    {
        for (auto *item : items(position))
            if (auto *block = dynamic_cast<RoutingBlock *>(item))
                return block;
        return nullptr;
    }

    void updateExtent()
    {
        setSceneRect(QRectF(-10, -10, 512, 240).united(itemsBoundingRect().adjusted(-12, -12, 12, 12)));
    }

    SettingsInputRouting *page;
    QTimer feedback;
    QTimer fitScene;
    QElapsedTimer clock;
    qint64 lastUpdate = 0;
    qint64 midiFeedbackUntil = 0;
    RoutingVideoPreview videoPreview;
    QHash<QString, void *> previews;
    AudioRoutes audioRoutes;
    QHash<int, uint32_t> midiRoutes;
    QHash<int, RoutingBlock *> blocks;
    QList<RoutingWire> wires;
    bool rebuilding = false;
    Socket anchor;
    Socket target;
    QPointF pressPosition;
    bool clickConnect = false;
    bool dragged = false;
    RoutingBlock *hoveredSocket = nullptr;
    QGraphicsPathItem *hoveredWire = nullptr;
    QGraphicsPathItem *preview = nullptr;
};

SettingsInputRouting::SettingsInputRouting(int domain, QWidget *parent)
    : QWidget(parent), domain(domain),
      nodes(isInputPage(domain) || domain == VideoPlayback ? decode(input_route_graph(domain), domain) : Nodes()),
      legacy(isInputPage(domain) && !*input_route_graph(domain)),
      showSecondaryMonitor(show_second_monitors), playbackRoutes(sound_playback_get_routes()), signalStandard(video_input_standard),
      signalRfChannel(video_input_rf_channel_for(video_input_standard, video_input_rf_channel))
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
            const QString what = QString::fromUtf8(sound_source_get_what(i));
            const bool muted = sound_source_get_muted(i) != 0;
            const auto dev = outputNames(sound_source_get_outputs(i));
            subSources.append({ i, route, what, muted, muted, dev, dev });
        }
    }
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    scene = new RoutingScene(this);
    view = new QGraphicsView(scene, this);
    view->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    view->setMouseTracking(true);
    view->setRenderHint(QPainter::Antialiasing);
    view->setMinimumSize(420, 140);
    view->setAccessibleName(isInputPage(domain) ? tr("Input routing blocks") : tr("Output routing blocks"));
    view->setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
    const auto shortcut = [this](const QKeySequence &keys, void (SettingsInputRouting::*action)(int)) {
        auto *binding = new QShortcut(keys, view);
        binding->setContext(Qt::WidgetShortcut);
        connect(binding, &QShortcut::activated, this, [this, action] { (this->*action)(selected); });
    };
    shortcut(QKeySequence::Delete, &SettingsInputRouting::removeBlock);
    shortcut(Qt::Key_F2, &SettingsInputRouting::renameBlock);
    shortcut(Qt::Key_Return, &SettingsInputRouting::editProperties);
    layout->addWidget(view, 1);

    status = new QLabel(this);
    status->setObjectName("routingActionStatus");
    status->setWordWrap(true);
    status->hide();
    layout->addWidget(status);

    if (domain == INPUT_ROUTE_AUDIO || domain == INPUT_ROUTE_MIDI) {
        auto *host = new QPushButton(tr("Host device settings"), this);
        host->setAutoDefault(false);
        layout->addWidget(host, 0, Qt::AlignRight);
        connect(host, &QPushButton::clicked, this, &SettingsInputRouting::sourceSettingsRequested);
    } else if (!isInputPage(domain)) {
        files = Recording::load(domain - VideoPlayback);
        auto *buttons = new QHBoxLayout;
        layout->addLayout(buttons);
        buttons->addStretch();
        auto *file = new QPushButton(domain == VideoPlayback ? tr("Add video file…") :
                                     domain == AudioPlayback ? tr("Add audio file…") : tr("Add MIDI file…"), this);
        file->setAutoDefault(false);
        buttons->addWidget(file);
        connect(file, &QPushButton::clicked, this, [this] { editFile(-1); });
        if (domain == AudioPlayback) {
            auto *outputs = new QPushButton(tr("Assign outputs…"), this);
            outputs->setAutoDefault(false);
            buttons->addWidget(outputs);
            connect(outputs, &QPushButton::clicked, this, [this] { editPlaybackRoutes(); });
        }
        if (domain == VideoPlayback)
            restoreFiles();
    }

    if (legacy && domain == INPUT_ROUTE_VIDEO && video_input_mode != VIDEO_INPUT_OFF) {
        const Kind kinds[] = { Pattern, Image, Video, Stream, Pattern, Raw };
        const Kind kind = kinds[video_input_mode];
        const char *path = kind == Image ? video_input_image :
                           kind == Stream ? video_input_url : video_input_file;
        legacySource = addNode(kind, QPointF(12, 16), kind == Pattern ? QString() : QString::fromUtf8(path));
    } else if (legacy && domain != INPUT_ROUTE_VIDEO) {
        legacySource = addNode(domain == INPUT_ROUTE_AUDIO ? HostAudio : HostMidi, QPointF(12, 16));
        if (domain == INPUT_ROUTE_AUDIO) {
            const int video = addNode(VideoAudio, QPointF(12, 94));
            const int mixer = addNode(Mix, QPointF(183, 48));
            node(mixer)->inputs[0] = legacySource;
            node(mixer)->inputs[1] = video;
            legacySource = mixer;
        }
    }
}

SettingsInputRouting::~SettingsInputRouting()
{
    scene->setFeedbackVisible(false);
}

void
SettingsInputRouting::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (isInputPage(domain))
        scene->setFeedbackVisible(true);
}

void
SettingsInputRouting::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    scene->setFeedbackVisible(false);
}

InputGraph::Endpoint
SettingsInputRouting::captureEndpoint(int slot, int type) const
{
    const auto *dev = capture_card_get_device(type);
    char key[INPUT_ROUTE_KEY_SIZE];
    input_route_key(key, sizeof(key), dev, slot, "");
    return { QString::fromUtf8(key),
             tr("%1 (Capture card %2)").arg(DeviceConfig::DeviceName(dev, dev->internal_name, 0)).arg(slot + 1),
             1, slot };
}

int
SettingsInputRouting::captureSlot(int id) const
{
    const auto *block = InputGraph::find(nodes, id);
    if (block && block->kind == VideoSlot && block->hardwareSlot >= CaptureSlotBase &&
        block->hardwareSlot < CaptureSlotBase + CAPTURE_CARD_MAX)
        return block->hardwareSlot - CaptureSlotBase;
    return -1;
}

void
SettingsInputRouting::setVideoEndpoints(Endpoints graphics, bool hasPci)
{
    displayEndpoints = std::move(graphics);
    captureSupported = hasPci;
    auto current = displayEndpoints;
    if (captureSupported)
        for (int slot = 0; slot < CAPTURE_CARD_MAX; ++slot)
            if (captureCards[slot] != CAPTURE_CARD_NONE)
                current.append(captureEndpoint(slot, captureCards[slot]));
    setEndpoints(current);
}

void
SettingsInputRouting::setSoundSettings(SettingsSound *sound)
{
    soundSettings = sound;
}

void
SettingsInputRouting::setVideoPreviewSource(SettingsInputRouting *video)
{
    videoSettings = video;
}

void
SettingsInputRouting::setDisplayOutputCards(const QString &primary, const QString &secondary)
{
    node(1)->value = primary;
    node(3)->value = secondary;
    setStatus();
    scene->rebuild();
}

bool
SettingsInputRouting::monitorWindowsAllowed() const
{
    return vid_api == RENDERER_OPENGL3
#if QT_CONFIG(vulkan)
           || vid_api == RENDERER_VULKAN
#endif
        ;
}

bool
SettingsInputRouting::canAddMonitorWindows(int count) const
{
    const auto existing = std::count_if(nodes.cbegin(), nodes.cend(), [](const Node &node) { return node.kind == MonitorWindow; });
    return monitorWindowsAllowed() && existing + count <= MaxMonitorWindows;
}

void
SettingsInputRouting::addMonitorWindows(int source, const QPointF &position, const QVector<QRect> &regions)
{
    if (!canAddMonitorWindows(regions.size()))
        return;
    auto place = position;
    const QSizeF spacing(cardWidth + 15, cardHeight + 20);
    for (const auto &region : regions) {
        while (std::any_of(nodes.cbegin(), nodes.cend(), [&](const Node &item) {
            return QRectF(item.position, spacing).intersects(QRectF(place, spacing));
        }))
            place.ry() += spacing.height();
        auto *window = node(addNode(MonitorWindow, place));
        window->inputs[0] = source;
        window->x = region.x();
        window->y = region.y();
        window->width = region.width();
        window->height = region.height();
        selected = window->id;
    }
    modified = true;
    scene->rebuild();
}

void
SettingsInputRouting::setCdromDrives(const QVector<QPair<int, QString>> &drives)
{
    cdromDrives = drives;
}

int
SettingsInputRouting::captureCard(int slot) const
{
    return (slot >= 0 && slot < CAPTURE_CARD_MAX) ? captureCards[slot] : CAPTURE_CARD_NONE;
}

void
SettingsInputRouting::setCaptureCard(int slot, int type)
{
    selectCaptureCard(slot, type);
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
    return QStringLiteral("slot:%1").arg(slot >= CdromRouteBase ? int(SOUND_PLAYBACK_CD) : slot);
}

void
SettingsInputRouting::restoreFiles()
{
    nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [](const Node &n) { return n.kind == FileOutput; }), nodes.end());
    for (int i = 0; i < files.size(); ++i) {
        auto &file = files[i];
        if (file.position.isNull() || std::any_of(nodes.cbegin(), nodes.cend(), [&](const Node &n) {
                return qAbs(file.position.x() - n.position.x()) < cardWidth && qAbs(file.position.y() - n.position.y()) < cardHeight;
            })) {
            QPointF pos(domain == VideoPlayback ? 475 : domain == AudioPlayback ? 326 : 263, 16);
            while (std::any_of(nodes.cbegin(), nodes.cend(), [&](const Node &n) {
                return qAbs(pos.x() - n.position.x()) < 160 && qAbs(pos.y() - n.position.y()) < 76;
            }))
                pos.ry() += 80;
            file.position = pos;
        }
        auto *sink = node(addNode(FileOutput, file.position));
        if (!sink)
            break;
        sink->hardwareSlot = i;
        sink->label = file.name;
        sink->secondary = file.sources.isEmpty() ? tr("Disconnected") : Recording::summary(file);
    }
}

void
SettingsInputRouting::editFile(int index)
{
    if (index < 0 && files.size() >= Recording::MaxFiles) {
        setStatus(tr("Remove a block before adding another."));
        return;
    }
    const int media = domain - VideoPlayback;
    auto draft = index < 0 ? Recording::defaults(media) : files.at(index);
    if (index < 0) {
        draft.id = QUuid::createUuid().toString();
        if (!files.isEmpty())
            draft.name += QStringLiteral(" %1").arg(files.size() + 1);
    }
    if (!Recording::edit(this, media, draft, audioFilePage ? audioFilePage->files : Recording::Targets{}))
        return;
    if (index < 0)
        files.append(draft);
    else
        files[index] = draft;
    filesDirty = true;
    restoreFiles();
    scene->rebuild();
}

void
SettingsInputRouting::disconnectFile(int source, int destination)
{
    auto *src = node(source);
    auto *sink = node(destination);
    if (src && sink && sink->kind == FileOutput) {
        auto &file = files[sink->hardwareSlot];
        file.sources.removeAll(fileSource(*src));
        if (file.sources.isEmpty())
            sink->secondary = tr("Disconnected");
        filesDirty = true;
        scene->rebuild();
    }
}

void
SettingsInputRouting::refreshSoundOutput()
{
    nodes.clear();
    if (domain == AudioPlayback) {
        addNode(MainMix, QPointF(16, 16));
        int row = 1;
        const auto addSource = [&](int slot, const QString &card) {
            const int id = addNode(AudioCard, QPointF(16, 16 + row * 80), card);
            node(id)->hardwareSlot = slot;
            ++row;
        };
        addSource(SOUND_PLAYBACK_SPEAKER, QString());
        for (int slot = 0; slot < SOUND_CARD_MAX; ++slot) {
            const auto card = soundSettings->soundCardName(slot);
            if (card.isEmpty())
                continue;
            QVector<int> liveForSlot;
            for (int si = 0; si < subSources.size(); ++si)
                if (subSources[si].cardSlot == slot)
                    liveForSlot.append(si);
            if (liveForSlot.size() > 1 || (!liveForSlot.isEmpty() &&
                (!subSources[liveForSlot.first()].devices.isEmpty() || subSources[liveForSlot.first()].muted))) {
                for (int si : liveForSlot)
                    addSource(SubSourceRouteBase + si, card);
            } else {
                addSource(slot, card);
            }
        }
        for (const auto &cd : cdromDrives)
            if (cd.first >= 0 && cd.first < CDROM_NUM)
                addSource(CdromRouteBase + cd.first, cd.second);
        for (int slot = SOUND_PLAYBACK_CD + 1; slot < SOUND_PLAYBACK_COUNT; ++slot) {
#ifdef PHYSICAL_STORAGE
            if (slot == SOUND_PLAYBACK_FDD)
                continue;
#endif
            addSource(slot, QString());
        }
        auto devices = audioDevices(sound_backend_get_output_devices_of(sound_backend_current));
        const int detected = devices.size();
        const auto appendSaved = [&](const QStringList &names) {
            for (const auto &device : names)
                if (!device.isEmpty() && !devices.contains(device))
                    devices.append(device);
        };
        for (const auto &names : playbackDevices)
            appendSaved(names);
        for (const auto &sub : subSources)
            appendSaved(sub.devices);
        devices.prepend(QString());
        for (int i = 0; i < devices.size(); ++i) {
            const int id = addNode(HostPlayback, QPointF(326, 16 + (i + 1) * 80), devices[i]);
            auto *sink = node(id);
            sink->hardwareSlot = i;
            if (!i)
                sink->secondary = *sound_output_device ? QString::fromUtf8(sound_output_device) : tr("System default");
            else
                sink->secondary = i <= detected ? devices[i] : tr("%1 (not detected)").arg(devices[i]);
        }
    } else if (domain == MidiPlayback) {
        const int guest = addNode(GuestMidi, QPointF(16, 16));
        const int destination = addNode(MidiPlaybackDevice, QPointF(263, 16), tr("None"));
        if (const int device = soundSettings->midiOutput()) {
            auto *sink = node(destination);
            sink->inputs[0] = guest;
            for (const auto &choice : soundSettings->midiOutputChoices())
                if (choice.first == device) {
                    sink->value = choice.second;
                    break;
                }
        }
    }
    restoreFiles();
    setStatus();
    scene->rebuild();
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
    return (playbackRoutes & (1u << slot)) ? playbackDevices[slot] : QStringList{};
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
            sub.devices = targets == playbackDevices[sub.cardSlot] ? QStringList{} : targets;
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

int
SettingsInputRouting::soundSlot(int id) const
{
    const auto *block = InputGraph::find(nodes, id);
    if (soundSettings && block && (block->kind == AudioSlot || block->kind == MidiSlot) &&
        block->hardwareSlot >= 0 && block->hardwareSlot < SOUND_CARD_MAX)
        return block->hardwareSlot;
    return -1;
}

void
SettingsInputRouting::setEndpoints(const Endpoints &current)
{
    endpoints = current;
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
        return isHardwareSlot(item.kind) && !slotsToBind.contains(item.hardwareSlot) &&
               !item.inputs[0] && !item.inputs[1];
    }), nodes.end());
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
    scene->rebuild();
}

void
SettingsInputRouting::setStatus(const QString &message)
{
    status->setText(message);
    status->setVisible(!message.isEmpty());
}

InputGraph::Node *
SettingsInputRouting::node(int id)
{
    for (auto &item : nodes)
        if (item.id == id)
            return &item;
    return nullptr;
}

QString
SettingsInputRouting::nodeName(const Node &item) const
{
    return item.label.isEmpty() ? defaultNodeName(item) : item.label;
}

QString
SettingsInputRouting::defaultNodeName(const Node &item) const
{
    if (item.kind == DisplayCard)
        return item.hardwareSlot == 0 ? tr("Primary video card") : tr("Secondary video card");
    if (item.kind == Monitor)
        return item.hardwareSlot == 0 ? tr("Main monitor") : tr("Secondary monitor");
    if (item.kind == MonitorWindow)
        return tr("Monitor window %1").arg(item.id - 4);
    if (item.kind == AudioCard) {
        if (item.hardwareSlot >= SubSourceRouteBase && item.hardwareSlot < SubSourceRouteBase + subSources.size()) {
            const auto &sub = subSources[item.hardwareSlot - SubSourceRouteBase];
            return tr("Sound card %1 · %2").arg(sub.cardSlot + 1).arg(sub.what);
        }
        return playbackName(item.hardwareSlot);
    }
    if (item.kind == HostPlayback)
        return item.hardwareSlot ? tr("Output %1").arg(item.hardwareSlot) : tr("Preferences");
    if (item.kind == AudioSlot || item.kind == MidiSlot) {
        const auto card = soundSettings ? soundSettings->soundCardName(item.hardwareSlot) : QString();
        return tr("%1 (Sound card %2)").arg(card.isEmpty() ? tr("Empty") : card).arg(item.hardwareSlot + 1);
    }
    if (item.kind == VideoSlot) {
        for (const auto &endpoint : endpoints)
            if (endpointSlot(endpoint, domain) == item.hardwareSlot)
                return endpoint.name;
        if (item.hardwareSlot >= CaptureSlotBase)
            return tr("Empty (Capture card %1)").arg(item.hardwareSlot - CaptureSlotBase + 1);
        return item.hardwareSlot == 0 ? tr("Empty (Primary display input)") : tr("Empty (Secondary display input)");
    }
    if (item.kind == Output) {
        for (const auto &endpoint : endpoints)
            if (endpoint.key == item.value)
                return endpoint.name;
    }
    return name(item.kind);
}

bool
SettingsInputRouting::visibleNode(const Node &item) const
{
    if (domain == VideoPlayback && (item.kind == DisplayCard || item.kind == Monitor) && item.hardwareSlot == 1) {
        const auto *card2 = InputGraph::find(nodes, 3);
        const bool  hasSecondary = card2 && !card2->value.isEmpty();
        const bool  hasWindow = std::any_of(nodes.cbegin(), nodes.cend(), [](const Node &n) {
            return n.kind == MonitorWindow && n.inputs[0] == 4;
        });
        return hasSecondary || hasWindow;
    }
    if (item.kind != Output)
        return true;
    if (item.hidden)
        return false;
    for (const auto &endpoint : endpoints)
        if (endpoint.key == item.value && endpointSlot(endpoint, domain) < 0)
            return true;
    return false;
}

int
SettingsInputRouting::addNode(Kind kind, const QPointF &position, const QString &value)
{
    const auto ordinary = std::count_if(nodes.cbegin(), nodes.cend(), [](const Node &item) {
        return !isHardwareSlot(item.kind);
    });
    if (domain != AudioPlayback && ordinary >= (kind == Output ? INPUT_ROUTE_LIMIT : INPUT_ROUTE_LIMIT - 8))
        return 0;
    int id = 1;
    while (node(id))
        ++id;
    Node item;
    item.id = id;
    item.kind = kind;
    item.position = position;
    item.value = value;
    if (kind == Resize)
        item.resizePercent = 100;
    if (kind == MidiChannel)
        item.amount = 1;
    nodes.append(item);
    return id;
}

void
SettingsInputRouting::addBlock(Kind kind, const QPointF &position)
{
    const int id = addNode(kind, position);
    if (!id) {
        setStatus(tr("Remove a block before adding another."));
        return;
    }
    selected = id;
    modified = true;
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::selectCaptureCard(int slot, int type)
{
    if (!captureSupported || slot < 0 || slot >= CAPTURE_CARD_MAX || captureCards[slot] == type)
        return;
    captureCards[slot] = type;
    modified = routingChanged = true;
    setVideoEndpoints(displayEndpoints, captureSupported);
    emit captureCardsChanged();
}

void
SettingsInputRouting::selectSoundCard(int slot, int card)
{
    if (!soundSettings || soundSettings->soundCard(slot) == card || !soundSettings->selectSoundCard(slot, card))
        return;
    setEndpoints(soundSettings->inputEndpoints(domain == INPUT_ROUTE_AUDIO));
    emit soundCardsChanged();
}

void
SettingsInputRouting::restoreOutput(int id, const QPointF &position)
{
    auto *output = node(id);
    if (!output || output->kind != Output || !output->hidden)
        return;
    output->hidden = false;
    output->position = position;
    selected = id;
    modified = true;
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::connectNodes(int source, int destination, int port, bool replace)
{
    if (auto *sink = node(destination); sink && sink->kind == FileOutput) {
        const auto *src = node(source);
        if (!src || fileSource(*src).isEmpty())
            return;
        auto &list = files[sink->hardwareSlot].sources;
        const auto key = fileSource(*src);
        if (replace || domain != AudioPlayback || key == "mix" || list.contains("mix"))
            list.clear();
        if (!list.contains(key))
            list.append(key);
        sink->secondary = Recording::summary(files[sink->hardwareSlot]);
        filesDirty = true;
        scene->rebuild();
        return;
    }
    if (domain == AudioPlayback) {
        const auto *card = node(source);
        const auto *sink = node(destination);
        if (card && card->kind == AudioCard && sink && sink->kind == HostPlayback) {
            const int slot = card->hardwareSlot;
            auto targets = replace ? QStringList{} : playbackTargets(slot);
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
            scene->rebuild();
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
        input = source;
        routingChanged = modified = true;
    }
    selected = destination;
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::renameBlock(int id)
{
    auto *active = node(id);
    if (!active || (!isInputPage(domain) && active->kind != MonitorWindow))
        return;
    bool accepted = false;
    const auto defaultLabel = defaultNodeName(*active);
    const auto label = QInputDialog::getText(this, tr("Rename block"), tr("Label (empty restores the default)"),
                                            QLineEdit::Normal, nodeName(*active), &accepted).simplified().left(80);
    const auto customLabel = label == defaultLabel ? QString() : label;
    if (!accepted || active->label == customLabel)
        return;
    active->label = customLabel;
    modified = true;
    scene->rebuild();
}

void
SettingsInputRouting::duplicateBlock(int id)
{
    const auto *active = node(id);
    if (!active || isFixed(active->kind) || (active->kind == MonitorWindow ? !canAddMonitorWindows(1) : isOutput(active->kind)))
        return;
    Node copy = *active;
    copy.position += QPointF(24, 78);
    while (std::any_of(nodes.cbegin(), nodes.cend(), [this, &copy](const Node &existing) {
        return visibleNode(existing) && QRectF(existing.position, QSizeF(cardWidth, blockHeight(existing.kind, domain)))
                                       .intersects(QRectF(copy.position, QSizeF(cardWidth, blockHeight(copy.kind, domain))));
    }))
        copy.position.ry() += 78;
    const int duplicate = addNode(copy.kind, copy.position);
    if (!duplicate) {
        setStatus(tr("Remove a block before adding another."));
        return;
    }
    copy.id = duplicate;
    *node(duplicate) = copy;
    selected = duplicate;
    modified = true;
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::removeBlock(int id)
{
    const auto *active = node(id);
    if (active && active->kind == FileOutput) {
        files.removeAt(active->hardwareSlot);
        filesDirty = true;
        selected = 0;
        restoreFiles();
        scene->rebuild();
        return;
    }
    if (!active || isFixed(active->kind))
        return;
    deleteBlock(id, active->kind == Output);
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::deleteBlock(int id, bool hideOutput)
{
    const auto *active = node(id);
    bool disconnected = active->kind == Output && active->inputs[0] != 0;
    for (int i = nodes.size() - 1; i >= 0; --i) {
        auto &item = nodes[i];
        if (item.id == id) {
            if (!hideOutput)
                nodes.removeAt(i);
            else {
                item.inputs[0] = 0;
                item.hidden = true;
            }
        } else {
            for (int &source : item.inputs) {
                if (source == id) {
                    source = 0;
                    disconnected = true;
                }
            }
        }
    }
    if (selected == id)
        selected = 0;
    routingChanged |= disconnected;
    modified = true;
}

void
SettingsInputRouting::editMonitorWindow(const Node &block, QDialog &dialog, QVBoxLayout *layout)
{
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *label = new QLineEdit(block.label, &dialog);
    label->setPlaceholderText(defaultNodeName(block));
    label->setMaxLength(80);
    form->addRow(tr("Label"), label);
    auto *source = new QComboBox(&dialog);
    source->addItem(tr("Disconnected"), 0);
    for (const auto &monitor : nodes) {
        if (monitor.kind == Monitor) {
            const auto *card = InputGraph::find(nodes, monitor.inputs[0]);
            const auto name = defaultNodeName(monitor);
            source->addItem(!card || card->value.isEmpty() ? tr("%1 (Empty)").arg(name) : name, monitor.id);
        }
    }
    source->setCurrentIndex(source->findData(block.inputs[0]));
    form->addRow(tr("Source"), source);

    const auto cropField = [this, &dialog, form](const QString &name, int min, int max, int value) {
        auto *field = new QSpinBox(&dialog);
        field->setRange(min, max);
        field->setSuffix(tr("%"));
        field->setValue(value);
        form->addRow(name, field);
        return field;
    };
    auto *left = cropField(tr("Crop left"), 0, 99, block.x);
    auto *top = cropField(tr("Crop top"), 0, 99, block.y);
    auto *width = cropField(tr("Crop width"), 1, 100 - left->value(), block.width);
    auto *height = cropField(tr("Crop height"), 1, 100 - top->value(), block.height);
    connect(left, qOverload<int>(&QSpinBox::valueChanged), width, [width](int value) { width->setMaximum(100 - value); });
    connect(top, qOverload<int>(&QSpinBox::valueChanged), height, [height](int value) { height->setMaximum(100 - value); });

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;
    auto *window = node(block.id);
    window->label = label->text().simplified();
    window->inputs[0] = source->currentData().toInt();
    window->x = left->value();
    window->y = top->value();
    window->width = width->value();
    window->height = height->value();
    modified |= window->label != block.label || window->inputs[0] != block.inputs[0] ||
                window->x != block.x || window->y != block.y || window->width != block.width || window->height != block.height;
    scene->rebuild();
}

void
SettingsInputRouting::editPlaybackRoutes(int source)
{
    QDialog dialog(window());
    dialog.setWindowTitle(tr("Assign audio outputs"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    const auto list = [&](const QString &title) {
        auto *box = new QGroupBox(title, &dialog);
        auto *column = new QVBoxLayout(box);
        auto *items = new QListWidget(box);
        items->setAccessibleName(title);
        items->setAlternatingRowColors(true);
        items->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        items->setTextElideMode(Qt::ElideRight);
        column->addWidget(items);
        row->addWidget(box);
        return items;
    };
    auto *sources = list(tr("Source"));
    auto *outputs = list(tr("Outputs"));
    QHash<int, QStringList> draft;
    for (const auto &block : nodes) {
        if (block.kind == AudioCard && (source < 0 || block.hardwareSlot == source)) {
            auto *item = new QListWidgetItem(nodeName(block), sources);
            item->setData(Qt::UserRole, block.hardwareSlot);
            item->setToolTip(block.value);
            draft.insert(block.hardwareSlot, playbackTargets(block.hardwareSlot));
        } else if (block.kind == HostPlayback) {
            const QString title = block.value.isEmpty() ? tr("Follow Preferences (%1)").arg(block.secondary) : block.secondary;
            auto *item = new QListWidgetItem(title, outputs);
            item->setData(Qt::UserRole, block.value);
            item->setToolTip(title);
            item->setCheckState(Qt::Unchecked);
        }
    }
    if (sources->count() == 0)
        return;
    if (sources->count() == 1) {
        sources->parentWidget()->hide();
        dialog.setWindowTitle(tr("Outputs for %1").arg(sources->item(0)->text()));
    }
    row->setStretch(1, 2);
    auto *note = new QLabel(&dialog);
    layout->addWidget(note);
    const auto refresh = [&] {
        const QSignalBlocker guard(outputs);
        const int slot = sources->currentItem()->data(Qt::UserRole).toInt();
        const auto &targets = draft[slot];
        for (int i = 0; i < outputs->count(); ++i) {
            auto *item = outputs->item(i);
            const bool checked = targets.contains(item->data(Qt::UserRole).toString());
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            item->setFlags(item->flags().setFlag(Qt::ItemIsEnabled, checked || targets.size() < SOUND_ROUTE_OUTPUTS));
        }
        note->setText(targets.size() >= SOUND_ROUTE_OUTPUTS ? tr("A source can use up to %1 outputs.").arg(SOUND_ROUTE_OUTPUTS) :
                      slot >= CdromRouteBase && slot < SubSourceRouteBase ? tr("Enabled CD drives share the same outputs.") : QString());
        note->setVisible(!note->text().isEmpty());
    };
    connect(sources, &QListWidget::currentRowChanged, &dialog, refresh);
    connect(outputs, &QListWidget::itemChanged, &dialog, [&](QListWidgetItem *item) {
        const int slot = sources->currentItem()->data(Qt::UserRole).toInt();
        auto &targets = draft[slot];
        const QString name = item->data(Qt::UserRole).toString();
        if (item->checkState() == Qt::Unchecked)
            targets.removeAll(name);
        else if (name.isEmpty())
            targets.prepend(name);
        else
            targets.append(name);
        if (slot >= CdromRouteBase && slot < SubSourceRouteBase && !targets.isEmpty()) {
            for (auto it = draft.begin(); it != draft.end(); ++it)
                if (it.key() >= CdromRouteBase && it.key() < SubSourceRouteBase && !it.value().isEmpty())
                    it.value() = targets;
        }
        refresh();
    });
    sources->setCurrentRow(0);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const int rows = std::max(sources->count(), outputs->count());
    dialog.resize(sources->count() == 1 ? 420 : 640,
                  108 + std::clamp(rows, 4, 12) * outputs->sizeHintForRow(0));
    if (dialog.exec() != QDialog::Accepted)
        return;
    for (auto it = draft.cbegin(); it != draft.cend(); ++it)
        if (it.value() != playbackTargets(it.key()))
            setPlaybackTargets(it.key(), it.value());
    setStatus();
    scene->rebuild();
}

void
SettingsInputRouting::editOutputProperties(const Node &block, QDialog &dialog, QVBoxLayout *layout)
{
    if (block.kind == MonitorWindow) {
        editMonitorWindow(block, dialog, layout);
        return;
    }
    const Kind kind = block.kind;
    const int slot = block.hardwareSlot;
    const bool switchable = kind == Monitor && slot == 1;
    const bool midi = kind == MidiPlaybackDevice;
    auto *buttons = new QDialogButtonBox(switchable || midi ? QDialogButtonBox::Ok | QDialogButtonBox::Cancel :
                                          QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QCheckBox *enabled = nullptr;
    QComboBox *device = nullptr;
    if (switchable) {
        enabled = new QCheckBox(tr("Show non-primary monitors"), &dialog);
        enabled->setChecked(showSecondaryMonitor);
        layout->addWidget(enabled);
    } else if (midi) {
        device = new QComboBox(&dialog);
        for (const auto &choice : soundSettings->midiOutputChoices())
            device->addItem(choice.second, choice.first);
        device->setCurrentIndex(device->findData(soundSettings->midiOutput()));
        auto *form = new QFormLayout;
        form->addRow(tr("Device"), device);
        layout->addLayout(form);
        auto *configure = buttons->addButton(tr("Configure…"), QDialogButtonBox::ActionRole);
        const auto updateConfigure = [configure, device] {
            configure->setEnabled(midi_out_device_has_config(device->currentData().toInt()));
        };
        updateConfigure();
        connect(device, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, updateConfigure);
        connect(configure, &QPushButton::clicked, &dialog, [this, device] {
            soundSettings->configureMidiOutput(device->currentData().toInt());
        });
    } else if (kind == DisplayCard) {
        layout->addWidget(new QLabel(block.value.isEmpty() ? tr("Empty") : block.value, &dialog));
        auto *display = buttons->addButton(tr("Display settings…"), QDialogButtonBox::ActionRole);
        connect(display, &QPushButton::clicked, &dialog, [this, &dialog] {
            dialog.accept();
            emit displaySettingsRequested();
        });
    } else {
        QString description;
        switch (kind) {
            case Monitor: description = tr("Displays the primary video card in the main 86Box window."); break;
            case GuestMidi: description = tr("MIDI sent by the virtual machine."); break;
            default: break;
        }
        layout->addWidget(new QLabel(description, &dialog));
    }
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (midi) {
        soundSettings->selectMidiOutput(device->currentData().toInt());
        refreshSoundOutput();
    } else if (enabled) {
        showSecondaryMonitor = enabled->isChecked();
        scene->rebuild();
    }
}

void
SettingsInputRouting::editProperties(int id)
{
    auto *active = node(id);
    if (active && active->kind == FileOutput) {
        editFile(active->hardwareSlot);
        return;
    }
    if (!active)
        return;
    if (domain == AudioPlayback) {
        editPlaybackRoutes(active->kind == AudioCard ? active->hardwareSlot : -1);
        return;
    }

    Node draft = *active;
    const Kind kind = draft.kind;
    QDialog dialog(window(), Qt::Dialog | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setWindowTitle(tr("%1 Properties").arg(nodeName(draft)));
    auto *layout = new QVBoxLayout(&dialog);
    if (!isInputPage(domain)) {
        editOutputProperties(draft, dialog, layout);
        return;
    }
    auto *content = new QHBoxLayout;
    layout->addLayout(content);
    auto *form = new QFormLayout;
    content->addLayout(form, 1);

    auto *labelEdit = new QLineEdit(draft.label, &dialog);
    labelEdit->setPlaceholderText(defaultNodeName(draft));
    labelEdit->setMaxLength(80);
    form->addRow(tr("Label"), labelEdit);
    if (kind == HostAudio) {
        auto *device = new QComboBox(&dialog);
        device->setObjectName(QStringLiteral("routingInputDevice"));
        device->setMinimumContentsLength(28);
        device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        device->addItem(tr("Follow Sound settings"), QString());
        const auto devices = audioDevices(sound_backend_get_input_devices_of(sound_backend_current));
        QStringList used;
        for (const auto &other : nodes)
            if (other.kind == HostAudio && other.id != id && !other.value.isEmpty() && !used.contains(other.value))
                used.append(other.value);
        const bool full = used.size() >= INPUT_ROUTE_HOSTS - 1;
        for (const auto &name : devices)
            if (!full || name == draft.value || used.contains(name))
                device->addItem(name, name);
        if (!draft.value.isEmpty() && !devices.contains(draft.value))
            device->addItem(tr("%1 (not detected)").arg(draft.value), draft.value);
        device->setCurrentIndex(device->findData(draft.value));
        form->addRow(tr("Host device"), device);
        auto *hint = new QLabel(full ? tr("All %1 named inputs are in use.").arg(INPUT_ROUTE_HOSTS - 1) :
            tr("Enable sound input in Sound settings to record in the guest."), &dialog);
        hint->setWordWrap(true);
        form->addRow(hint);
        connect(device, qOverload<int>(&QComboBox::currentIndexChanged), &dialog,
                [&draft, device] { draft.value = device->currentData().toString(); });
    }
    for (int port = 0; port < ports(kind); ++port) {
        auto *combo = new QComboBox(&dialog);
        combo->addItem(tr("Disconnected"), 0);
        for (const auto &source : nodes) {
            if (!canConnect(nodes, source.id, id, port))
                continue;
            const auto label = nodeName(source);
            const auto matching = std::count_if(nodes.cbegin(), nodes.cend(), [&](const Node &candidate) {
                return nodeName(candidate) == label && canConnect(nodes, candidate.id, id, port);
            });
            combo->addItem(matching > 1 ? tr("%1 (%2)").arg(label).arg(source.id) : label, source.id);
        }
        combo->setCurrentIndex(combo->findData(draft.inputs[port]));
        form->addRow(portName(kind, port), combo);
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [combo, &draft, port] {
            draft.inputs[port] = combo->currentData().toInt();
        });
    }

    if (kind == Image || kind == Video || kind == Raw || kind == Stream || kind == Camera || kind == Screen) {
        auto *edit = new QLineEdit(draft.value, &dialog);
        edit->setMaxLength(1024);
        connect(edit, &QLineEdit::textChanged, &dialog, [&draft](const QString &value) { draft.value = value; });
        if (kind == Image || kind == Video || kind == Raw) {
            auto *row = new QHBoxLayout;
            auto *browse = new QPushButton(tr("Browse…"), &dialog);
            row->addWidget(edit, 1);
            row->addWidget(browse);
            form->addRow(tr("File"), row);
            connect(browse, &QPushButton::clicked, &dialog, [&dialog, edit] {
                const auto path = QFileDialog::getOpenFileName(&dialog, tr("Select input file"), edit->text());
                if (!path.isEmpty())
                    edit->setText(path);
            });
        } else {
            QString label = tr("URL");
            if (kind == Camera) {
                label = tr("Camera");
#ifdef Q_OS_WIN
                edit->setPlaceholderText(tr("DirectShow device name"));
#elif defined(Q_OS_MACOS)
                edit->setPlaceholderText(tr("AVFoundation camera name or index"));
#else
                edit->setPlaceholderText(QStringLiteral("/dev/video0"));
#endif
            } else if (kind == Screen) {
                label = tr("Display");
#ifdef Q_OS_WIN
                edit->setPlaceholderText(QStringLiteral("desktop"));
#elif defined(Q_OS_MACOS)
                edit->setPlaceholderText(tr("AVFoundation screen name or index"));
#else
                edit->setPlaceholderText(tr("X11 display, e.g. :0.0"));
#endif
            }
            form->addRow(label, edit);
        }
        auto *error = new QLabel(&dialog);
        error->setWordWrap(true);
        form->addRow(error);
        const auto validate = [this, edit, error, kind] {
            video_input_config_t config{};
            config.mode = kind == Image ? VIDEO_INPUT_IMAGE : kind == Raw ? VIDEO_INPUT_RAW :
                          kind == Video ? VIDEO_INPUT_FILE : kind == Stream ? VIDEO_INPUT_STREAM :
                          kind == Screen ? VIDEO_INPUT_SCREEN : VIDEO_INPUT_CAMERA;
            const auto value = edit->text().toUtf8();
            config.standard = signalStandard;
            config.image_path = config.file_path = config.stream_url = value.constData();
            config.ffmpeg_path = video_input_ffmpeg;
            char message[256]{};
            const bool valid = video_input_validate_config(&config, message, sizeof(message));
            error->setText(QString::fromUtf8(message));
            error->setVisible(!valid);
        };
        connect(edit, &QLineEdit::editingFinished, &dialog, validate);
        validate();
    }

    auto spin = [&](const QString &label, int Node::*member, int low, int high) {
        auto *field = new QSpinBox(&dialog);
        field->setRange(low, high);
        field->setValue(draft.*member);
        form->addRow(label, field);
        connect(field, qOverload<int>(&QSpinBox::valueChanged), &dialog, [&draft, member](int value) {
            draft.*member = value;
        });
    };
    if (kind == Crop || kind == Overlay) {
        spin(tr("X"), &Node::x, kind == Crop ? 0 : -4096, 4096);
        spin(tr("Y"), &Node::y, kind == Crop ? 0 : -4096, 4096);
    }
    if (kind == Crop || kind == Stretch) {
        spin(tr("Width"), &Node::width, 1, 2048);
        spin(tr("Height"), &Node::height, 1, 2048);
    }
    if (kind == Resize) {
        auto *scale = new QSpinBox(&dialog);
        scale->setObjectName("routingResizeScale");
        scale->setRange(draft.resizePercent ? 1 : 0, MaxResizePercent);
        scale->setSuffix(tr(" %"));
        if (!draft.resizePercent)
            scale->setSpecialValueText(tr("Saved size (%1 × %2)").arg(draft.width).arg(draft.height));
        scale->setValue(draft.resizePercent);
        form->addRow(tr("Scale"), scale);
        connect(scale, qOverload<int>(&QSpinBox::valueChanged), &dialog, [&draft](int value) {
            draft.resizePercent = value;
        });
    }
    if (kind == Crop || kind == Resize || kind == Stretch) {
        auto *keep = new QCheckBox(tr("Keep the input canvas size"), &dialog);
        keep->setChecked(draft.keepCanvas);
        form->addRow(keep);
        connect(keep, &QCheckBox::toggled, &dialog, [&draft](bool value) { draft.keepCanvas = value; });
    }
    if (kind == Overlay || kind == Gain)
        spin(kind == Overlay ? tr("Opacity (%)") : tr("Gain (%)"), &Node::amount, 0, kind == Overlay ? 100 : 400);
    if (kind == MidiChannel)
        spin(tr("Channel"), &Node::amount, 1, 16);

    QComboBox *standard = nullptr;
    QComboBox *rfChannel = nullptr;
    if (domain == INPUT_ROUTE_VIDEO && isOutput(kind)) {
        auto *analog = new QGroupBox(tr("Analog signal shared by video outputs"), &dialog);
        auto *signalForm = new QFormLayout(analog);
        standard = new QComboBox(analog);
        const QStringList standards {
            QStringLiteral("NTSC-M"), QStringLiteral("PAL-B"), QStringLiteral("NTSC-M-JP"),
            QStringLiteral("NTSC-KR"), QStringLiteral("PAL-G"), QStringLiteral("PAL-H"),
            QStringLiteral("PAL-I"), QStringLiteral("PAL-D"), QStringLiteral("PAL-M"),
            QStringLiteral("PAL-N"), QStringLiteral("PAL-Nc"), QStringLiteral("PAL-60"),
            QStringLiteral("SECAM-B"), QStringLiteral("SECAM-G"), QStringLiteral("SECAM-H"),
            QStringLiteral("SECAM-D"), QStringLiteral("SECAM-K"), QStringLiteral("SECAM-L"),
            QStringLiteral("SECAM-Lc")
        };
        for (int i = 0; i < standards.size(); ++i)
            standard->addItem(standards[i], i);
        static_assert(VIDEO_INPUT_STANDARD_COUNT == 19);
        standard->setCurrentIndex(standard->findData(signalStandard));
        signalForm->addRow(tr("Signal standard"), standard);

        rfChannel = new QComboBox(analog);
        populateRfChannels(rfChannel, signalStandard, signalRfChannel);
        signalForm->addRow(tr("RF channel"), rfChannel);
        rfChannel->setToolTip(tr("The channel that the guest's TV tuner receives."));
        connect(standard, qOverload<int>(&QComboBox::currentIndexChanged), &dialog, [standard, rfChannel] {
            populateRfChannels(rfChannel, standard->currentData().toInt(), rfChannel->currentData().toInt());
        });
        form->addRow(analog);
    }

    const bool showPreview = domain == INPUT_ROUTE_VIDEO && !videoSource(kind, domain);
    if (showPreview) {
        auto *panel = new QGroupBox(tr("Preview"), &dialog);
        auto *previewLayout = new QVBoxLayout(panel);
        auto *picture = new QLabel(panel);
        picture->setObjectName("routingVideoPreview");
        picture->setFixedSize(250, 188);
        picture->setFrameShape(QFrame::StyledPanel);
        picture->setAutoFillBackground(true);
        picture->setBackgroundRole(QPalette::Base);
        picture->setAlignment(Qt::AlignCenter);
        previewLayout->addWidget(picture);
        auto *dimensions = new QLabel(panel);
        dimensions->setObjectName("routingVideoPreviewDimensions");
        dimensions->setAlignment(Qt::AlignCenter);
        previewLayout->addWidget(dimensions);
        content->addWidget(panel, 0, Qt::AlignTop);
        const auto refresh = [this, &draft, standard, picture, dimensions] {
            const int signal = standard ? standard->currentData().toInt() : signalStandard;
            const auto frame = scene->videoBlockPreview(draft, signal);
            if (frame.isNull()) {
                picture->setText(draft.inputs[0] || draft.inputs[1] ? tr("No video at this block") : tr("Connect a video source"));
                dimensions->clear();
            } else {
                const QSize available = picture->size() - QSize(4, 4);
                picture->setPixmap(QPixmap::fromImage(frame.scaled(available,
                    isOutput(draft.kind) ? Qt::IgnoreAspectRatio : Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                dimensions->setText(tr("%1 × %2 pixels").arg(frame.width()).arg(frame.height()));
            }
        };
        auto *timer = new QTimer(&dialog);
        timer->setInterval(160);
        connect(timer, &QTimer::timeout, &dialog, refresh);
        refresh();
        timer->start();
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(showPreview ? 650 : 390, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return;

    if (standard) {
        signalStandard = standard->currentData().toInt();
        signalRfChannel = rfChannel->currentData().toInt();
    }

    draft.label = labelEdit->text().simplified();
    const bool settingsChanged = draft.inputs[0] != active->inputs[0] || draft.inputs[1] != active->inputs[1] ||
                                 draft.value != active->value || draft.x != active->x || draft.y != active->y ||
                                 draft.width != active->width || draft.height != active->height ||
                                 draft.amount != active->amount || draft.keepCanvas != active->keepCanvas ||
                                 draft.resizePercent != active->resizePercent;
    if (settingsChanged || draft.label != active->label) {
        *active = draft;
        routingChanged |= settingsChanged;
        modified = true;
        setStatus();
        scene->rebuild();
    }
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
        return (modified || signalStandard != video_input_standard ||
                signalRfChannel != video_input_rf_channel_for(video_input_standard, video_input_rf_channel))
                   ? SETTINGS_ROUTING_CHANGED : 0;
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
            if (!file.audio.isEmpty() && std::none_of(audioFilePage->files.cbegin(), audioFilePage->files.cend(),
                                                      [&](const auto &t) { return t.id == file.audio; })) {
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
            const auto encoded = windows.isEmpty() ? QByteArray{} : encode(windows);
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
                cdrom[i].sound_on = cdromSoundOn[i];
                cdromSoundInitial[i] = cdromSoundOn[i];
                cdChanged = true;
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
                moved = true;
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
        video_input_standard = signalStandard;
        video_input_rf_channel = signalRfChannel;
        if (soft && updateSource)
            video_input_apply();
    } else if (routingChanged)
        applyAudioMidi(domain);
}
