/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_INPUTGRAPH_HPP
#define QT_INPUTGRAPH_HPP

#include <QByteArray>
#include <QHash>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

extern "C" {
#include <86box/input_routing.h>
}

namespace InputGraph {
/* Values are stored in the VM configuration. Append new kinds. */
enum Kind {
    Output, Pattern, Image, Video, Stream, Raw, Screen, Camera, Crop, Resize, Stretch,
    Split, Overlay, SideBySide, HostAudio, VideoAudio, Gain, Mix, HostMidi, MidiChannel, Merge,
    AudioSlot, MidiSlot, VideoSlot, DisplayCard, Monitor, AudioCard, HostPlayback, GuestMidi, MidiPlaybackDevice,
    MonitorWindow, FileOutput, MainMix, NetworkCard, NetworkHost
};

/* Output pages use the native display, audio and MIDI configuration, and Network that of the network cards. */
enum OutputPage { VideoPlayback = ROUTE_VIDEO_OUTPUT, AudioPlayback, MidiPlayback, Network };
constexpr bool isInputPage(int domain) { return domain < INPUT_ROUTE_COUNT; }
constexpr int MaxResizePercent = 1000;
constexpr int CaptureSlotBase = 16;
constexpr int HardwareSlotLimit = 64;
constexpr int MaxMonitorWindows = 4;

struct Node {
    int id = 0;
    Kind kind = Pattern;
    int inputs[2] = { 0, 0 };
    QPointF position;
    QString value;
    QString label;
    bool hidden = false; /* A removed hardware output remains available to add again. */
    int x = 0;
    int y = 0;
    int width = 320;
    int height = 240;
    int amount = 100;
    bool keepCanvas = false;
    int resizePercent = 0; /* Zero keeps the dimensions of older Resize blocks. */
    int hardwareSlot = -1;
    QString secondary;
    QStringList sockets; /* Labelled inputs, listed under the title, in place of ports(kind). */
    QString link;        /* Text to click under them. */
    int blockWidth = 0;  /* 0 for the usual width. */
};

struct Endpoint {
    QString key;
    QString name;
    int legacy = 1;
    int captureSlot = -1;
    int soundSlot = -1;
    int displaySlot = -1;
};

using Nodes = QVector<Node>;
using Endpoints = QVector<Endpoint>;

QString name(Kind kind);
QString portName(Kind kind, int port);
int ports(Kind kind);
bool isOutput(Kind kind);
bool isHardwareSlot(Kind kind);
bool isFixed(Kind kind);
Nodes displayOutputNodes(const QString &primary, const QString &secondary);
QRect monitorCrop(const Node &window, const QSize &frameSize);
int endpointSlot(const Endpoint &endpoint, int domain);
bool bindHardwareSlots(Nodes &nodes, int domain, const Endpoints &endpoints,
                       const QVector<int> &requestedSlots, int legacySource);
bool available(Kind kind, int domain);
const Node *find(const Nodes &nodes, int id);
bool canConnect(const Nodes &nodes, int source, int destination, int port);
Nodes decode(const QByteArray &encoded, int domain);
QByteArray encode(const Nodes &nodes);
struct AudioRoutes {
    QStringList devices{ QString() }; /* Slot zero follows the VM input setting. */
    QHash<int, input_audio_route_t> gains;
};
AudioRoutes audioRoutes(const Nodes &nodes);
QHash<int, uint32_t> midiRoutes(const Nodes &nodes);
void applyAudioMidi(int domain);
}

#endif
