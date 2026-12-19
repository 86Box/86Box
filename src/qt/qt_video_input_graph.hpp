/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QT_VIDEO_INPUT_GRAPH_HPP
#define QT_VIDEO_INPUT_GRAPH_HPP

#include "qt_video_input.hpp"
#include "qt_inputgraph.hpp"
#include <QHash>
#include <memory>

extern const video_input_route_ops_t qtVideoInputRouteOps;
extern const video_input_host_ops_t qtVideoInputSourceOps;

QImage qtVideoInputThumbnail(const InputGraph::Node &node, const QSize &size, bool *applied);
QImage qtVideoInputStillThumbnail(const InputGraph::Node &node, int standard, const QSize &size);

class RoutingVideoPreview {
public:
    RoutingVideoPreview();
    ~RoutingVideoPreview();
    void clear();
    void expireSources();
    QImage frame(const InputGraph::Node &node, int standard, const QSize &size, bool *waiting = nullptr);
    QImage blockFrame(const InputGraph::Node &draft, const InputGraph::Nodes &nodes, int standard);
    void setAudioRoutes(const InputGraph::Nodes &nodes);
    size_t readAudio(int standard, int16_t *buffer, size_t frames);

private:
    struct Sources;
    std::unique_ptr<Sources> sources;
};

#endif
