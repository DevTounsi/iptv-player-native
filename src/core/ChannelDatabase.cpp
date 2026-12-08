#include "core/ChannelDatabase.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStringList>

#include <sqlite3.h>

#include <algorithm>

namespace {

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) {
            sqlite3_finalize(stmt);
        }
    }
};

struct QuerySqlParts {
    QByteArray sql;
    std::vector<QByteArray> textBindings;
    std::optional<int> mediaTypeBinding;
    bool hasFts = false;
};

QString columnText(sqlite3_stmt* stmt, int col) {
    const unsigned char* text = sqlite3_column_text(stmt, col);
    if (!text) {
        return {};
    }
    const int bytes = sqlite3_column_bytes(stmt, col);
    return QString::fromUtf8(reinterpret_cast<const char*>(text), bytes);
}

ChannelRecord readChannelRecordRow(sqlite3_stmt* stmt) {
    ChannelRecord rec;
    rec.id = sqlite3_column_int64(stmt, 0);
    rec.entry.name = columnText(stmt, 1);
    rec.entry.url = columnText(stmt, 2);
    rec.entry.group = columnText(stmt, 3);
    rec.entry.tvgId = columnText(stmt, 4);
    rec.entry.tvgName = columnText(stmt, 5);
    rec.entry.tvgLogo = columnText(stmt, 6);
    rec.entry.mediaType = static_cast<MediaType>(sqlite3_column_int(stmt, 7));
    rec.isFavorite = sqlite3_column_int(stmt, 8) != 0;
    return rec;
}

QuerySqlParts buildFilteredFromWhere(const ChannelQuery& query) {
    QuerySqlParts parts;
    const QString ftsExpr = ChannelDatabase::buildFtsQuery(query.searchText);
    parts.hasFts = !ftsExpr.isEmpty();

    QByteArray sql = "FROM channels c ";
    if (query.favoritesOnly) {
        sql += "INNER JOIN favorites f ON f.url = c.url ";
    } else {
        sql += "LEFT JOIN favorites f ON f.url = c.url ";
    }
    if (parts.hasFts) {
        sql += "INNER JOIN channels_fts ON channels_fts.rowid = c.id ";
    }

    QStringList conditions;
    if (query.mediaType.has_value()) {
        conditions.append(QStringLiteral("c.media_type = ?"));
        parts.mediaTypeBinding = static_cast<int>(*query.mediaType);
    }
    if (!query.group.isEmpty()) {
        conditions.append(QStringLiteral("c.group_name = ?"));
        parts.textBindings.push_back(query.group.toUtf8());
    }
    if (parts.hasFts) {
        conditions.append(QStringLiteral("channels_fts MATCH ?"));
        parts.textBindings.push_back(ftsExpr.toUtf8());
    }

    if (!conditions.isEmpty()) {
        sql += "WHERE ";
        sql += conditions.join(QStringLiteral(" AND ")).toUtf8();
        sql += " ";
    }

    parts.sql = std::move(sql);
    return parts;
}

void bindFilterParams(sqlite3_stmt* stmt, const QuerySqlParts& parts, int& nextIndex) {
    if (parts.mediaTypeBinding.has_value()) {
        sqlite3_bind_int(stmt, nextIndex++, *parts.mediaTypeBinding);
    }
    for (const QByteArray& param : parts.textBindings) {
        sqlite3_bind_text(stmt, nextIndex++, param.constData(), param.size(), SQLITE_TRANSIENT);
    }
}

} // namespace

ChannelDatabase::~ChannelDatabase() {
    close();
}

QString ChannelDatabase::defaultDatabasePath() {
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(dataDir).filePath(QStringLiteral("channels.db"));
}

QString ChannelDatabase::buildFtsQuery(const QString& rawSearchText) {
    QStringList tokens;
    QString current;

    for (const QChar ch : rawSearchText) {
        if (ch.isSpace()) {
            if (!current.isEmpty()) {
                tokens.append(current);
                current.clear();
            }
            continue;
        }
        if (ch == QLatin1Char('"') || ch.unicode() < 0x20 || ch.unicode() == 0x7F) {
            continue;
        }
        current.append(ch);
    }
    if (!current.isEmpty()) {
        tokens.append(current);
    }

    if (tokens.isEmpty()) {
        return {};
    }

    QStringList wrapped;
    wrapped.reserve(tokens.size());
    for (const QString& token : tokens) {
        wrapped.append(QStringLiteral("\"%1\"*").arg(token));
    }
    return wrapped.join(QStringLiteral(" AND "));
}

