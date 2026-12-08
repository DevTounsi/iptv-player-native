#include "player/MpvController.h"
#include "core/AppConfig.h"

#include <QByteArray>
#include <QMetaObject>
#include <QTimer>

#include <mpv/client.h>

#include <algorithm>
#include <clocale>
#include <cmath>

namespace {

void wakeupCallback(void* ctx) {
    auto* controller = static_cast<MpvController*>(ctx);
    QMetaObject::invokeMethod(controller, "processEvents", Qt::QueuedConnection);
}

QString formatMpvError(int errCode) {
    return QString::fromUtf8(mpv_error_string(errCode));
}

bool setMpvOption(mpv_handle* mpv, const char* name, const char* value, QString* errorOut) {
    const int rc = mpv_set_option_string(mpv, name, value);
    if (rc < 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to set mpv option '%1': %2")
                            .arg(QString::fromUtf8(name), formatMpvError(rc));
        }
        return false;
    }
    return true;
}

} // namespace

MpvController::MpvController(QObject* parent)
    : QObject(parent), reconnectTimer_(new QTimer(this)) {
    reconnectTimer_->setSingleShot(true);
    connect(reconnectTimer_, &QTimer::timeout, this, &MpvController::attemptReconnect);
}

MpvController::~MpvController() {
    shutdown();
}

bool MpvController::initialize(const MpvOptions& options, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    shutdown();

    // libmpv requires C numeric locale (decimal point) before mpv_create().
    std::setlocale(LC_NUMERIC, "C");

    mpv_ = mpv_create();
    if (!mpv_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to create mpv instance");
        }
        return false;
    }

    options_ = options;
    options_.networkCacheMb = std::clamp(options_.networkCacheMb, 4, 64);

    const QString hwdec =
        options_.hwdec.isEmpty() ? QStringLiteral("auto-copy") : options_.hwdec;
    const QByteArray hwdecUtf8 = hwdec.toUtf8();
    const QString userAgent = options_.userAgent.trimmed().isEmpty()
        ? QStringLiteral("VLC/3.0.20 LibVLC/3.0.20")
        : options_.userAgent.trimmed();
    const QByteArray uaUtf8 = userAgent.toUtf8();
    const QByteArray maxBytesUtf8 =
        QStringLiteral("%1MiB").arg(options_.networkCacheMb).toUtf8();
    const QByteArray maxBackBytesUtf8 =
        QStringLiteral("%1MiB").arg(std::max(2, options_.networkCacheMb / 2)).toUtf8();

    bool ok = true;
    ok = ok && setMpvOption(mpv_, "terminal", "no", errorOut);
    ok = ok && setMpvOption(mpv_, "osc", "no", errorOut);
    ok = ok && setMpvOption(mpv_, "input-default-bindings", "no", errorOut);
    ok = ok && setMpvOption(mpv_, "input-vo-keyboard", "no", errorOut);
    ok = ok && setMpvOption(mpv_, "keep-open", "no", errorOut);
    ok = ok && setMpvOption(mpv_, "hwdec", hwdecUtf8.constData(), errorOut);
    ok = ok && setMpvOption(mpv_, "cache", "yes", errorOut);
    ok = ok && setMpvOption(mpv_, "demuxer-max-bytes", maxBytesUtf8.constData(), errorOut);
    ok = ok && setMpvOption(mpv_, "demuxer-max-back-bytes", maxBackBytesUtf8.constData(), errorOut);
    ok = ok && setMpvOption(mpv_, "network-timeout", "15", errorOut);
    ok = ok && setMpvOption(mpv_, "user-agent", uaUtf8.constData(), errorOut);

    if (options_.lowResourceMode) {
        ok = ok && setMpvOption(mpv_, "framedrop", "decoder+vo", errorOut);
        ok = ok && setMpvOption(mpv_, "vd-lavc-fast", "yes", errorOut);
        ok = ok && setMpvOption(mpv_, "vd-lavc-skiploopfilter", "nonref", errorOut);
        ok = ok && setMpvOption(mpv_, "vd-lavc-framedrop", "nonref", errorOut);
        ok = ok && setMpvOption(mpv_, "vd-lavc-threads", "0", errorOut);
        ok = ok && setMpvOption(mpv_, "deinterlace", "no", errorOut);
        if (!options_.headlessNullOutput) {
            ok = ok && setMpvOption(mpv_, "scale", "bilinear", errorOut);
            ok = ok && setMpvOption(mpv_, "cscale", "bilinear", errorOut);
            ok = ok && setMpvOption(mpv_, "dscale", "bilinear", errorOut);
            ok = ok && setMpvOption(mpv_, "dither-depth", "no", errorOut);
            ok = ok && setMpvOption(mpv_, "deband", "no", errorOut);
        }
    }

    if (options_.antiStutterBuffer && !options_.headlessNullOutput) {
        ok = ok && setMpvOption(mpv_, "cache-secs", "10", errorOut);
        ok = ok && setMpvOption(mpv_, "cache-pause", "yes", errorOut);
        ok = ok && setMpvOption(mpv_, "cache-pause-initial", "yes", errorOut);
        ok = ok && setMpvOption(mpv_, "cache-pause-wait", "2", errorOut);
    }

    if (options_.headlessNullOutput) {
        ok = ok && setMpvOption(mpv_, "vo", "null", errorOut);
        ok = ok && setMpvOption(mpv_, "ao", "null", errorOut);
    } else {
        ok = ok && setMpvOption(mpv_, "vo", "libmpv", errorOut);
    }

    if (!ok) {
        shutdown();
        return false;
    }

    const int initRc = mpv_initialize(mpv_);
    if (initRc < 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("mpv_initialize failed: %1").arg(formatMpvError(initRc));
        }
        shutdown();
        return false;
    }

    mpv_observe_property(mpv_, 0, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, 0, "core-idle", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, 0, "volume", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 0, "mute", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 0, "hwdec-current", MPV_FORMAT_STRING);
    mpv_observe_property(mpv_, 0, "track-list", MPV_FORMAT_NODE);

    double vol = static_cast<double>(volume_);
    mpv_set_property(mpv_, "volume", MPV_FORMAT_DOUBLE, &vol);
    int muteFlag = muted_ ? 1 : 0;
    mpv_set_property(mpv_, "mute", MPV_FORMAT_FLAG, &muteFlag);

    mpv_set_wakeup_callback(mpv_, wakeupCallback, this);
    return true;
}

