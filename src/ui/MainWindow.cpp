#include "ui/MainWindow.h"
#include "player/MpvVideoWidget.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

namespace {

enum FilterMode {
    FilterAll = 0,
    FilterLive = 1,
    FilterMovies = 2,
    FilterSeries = 3,
    FilterFavorites = 4,
    FilterHistory = 5,
};

QString formatDurationSeconds(double seconds) {
    if (seconds <= 0.0) {
        return QStringLiteral("00:00");
    }
    const qint64 total = static_cast<qint64>(std::floor(seconds));
    const qint64 h = total / 3600;
    const qint64 m = (total % 3600) / 60;
    const qint64 s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

QString stateLabel(PlaybackState state) {
    switch (state) {
    case PlaybackState::Stopped:
        return QStringLiteral("Arrêté");
    case PlaybackState::Loading:
        return QStringLiteral("Chargement...");
    case PlaybackState::Playing:
        return QStringLiteral("Lecture");
    case PlaybackState::Paused:
        return QStringLiteral("En pause");
    case PlaybackState::Reconnecting:
        return QStringLiteral("Reconnexion...");
    case PlaybackState::Error:
        return QStringLiteral("Erreur");
    }
    return {};
}

} // namespace

MainWindow::MainWindow(bool smokeTestMode, QWidget* parent)
    : QMainWindow(parent),
      smokeTestMode_(smokeTestMode),
      logoCache_(LogoCache::defaultCacheDir(), 50LL * 1024 * 1024, 128, this),
      channelModel_(&db_, &logoCache_, this),
      searchDebounceTimer_(new QTimer(this)) {
    setWindowTitle(QStringLiteral("IPTV Player"));
    resize(1160, 700);

    if (!smokeTestMode_) {
        config_ = AppConfig::load();
    }

    QString dbErr;
    const QString dbPath = smokeTestMode_
        ? QStringLiteral(":memory:")
        : ChannelDatabase::defaultDatabasePath();
    db_.open(dbPath, &dbErr);

    setupUi();
    applyDarkTheme();
    setupConnections();
    setupShortcuts();

    MpvOptions opts;
    opts.hwdec = config_.hwdec;
    opts.userAgent = config_.userAgent;
    opts.networkCacheMb = config_.networkCacheMb;
    opts.headlessNullOutput = smokeTestMode_;
    opts.lowResourceMode = config_.lowResourceMode;
    opts.antiStutterBuffer = config_.antiStutterBuffer;

    QString mpvErr;
    if (mpv_.initialize(opts, &mpvErr)) {
        videoWidget_->attachController(&mpv_);
        mpv_.setVolume(config_.volume);
        mpv_.setMuted(config_.muted);
        volumeSlider_->setValue(mpv_.volume());
        muteBtn_->setText(mpv_.isMuted() ? QStringLiteral("Muet") : QStringLiteral("Son"));
    } else if (statusLabel_) {
        statusLabel_->setText(mpvErr);
    }

    reloadGroups();
    channelModel_.refresh();
    historyBtn_->setVisible(config_.enableHistory);
    updateSidebarActionButtons();

    if (!dbErr.isEmpty() && statusLabel_) {
        statusLabel_->setText(dbErr);
    } else if (!smokeTestMode_) {
        if (config_.resumeLastChannel && !config_.lastChannelUrl.isEmpty()) {
            const std::optional<ChannelRecord> lastRec = db_.findByUrl(config_.lastChannelUrl);
            if (lastRec.has_value()) {
                QTimer::singleShot(0, this, [this, rec = *lastRec]() {
                    playRecord(rec);
                });
            }
        } else if (config_.m3uUrl.isEmpty() && channelModel_.rowCount() == 0 && statusLabel_) {
            statusLabel_->setText(
                QStringLiteral("Cliquez sur 'URL M3U' pour configurer votre playlist"));
        }
    }
}

MainWindow::~MainWindow() {
    downloader_.cancel();
    xtreamClient_.cancel();
    if (videoWidget_) {
        videoWidget_->detachController();
    }
    mpv_.shutdown();
    db_.close();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!smokeTestMode_) {
        config_.volume = mpv_.volume();
        config_.muted = mpv_.isMuted();
        if (activeChannel_.has_value()) {
            config_.lastChannelUrl = activeChannel_->entry.url;
        }
        AppConfig::save(config_);
    }