bool ChannelDatabase::open(const QString& path, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    close();

    const bool isMemory = (path == QLatin1String(":memory:"));
    if (!isMemory) {
        const QFileInfo info(path);
        if (!QDir().mkpath(info.absolutePath())) {
            if (errorOut) {
                *errorOut = QStringLiteral("Failed to create database directory: %1")
                                .arg(info.absolutePath());
            }
            return false;
        }
    }

    const QByteArray pathUtf8 = path.toUtf8();
    const int rc = sqlite3_open_v2(
        pathUtf8.constData(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        if (errorOut) {
            *errorOut = db_ ? lastSqliteError() : QStringLiteral("Failed to allocate sqlite3 handle");
        }
        close();
        return false;
    }

    if (!isMemory && !execSql("PRAGMA journal_mode=WAL;", errorOut)) {
        close();
        return false;
    }
    if (!execSql("PRAGMA synchronous=NORMAL;"
                 "PRAGMA temp_store=MEMORY;"
                 "PRAGMA cache_size=-8000;",
                 errorOut)) {
        close();
        return false;
    }

    const char* schemaSql =
        "CREATE TABLE IF NOT EXISTS channels ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  name TEXT NOT NULL,"
        "  url TEXT NOT NULL,"
        "  group_name TEXT NOT NULL,"
        "  tvg_id TEXT NOT NULL DEFAULT '',"
        "  tvg_name TEXT NOT NULL DEFAULT '',"
        "  tvg_logo TEXT NOT NULL DEFAULT '',"
        "  media_type INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_channels_type_group ON channels(media_type, group_name);"
        "CREATE INDEX IF NOT EXISTS idx_channels_url ON channels(url);"
        "CREATE VIRTUAL TABLE IF NOT EXISTS channels_fts USING fts5("
        "  name, group_name, tvg_name,"
        "  content='channels', content_rowid='id',"
        "  tokenize='unicode61 remove_diacritics 2'"
        ");"
        "CREATE TABLE IF NOT EXISTS favorites ("
        "  url TEXT PRIMARY KEY,"
        "  added_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS history ("
        "  url TEXT PRIMARY KEY,"
        "  name TEXT NOT NULL DEFAULT '',"
        "  group_name TEXT NOT NULL DEFAULT '',"
        "  last_played_at INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_history_played_at ON history(last_played_at DESC);";

    if (!execSql(schemaSql, errorOut)) {
        close();
        return false;
    }

    return true;
}

void ChannelDatabase::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool ChannelDatabase::isOpen() const {
    return db_ != nullptr;
}

M3uParseStats ChannelDatabase::importFromM3u(QIODevice& device, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }

    M3uParseStats stats;
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return stats;
    }

    if (!execSql("BEGIN IMMEDIATE;", errorOut)) {
        return stats;
    }

    auto rollback = [&]() { execSql("ROLLBACK;", nullptr); };

    if (!execSql("DELETE FROM channels;", errorOut)) {
        rollback();
        return stats;
    }

    StmtGuard insertGuard;
    const char* insertSql =
        "INSERT INTO channels (name, url, group_name, tvg_id, tvg_name, tvg_logo, media_type) "
        "VALUES (?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, insertSql, -1, &insertGuard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        rollback();
        return stats;
    }

    bool dbError = false;
    QString parseError;
    stats = M3uParser::parse(
        device,
        [&](ChannelEntry&& entry) {
            sqlite3_stmt* stmt = insertGuard.stmt;
            const QByteArray nameUtf8 = entry.name.toUtf8();
            const QByteArray urlUtf8 = entry.url.toUtf8();
            const QByteArray groupUtf8 = entry.group.toUtf8();
            const QByteArray tvgIdUtf8 = entry.tvgId.toUtf8();
            const QByteArray tvgNameUtf8 = entry.tvgName.toUtf8();
            const QByteArray tvgLogoUtf8 = entry.tvgLogo.toUtf8();

            sqlite3_bind_text(stmt, 1, nameUtf8.constData(), nameUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_text(stmt, 2, urlUtf8.constData(), urlUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_text(stmt, 3, groupUtf8.constData(), groupUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_text(stmt, 4, tvgIdUtf8.constData(), tvgIdUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_text(stmt, 5, tvgNameUtf8.constData(), tvgNameUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_text(stmt, 6, tvgLogoUtf8.constData(), tvgLogoUtf8.size(), SQLITE_STATIC);
            sqlite3_bind_int(stmt, 7, static_cast<int>(entry.mediaType));

            const int stepRc = sqlite3_step(stmt);
            sqlite3_reset(stmt);
            sqlite3_clear_bindings(stmt);

            if (stepRc != SQLITE_DONE) {
                dbError = true;
                if (errorOut) {
                    *errorOut = lastSqliteError();
                }
                return false;
            }
            return true;
        },
        &parseError);

    if (dbError) {
        rollback();
        return M3uParseStats{};
    }
    if (!parseError.isEmpty()) {
        if (errorOut) {
            *errorOut = parseError;
        }
        rollback();
        return M3uParseStats{};
    }

    if (!execSql("INSERT INTO channels_fts(channels_fts) VALUES('rebuild');", errorOut)) {
        rollback();
        return M3uParseStats{};
    }

    if (!execSql("COMMIT;", errorOut)) {
        rollback();
        return M3uParseStats{};
    }

    return stats;
}

qint64 ChannelDatabase::countChannels(const ChannelQuery& query, QString* errorOut) const {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return 0;
    }

    const QuerySqlParts parts = buildFilteredFromWhere(query);
    const QByteArray sql = "SELECT COUNT(*) " + parts.sql + ";";

    StmtGuard guard;
    if (sqlite3_prepare_v2(db_, sql.constData(), sql.size(), &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return 0;
    }

    int idx = 1;
    bindFilterParams(guard.stmt, parts, idx);

    if (sqlite3_step(guard.stmt) != SQLITE_ROW) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return 0;
    }

    return sqlite3_column_int64(guard.stmt, 0);
}

std::vector<ChannelRecord> ChannelDatabase::queryChannels(const ChannelQuery& query,
                                                          int offset,
                                                          int limit,
                                                          QString* errorOut) const {
    if (errorOut) {
        errorOut->clear();
    }
    std::vector<ChannelRecord> results;
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return results;
    }
    if (limit <= 0) {
        return results;
    }
    const int safeOffset = std::max(0, offset);

    const QuerySqlParts parts = buildFilteredFromWhere(query);
    QByteArray sql =
        "SELECT c.id, c.name, c.url, c.group_name, c.tvg_id, c.tvg_name, c.tvg_logo, "
        "c.media_type, (f.url IS NOT NULL) AS is_fav ";
    sql += parts.sql;
    if (parts.hasFts) {
        sql += "ORDER BY bm25(channels_fts), c.id ASC LIMIT ? OFFSET ?;";
    } else {
        sql += "ORDER BY c.id ASC LIMIT ? OFFSET ?;";
    }

    StmtGuard guard;
    if (sqlite3_prepare_v2(db_, sql.constData(), sql.size(), &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return results;
    }

    int idx = 1;
    bindFilterParams(guard.stmt, parts, idx);
    sqlite3_bind_int(guard.stmt, idx++, limit);
    sqlite3_bind_int(guard.stmt, idx++, safeOffset);

    results.reserve(static_cast<std::size_t>(std::min(limit, 512)));
    while (true) {
        const int rc = sqlite3_step(guard.stmt);
        if (rc == SQLITE_ROW) {
            results.push_back(readChannelRecordRow(guard.stmt));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            results.clear();
            break;
        }
    }

    return results;
}

std::optional<ChannelRecord> ChannelDatabase::findByUrl(const QString& url,
                                                        QString* errorOut) const {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return std::nullopt;
    }

    const char* sql =
        "SELECT c.id, c.name, c.url, c.group_name, c.tvg_id, c.tvg_name, c.tvg_logo, "
        "c.media_type, (f.url IS NOT NULL) AS is_fav "
        "FROM channels c "
        "LEFT JOIN favorites f ON f.url = c.url "
        "WHERE c.url = ? "
        "LIMIT 1;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return std::nullopt;
    }

    const QByteArray urlUtf8 = url.toUtf8();
    sqlite3_bind_text(guard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(guard.stmt);
    if (rc == SQLITE_ROW) {
        return readChannelRecordRow(guard.stmt);
    }
    if (rc != SQLITE_DONE && errorOut) {
        *errorOut = lastSqliteError();
    }
    return std::nullopt;
}

std::vector<GroupInfo> ChannelDatabase::listGroups(std::optional<MediaType> mediaType,
                                                   bool favoritesOnly,
                                                   QString* errorOut) const {
    if (errorOut) {
        errorOut->clear();
    }
    std::vector<GroupInfo> groups;
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return groups;
    }

    QByteArray sql = "SELECT c.group_name, COUNT(*) FROM channels c ";
    if (favoritesOnly) {
        sql += "INNER JOIN favorites f ON f.url = c.url ";
    }
    if (mediaType.has_value()) {
        sql += "WHERE c.media_type = ? ";
    }
    sql += "GROUP BY c.group_name ORDER BY c.group_name COLLATE NOCASE ASC;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(db_, sql.constData(), sql.size(), &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return groups;
    }

    if (mediaType.has_value()) {
        sqlite3_bind_int(guard.stmt, 1, static_cast<int>(*mediaType));
    }

    while (true) {
        const int rc = sqlite3_step(guard.stmt);
        if (rc == SQLITE_ROW) {
            GroupInfo info;
            info.name = columnText(guard.stmt, 0);
            info.count = sqlite3_column_int64(guard.stmt, 1);
            groups.push_back(std::move(info));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            groups.clear();
            break;
        }
    }

    return groups;
}