void MpvController::shutdown() {
    if (reconnectTimer_) {
        reconnectTimer_->stop();
    }
    if (mpv_) {
        mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
    }
    currentUrl_.clear();
    activeHwdec_.clear();
    paused_ = false;
    userStopped_ = false;
    expectingNewStart_ = false;
    reconnectAttempts_ = 0;
    positionSeconds_ = 0.0;
    durationSeconds_ = 0.0;
    tracks_.clear();
    setState(PlaybackState::Stopped);
}

bool MpvController::isInitialized() const {
    return mpv_ != nullptr;
}

mpv_handle* MpvController::handle() const {
    return mpv_;
}

void MpvController::playUrl(const QString& url) {
    if (!mpv_) {
        emit errorOccurred(QStringLiteral("Player is not initialized"));
        return;
    }
    if (url.trimmed().isEmpty()) {
        emit errorOccurred(QStringLiteral("Cannot play an empty URL"));
        return;
    }

    reconnectTimer_->stop();
    reconnectAttempts_ = 0;
    userStopped_ = false;
    expectingNewStart_ = (state_ != PlaybackState::Stopped && state_ != PlaybackState::Error);
    currentUrl_ = url;
    paused_ = false;
    positionSeconds_ = 0.0;
    durationSeconds_ = 0.0;
    setState(PlaybackState::Loading);

    dispatchLoadFile(currentUrl_);
}

void MpvController::stop() {
    reconnectTimer_->stop();
    reconnectAttempts_ = 0;
    userStopped_ = true;
    expectingNewStart_ = false;
    currentUrl_.clear();
    paused_ = false;

    if (mpv_) {
        const char* args[] = {"stop", nullptr};
        mpv_command_async(mpv_, 0, args);
    }
    setState(PlaybackState::Stopped);
}

void MpvController::setPaused(bool paused) {
    if (!mpv_) {
        return;
    }
    int flag = paused ? 1 : 0;
    mpv_set_property_async(mpv_, 0, "pause", MPV_FORMAT_FLAG, &flag);
    if (paused_ != paused) {
        paused_ = paused;
        if (state_ == PlaybackState::Playing && paused_) {
            setState(PlaybackState::Paused);
        } else if (state_ == PlaybackState::Paused && !paused_) {
            setState(PlaybackState::Playing);
        }
    }
}

void MpvController::togglePause() {
    setPaused(!paused_);
}

void MpvController::setVolume(int volume) {
    const int clamped = std::clamp(volume, 0, 100);
    if (mpv_) {
        double vol = static_cast<double>(clamped);
        mpv_set_property_async(mpv_, 0, "volume", MPV_FORMAT_DOUBLE, &vol);
    }
    if (volume_ != clamped) {
        volume_ = clamped;
        emit volumeChanged(volume_);
    }
}

int MpvController::volume() const {
    return volume_;
}

