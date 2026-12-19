/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "qt_rendererstack.hpp"

struct bitmap_t;
class QMenu;

class VideoOutputRouter : public QObject {
    Q_OBJECT
public:
    VideoOutputRouter(QWidget *owner, QMenu *viewMenu);
    ~VideoOutputRouter() override;

    void setRenderer(RendererStack::Renderer renderer);
    void setMonitorPresent(int monitor, bool present);
    void applyRoutes(bool reopen = false);
    void capture(int monitor, const QRect &rect, const bitmap_t *picture);

private:
    struct State;
    std::unique_ptr<State> state;
};