bool ChannelDatabase::setFavorite(const QString& url, bool favorite, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return false;
    }

    const QByteArray urlUtf8 = url.toUtf8();
    StmtGuard guard;
    if (favorite) {
        const char* sql =
            "INSERT INTO favorites (url, added_at) VALUES (?, ?) "
            "ON CONFLICT(url) DO UPDATE SET added_at = excluded.added_at;";
        if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            return false;
        }
        sqlite3_bind_text(guard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);
        sqlite3_bind_int64(guard.stmt, 2, QDateTime::currentMSecsSinceEpoch());
    } else {
        const char* sql = "DELETE FROM favorites WHERE url = ?;";
        if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            return false;
        }
        sqlite3_bind_text(guard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);
    }

    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return false;
    }
    return true;
}

bool ChannelDatabase::isFavorite(const QString& url) const {
    if (!db_) {
        return false;
    }

    StmtGuard guard;
    const char* sql = "SELECT 1 FROM favorites WHERE url = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    const QByteArray urlUtf8 = url.toUtf8();
    sqlite3_bind_text(guard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);
    return sqlite3_step(guard.stmt) == SQLITE_ROW;
}

bool ChannelDatabase::recordHistory(const QString& url,
                                    const QString& name,
                                    const QString& group,
                                    int maxEntries,
                                    QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return false;
    }

    qint64 timestamp = QDateTime::currentMSecsSinceEpoch();
    {
        StmtGuard maxGuard;
        if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(last_played_at), 0) FROM history;", -1,
                               &maxGuard.stmt, nullptr) == SQLITE_OK &&
            sqlite3_step(maxGuard.stmt) == SQLITE_ROW) {
            const qint64 maxExisting = sqlite3_column_int64(maxGuard.stmt, 0);
            if (timestamp <= maxExisting) {
                timestamp = maxExisting + 1;
            }
        }
    }

    if (!execSql("BEGIN IMMEDIATE;", errorOut)) {
        return false;
    }
    auto rollback = [&]() { execSql("ROLLBACK;", nullptr); };

    {
        StmtGuard upsertGuard;
        const char* upsertSql =
            "INSERT INTO history (url, name, group_name, last_played_at) VALUES (?, ?, ?, ?) "
            "ON CONFLICT(url) DO UPDATE SET "
            "  name = excluded.name,"
            "  group_name = excluded.group_name,"
            "  last_played_at = excluded.last_played_at;";
        if (sqlite3_prepare_v2(db_, upsertSql, -1, &upsertGuard.stmt, nullptr) != SQLITE_OK) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            rollback();
            return false;
        }

        const QByteArray urlUtf8 = url.toUtf8();
        const QByteArray nameUtf8 = name.toUtf8();
        const QByteArray groupUtf8 = group.toUtf8();
        sqlite3_bind_text(upsertGuard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);
        sqlite3_bind_text(upsertGuard.stmt, 2, nameUtf8.constData(), nameUtf8.size(), SQLITE_TRANSIENT);
        sqlite3_bind_text(upsertGuard.stmt, 3, groupUtf8.constData(), groupUtf8.size(), SQLITE_TRANSIENT);
        sqlite3_bind_int64(upsertGuard.stmt, 4, timestamp);

        if (sqlite3_step(upsertGuard.stmt) != SQLITE_DONE) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            rollback();
            return false;
        }
    }

    const int safeMax = std::max(0, maxEntries);
    {
        StmtGuard pruneGuard;
        const char* pruneSql =
            "DELETE FROM history WHERE url NOT IN ("
            "  SELECT url FROM history ORDER BY last_played_at DESC LIMIT ?"
            ");";
        if (sqlite3_prepare_v2(db_, pruneSql, -1, &pruneGuard.stmt, nullptr) != SQLITE_OK) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            rollback();
            return false;
        }
        sqlite3_bind_int(pruneGuard.stmt, 1, safeMax);
        if (sqlite3_step(pruneGuard.stmt) != SQLITE_DONE) {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            rollback();
            return false;
        }
    }

    if (!execSql("COMMIT;", errorOut)) {
        rollback();
        return false;
    }
    return true;
}

