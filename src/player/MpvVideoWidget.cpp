#include "player/MpvVideoWidget.h"
#include "player/MpvController.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QMetaObject>
#include <QOpenGLContext>
#include <QOpenGLFunctions>

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

void* getOpenGLProcAddress(void* ctx, const char* name) {
    Q_UNUSED(ctx);
    QOpenGLContext* glCtx = QOpenGLContext::currentContext();
    if (!glCtx) {
        return nullptr;
    }
    return reinterpret_cast<void*>(glCtx->getProcAddress(QByteArray(name)));
}

void onMpvRenderUpdate(void* ctx) {
    auto* widget = static_cast<MpvVideoWidget*>(ctx);
    QMetaObject::invokeMethod(widget, "onMpvFrameReady", Qt::QueuedConnection);
}

} // namespace

MpvVideoWidget::MpvVideoWidget(QWidget* parent) : QOpenGLWidget(parent) {
    connect(this, &QOpenGLWidget::frameSwapped, this, &MpvVideoWidget::onFrameSwapped);
}

MpvVideoWidget::~MpvVideoWidget() {
    detachController();
}

void MpvVideoWidget::attachController(MpvController* controller) {
    if (controller_ == controller) {
        if (!renderCtx_ && isValid() && controller_ && controller_->isInitialized()) {
            makeCurrent();
            initRenderContext();
            doneCurrent();
            update();
        }
        return;
    }

    detachController();
    controller_ = controller;

    if (isValid() && controller_ && controller_->isInitialized()) {
        makeCurrent();
        initRenderContext();
        doneCurrent();
        update();
    }
}

void MpvVideoWidget::detachController() {
    if (renderCtx_) {
        if (isValid()) {
            makeCurrent();
            freeRenderContext();
            doneCurrent();
        } else {
            freeRenderContext();
        }
    }
    controller_ = nullptr;
}

void MpvVideoWidget::initializeGL() {
    if (QOpenGLContext* glCtx = context()) {
        connect(glCtx, &QOpenGLContext::aboutToBeDestroyed,
                this, &MpvVideoWidget::onContextAboutToBeDestroyed, Qt::UniqueConnection);
    }
    initRenderContext();
}

void MpvVideoWidget::paintGL() {
    if (!renderCtx_) {
        if (QOpenGLContext* glCtx = QOpenGLContext::currentContext()) {
            if (QOpenGLFunctions* fn = glCtx->functions()) {
                fn->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                fn->glClear(GL_COLOR_BUFFER_BIT);
            }
        }
        return;
    }

    const qreal dpr = devicePixelRatioF();
    const int fboWidth = std::max(1, static_cast<int>(std::lround(width() * dpr)));
    const int fboHeight = std::max(1, static_cast<int>(std::lround(height() * dpr)));

    mpv_opengl_fbo fbo{
        static_cast<int>(defaultFramebufferObject()),
        fboWidth,
        fboHeight,
        0,
    };
    int flipY = 1;
    int blockForTargetTime = 0;

    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flipY},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &blockForTargetTime},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };

    mpv_render_context_render(renderCtx_, params);
}

void MpvVideoWidget::onMpvFrameReady() {
    if (!renderCtx_) {
        return;
    }
    const uint64_t flags = mpv_render_context_update(renderCtx_);
    if (flags & MPV_RENDER_UPDATE_FRAME) {
        update();
    }
}

void MpvVideoWidget::onFrameSwapped() {
    if (renderCtx_) {
        mpv_render_context_report_swap(renderCtx_);
    }
}

void MpvVideoWidget::onContextAboutToBeDestroyed() {
    makeCurrent();
    freeRenderContext();
    doneCurrent();
}

void MpvVideoWidget::initRenderContext() {
    if (renderCtx_ || !controller_ || !controller_->isInitialized()) {
        return;
    }

    mpv_opengl_init_params glInitParams{
        &getOpenGLProcAddress,
        nullptr,
    };

    std::vector<mpv_render_param> params;
    params.push_back({MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL)});
    params.push_back({MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInitParams});

#if defined(Q_OS_LINUX) && QT_CONFIG(xcb)
    if (auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
        if (void* display = x11->display()) {
            params.push_back({MPV_RENDER_PARAM_X11_DISPLAY, display});
        }
    }
#endif

    params.push_back({MPV_RENDER_PARAM_INVALID, nullptr});

    const int rc = mpv_render_context_create(&renderCtx_, controller_->handle(), params.data());
    if (rc < 0) {
        renderCtx_ = nullptr;
        return;
    }

    mpv_render_context_set_update_callback(renderCtx_, &onMpvRenderUpdate, this);
}

void MpvVideoWidget::freeRenderContext() {
    if (renderCtx_) {
        mpv_render_context_set_update_callback(renderCtx_, nullptr, nullptr);
        mpv_render_context_free(renderCtx_);
        renderCtx_ = nullptr;
    }
}