    downloader_.cancel();
    xtreamClient_.cancel();
    if (videoWidget_) {
        videoWidget_->detachController();
    }
    mpv_.shutdown();
    QMainWindow::closeEvent(event);
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space) {
        mpv_.togglePause();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F) {
        onToggleFullscreen();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_M) {
        mpv_.setMuted(!mpv_.isMuted());
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_B) {
        togglePanelBtn_->toggle();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_PageUp) {
        zapRelative(-1);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_PageDown) {
        zapRelative(1);
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == videoWidget_ && event->type() == QEvent::MouseButtonDblClick) {
        onToggleFullscreen();
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::setupUi() {
    auto* central = new QWidget(this);
    auto* rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(6, 6, 6, 4);
    rootLayout->setSpacing(6);

    topBar_ = new QWidget(central);
    auto* topLayout = new QHBoxLayout(topBar_);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(6);

    filterButtons_ = new QButtonGroup(this);
    filterButtons_->setExclusive(true);

    auto makeFilterBtn = [&](const QString& label, int id, bool checked = false) {
        auto* btn = new QPushButton(label, topBar_);
        btn->setCheckable(true);
        btn->setChecked(checked);
        btn->setFocusPolicy(Qt::NoFocus);
        filterButtons_->addButton(btn, id);
        topLayout->addWidget(btn);
        return btn;
    };

    allBtn_ = makeFilterBtn(QStringLiteral("Tous"), FilterAll, true);
    liveBtn_ = makeFilterBtn(QStringLiteral("Live"), FilterLive);
    moviesBtn_ = makeFilterBtn(QStringLiteral("Films"), FilterMovies);
    seriesBtn_ = makeFilterBtn(QStringLiteral("Séries"), FilterSeries);
    favFilterBtn_ = makeFilterBtn(QStringLiteral("Favoris"), FilterFavorites);
    historyBtn_ = makeFilterBtn(QStringLiteral("Récents"), FilterHistory);

    searchEdit_ = new QLineEdit(topBar_);
    searchEdit_->setPlaceholderText(QStringLiteral("Rechercher chaîne, film, série... (Ctrl+F)"));
    searchEdit_->setClearButtonEnabled(true);
    topLayout->addWidget(searchEdit_, 1);

    refreshBtn_ = new QPushButton(QStringLiteral("Actualiser"), topBar_);
    refreshBtn_->setFocusPolicy(Qt::NoFocus);
    settingsBtn_ = new QPushButton(QStringLiteral("URL M3U"), topBar_);
    settingsBtn_->setFocusPolicy(Qt::NoFocus);
    togglePanelBtn_ = new QPushButton(QStringLiteral("Panneau"), topBar_);
    togglePanelBtn_->setCheckable(true);
    togglePanelBtn_->setChecked(true);
    togglePanelBtn_->setFocusPolicy(Qt::NoFocus);

    topLayout->addWidget(refreshBtn_);
    topLayout->addWidget(settingsBtn_);
    topLayout->addWidget(togglePanelBtn_);
    rootLayout->addWidget(topBar_);

    splitter_ = new QSplitter(Qt::Horizontal, central);

    sidebarWidget_ = new QWidget(splitter_);
    auto* sideLayout = new QVBoxLayout(sidebarWidget_);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    sideLayout->setSpacing(6);

    groupCombo_ = new QComboBox(sidebarWidget_);
    sideLayout->addWidget(groupCombo_);

    auto* sideActions = new QWidget(sidebarWidget_);
    auto* sideActionsLayout = new QHBoxLayout(sideActions);
    sideActionsLayout->setContentsMargins(0, 0, 0, 0);
    sideActionsLayout->setSpacing(6);

    toggleSelectedFavBtn_ = new QPushButton(QStringLiteral("☆ Ajouter aux favoris"), sideActions);
    toggleSelectedFavBtn_->setEnabled(false);
    toggleSelectedFavBtn_->setFocusPolicy(Qt::NoFocus);
    toggleSelectedFavBtn_->setToolTip(QStringLiteral("Ajouter ou retirer des favoris (Ctrl+D)"));

    clearHistoryBtn_ = new QPushButton(QStringLiteral("Vider les récents"), sideActions);
    clearHistoryBtn_->setVisible(false);
    clearHistoryBtn_->setFocusPolicy(Qt::NoFocus);

    sideActionsLayout->addWidget(toggleSelectedFavBtn_, 1);
    sideActionsLayout->addWidget(clearHistoryBtn_);
    sideLayout->addWidget(sideActions);

    channelView_ = new QListView(sidebarWidget_);
    channelView_->setModel(&channelModel_);
    channelView_->setUniformItemSizes(true);
    channelView_->setIconSize(QSize(24, 24));
    channelView_->setSelectionMode(QAbstractItemView::SingleSelection);
    channelView_->setContextMenuPolicy(Qt::CustomContextMenu);
    sideLayout->addWidget(channelView_, 1);

    playerContainer_ = new QWidget(splitter_);
    auto* playerLayout = new QVBoxLayout(playerContainer_);
    playerLayout->setContentsMargins(0, 0, 0, 0);
    playerLayout->setSpacing(4);

    videoWidget_ = new MpvVideoWidget(playerContainer_);
    videoWidget_->setMinimumSize(320, 200);
    videoWidget_->installEventFilter(this);
    playerLayout->addWidget(videoWidget_, 1);

    controlsBar_ = new QWidget(playerContainer_);
    auto* ctrlLayout = new QHBoxLayout(controlsBar_);
    ctrlLayout->setContentsMargins(4, 2, 4, 2);
    ctrlLayout->setSpacing(6);

    playPauseBtn_ = new QPushButton(QStringLiteral("Lecture"), controlsBar_);
    playPauseBtn_->setFocusPolicy(Qt::NoFocus);
    stopBtn_ = new QPushButton(QStringLiteral("Stop"), controlsBar_);
    stopBtn_->setFocusPolicy(Qt::NoFocus);
    favBtn_ = new QPushButton(QStringLiteral("☆"), controlsBar_);
    favBtn_->setToolTip(QStringLiteral("Ajouter / retirer des favoris"));
    favBtn_->setEnabled(false);
    favBtn_->setFocusPolicy(Qt::NoFocus);

    positionLabel_ = new QLabel(QStringLiteral("00:00 / 00:00"), controlsBar_);
    positionLabel_->setVisible(false);

    seekSlider_ = new QSlider(Qt::Horizontal, controlsBar_);
    seekSlider_->setRange(0, 0);
    seekSlider_->setVisible(false);

    muteBtn_ = new QPushButton(QStringLiteral("Son"), controlsBar_);
    muteBtn_->setFocusPolicy(Qt::NoFocus);
    volumeSlider_ = new QSlider(Qt::Horizontal, controlsBar_);
    volumeSlider_->setRange(0, 100);
    volumeSlider_->setFixedWidth(95);

    audioCombo_ = new QComboBox(controlsBar_);
    audioCombo_->setMinimumWidth(90);
    audioCombo_->setToolTip(QStringLiteral("Piste audio"));

    subtitleCombo_ = new QComboBox(controlsBar_);
    subtitleCombo_->setMinimumWidth(90);
    subtitleCombo_->setToolTip(QStringLiteral("Sous-titres"));

    fullscreenBtn_ = new QPushButton(QStringLiteral("Plein écran"), controlsBar_);
    fullscreenBtn_->setFocusPolicy(Qt::NoFocus);

    externalMpvBtn_ = new QPushButton(QStringLiteral("mpv externe"), controlsBar_);
    externalMpvBtn_->setFocusPolicy(Qt::NoFocus);
    externalMpvBtn_->setEnabled(false);
    externalMpvBtn_->setToolTip(QStringLiteral("Ouvrir le flux dans mpv natif (fluidité maximale)"));

    ctrlLayout->addWidget(playPauseBtn_);
    ctrlLayout->addWidget(stopBtn_);
    ctrlLayout->addWidget(favBtn_);
    ctrlLayout->addWidget(positionLabel_);
    ctrlLayout->addWidget(seekSlider_, 1);
    ctrlLayout->addStretch(1);
    ctrlLayout->addWidget(muteBtn_);
    ctrlLayout->addWidget(volumeSlider_);
    ctrlLayout->addWidget(audioCombo_);
    ctrlLayout->addWidget(subtitleCombo_);
    ctrlLayout->addWidget(fullscreenBtn_);
    ctrlLayout->addWidget(externalMpvBtn_);
    playerLayout->addWidget(controlsBar_);

    splitter_->addWidget(sidebarWidget_);
    splitter_->addWidget(playerContainer_);
    splitter_->setSizes({320, 840});
    splitter_->setStretchFactor(0, 0);
    splitter_->setStretchFactor(1, 1);

    rootLayout->addWidget(splitter_, 1);
    setCentralWidget(central);

    statusLabel_ = new QLabel(QStringLiteral("Prêt"), this);
    downloadProgressBar_ = new QProgressBar(this);
    downloadProgressBar_->setMaximumWidth(180);
    downloadProgressBar_->setVisible(false);
    hwdecLabel_ = new QLabel(QStringLiteral("hwdec: -"), this);

    statusBar()->addWidget(statusLabel_, 1);
    statusBar()->addPermanentWidget(downloadProgressBar_);
    statusBar()->addPermanentWidget(hwdecLabel_);

    searchDebounceTimer_->setSingleShot(true);
    searchDebounceTimer_->setInterval(200);
}

void MainWindow::setupConnections() {
    connect(filterButtons_, &QButtonGroup::idClicked, this, [this](int) {
        reloadGroups();
        applyFilters();
    });

    connect(groupCombo_, &QComboBox::currentIndexChanged, this, [this](int) {
        applyFilters();
    });

    connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString&) {
        searchDebounceTimer_->start();
    });
    connect(searchDebounceTimer_, &QTimer::timeout, this, &MainWindow::applyFilters);

    connect(refreshBtn_, &QPushButton::clicked, this, &MainWindow::onRefreshPlaylist);
    connect(settingsBtn_, &QPushButton::clicked, this, &MainWindow::onOpenSettingsDialog);
    connect(togglePanelBtn_, &QPushButton::toggled, this, &MainWindow::onToggleSidebar);

    connect(channelView_, &QListView::activated, this, &MainWindow::onChannelActivated);
    connect(channelView_, &QListView::customContextMenuRequested,
            this, &MainWindow::onChannelContextMenu);
    if (channelView_->selectionModel()) {
        connect(channelView_->selectionModel(), &QItemSelectionModel::currentChanged,
                this, [this](const QModelIndex&, const QModelIndex&) {
            updateSidebarActionButtons();
        });
    }
    connect(&channelModel_, &QAbstractItemModel::modelReset,
            this, &MainWindow::updateSidebarActionButtons);
    connect(&channelModel_, &QAbstractItemModel::dataChanged,
            this, [this](const QModelIndex&, const QModelIndex&, const QList<int>&) {
        updateSidebarActionButtons();
    });

    connect(toggleSelectedFavBtn_, &QPushButton::clicked,
            this, &MainWindow::onToggleSelectedFavorite);
    connect(clearHistoryBtn_, &QPushButton::clicked,
            this, &MainWindow::onClearHistory);

    connect(playPauseBtn_, &QPushButton::clicked, &mpv_, &MpvController::togglePause);
    connect(stopBtn_, &QPushButton::clicked, &mpv_, &MpvController::stop);
    connect(favBtn_, &QPushButton::clicked, this, &MainWindow::onToggleCurrentFavorite);

    connect(muteBtn_, &QPushButton::clicked, this, [this]() {
        mpv_.setMuted(!mpv_.isMuted());
    });
    connect(volumeSlider_, &QSlider::valueChanged, &mpv_, &MpvController::setVolume);
    connect(&mpv_, &MpvController::volumeChanged, this, [this](int vol) {
        if (volumeSlider_->value() != vol) {
            volumeSlider_->blockSignals(true);
            volumeSlider_->setValue(vol);
            volumeSlider_->blockSignals(false);
        }
    });
    connect(&mpv_, &MpvController::mutedChanged, this, [this](bool muted) {
        muteBtn_->setText(muted ? QStringLiteral("Muet") : QStringLiteral("Son"));
    });

    connect(seekSlider_, &QSlider::sliderMoved, this, [this](int sec) {
        mpv_.seekAbsolute(static_cast<double>(sec));
    });
    connect(&mpv_, &MpvController::positionChanged, this, [this](double pos) {
        updateTimeDisplay(pos, mpv_.durationSeconds());
    });
    connect(&mpv_, &MpvController::durationChanged, this, [this](double dur) {
        updateTimeDisplay(mpv_.positionSeconds(), dur);
    });

    connect(audioCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updatingTrackCombos_ || idx < 0) {
            return;
        }
        mpv_.setAudioTrack(audioCombo_->itemData(idx).toInt());
    });
    connect(subtitleCombo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        if (updatingTrackCombos_ || idx < 0) {
            return;
        }
        mpv_.setSubtitleTrack(subtitleCombo_->itemData(idx).toInt());
    });

    connect(fullscreenBtn_, &QPushButton::clicked, this, &MainWindow::onToggleFullscreen);
    connect(externalMpvBtn_, &QPushButton::clicked, this, &MainWindow::onOpenExternalMpv);

    connect(&mpv_, &MpvController::stateChanged, this, &MainWindow::onPlaybackStateChanged);
    connect(&mpv_, &MpvController::tracksChanged, this, &MainWindow::onTracksChanged);
    connect(&mpv_, &MpvController::hwdecChanged, this, [this](const QString& hw) {
        hwdecLabel_->setText(QStringLiteral("hwdec: %1").arg(hw.isEmpty() ? QStringLiteral("-") : hw));
    });
    connect(&mpv_, &MpvController::reconnecting, this, [this](int attempt, int max) {
        statusLabel_->setText(QStringLiteral("Reconnexion (%1/%2)...").arg(attempt).arg(max));
    });
    connect(&mpv_, &MpvController::errorOccurred, this, [this](const QString& msg) {
        statusLabel_->setText(msg);
    });

    connect(&downloader_, &PlaylistDownloader::progress,
            this, [this](qint64 received, qint64 total) {
        downloadProgressBar_->setVisible(true);
        if (total > 0) {
            downloadProgressBar_->setRange(0, 100);
            downloadProgressBar_->setValue(static_cast<int>((received * 100) / total));
        } else {
            downloadProgressBar_->setRange(0, 0);
        }
    });
    connect(&downloader_, &PlaylistDownloader::finished, this, &MainWindow::onDownloadFinished);
    connect(&downloader_, &PlaylistDownloader::failed, this, &MainWindow::onDownloadFailed);

    connect(&xtreamClient_, &XtreamClient::statusMessage,
            this, [this](const QString& msg) { statusLabel_->setText(msg); });
    connect(&xtreamClient_, &XtreamClient::progress,
            this, [this](qint64 step, qint64 totalSteps) {
        downloadProgressBar_->setVisible(true);
        downloadProgressBar_->setRange(0, static_cast<int>(totalSteps));
        downloadProgressBar_->setValue(static_cast<int>(step));
    });
    connect(&xtreamClient_, &XtreamClient::finished, this, &MainWindow::onDownloadFinished);
    connect(&xtreamClient_, &XtreamClient::failed, this, &MainWindow::onDownloadFailed);
}