void MpvController::setMuted(bool muted) {
    if (mpv_) {
        int flag = muted ? 1 : 0;
        mpv_set_property_async(mpv_, 0, "mute", MPV_FORMAT_FLAG, &flag);
    }
    if (muted_ != muted) {
        muted_ = muted;
        emit mutedChanged(muted_);
    }
}

bool MpvController::isMuted() const {
    return muted_;
}

void MpvController::seekAbsolute(double seconds) {
    if (!mpv_) {
        return;
    }
    const QByteArray secStr = QByteArray::number(std::max(0.0, seconds), 'f', 3);
    const char* args[] = {"seek", secStr.constData(), "absolute", nullptr};
    mpv_command_async(mpv_, 0, args);
}

void MpvController::setAudioTrack(int trackId) {
    if (!mpv_) {
        return;
    }
    if (trackId <= 0) {
        const char* val = "no";
        mpv_set_property_async(mpv_, 0, "aid", MPV_FORMAT_STRING, &val);
    } else {
        const qint64 id = trackId;
        mpv_set_property_async(mpv_, 0, "aid", MPV_FORMAT_INT64, const_cast<qint64*>(&id));
    }
}

void MpvController::setSubtitleTrack(int trackId) {
    if (!mpv_) {
        return;
    }
    if (trackId <= 0) {
        const char* val = "no";
        mpv_set_property_async(mpv_, 0, "sid", MPV_FORMAT_STRING, &val);
    } else {
        const qint64 id = trackId;
        mpv_set_property_async(mpv_, 0, "sid", MPV_FORMAT_INT64, const_cast<qint64*>(&id));
    }
}

PlaybackState MpvController::state() const {
    return state_;
}

QString MpvController::currentUrl() const {
    return currentUrl_;
}

QString MpvController::activeHwdec() const {
    return activeHwdec_;
}

double MpvController::positionSeconds() const {
    return positionSeconds_;
}

double MpvController::durationSeconds() const {
    return durationSeconds_;
}

std::vector<TrackInfo> MpvController::tracks() const {
    return tracks_;
}

void MpvController::processEvents() {
    while (mpv_) {
        mpv_event* ev = mpv_wait_event(mpv_, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) {
            break;
        }

        switch (ev->event_id) {
        case MPV_EVENT_START_FILE:
            expectingNewStart_ = false;
            break;

        case MPV_EVENT_FILE_LOADED:
            reconnectAttempts_ = 0;
            setState(paused_ ? PlaybackState::Paused : PlaybackState::Playing);
            break;

        case MPV_EVENT_PLAYBACK_RESTART:
            if (state_ == PlaybackState::Loading || state_ == PlaybackState::Reconnecting) {
                reconnectAttempts_ = 0;
                setState(paused_ ? PlaybackState::Paused : PlaybackState::Playing);
            }
            break;

        case MPV_EVENT_END_FILE: {
            auto* endFile = static_cast<mpv_event_end_file*>(ev->data);
            const int reason = endFile ? endFile->reason : MPV_END_FILE_REASON_STOP;
            const int errCode = endFile ? endFile->error : 0;

            if (userStopped_) {
                setState(PlaybackState::Stopped);
                break;
            }
            if (reason == MPV_END_FILE_REASON_STOP || reason == MPV_END_FILE_REASON_REDIRECT) {
                if (!expectingNewStart_ && state_ != PlaybackState::Loading) {
                    setState(PlaybackState::Stopped);
                }
                break;
            }
            if (reason == MPV_END_FILE_REASON_EOF) {
                currentUrl_.clear();
                setState(PlaybackState::Stopped);
                break;
            }
            if (reason == MPV_END_FILE_REASON_ERROR && !currentUrl_.isEmpty()) {
                if (reconnectAttempts_ < options_.maxReconnectAttempts) {
                    ++reconnectAttempts_;
                    setState(PlaybackState::Reconnecting);
                    emit reconnecting(reconnectAttempts_, options_.maxReconnectAttempts);
                    reconnectTimer_->start(options_.reconnectDelayMs);
                } else {
                    const QString safeUrl = AppConfig::redactUrl(currentUrl_);
                    const QString detail =
                        errCode < 0 ? formatMpvError(errCode) : QStringLiteral("Stream ended");
                    setState(PlaybackState::Error);
                    emit errorOccurred(
                        QStringLiteral("Playback failed after %1 attempts for %2: %3")
                            .arg(options_.maxReconnectAttempts)
                            .arg(safeUrl)
                            .arg(detail));
                }
            }
            break;
        }

        case MPV_EVENT_PROPERTY_CHANGE: {
            auto* prop = static_cast<mpv_event_property*>(ev->data);
            if (prop && prop->name) {
                handlePropertyChange(prop->name, prop->format, prop->data);
            }
            break;
        }

        case MPV_EVENT_SHUTDOWN:
            shutdown();
            return;

        default:
            break;
        }
    }
}

