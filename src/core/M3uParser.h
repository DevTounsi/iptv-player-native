#pragma once

#include "core/ChannelEntry.h"

#include <QIODevice>
#include <QString>

#include <functional>

/**
 * @brief Summary metrics produced by M3uParser::parse.
 */
struct M3uParseStats {
    qint64 entriesParsed = 0;
    qint64 linesRead = 0;
    qint64 skippedMalformed = 0;
};

/**
 * @brief Streaming line-by-line M3U / M3U Plus parser.
 */
class M3uParser {
public:
    using EntryCallback = std::function<bool(ChannelEntry&&)>;

    static M3uParseStats parse(QIODevice& device,
                               const EntryCallback& onEntry,
                               QString* errorOut = nullptr);

    static MediaType classifyMediaType(const QString& url,
                                       const QString& group,
                                       const QString& name);
};