void MainWindow::setupShortcuts() {
    auto* focusSearch = new QShortcut(QKeySequence(QStringLiteral("Ctrl+F")), this);
    connect(focusSearch, &QShortcut::activated, this, [this]() {
        if (!sidebarWidget_->isVisible()) {
            togglePanelBtn_->setChecked(true);
        }
        searchEdit_->setFocus();
        searchEdit_->selectAll();
    });

    auto* f11Shortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    connect(f11Shortcut, &QShortcut::activated, this, &MainWindow::onToggleFullscreen);

    auto* escShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escShortcut, &QShortcut::activated, this, [this]() {
        if (isFullScreen()) {
            onToggleFullscreen();
        }
    });

    auto* favShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+D")), this);
    connect(favShortcut, &QShortcut::activated, this, &MainWindow::onToggleSelectedFavorite);
}

void MainWindow::applyDarkTheme() {
    setStyleSheet(QStringLiteral(
        "QMainWindow, QDialog { background-color: #15171c; color: #e5e7eb; }"
        "QWidget { color: #e5e7eb; font-size: 13px; }"
        "QLineEdit, QComboBox, QSpinBox { background-color: #1f232b; border: 1px solid #303642; "
        "  border-radius: 4px; padding: 4px 8px; }"
        "QPushButton { background-color: #232832; border: 1px solid #343b48; "
        "  border-radius: 4px; padding: 5px 10px; }"
        "QPushButton:hover { background-color: #2d3340; }"
        "QPushButton:checked { background-color: #2563eb; border-color: #3b82f6; color: #ffffff; }"
        "QListView { background-color: #1a1d24; border: 1px solid #2b303b; outline: none; }"
        "QListView::item { padding: 5px 8px; }"
        "QListView::item:selected { background-color: #2563eb; color: #ffffff; }"
        "QStatusBar { background-color: #111318; border-top: 1px solid #262a33; }"
    ));
}

