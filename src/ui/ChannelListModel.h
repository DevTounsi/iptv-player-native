#pragma once

#include "core/ChannelDatabase.h"

#include <QAbstractListModel>

#include <deque>
#include <optional>
#include <vector>

class LogoCache;

/**
 * @brief Virtualized, page-cached list model backed by ChannelDatabase.
 */
class ChannelListModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Roles {
        UrlRole = Qt::UserRole + 1,
        GroupRole,
        LogoUrlRole,
        MediaTypeRole,
        IsFavoriteRole,
        RecordIdRole,
    };

    static constexpr int kPageSize = 100;
    static constexpr int kMaxCachedPages = 6;

    explicit ChannelListModel(ChannelDatabase* db,
                              LogoCache* logoCache = nullptr,
                              QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    void setQuery(const ChannelQuery& query);
    const ChannelQuery& query() const;
    void setHistoryMode(bool enabled);
    bool isHistoryMode() const;
    void refresh();

    std::optional<ChannelRecord> recordAt(int row) const;
    void notifyFavoriteChanged(const QString& url, bool isFavorite);
    int cachedPageCount() const;

private slots:
    void onLogoReady(const QString& url);

private:
    struct CachedPage {
        int pageIndex = 0;
        std::vector<ChannelRecord> rows;
    };

    const CachedPage* loadPage(int pageIndex) const;

    ChannelDatabase* db_ = nullptr;
    LogoCache* logoCache_ = nullptr;
    ChannelQuery query_;
    bool historyMode_ = false;
    int totalCount_ = 0;
    mutable std::deque<CachedPage> pageCache_;
    std::vector<ChannelRecord> historyRows_;
};
