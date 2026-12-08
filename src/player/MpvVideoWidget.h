#pragma once

#include <QOpenGLWidget>

struct mpv_render_context;
class MpvController;

/**
 * @brief OpenGL video output surface bound to an MpvController via mpv_render_context.
 */
class MpvVideoWidget : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit MpvVideoWidget(QWidget* parent = nullptr);
    ~MpvVideoWidget() override;

    void attachController(MpvController* controller);
    void detachController();

protected:
    void initializeGL() override;
    void paintGL() override;

private slots:
    void onMpvFrameReady();
    void onFrameSwapped();
    void onContextAboutToBeDestroyed();

private:
    void initRenderContext();
    void freeRenderContext();

    MpvController* controller_ = nullptr;
    mpv_render_context* renderCtx_ = nullptr;
};