void MainWindow::reloadGroups() {
    const QString prevGroup = groupCombo_->currentData().toString();
    const int filterId = filterButtons_->checkedId();

    groupCombo_->blockSignals(true);
    groupCombo_->clear();

    if (filterId == FilterHistory) {
        groupCombo_->addItem(QStringLiteral("Historique récent"), QString());
        groupCombo_->setEnabled(false);
        groupCombo_->blockSignals(false);
        return;
    }

    groupCombo_->setEnabled(true);
    std::optional<MediaType> mediaType;
    bool favOnly = false;
    if (filterId == FilterLive) {
        mediaType = MediaType::Live;
    } else if (filterId == FilterMovies) {
        mediaType = MediaType::Movie;
    } else if (filterId == FilterSeries) {
        mediaType = MediaType::Series;
    } else if (filterId == FilterFavorites) {
        favOnly = true;
    }

    groupCombo_->addItem(QStringLiteral("Tous les groupes"), QString());

    const auto groups = db_.listGroups(mediaType, favOnly);
    int restoreIdx = 0;
    for (const GroupInfo& g : groups) {
        groupCombo_->addItem(QStringLiteral("%1 (%2)").arg(g.name).arg(g.count), g.name);
        if (!prevGroup.isEmpty() && g.name == prevGroup) {
            restoreIdx = groupCombo_->count() - 1;
        }
    }
    groupCombo_->setCurrentIndex(restoreIdx);
    groupCombo_->blockSignals(false);
}

