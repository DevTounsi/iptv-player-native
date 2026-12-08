#pragma once

#include "core/ChannelEntry.h"
#include "core/M3uParser.h"

#include <QIODevice>
#include <QString>

#include <optional>
#include <vector>

struct sqlite3;

/**
 * @brief Channel row stored in SQLite along with database ID and favorite flag.
 */
struct ChannelRecord {
    qint64 id = 0;
    ChannelEntry entry;
    bool isFavorite = false;
};

/**
 * @brief Filter and search criteria for querying stored channels.
 */
struct ChannelQuery {
    std::optional<MediaType> mediaType;
    QString group;
    QString searchText;
    bool favoritesOnly = false;
};

/**
 * @brief Channel group summary with item count.
 */
struct GroupInfo {
    QString name;
    qint64 count = 0;
};

/**
 * @brief Local SQLite storage with FTS5 full-text search and paginated access.
 */
class ChannelDatabase {
public:
    ChannelDatabase() = default;
    ~ChannelDatabase();

    ChannelDatabase(const ChannelDatabase&) = delete;
    ChannelDatabase& operator=(const ChannelDatabase&) = delete;

    static QString defaultDatabasePath();
    static QString buildFtsQuery(const QString& rawSearchText);

    bool open(const QString& path = defaultDatabasePath(), QString* errorOut = nullptr);
    void close();
    bool isOpen() const;

    M3uParseStats importFromM3u(QIODevice& device, QString* errorOut = nullptr);

    qint64 countChannels(const ChannelQuery& query, QString* errorOut = nullptr) const;
    std::vector<ChannelRecord> queryChannels(const ChannelQuery& query,
                                             int offset,
                                             int limit,
                                             QString* errorOut = nullptr) const;

    std::vector<GroupInfo> listGroups(std::optional<MediaType> mediaType = std::nullopt,
                                      bool favoritesOnly = false,
                                      QString* errorOut = nullptr) const;

    std::optional<ChannelRecord> findByUrl(const QString& url,
                                           QString* errorOut = nullptr) const;

    bool setFavorite(const QString& url, bool favorite, QString* errorOut = nullptr);
    bool isFavorite(const QString& url) const;

    bool recordHistory(const QString& url,
                       const QString& name,
                       const QString& group,
                       int maxEntries = 100,
                       QString* errorOut = nullptr);
    std::vector<ChannelRecord> listHistory(int limit = 50, QString* errorOut = nullptr) const;
    bool removeFromHistory(const QString& url, QString* errorOut = nullptr);
    bool clearHistory(QString* errorOut = nullptr);

private:
    bool execSql(const char* sql, QString* errorOut = nullptr) const;
    QString lastSqliteError() const;

    sqlite3* db_ = nullptr;
};
