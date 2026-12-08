#pragma once

#include "core/AppConfig.h"
#include "core/ChannelDatabase.h"
#include "core/PlaylistDownloader.h"
#include "core/XtreamClient.h"
#include "player/MpvController.h"
#include "ui/ChannelListModel.h"
#include "ui/LogoCache.h"

#include <QMainWindow>

#include <optional>
#include <vector>

class QButtonGroup;
class QCloseEvent;
class QComboBox;
class QEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QListView;
class QPoint;
class QProgressBar;
class QPushButton;
class QSlider;
class QSplitter;
class QTimer;
class QWidget;
class MpvVideoWidget;

/**
 * @brief Main IPTV desktop window combining virtualized channel list and libmpv playback.
 */
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(bool smokeTestMode = false, QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void applyFilters();
    void onChannelActivated(const QModelIndex& index);
    void onChannelContextMenu(const QPoint& pos);
    void onToggleCurrentFavorite();
    void onToggleSelectedFavorite();
    void onClearHistory();
    void onOpenSettingsDialog();
    void onRefreshPlaylist();
    void onDownloadFinished(const QString& savedPath);
    void onDownloadFailed(const QString& errorMessage);
    void onPlaybackStateChanged(PlaybackState state);
    void onTracksChanged(const std::vector<TrackInfo>& tracks);
    void onToggleFullscreen();
    void onToggleSidebar(bool visible);
    void onOpenExternalMpv();

private:
    void setupUi();
    void setupConnections();
    void setupShortcuts();
    void applyDarkTheme();
    void reloadGroups();
    void playRecord(const ChannelRecord& record);
    void zapRelative(int delta);
    void toggleFavoriteForRecord(const ChannelRecord& record);
    std::optional<ChannelRecord> selectedOrActiveRecord() const;
    void updateSidebarActionButtons();
    void updateFavoriteButton(bool isFavorite);
    void updateTimeDisplay(double posSec, double durSec);

    bool smokeTestMode_ = false;
    AppConfigData config_;
    ChannelDatabase db_;
    PlaylistDownloader downloader_;
    XtreamClient xtreamClient_;
    MpvController mpv_;
    LogoCache logoCache_;
    ChannelListModel channelModel_;
    QString pendingPlaylistPath_;
    bool triedXtreamFallback_ = false;

    QWidget* topBar_ = nullptr;
    QButtonGroup* filterButtons_ = nullptr;
    QPushButton* allBtn_ = nullptr;
    QPushButton* liveBtn_ = nullptr;
    QPushButton* moviesBtn_ = nullptr;
    QPushButton* seriesBtn_ = nullptr;
    QPushButton* favFilterBtn_ = nullptr;
    QPushButton* historyBtn_ = nullptr;
    QLineEdit* searchEdit_ = nullptr;
    QTimer* searchDebounceTimer_ = nullptr;
    QPushButton* refreshBtn_ = nullptr;
    QPushButton* settingsBtn_ = nullptr;
    QPushButton* togglePanelBtn_ = nullptr;

    QSplitter* splitter_ = nullptr;
    QWidget* sidebarWidget_ = nullptr;
    QComboBox* groupCombo_ = nullptr;
    QPushButton* toggleSelectedFavBtn_ = nullptr;
    QPushButton* clearHistoryBtn_ = nullptr;
    QListView* channelView_ = nullptr;

    QWidget* playerContainer_ = nullptr;
    MpvVideoWidget* videoWidget_ = nullptr;
    QWidget* controlsBar_ = nullptr;
    QPushButton* playPauseBtn_ = nullptr;
    QPushButton* stopBtn_ = nullptr;
    QPushButton* favBtn_ = nullptr;
    QLabel* positionLabel_ = nullptr;
    QSlider* seekSlider_ = nullptr;
    QPushButton* muteBtn_ = nullptr;
    QSlider* volumeSlider_ = nullptr;
    QComboBox* audioCombo_ = nullptr;
    QComboBox* subtitleCombo_ = nullptr;
    QPushButton* fullscreenBtn_ = nullptr;
    QPushButton* externalMpvBtn_ = nullptr;

    QLabel* statusLabel_ = nullptr;
    QLabel* hwdecLabel_ = nullptr;
    QProgressBar* downloadProgressBar_ = nullptr;

    std::optional<ChannelRecord> activeChannel_;
    bool updatingSeekSlider_ = false;
    bool updatingTrackCombos_ = false;
    int lastDisplayedPosSec_ = -1;
    int lastDisplayedDurSec_ = -1;
};