void MainWindow::applyFilters() {
    ChannelQuery query;
    const int filterId = filterButtons_->checkedId();
    const bool isHistory = (filterId == FilterHistory);

    if (filterId == FilterLive) {
        query.mediaType = MediaType::Live;
    } else if (filterId == FilterMovies) {
        query.mediaType = MediaType::Movie;
    } else if (filterId == FilterSeries) {
        query.mediaType = MediaType::Series;
    } else if (filterId == FilterFavorites) {
        query.favoritesOnly = true;
    }

    query.group = isHistory ? QString() : groupCombo_->currentData().toString();
    query.searchText = searchEdit_->text().trimmed();
    channelModel_.setHistoryMode(isHistory);
    channelModel_.setQuery(query);
    updateSidebarActionButtons();
}

void MainWindow::onChannelActivated(const QModelIndex& index) {
    if (!index.isValid()) {
        return;
    }
    const std::optional<ChannelRecord> rec = channelModel_.recordAt(index.row());
    if (rec.has_value()) {
        playRecord(*rec);
    }
}

void MainWindow::onChannelContextMenu(const QPoint& pos) {
    const QModelIndex idx = channelView_->indexAt(pos);
    if (!idx.isValid()) {
        return;
    }
    const std::optional<ChannelRecord> recOpt = channelModel_.recordAt(idx.row());
    if (!recOpt.has_value()) {
        return;
    }
    const ChannelRecord rec = *recOpt;

    QMenu menu(this);
    QAction* playAction = menu.addAction(QStringLiteral("Lire"));
    QAction* favAction = menu.addAction(
        rec.isFavorite ? QStringLiteral("Retirer des favoris")
                       : QStringLiteral("Ajouter aux favoris"));
    QAction* removeRecentAction = nullptr;
    QAction* clearHistAction = nullptr;
    if (channelModel_.isHistoryMode()) {
        menu.addSeparator();
        removeRecentAction = menu.addAction(QStringLiteral("Retirer des récents"));
        clearHistAction = menu.addAction(QStringLiteral("Vider tous les récents"));
    }

    QAction* chosen = menu.exec(channelView_->viewport()->mapToGlobal(pos));
    if (chosen == playAction) {
        playRecord(rec);
    } else if (chosen == favAction) {
        toggleFavoriteForRecord(rec);
    } else if (removeRecentAction && chosen == removeRecentAction) {
        if (db_.removeFromHistory(rec.entry.url)) {
            channelModel_.refresh();
            updateSidebarActionButtons();
        }
    } else if (clearHistAction && chosen == clearHistAction) {
        onClearHistory();
    }
}

void MainWindow::onToggleCurrentFavorite() {
    if (!activeChannel_.has_value()) {
        return;
    }
    toggleFavoriteForRecord(*activeChannel_);
}

void MainWindow::onToggleSelectedFavorite() {
    const std::optional<ChannelRecord> target = selectedOrActiveRecord();
    if (!target.has_value()) {
        return;
    }
    toggleFavoriteForRecord(*target);
}

void MainWindow::onClearHistory() {
    if (db_.clearHistory()) {
        channelModel_.refresh();
        updateSidebarActionButtons();
    }
}

