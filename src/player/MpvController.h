#pragma once

#include <QObject>
#include <QString>

#include <vector>

struct mpv_handle;
class QTimer;

/**
 * @brief High-level playback lifecycle states exposed to the UI.
 */
enum class PlaybackState {
    Stopped = 0,
    Loading,
    Playing,
    Paused,
    Reconnecting,
    Error,
};

/**
 * @brief Audio, video, or subtitle stream reported by libmpv.
 */
struct TrackInfo {
    int id = 0;
    QString type;
    QString title;
    QString lang;
    bool selected = false;
};

/**
 * @brief Initialization options for MpvController.
 */
struct MpvOptions {
    QString hwdec = QStringLiteral("auto-copy");
    QString userAgent = QStringLiteral("VLC/3.0.20 LibVLC/3.0.20");
    int networkCacheMb = 16;
    bool headlessNullOutput = false;
    bool lowResourceMode = true;
    bool antiStutterBuffer = true;
    int maxReconnectAttempts = 3;
    int reconnectDelayMs = 1500;
};

/**
 * @brief Encapsulates libmpv lifecycle, IPTV options, and auto-reconnection.
 */
class MpvController : public QObject {
    Q_OBJECT

public:
    explicit MpvController(QObject* parent = nullptr);
    ~MpvController() override;

    MpvController(const MpvController&) = delete;
    MpvController& operator=(const MpvController&) = delete;

    bool initialize(const MpvOptions& options = {}, QString* errorOut = nullptr);
    void shutdown();

    bool isInitialized() const;
    mpv_handle* handle() const;

    void playUrl(const QString& url);
    void stop();
    void setPaused(bool paused);
    void togglePause();

    void setVolume(int volume);
    int volume() const;

    void setMuted(bool muted);
    bool isMuted() const;

    void seekAbsolute(double seconds);
    void setAudioTrack(int trackId);
    void setSubtitleTrack(int trackId);

    PlaybackState state() const;
    QString currentUrl() const;
    QString activeHwdec() const;
    double positionSeconds() const;
    double durationSeconds() const;
    std::vector<TrackInfo> tracks() const;

signals:
    void stateChanged(PlaybackState state);
    void volumeChanged(int volume);
    void mutedChanged(bool muted);
    void positionChanged(double seconds);
    void durationChanged(double seconds);
    void tracksChanged(const std::vector<TrackInfo>& tracks);
    void hwdecChanged(const QString& hwdec);
    void reconnecting(int attempt, int maxAttempts);
    void errorOccurred(const QString& message);

private slots:
    void processEvents();
    void attemptReconnect();

private:
    void setState(PlaybackState newState);
    void dispatchLoadFile(const QString& url);
    void handlePropertyChange(const char* name, int format, void* data);
    void updateTracksFromNode(void* nodeData);

    mpv_handle* mpv_ = nullptr;
    MpvOptions options_;
    QTimer* reconnectTimer_ = nullptr;

    PlaybackState state_ = PlaybackState::Stopped;
    QString currentUrl_;
    QString activeHwdec_;
    int volume_ = 80;
    bool muted_ = false;
    bool paused_ = false;
    bool userStopped_ = false;
    bool expectingNewStart_ = false;
    int reconnectAttempts_ = 0;
    double positionSeconds_ = 0.0;
    double durationSeconds_ = 0.0;
    std::vector<TrackInfo> tracks_;
};