std::vector<ChannelRecord> ChannelDatabase::listHistory(int limit, QString* errorOut) const {
    if (errorOut) {
        errorOut->clear();
    }
    std::vector<ChannelRecord> results;
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return results;
    }
    if (limit <= 0) {
        return results;
    }

    const char* sql =
        "SELECT "
        "  COALESCE(c.id, 0),"
        "  COALESCE(c.name, h.name),"
        "  h.url,"
        "  COALESCE(c.group_name, h.group_name),"
        "  COALESCE(c.tvg_id, ''),"
        "  COALESCE(c.tvg_name, ''),"
        "  COALESCE(c.tvg_logo, ''),"
        "  COALESCE(c.media_type, 0),"
        "  (f.url IS NOT NULL) AS is_fav "
        "FROM history h "
        "LEFT JOIN channels c ON c.id = (SELECT id FROM channels WHERE url = h.url LIMIT 1) "
        "LEFT JOIN favorites f ON f.url = h.url "
        "ORDER BY h.last_played_at DESC "
        "LIMIT ?;";

    StmtGuard guard;
    if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return results;
    }

    sqlite3_bind_int(guard.stmt, 1, limit);
    while (true) {
        const int rc = sqlite3_step(guard.stmt);
        if (rc == SQLITE_ROW) {
            results.push_back(readChannelRecordRow(guard.stmt));
        } else if (rc == SQLITE_DONE) {
            break;
        } else {
            if (errorOut) {
                *errorOut = lastSqliteError();
            }
            results.clear();
            break;
        }
    }

    return results;
}

