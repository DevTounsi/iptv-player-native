#include "ui/ChannelListModel.h"
#include "ui/LogoCache.h"

#include <QIcon>
#include <QPixmap>

#include <algorithm>
#include <limits>

ChannelListModel::ChannelListModel(ChannelDatabase* db,
                                   LogoCache* logoCache,
                                   QObject* parent)
    : QAbstractListModel(parent), db_(db), logoCache_(logoCache) {
    if (logoCache_) {
        connect(logoCache_, &LogoCache::logoReady,
                this, &ChannelListModel::onLogoReady);
    }
}

int ChannelListModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return totalCount_;
}

QVariant ChannelListModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.column() != 0 ||
        index.row() < 0 || index.row() >= totalCount_) {
        return {};
    }

    const std::optional<ChannelRecord> recOpt = recordAt(index.row());
    if (!recOpt.has_value()) {
        return {};
    }
    const ChannelRecord& rec = *recOpt;

    switch (role) {
    case Qt::DisplayRole:
        return rec.isFavorite
            ? QStringLiteral("★ %1").arg(rec.entry.name)
            : rec.entry.name;

    case Qt::DecorationRole:
        if (logoCache_ && !rec.entry.tvgLogo.isEmpty()) {
            const QPixmap pix = logoCache_->logoForUrl(rec.entry.tvgLogo);
            if (!pix.isNull()) {
                return QIcon(pix);
            }
        }
        return {};

    case Qt::ToolTipRole:
        return QStringLiteral("%1 — %2").arg(rec.entry.name, rec.entry.group);

    case UrlRole:
        return rec.entry.url;

    case GroupRole:
        return rec.entry.group;

    case LogoUrlRole:
        return rec.entry.tvgLogo;

    case MediaTypeRole:
        return static_cast<int>(rec.entry.mediaType);

    case IsFavoriteRole:
        return rec.isFavorite;

    case RecordIdRole:
        return rec.id;

    default:
        return {};
    }
}

void ChannelListModel::setQuery(const ChannelQuery& query) {
    query_ = query;
    refresh();
}

const ChannelQuery& ChannelListModel::query() const {
    return query_;
}

void ChannelListModel::setHistoryMode(bool enabled) {
    if (historyMode_ != enabled) {
        historyMode_ = enabled;
        refresh();
    }
}

bool ChannelListModel::isHistoryMode() const {
    return historyMode_;
}

void ChannelListModel::refresh() {
    beginResetModel();
    pageCache_.clear();
    historyRows_.clear();
    if (db_ && db_->isOpen()) {
        if (historyMode_) {
            auto allRecent = db_->listHistory(100);
            const QString filter = query_.searchText.trimmed();
            if (filter.isEmpty()) {
                historyRows_ = std::move(allRecent);
            } else {
                for (ChannelRecord& rec : allRecent) {
                    if (rec.entry.name.contains(filter, Qt::CaseInsensitive) ||
                        rec.entry.group.contains(filter, Qt::CaseInsensitive)) {
                        historyRows_.push_back(std::move(rec));
                    }
                }
            }
            totalCount_ = static_cast<int>(historyRows_.size());
        } else {
            const qint64 count = db_->countChannels(query_);
            totalCount_ = static_cast<int>(
                std::clamp<qint64>(count, 0, std::numeric_limits<int>::max()));
        }
    } else {
        totalCount_ = 0;
    }
    endResetModel();
}

std::optional<ChannelRecord> ChannelListModel::recordAt(int row) const {
    if (row < 0 || row >= totalCount_ || !db_ || !db_->isOpen()) {
        return std::nullopt;
    }

    if (historyMode_) {
        if (row >= static_cast<int>(historyRows_.size())) {
            return std::nullopt;
        }
        return historyRows_[static_cast<std::size_t>(row)];
    }

    const int pageIndex = row / kPageSize;
    const int offsetInPage = row % kPageSize;
    const CachedPage* page = loadPage(pageIndex);
    if (!page || offsetInPage >= static_cast<int>(page->rows.size())) {
        return std::nullopt;
    }
    return page->rows[static_cast<std::size_t>(offsetInPage)];
}

void ChannelListModel::notifyFavoriteChanged(const QString& url, bool isFavorite) {
    if (historyMode_) {
        for (int i = 0; i < static_cast<int>(historyRows_.size()); ++i) {
            auto& rec = historyRows_[static_cast<std::size_t>(i)];
            if (rec.entry.url == url && rec.isFavorite != isFavorite) {
                rec.isFavorite = isFavorite;
                const QModelIndex idx = index(i, 0);
                emit dataChanged(idx, idx, {Qt::DisplayRole, IsFavoriteRole});
            }
        }
        return;
    }

    for (CachedPage& page : pageCache_) {
        for (int i = 0; i < static_cast<int>(page.rows.size()); ++i) {
            auto& rec = page.rows[static_cast<std::size_t>(i)];
            if (rec.entry.url == url && rec.isFavorite != isFavorite) {
                rec.isFavorite = isFavorite;
                const int row = page.pageIndex * kPageSize + i;
                if (row >= 0 && row < totalCount_) {
                    const QModelIndex idx = index(row, 0);
                    emit dataChanged(idx, idx, {Qt::DisplayRole, IsFavoriteRole});
                }
            }
        }
    }
}

int ChannelListModel::cachedPageCount() const {
    return static_cast<int>(pageCache_.size());
}

void ChannelListModel::onLogoReady(const QString& url) {
    if (url.isEmpty()) {
        return;
    }
    if (historyMode_) {
        for (int i = 0; i < static_cast<int>(historyRows_.size()); ++i) {
            if (historyRows_[static_cast<std::size_t>(i)].entry.tvgLogo == url) {
                const QModelIndex idx = index(i, 0);
                emit dataChanged(idx, idx, {Qt::DecorationRole});
            }
        }
        return;
    }

    for (const CachedPage& page : pageCache_) {
        for (int i = 0; i < static_cast<int>(page.rows.size()); ++i) {
            const auto& rec = page.rows[static_cast<std::size_t>(i)];
            if (rec.entry.tvgLogo == url) {
                const int row = page.pageIndex * kPageSize + i;
                if (row >= 0 && row < totalCount_) {
                    const QModelIndex idx = index(row, 0);
                    emit dataChanged(idx, idx, {Qt::DecorationRole});
                }
            }
        }
    }
}

const ChannelListModel::CachedPage* ChannelListModel::loadPage(int pageIndex) const {
    for (auto it = pageCache_.begin(); it != pageCache_.end(); ++it) {
        if (it->pageIndex == pageIndex) {
            if (it != pageCache_.begin()) {
                CachedPage hit = std::move(*it);
                pageCache_.erase(it);
                pageCache_.push_front(std::move(hit));
            }
            return &pageCache_.front();
        }
    }

    CachedPage page;
    page.pageIndex = pageIndex;
    page.rows = db_->queryChannels(query_, pageIndex * kPageSize, kPageSize);

    if (static_cast<int>(pageCache_.size()) >= kMaxCachedPages) {
        pageCache_.pop_back();
    }
    pageCache_.push_front(std::move(page));
    return &pageCache_.front();
}
