/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qt_video_output.hpp"

#include "qt_inputgraph.hpp"
#include "qt_openglrenderer.hpp"
#include "qt_vulkanwindowrenderer.hpp"

#include <QAction>
#include <QCloseEvent>
#include <QMainWindow>
#include <QMenu>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <stdexcept>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/video.h>
}

namespace {
using InputGraph::Node;
using Renderer = RendererStack::Renderer;
using Clock = std::chrono::steady_clock;
constexpr auto captureInterval = std::chrono::milliseconds(32);

class OutputWindow : public QWidget {
public:
    explicit OutputWindow(QWidget *owner) : QWidget(owner, Qt::Window)
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setObjectName("videoOutputWindow");
        setWindowIcon(owner->windowIcon());
        setMinimumSize(120, 90);
        resize(480, 360);
    }

    void closeEvent(QCloseEvent *event) override
    {
        dismissed = true;
        QWidget::closeEvent(event);
    }

    bool event(QEvent *event) override
    {
        const bool handled = QWidget::event(event);
        if (visibilityChanged && (event->type() == QEvent::Hide || event->type() == QEvent::Show ||
                                  event->type() == QEvent::WindowStateChange))
            visibilityChanged();
        return handled;
    }

    std::function<void()> visibilityChanged;
    std::function<void(const uint8_t *, int, const QRect &)> present;
    Node route;
    int monitor = 0;
    bool ready = false;
    bool dismissed = false;
    bool failed = false;
};
}

struct VideoOutputRouter::State {
    struct Frame {
        std::atomic_flag pending = ATOMIC_FLAG_INIT;
        Clock::time_point lastCapture{};
        QSize size;
        std::vector<uint8_t> pixels;
    };

    QWidget *owner;
    QAction *reopenAction = nullptr;
    Renderer renderer = Renderer::None;
    std::atomic_uint activeSources{0};
    std::array<Frame, GFXCARD_MAX> frames;
    std::array<bool, GFXCARD_MAX> monitorPresent{true};
    std::vector<std::unique_ptr<OutputWindow>> windows;

    void updateActiveSources()
    {
        unsigned mask = 0;
        for (const auto &window : windows)
            if (window->ready && window->isVisible() && !window->isMinimized())
                mask |= 1u << window->monitor;
        activeSources.store(mask, std::memory_order_relaxed);
        if (reopenAction)
            reopenAction->setEnabled(!windows.empty());
    }

    std::unique_ptr<OutputWindow> createWindow()
    {
        auto window = std::make_unique<OutputWindow>(owner);
        auto *viewport = window.get();
        QWindow *surface = nullptr;
        const auto ready = [this, viewport] {
            viewport->ready = true;
            updateActiveSources();
        };
        const auto failed = [this, viewport] {
            viewport->ready = false;
            viewport->failed = true;
            viewport->hide();
            if (auto *main = qobject_cast<QMainWindow *>(owner))
                main->statusBar()->showMessage(VideoOutputRouter::tr("Could not start the renderer for an extra monitor window."), 5000);
            updateActiveSources();
        };

        if (renderer == Renderer::OpenGL3) {
            auto *gpu = new OpenGLRenderer(viewport, nullptr, true);
            QObject::connect(gpu, &OpenGLRenderer::initialized, viewport, ready);
            QObject::connect(gpu, &OpenGLRenderer::errorInitializing, viewport, failed);
            surface = gpu;
            viewport->present = [gpu](const uint8_t *pixels, int pitch, const QRect &crop) {
                gpu->presentViewport(pixels, pitch, crop);
            };
        }
#if QT_CONFIG(vulkan)
        else if (renderer == Renderer::Vulkan) {
            try {
                auto *gpu = new VulkanWindowRenderer(viewport, nullptr, true);
                QObject::connect(gpu, &VulkanWindowRenderer::rendererInitialized, viewport, ready);
                QObject::connect(gpu, &VulkanWindowRenderer::errorInitializing, viewport, failed);
                surface = gpu;
                viewport->present = [gpu](const uint8_t *pixels, int pitch, const QRect &crop) {
                    gpu->presentViewport(pixels, pitch, crop);
                };
            } catch (const std::runtime_error &) {
                failed();
            }
        }
#endif
        if (surface) {
            surface->setObjectName("videoOutputSurface");
            auto *layout = new QVBoxLayout(viewport);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->addWidget(QWidget::createWindowContainer(surface, viewport));
        }
        return window;
    }
};