void MpvController::attemptReconnect() {
    if (!mpv_ || userStopped_ || currentUrl_.isEmpty()) {
        return;
    }
    expectingNewStart_ = false;
    setState(PlaybackState::Reconnecting);
    dispatchLoadFile(currentUrl_);
}

void MpvController::setState(PlaybackState newState) {
    if (state_ != newState) {
        state_ = newState;
        emit stateChanged(state_);
    }
}

void MpvController::dispatchLoadFile(const QString& url) {
    const QByteArray urlUtf8 = url.toUtf8();
    const char* args[] = {"loadfile", urlUtf8.constData(), "replace", nullptr};
    const int rc = mpv_command_async(mpv_, 0, args);
    if (rc < 0) {
        const QString safeUrl = AppConfig::redactUrl(url);
        setState(PlaybackState::Error);
        emit errorOccurred(QStringLiteral("Failed to load %1: %2")
                               .arg(safeUrl, formatMpvError(rc)));
    }
}

void MpvController::handlePropertyChange(const char* name, int format, void* data) {
    const QByteArray propName(name);

    if (propName == "pause" && format == MPV_FORMAT_FLAG && data) {
        const bool isPaused = (*static_cast<int*>(data) != 0);
        if (paused_ != isPaused) {
            paused_ = isPaused;
            if (state_ == PlaybackState::Playing && paused_) {
                setState(PlaybackState::Paused);
            } else if (state_ == PlaybackState::Paused && !paused_) {
                setState(PlaybackState::Playing);
            }
        }
    } else if (propName == "volume" && format == MPV_FORMAT_DOUBLE && data) {
        const int newVol = std::clamp(static_cast<int>(std::lround(*static_cast<double*>(data))),
                                      0, 100);
        if (volume_ != newVol) {
            volume_ = newVol;
            emit volumeChanged(volume_);
        }
    } else if (propName == "mute" && format == MPV_FORMAT_FLAG && data) {
        const bool isMuted = (*static_cast<int*>(data) != 0);
        if (muted_ != isMuted) {
            muted_ = isMuted;
            emit mutedChanged(muted_);
        }
    } else if (propName == "time-pos" && format == MPV_FORMAT_DOUBLE && data) {
        positionSeconds_ = *static_cast<double*>(data);
        emit positionChanged(positionSeconds_);
    } else if (propName == "duration" && format == MPV_FORMAT_DOUBLE && data) {
        durationSeconds_ = *static_cast<double*>(data);
        emit durationChanged(durationSeconds_);
    } else if (propName == "hwdec-current" && format == MPV_FORMAT_STRING && data) {
        const char* str = *static_cast<char**>(data);
        const QString hwdec = str ? QString::fromUtf8(str) : QString();
        if (activeHwdec_ != hwdec) {
            activeHwdec_ = hwdec;
            emit hwdecChanged(activeHwdec_);
        }
    } else if (propName == "track-list" && format == MPV_FORMAT_NODE && data) {
        updateTracksFromNode(data);
    }
}

void MpvController::updateTracksFromNode(void* nodeData) {
    auto* root = static_cast<mpv_node*>(nodeData);
    std::vector<TrackInfo> parsed;

    if (root && root->format == MPV_FORMAT_NODE_ARRAY && root->u.list) {
        const mpv_node_list* list = root->u.list;
        parsed.reserve(static_cast<std::size_t>(list->num));

        for (int i = 0; i < list->num; ++i) {
            const mpv_node& item = list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) {
                continue;
            }
            TrackInfo track;
            const mpv_node_list* map = item.u.list;
            for (int k = 0; k < map->num; ++k) {
                const char* key = map->keys[k];
                const mpv_node& val = map->values[k];
                if (!key) {
                    continue;
                }
                const QByteArray keyName(key);
                if (keyName == "id" && val.format == MPV_FORMAT_INT64) {
                    track.id = static_cast<int>(val.u.int64);
                } else if (keyName == "type" && val.format == MPV_FORMAT_STRING && val.u.string) {
                    track.type = QString::fromUtf8(val.u.string);
                } else if (keyName == "title" && val.format == MPV_FORMAT_STRING && val.u.string) {
                    track.title = QString::fromUtf8(val.u.string);
                } else if (keyName == "lang" && val.format == MPV_FORMAT_STRING && val.u.string) {
                    track.lang = QString::fromUtf8(val.u.string);
                } else if (keyName == "selected" && val.format == MPV_FORMAT_FLAG) {
                    track.selected = (val.u.flag != 0);
                }
            }
            parsed.push_back(std::move(track));
        }
    }

    tracks_ = std::move(parsed);
    emit tracksChanged(tracks_);
}
