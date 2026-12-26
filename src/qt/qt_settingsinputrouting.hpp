/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_SETTINGSINPUTROUTING_HPP
#define QT_SETTINGSINPUTROUTING_HPP

#include <QPair>
#include <QVector>
#include <QWidget>
#include "qt_inputgraph.hpp"
#include "qt_networklink.hpp"
#include "qt_recording.hpp"
#include <86box/vid_capture.h>
#include <86box/media.h>

class QLabel;
class QDialog;
class QGraphicsView;
class QVBoxLayout;
namespace InputGraph {
extern const int CdromRouteBase;
extern const int SubSourceRouteBase;
}

class RoutingScene;
class SettingsSound;
class SettingsNetwork;
class SettingsPcmcia;
class SettingsPorts;

class SettingsInputRouting : public QWidget {
    Q_OBJECT

public:
    explicit SettingsInputRouting(int domain, QWidget *parent = nullptr);
    ~SettingsInputRouting() override;
    void setEndpoints(const InputGraph::Endpoints &endpoints);
    void setVideoEndpoints(InputGraph::Endpoints graphics, bool hasPci);
    void setAudioFilePage(SettingsInputRouting *page) { audioFilePage = page; }
    void setSoundSettings(SettingsSound *sound);
    void setVideoPreviewSource(SettingsInputRouting *video);
    void setDisplayOutputCards(const QString &primary, const QString &secondary);
    void setCdromDrives(const QVector<QPair<int, QString>> &drives);
    void refreshSoundOutput();
    void setNetworkPages(SettingsNetwork *cards, SettingsPcmcia *sockets, SettingsPorts *ports);
    void refreshNetwork();
    int captureCard(int slot) const;
    void setCaptureCard(int slot, int type);
    int changed() const;
    bool audioRoutesChanged() const { return routingChanged; }
    void save(int soft);

signals:
    void sourceSettingsRequested();
    void soundCardsChanged();
    void captureCardsChanged();
    void displaySettingsRequested();
    void networkCardSettingsRequested(int card);
    void pcCardSettingsRequested(int socket);
    void nonPrimaryMonitorsChanged(bool visible);
    void videoOutputRoutesChanged();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    friend class RoutingScene;

    InputGraph::Node *node(int id);
    QString nodeName(const InputGraph::Node &node) const;
    QString defaultNodeName(const InputGraph::Node &node) const;
    bool visibleNode(const InputGraph::Node &node) const;
    int addNode(InputGraph::Kind kind, const QPointF &position, const QString &value = {});
    void addBlock(InputGraph::Kind kind, const QPointF &position);
    void restoreOutput(int id, const QPointF &position);
    InputGraph::Endpoint captureEndpoint(int slot, int type) const;
    int captureSlot(int id) const;
    void selectCaptureCard(int slot, int type);
    int soundSlot(int id) const;
    void selectSoundCard(int slot, int card);
    void deleteBlock(int id, bool hideOutput);
    void editProperties(int id);
    void editOutputProperties(const InputGraph::Node &block, QDialog &dialog, QVBoxLayout *layout);
    void editMonitorWindow(const InputGraph::Node &block, QDialog &dialog, QVBoxLayout *layout);
    bool monitorWindowsAllowed() const;
    bool canAddMonitorWindows(int count) const;
    void addMonitorWindows(int source, const QPointF &position, const QVector<QRect> &regions);
    void renameBlock(int id);
    void duplicateBlock(int id);
    void removeBlock(int id);
    void removeSelected(int id);
    void setStatus(const QString &message = {});
    void loadRoutingState();
    void rebuildScene();
    void connectNodes(int source, int destination, int port, bool replace = false);
    QStringList playbackTargets(int slot) const;
    void setPlaybackTargets(int slot, const QStringList &targets);
    void editPlaybackRoutes(int source = -1);

    Recording::Targets files;
    SettingsInputRouting *audioFilePage = nullptr;
    bool filesDirty = false;
    QString fileSource(const InputGraph::Node &source) const;
    void restoreFiles();
    void editFile(int index);
    void disconnectFile(int source, int destination);
    bool canDisconnect(int source, int destination) const;
    void disconnectNodes(int source, int destination, int port);

    struct NetworkWire {
        int     card;
        int     host;
        int     port;
        bool    fixed; /* It cannot be taken off. */
        bool    muted; /* It is not made here. */
        QString warning;
    };
    NetworkLink networkLink(int slot) const;
    bool slirpOnly(int slot) const;
    bool canConnectNetwork(int source, int destination, int port) const;
    void connectNetwork(int source, int destination, int port);
    void disconnectNetwork(int source);
    void setNetworkLink(int slot, int type, int intf);
    void toggleInterfaces();
    void editNetworkCard(int id);

    SettingsNetwork *networkCards = nullptr;
    SettingsPcmcia *pcCards = nullptr;
    SettingsPorts *modems = nullptr;
    QVector<NetworkWire> networkWires;
    QVector<int> pcapInterfaces; /* The network_devs index of each PCap socket. */
    bool allInterfaces = false; /* PCap lists all of them. */

    int domain;
    InputGraph::Nodes nodes;
    InputGraph::Endpoints endpoints;
    InputGraph::Endpoints displayEndpoints;
    bool legacy;
    bool captureSupported = false;
    bool showSecondaryMonitor = false;
    struct SubSource {
        int     sourceIndex = -1;
        int     cardSlot    = -1;
        QString what;
        bool    muted        = false;
        bool    initialMuted = false;
        QStringList devices;
        QStringList initialDevices;
    };

    unsigned playbackRoutes = 0;
    QVector<QStringList> playbackDevices;
    QVector<SubSource> subSources;
    QVector<QPair<int, QString>> cdromDrives;
    uint8_t cdromSoundOn[MEDIA_MAX_DRIVES]{};
    uint8_t cdromSoundInitial[MEDIA_MAX_DRIVES]{};
    int captureCards[CAPTURE_CARD_MAX]{};
    bool modified = false;
    bool routingChanged = false;
    int selected = 0;
    int legacySource = 0;
    RoutingScene *scene;
    QGraphicsView *view;
    SettingsSound *soundSettings = nullptr;
    SettingsInputRouting *videoSettings = nullptr;
    QLabel *status;
    int signalStandard;
    int signalRfChannel;
};

#endif