void MainWindow::onOpenSettingsDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Configuration IPTV"));
    dlg.resize(540, 230);

    auto* layout = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout();

    auto* urlEdit = new QLineEdit(config_.m3uUrl, &dlg);
    urlEdit->setPlaceholderText(QStringLiteral("http://.../get.php?username=...&password=...&type=m3u_plus&output=ts"));

    auto* hwdecCombo = new QComboBox(&dlg);
    hwdecCombo->setEditable(true);
    hwdecCombo->addItems({QStringLiteral("auto-copy"),
                          QStringLiteral("vaapi-copy"),
                          QStringLiteral("vaapi"),
                          QStringLiteral("auto-safe"),
                          QStringLiteral("d3d11va"),
                          QStringLiteral("no")});
    hwdecCombo->setCurrentText(config_.hwdec);

    auto* uaCombo = new QComboBox(&dlg);
    uaCombo->setEditable(true);
    uaCombo->addItems({QStringLiteral("VLC/3.0.20 LibVLC/3.0.20"),
                       QStringLiteral("IPTVSmartersPlayer"),
                       QStringLiteral("Mozilla/5.0"),
                       QStringLiteral("mpv/0.38")});
    uaCombo->setCurrentText(config_.userAgent);

    auto* cacheSpin = new QSpinBox(&dlg);
    cacheSpin->setRange(4, 64);
    cacheSpin->setSuffix(QStringLiteral(" Mo"));
    cacheSpin->setValue(config_.networkCacheMb);

    auto* lowResourceCheck =
        new QCheckBox(QStringLiteral("Mode PC léger (fluidité sport / faible CPU)"), &dlg);
    lowResourceCheck->setChecked(config_.lowResourceMode);

    auto* antiStutterCheck =
        new QCheckBox(QStringLiteral("Tampon anti-saccades (direct IPTV, +2s de tampon)"), &dlg);
    antiStutterCheck->setChecked(config_.antiStutterBuffer);

    auto* resumeCheck =
        new QCheckBox(QStringLiteral("Reprendre la dernière chaîne au démarrage"), &dlg);
    resumeCheck->setChecked(config_.resumeLastChannel);

    auto* historyCheck =
        new QCheckBox(QStringLiteral("Activer l'historique (onglet Récents)"), &dlg);
    historyCheck->setChecked(config_.enableHistory);

    auto* downloadCheck = new QCheckBox(QStringLiteral("Télécharger la playlist maintenant"), &dlg);
    downloadCheck->setChecked(channelModel_.rowCount() == 0);

    form->addRow(QStringLiteral("URL M3U :"), urlEdit);
    form->addRow(QStringLiteral("Décodage matériel :"), hwdecCombo);
    form->addRow(QStringLiteral("User-Agent :"), uaCombo);
    form->addRow(QStringLiteral("Cache réseau :"), cacheSpin);
    layout->addLayout(form);
    layout->addWidget(lowResourceCheck);
    layout->addWidget(antiStutterCheck);
    layout->addWidget(resumeCheck);
    layout->addWidget(historyCheck);
    layout->addWidget(downloadCheck);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    const QString prevHwdec = config_.hwdec;
    const QString prevUa = config_.userAgent;
    const int prevCache = config_.networkCacheMb;
    const bool prevLowRes = config_.lowResourceMode;
    const bool prevAntiStutter = config_.antiStutterBuffer;

    config_.m3uUrl = urlEdit->text().trimmed();
    config_.hwdec = hwdecCombo->currentText().trimmed().isEmpty()
        ? QStringLiteral("auto-copy")
        : hwdecCombo->currentText().trimmed();
    config_.userAgent = uaCombo->currentText().trimmed().isEmpty()
        ? QStringLiteral("VLC/3.0.20 LibVLC/3.0.20")
        : uaCombo->currentText().trimmed();
    config_.networkCacheMb = cacheSpin->value();
    config_.lowResourceMode = lowResourceCheck->isChecked();
    config_.antiStutterBuffer = antiStutterCheck->isChecked();
    config_.resumeLastChannel = resumeCheck->isChecked();
    config_.enableHistory = historyCheck->isChecked();

    historyBtn_->setVisible(config_.enableHistory);
    if (!config_.enableHistory && filterButtons_->checkedId() == FilterHistory) {
        allBtn_->setChecked(true);
        reloadGroups();
        applyFilters();
    }

    QString saveErr;
    if (!AppConfig::save(config_, AppConfig::defaultConfigPath(), &saveErr)) {
        QMessageBox::warning(this, QStringLiteral("Erreur"), saveErr);
        return;
    }

    if ((config_.hwdec != prevHwdec || config_.userAgent != prevUa ||
         config_.networkCacheMb != prevCache || config_.lowResourceMode != prevLowRes ||
         config_.antiStutterBuffer != prevAntiStutter) &&
        !smokeTestMode_) {
        videoWidget_->detachController();
        mpv_.shutdown();
        MpvOptions opts;
        opts.hwdec = config_.hwdec;
        opts.userAgent = config_.userAgent;
        opts.networkCacheMb = config_.networkCacheMb;
        opts.lowResourceMode = config_.lowResourceMode;
        opts.antiStutterBuffer = config_.antiStutterBuffer;
        if (mpv_.initialize(opts)) {
            videoWidget_->attachController(&mpv_);
            mpv_.setVolume(config_.volume);
            mpv_.setMuted(config_.muted);
        }
    }

    if (downloadCheck->isChecked() && !config_.m3uUrl.isEmpty()) {
        onRefreshPlaylist();
    }
}

void MainWindow::onRefreshPlaylist() {
    if (config_.m3uUrl.trimmed().isEmpty()) {
        onOpenSettingsDialog();
        return;
    }
    if (downloader_.isRunning()) {
        downloader_.cancel();
    }
    if (xtreamClient_.isRunning()) {
        xtreamClient_.cancel();
    }

    const QFileInfo dbInfo(ChannelDatabase::defaultDatabasePath());
    const QString destPath = dbInfo.dir().filePath(QStringLiteral("playlist.m3u"));

    triedXtreamFallback_ = false;
    pendingPlaylistPath_ = destPath;
    statusLabel_->setText(QStringLiteral("Téléchargement de la playlist..."));
    downloadProgressBar_->setRange(0, 0);
    downloadProgressBar_->setVisible(true);
    refreshBtn_->setEnabled(false);

    downloader_.downloadToFile(QUrl(config_.m3uUrl), destPath, 30000, config_.userAgent);
}