VideoOutputRouter::VideoOutputRouter(QWidget *owner, QMenu *viewMenu)
    : QObject(owner), state(std::make_unique<State>())
{
    state->owner = owner;
    state->reopenAction = viewMenu->addAction(tr("Reopen routed monitor windows"), this, [this] { applyRoutes(true); });
    state->updateActiveSources();
}

VideoOutputRouter::~VideoOutputRouter()
{
    for (auto &window : state->windows)
        window->visibilityChanged = {};
}

void
VideoOutputRouter::setRenderer(Renderer renderer)
{
    if (renderer == state->renderer)
        return;
    state->renderer = renderer;
    state->activeSources.store(0, std::memory_order_relaxed);
    for (auto &window : state->windows)
        window->visibilityChanged = {};
    state->windows.clear();
    applyRoutes();
}

void
VideoOutputRouter::setMonitorPresent(int monitor, bool present)
{
    if (monitor < 0 || monitor >= GFXCARD_MAX || state->monitorPresent[monitor] == present)
        return;
    state->monitorPresent[monitor] = present;
    applyRoutes();
}

void
VideoOutputRouter::applyRoutes(bool reopen)
{
    auto &windows = state->windows;
    if (state->renderer != Renderer::OpenGL3 && state->renderer != Renderer::Vulkan) {
        state->updateActiveSources();
        return;
    }

    const auto nodes = InputGraph::decode(input_route_graph(ROUTE_VIDEO_OUTPUT), InputGraph::VideoPlayback);
    auto previous = std::move(windows);
    windows.clear();
    for (const auto &route : nodes) {
        if (route.kind != InputGraph::MonitorWindow)
            continue;
        const auto *source = InputGraph::find(nodes, route.inputs[0]);
        if (!source || source->hardwareSlot < 0 || source->hardwareSlot >= GFXCARD_MAX || !state->monitorPresent[source->hardwareSlot])
            continue;
        auto existing = std::find_if(previous.begin(), previous.end(), [&route](const auto &window) {
            return window && window->route.id == route.id;
        });
        std::unique_ptr<OutputWindow> window;
        if (existing != previous.end() && !(reopen && (*existing)->failed))
            window = std::move(*existing);
        else {
            window = state->createWindow();
            const auto origin = state->owner->frameGeometry().topLeft();
            const int stagger = 34 * (1 + int(windows.size()));
            window->move(origin + QPoint(stagger, stagger));
        }
        window->route = route;
        window->monitor = source->hardwareSlot;
        if (reopen)
            window->dismissed = false;
        window->setWindowTitle(route.label.isEmpty() ? tr("Monitor window %1").arg(route.id - 4) : route.label);
        window->visibilityChanged = [this] { state->updateActiveSources(); };
        windows.emplace_back(std::move(window));
        if (!windows.back()->dismissed && !windows.back()->failed && !windows.back()->isVisible())
            windows.back()->show();
    }
    for (auto &window : previous)
        if (window)
            window->visibilityChanged = {};
    state->updateActiveSources();
}

void
VideoOutputRouter::capture(int monitor, const QRect &rect, const bitmap_t *picture)
{
    if (monitor < 0 || monitor >= GFXCARD_MAX || !(state->activeSources.load(std::memory_order_relaxed) & (1u << monitor)) ||
        !picture || rect.isEmpty() || !QRect(0, 0, std::min(picture->w, 2048), std::min(picture->h, 2048)).contains(rect))
        return;

    auto &frame = state->frames[monitor];
    const auto now = Clock::now();
    if (frame.pending.test_and_set(std::memory_order_acquire))
        return;
    if (now - frame.lastCapture < captureInterval) {
        frame.pending.clear(std::memory_order_release);
        return;
    }

    frame.lastCapture = now;
    frame.size = rect.size();
    const int pitch = rect.width() * 4;
    frame.pixels.resize(size_t(pitch) * rect.height());
    for (int y = 0; y < rect.height(); ++y)
        video_copy(frame.pixels.data() + y * pitch, picture->line[rect.y() + y] + rect.x(), pitch);

    if (!QMetaObject::invokeMethod(this, [this, monitor] {
            auto &frame = state->frames[monitor];
            const int pitch = frame.size.width() * 4;
            for (const auto &window : state->windows)
                if (window->monitor == monitor && window->ready && window->isVisible() && !window->isMinimized())
                    window->present(frame.pixels.data(), pitch, InputGraph::monitorCrop(window->route, frame.size));
            frame.pending.clear(std::memory_order_release);
        }, Qt::QueuedConnection))
        frame.pending.clear(std::memory_order_release);
}
