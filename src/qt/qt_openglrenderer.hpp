/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Header file for OpenGL renderer
 *
 * Authors: Teemu Korhonen
 *          Cacodemon345
 *
 *          Copyright 2022 Teemu Korhonen
 *          Copyright 2025 Cacodemon345
 */
#ifndef QT_OpenGLRenderer_HPP
#define QT_OpenGLRenderer_HPP

#if defined Q_OS_MACOS || __arm__
#    define NO_BUFFER_STORAGE
#endif

#include <QBackingStore>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QResizeEvent>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#if !defined NO_BUFFER_STORAGE && !(QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
#    include <QtOpenGLExtensions/QOpenGLExtensions>
#endif

#include <array>
#include <atomic>
#include <stdexcept>
#include <tuple>
#include <vector>

#include "qt_renderercommon.hpp"

extern "C" {
#include <86box/qt_glslp_parser.h>
}

struct render_data {
    int                 pass;
    struct glsl_shader *shader;
    struct shader_pass *shader_pass;
    GLfloat            *output_size;
    struct shader_pass *orig_pass;
    GLint               texture;
    int                 frame_count;
};

class QOpenGLFramebufferObject;
class OpenGLPipeline;

class OpenGLRenderer : public QWindow, public RendererCommon {
    Q_OBJECT

public:
    OpenGLRenderer(QWidget *parent, monitor_t *monitor, bool auxiliary = false);
    void presentViewport(const uint8_t *pixels, int pitch, const QRect &crop);
    ~OpenGLRenderer();

    std::vector<std::tuple<uint8_t *, std::atomic_flag *>> getBuffers() override;

    void     finalize() override final;
    bool     hasOptions() const override { return true; }
    QDialog *getOptions(QWidget *parent) override;
    bool     reloadRendererOption() override { return true; }

signals:
    void initialized();
    void errorInitializing();

public slots:
    void onBlit(int buf_idx, int x, int y, int w, int h);

protected:
    void exposeEvent(QExposeEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool event(QEvent *event) override;

private:
    OpenGLPipeline *pipeline = nullptr;
    QThread        *worker = nullptr;
    QSurfaceFormat glFormat;
    std::unique_ptr<QBackingStore> store;
    QImage front;
    bool   busy = false;
    bool   repaintPending = false;
    int    pendingBuffer = -1;
    bool   isFinalized = false;

    void initialize();
    void render();
    void submit(int buffer);
    void present();
    void screenshot(const QImage &image);
    QRect sceneRenderRect() const;

    QTimer *renderTimer;
    QTimer *osdRenderTimer;
    bool was_osd_visible = false;

};

// The pipeline owns every GL resource. A custom shader may stall inside the
// driver, so in that mode the pipeline never holds a pointer to a UI object.
class OpenGLPipeline final : public QObject {
    Q_OBJECT

public:
    OpenGLPipeline(QSurface *surface, const QSurfaceFormat &format, bool offscreen, bool auxiliary = false);
    ~OpenGLPipeline() override;
    void initialize();

    struct Frame {
        QRect source;
        QRect destination;
        QSize size;
        QRect scene;
        int   filter;
        int   buffer;
        bool  draw;
        bool  capture;
    };
    void process(const Frame &frame);
    void presentViewport(const uint8_t *pixels, int pitch, const QRect &crop,
                         const QRect &dest, const QSize &outSize, const QRect &scene, int filt);
    void swap(int width, int height, double dpr, float scale);

    std::array<std::unique_ptr<uint8_t[]>, 2> imagebufs;
    std::array<std::atomic_flag, 2> buf_usage;

signals:
    void initialized();
    void failed(const QString &message);
    void completed(const QImage &image, const QRect &visible);

private:
    struct Preset {
        QByteArray path;
        std::shared_ptr<glslp_t> data;
    };
    std::vector<Preset> presets;

    QSurface            *surface;
    QSurfaceFormat       format;
    const bool           offscreen;
    const bool           auxiliary;
    QOpenGLContext      *context = nullptr;
    std::unique_ptr<QOpenGLFramebufferObject> target;
    QSize  output_size;
    QRect  destination;
    QSize  textureSize;
    int    filter;
    QString glslVersion;
    QString shaderError;
    bool ready = false;
    int max_texture_size = 65536;
    int frameCounter     = 0;

    QOpenGLExtraFunctions glw;
    struct shader_texture scene_texture {};
    glsl_t               *active_shader = nullptr;

    int gl_version[2] = { 0, 0 };

    void upload(const Frame &frame);
    void render(const QRect &scene);
    void create_scene_shader();
    void create_texture(struct shader_texture *tex);
    void create_fbo(struct shader_fbo *fbo);
    void recreate_fbo(struct shader_fbo *fbo, int width, int height);
    void setup_fbo(struct shader *shader, struct shader_fbo *fbo);

    glsl_t *load_glslp(glsl_t *glsl, int num_shader, const Preset &preset);
    glsl_t *load_shaders();
    int     compile_shader(GLenum shader_type, const char *prepend, const char *program, int *dst);
    int     create_default_shader_tex(struct shader_pass *pass);
    int     create_default_shader_color(struct shader_pass *pass);
    int     create_program(struct shader_program *program);

    GLuint get_uniform(GLuint program, const char *name);
    GLuint get_attrib(GLuint program, const char *name);

    void find_uniforms(struct glsl_shader *glsl, int num_pass);
    void delete_texture(struct shader_texture *tex);
    void delete_fbo(struct shader_fbo *fbo);
    void delete_program(struct shader_program *program);
    void delete_vbo(struct shader_vbo *vbo);
    void delete_pass(struct shader_pass *pass);
    void delete_prev(struct shader_prev *prev);
    void delete_shader(struct glsl_shader *glsl);
    void delete_glsl(glsl_t *glsl);
    int   destinationGLY() const;

    void render_pass(struct render_data *data);
};

class opengl_init_error : public std::runtime_error {
public:
    opengl_init_error(const QString &what)
        : std::runtime_error(what.toStdString())
    {
    }
};

#endif