void MainWindow::onDownloadFinished(const QString& savedPath) {
    downloadProgressBar_->setVisible(false);
    refreshBtn_->setEnabled(true);
    statusLabel_->setText(QStringLiteral("Importation de la playlist..."));
    QApplication::processEvents();

    QFile file(savedPath);
    if (!file.open(QIODevice::ReadOnly)) {
        statusLabel_->setText(QStringLiteral("Erreur lecture fichier M3U: %1").arg(file.errorString()));
        return;
    }

    QString importErr;
    const M3uParseStats stats = db_.importFromM3u(file, &importErr);
    if (!importErr.isEmpty()) {
        statusLabel_->setText(QStringLiteral("Erreur import SQLite: %1").arg(importErr));
        return;
    }

    reloadGroups();
    applyFilters();
    statusLabel_->setText(QStringLiteral("Playlist prête (%1 chaînes)").arg(stats.entriesParsed));
}

void MainWindow::onDownloadFailed(const QString& errorMessage) {
    if (!triedXtreamFallback_) {
        const std::optional<XtreamCredentials> creds =
            XtreamClient::extractFromM3uUrl(QUrl(config_.m3uUrl));
        if (creds.has_value() && !pendingPlaylistPath_.isEmpty()) {
            triedXtreamFallback_ = true;
            statusLabel_->setText(
                QStringLiteral("get.php refusé — bascule automatique sur l'API Xtream..."));
            downloadProgressBar_->setVisible(true);
            downloadProgressBar_->setRange(0, 4);
            downloadProgressBar_->setValue(0);
            refreshBtn_->setEnabled(false);
            xtreamClient_.fetchToM3uFile(*creds, pendingPlaylistPath_, 30000, config_.userAgent);
            return;
        }
    }

    downloadProgressBar_->setVisible(false);
    refreshBtn_->setEnabled(true);
    statusLabel_->setText(errorMessage);
}

void MainWindow::onPlaybackStateChanged(PlaybackState state) {
    playPauseBtn_->setText(state == PlaybackState::Playing ? QStringLiteral("Pause")
                                                           : QStringLiteral("Lecture"));
    if (activeChannel_.has_value()) {
        statusLabel_->setText(QStringLiteral("%1 — %2")
                                  .arg(stateLabel(state), activeChannel_->entry.name));
    } else {
        statusLabel_->setText(stateLabel(state));
    }
}

void MainWindow::onTracksChanged(const std::vector<TrackInfo>& tracks) {
    updatingTrackCombos_ = true;
    audioCombo_->clear();
    subtitleCombo_->clear();
    subtitleCombo_->addItem(QStringLiteral("Sous-titres: Non"), 0);

    int selectedAudioIdx = -1;
    int selectedSubIdx = 0;

    for (const TrackInfo& t : tracks) {
        QString label = t.title.isEmpty()
            ? (t.lang.isEmpty() ? QStringLiteral("Piste %1").arg(t.id) : t.lang)
            : t.title;
        if (!t.lang.isEmpty() && !t.title.isEmpty()) {
            label = QStringLiteral("%1 (%2)").arg(t.title, t.lang);
        }

        if (t.type == QLatin1String("audio")) {
            audioCombo_->addItem(QStringLiteral("Audio: %1").arg(label), t.id);
            if (t.selected) {
                selectedAudioIdx = audioCombo_->count() - 1;
            }
        } else if (t.type == QLatin1String("sub")) {
            subtitleCombo_->addItem(QStringLiteral("Sub: %1").arg(label), t.id);
            if (t.selected) {
                selectedSubIdx = subtitleCombo_->count() - 1;
            }
        }
    }

    if (selectedAudioIdx >= 0) {
        audioCombo_->setCurrentIndex(selectedAudioIdx);
    }
    subtitleCombo_->setCurrentIndex(selectedSubIdx);
    updatingTrackCombos_ = false;
}

void MainWindow::onToggleFullscreen() {
    if (isFullScreen()) {
        showNormal();
        topBar_->setVisible(true);
        sidebarWidget_->setVisible(togglePanelBtn_->isChecked());
        controlsBar_->setVisible(true);
        statusBar()->setVisible(true);
        fullscreenBtn_->setText(QStringLiteral("Plein écran"));
    } else {
        topBar_->setVisible(false);
        sidebarWidget_->setVisible(false);
        statusBar()->setVisible(false);
        showFullScreen();
        fullscreenBtn_->setText(QStringLiteral("Quitter"));
    }
}

void MainWindow::onToggleSidebar(bool visible) {
    if (!isFullScreen()) {
        sidebarWidget_->setVisible(visible);
    }
}