bool ChannelDatabase::removeFromHistory(const QString& url, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return false;
    }

    StmtGuard guard;
    const char* sql = "DELETE FROM history WHERE url = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &guard.stmt, nullptr) != SQLITE_OK) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return false;
    }

    const QByteArray urlUtf8 = url.toUtf8();
    sqlite3_bind_text(guard.stmt, 1, urlUtf8.constData(), urlUtf8.size(), SQLITE_TRANSIENT);
    if (sqlite3_step(guard.stmt) != SQLITE_DONE) {
        if (errorOut) {
            *errorOut = lastSqliteError();
        }
        return false;
    }
    return true;
}

bool ChannelDatabase::clearHistory(QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }
    if (!db_) {
        if (errorOut) {
            *errorOut = QStringLiteral("Database is not open");
        }
        return false;
    }
    return execSql("DELETE FROM history;", errorOut);
}

bool ChannelDatabase::execSql(const char* sql, QString* errorOut) const {
    char* errMsg = nullptr;
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errMsg);
    if (rc != SQLITE_OK) {
        if (errorOut) {
            *errorOut = errMsg ? QString::fromUtf8(errMsg) : lastSqliteError();
        }
        sqlite3_free(errMsg);
        return false;
    }
    return true;
}

QString ChannelDatabase::lastSqliteError() const {
    if (!db_) {
        return QStringLiteral("Database is not open");
    }
    return QString::fromUtf8(sqlite3_errmsg(db_));
}