void MainWindow::onOpenExternalMpv() {
    if (!activeChannel_.has_value()) {
        return;
    }
    const ChannelRecord rec = *activeChannel_;
    mpv_.stop();

    QStringList args = {
        QStringLiteral("--hwdec=auto"),
        QStringLiteral("--framedrop=vo"),
        QStringLiteral("--force-window=immediate"),
        QStringLiteral("--cache=yes"),
        QStringLiteral("--demuxer-max-bytes=%1MiB").arg(config_.networkCacheMb),
        QStringLiteral("--user-agent=%1").arg(config_.userAgent),
        QStringLiteral("--title=%1").arg(rec.entry.name),
    };
    if (config_.antiStutterBuffer) {
        args << QStringLiteral("--cache-secs=10")
             << QStringLiteral("--cache-pause=yes")
             << QStringLiteral("--cache-pause-initial=yes")
             << QStringLiteral("--cache-pause-wait=2");
    }
    args << rec.entry.url;
    if (!QProcess::startDetached(QStringLiteral("mpv"), args)) {
        statusLabel_->setText(
            QStringLiteral("Lecteur mpv introuvable (installez-le avec: sudo apt install mpv)"));
    } else {
        statusLabel_->setText(QStringLiteral("Lecture dans mpv externe — %1").arg(rec.entry.name));
    }
}

void MainWindow::playRecord(const ChannelRecord& record) {
    activeChannel_ = record;
    favBtn_->setEnabled(true);
    externalMpvBtn_->setEnabled(true);
    updateFavoriteButton(record.isFavorite);
    if (config_.enableHistory) {
        db_.recordHistory(record.entry.url, record.entry.name, record.entry.group);
    }
    updateSidebarActionButtons();
    mpv_.playUrl(record.entry.url);
}

void MainWindow::toggleFavoriteForRecord(const ChannelRecord& record) {
    const bool nextFav = !record.isFavorite;
    if (!db_.setFavorite(record.entry.url, nextFav)) {
        return;
    }
    if (activeChannel_.has_value() && activeChannel_->entry.url == record.entry.url) {
        activeChannel_->isFavorite = nextFav;
        updateFavoriteButton(nextFav);
    }
    if (filterButtons_->checkedId() == FilterFavorites) {
        reloadGroups();
        channelModel_.refresh();
    } else {
        channelModel_.notifyFavoriteChanged(record.entry.url, nextFav);
    }
    updateSidebarActionButtons();
}

std::optional<ChannelRecord> MainWindow::selectedOrActiveRecord() const {
    const QModelIndex current = channelView_->currentIndex();
    if (current.isValid()) {
        const std::optional<ChannelRecord> rec = channelModel_.recordAt(current.row());
        if (rec.has_value()) {
            return rec;
        }
    }
    return activeChannel_;
}

void MainWindow::updateSidebarActionButtons() {
    const std::optional<ChannelRecord> target = selectedOrActiveRecord();
    if (target.has_value()) {
        toggleSelectedFavBtn_->setEnabled(true);
        toggleSelectedFavBtn_->setText(
            target->isFavorite ? QStringLiteral("★ Retirer des favoris")
                               : QStringLiteral("☆ Ajouter aux favoris"));
    } else {
        toggleSelectedFavBtn_->setEnabled(false);
        toggleSelectedFavBtn_->setText(QStringLiteral("☆ Ajouter aux favoris"));
    }

    const bool isHistory = channelModel_.isHistoryMode();
    clearHistoryBtn_->setVisible(isHistory);
    clearHistoryBtn_->setEnabled(isHistory && channelModel_.rowCount() > 0);
}

void MainWindow::zapRelative(int delta) {
    const int count = channelModel_.rowCount();
    if (count <= 0) {
        return;
    }
    const QModelIndex current = channelView_->currentIndex();
    int nextRow = 0;
    if (!current.isValid()) {
        nextRow = (delta >= 0) ? 0 : (count - 1);
    } else {
        nextRow = std::clamp(current.row() + delta, 0, count - 1);
        if (nextRow == current.row()) {
            return;
        }
    }

    const QModelIndex nextIdx = channelModel_.index(nextRow, 0);
    channelView_->setCurrentIndex(nextIdx);
    channelView_->scrollTo(nextIdx);
    const std::optional<ChannelRecord> rec = channelModel_.recordAt(nextRow);
    if (rec.has_value()) {
        playRecord(*rec);
    }
}

void MainWindow::updateFavoriteButton(bool isFavorite) {
    favBtn_->setText(isFavorite ? QStringLiteral("★") : QStringLiteral("☆"));
}

void MainWindow::updateTimeDisplay(double posSec, double durSec) {
    const bool showSeek = durSec > 1.0;
    if (!showSeek) {
        if (positionLabel_->isVisible()) {
            positionLabel_->setVisible(false);
            seekSlider_->setVisible(false);
        }
        lastDisplayedPosSec_ = -1;
        lastDisplayedDurSec_ = -1;
        return;
    }

    if (!positionLabel_->isVisible()) {
        positionLabel_->setVisible(true);
        seekSlider_->setVisible(true);
    }

    const int posInt = std::max(0, static_cast<int>(std::floor(posSec)));
    const int durInt = std::max(1, static_cast<int>(std::floor(durSec)));
    if (posInt == lastDisplayedPosSec_ && durInt == lastDisplayedDurSec_) {
        return;
    }

    const bool durChanged = (durInt != lastDisplayedDurSec_);
    lastDisplayedPosSec_ = posInt;
    lastDisplayedDurSec_ = durInt;

    positionLabel_->setText(QStringLiteral("%1 / %2")
                                .arg(formatDurationSeconds(posSec), formatDurationSeconds(durSec)));
    if (!seekSlider_->isSliderDown() && !updatingSeekSlider_) {
        updatingSeekSlider_ = true;
        if (durChanged) {
            seekSlider_->setRange(0, durInt);
        }
        seekSlider_->setValue(posInt);
        updatingSeekSlider_ = false;
    }
}
