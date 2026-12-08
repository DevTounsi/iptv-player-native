#include "core/M3uParser.h"

#include <QByteArray>
#include <QChar>
#include <QStringView>

namespace {

qsizetype findExtInfSeparatorComma(QStringView content) {
    bool inQuotes = false;
    qsizetype lastComma = -1;

    for (qsizetype i = 0; i < content.size(); ++i) {
        const QChar ch = content.at(i);
        if (ch == QLatin1Char('"')) {
            inQuotes = !inQuotes;
        } else if (ch == QLatin1Char(',')) {
            lastComma = i;
            if (!inQuotes) {
                return i;
            }
        }
    }

    return lastComma;
}

void parseExtInfAttributes(QStringView header, ChannelEntry& entry) {
    qsizetype i = 0;
    const qsizetype n = header.size();

    // Skip duration / prefix token (e.g. "-1" or "0") before attributes.
    while (i < n && header.at(i).isSpace()) {
        ++i;
    }
    while (i < n && !header.at(i).isSpace()) {
        // If there is already an '=' in the first token, don't skip it.
        if (header.at(i) == QLatin1Char('=')) {
            while (i > 0 && !header.at(i - 1).isSpace()) {
                --i;
            }
            break;
        }
        ++i;
    }

    while (i < n) {
        while (i < n && header.at(i).isSpace()) {
            ++i;
        }
        if (i >= n) {
            break;
        }

        const qsizetype keyStart = i;
        while (i < n && header.at(i) != QLatin1Char('=') && !header.at(i).isSpace()) {
            ++i;
        }
        if (i >= n || header.at(i) != QLatin1Char('=')) {
            while (i < n && !header.at(i).isSpace()) {
                ++i;
            }
            continue;
        }

        const QStringView key = header.mid(keyStart, i - keyStart).trimmed();
        ++i; // skip '='

        QStringView value;
        if (i < n && header.at(i) == QLatin1Char('"')) {
            ++i;
            const qsizetype valStart = i;
            while (i < n && header.at(i) != QLatin1Char('"')) {
                ++i;
            }
            value = header.mid(valStart, i - valStart);
            if (i < n && header.at(i) == QLatin1Char('"')) {
                ++i;
            }
        } else {
            const qsizetype valStart = i;
            while (i < n && !header.at(i).isSpace()) {
                ++i;
            }
            value = header.mid(valStart, i - valStart);
        }

        if (key.compare(QLatin1String("tvg-id"), Qt::CaseInsensitive) == 0) {
            entry.tvgId = value.toString();
        } else if (key.compare(QLatin1String("tvg-name"), Qt::CaseInsensitive) == 0) {
            entry.tvgName = value.toString();
        } else if (key.compare(QLatin1String("tvg-logo"), Qt::CaseInsensitive) == 0) {
            entry.tvgLogo = value.toString();
        } else if (key.compare(QLatin1String("group-title"), Qt::CaseInsensitive) == 0) {
            entry.group = value.toString();
        }
    }
}

bool hasSeasonEpisodePattern(QStringView text) {
    const qsizetype n = text.size();
    for (qsizetype i = 0; i + 3 < n; ++i) {
        const QChar c0 = text.at(i);
        if (c0 != QLatin1Char('s') && c0 != QLatin1Char('S')) {
            continue;
        }
        if (i > 0 && text.at(i - 1).isLetterOrNumber()) {
            continue;
        }

        qsizetype j = i + 1;
        int seasonDigits = 0;
        while (j < n && text.at(j).isDigit() && seasonDigits < 2) {
            ++j;
            ++seasonDigits;
        }
        if (seasonDigits == 0 || j >= n) {
            continue;
        }

        const QChar cE = text.at(j);
        if (cE != QLatin1Char('e') && cE != QLatin1Char('E')) {
            continue;
        }
        ++j;

        int epDigits = 0;
        while (j < n && text.at(j).isDigit() && epDigits < 3) {
            ++j;
            ++epDigits;
        }
        if (epDigits == 0) {
            continue;
        }
        if (j < n && text.at(j).isLetterOrNumber()) {
            continue;
        }

        return true;
    }
    return false;
}

} // namespace

M3uParseStats M3uParser::parse(QIODevice& device,
                               const EntryCallback& onEntry,
                               QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }

    M3uParseStats stats;
    if (!device.isOpen() || !device.isReadable()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Input device is not open or not readable");
        }
        return stats;
    }

    bool hasPending = false;
    bool aborted = false;
    ChannelEntry pending;

    while (!device.atEnd()) {
        const QByteArray rawLine = device.readLine();
        ++stats.linesRead;

        QString line = QString::fromUtf8(rawLine);
        if (stats.linesRead == 1 && line.startsWith(QChar(0xFEFF))) {
            line.remove(0, 1);
        }
        line = line.trimmed();

        if (line.isEmpty()) {
            continue;
        }

        if (line.startsWith(QLatin1Char('#'))) {
            if (line.startsWith(QLatin1String("#EXTINF:"), Qt::CaseInsensitive)) {
                if (hasPending) {
                    ++stats.skippedMalformed;
                    pending = ChannelEntry{};
                }
                hasPending = true;

                const QStringView rest = QStringView(line).mid(8);
                const qsizetype commaPos = findExtInfSeparatorComma(rest);
                if (commaPos >= 0) {
                    const QStringView header = rest.left(commaPos);
                    parseExtInfAttributes(header, pending);
                    pending.name = rest.mid(commaPos + 1).trimmed().toString();
                } else {
                    parseExtInfAttributes(rest, pending);
                }

                if (pending.name.isEmpty() && !pending.tvgName.isEmpty()) {
                    pending.name = pending.tvgName;
                }
            } else if (line.startsWith(QLatin1String("#EXTGRP:"), Qt::CaseInsensitive)) {
                if (hasPending && pending.group.isEmpty()) {
                    pending.group = line.mid(8).trimmed();
                }
            }
            continue;
        }

        if (hasPending && line.contains(QLatin1String("://"))) {
            pending.url = line;
            if (pending.name.isEmpty()) {
                pending.name = pending.url;
            }
            if (pending.group.isEmpty()) {
                pending.group = QStringLiteral("Uncategorized");
            }
            pending.mediaType = classifyMediaType(pending.url, pending.group, pending.name);
            ++stats.entriesParsed;
            hasPending = false;

            const bool shouldContinue = onEntry ? onEntry(std::move(pending)) : true;
            pending = ChannelEntry{};
            if (!shouldContinue) {
                aborted = true;
                break;
            }
        } else {
            ++stats.skippedMalformed;
            hasPending = false;
            pending = ChannelEntry{};
        }
    }

    if (!aborted && hasPending) {
        ++stats.skippedMalformed;
    }

    return stats;
}

MediaType M3uParser::classifyMediaType(const QString& url,
                                         const QString& group,
                                         const QString& name) {
    const QString lowerUrl = url.toLower();

    if (lowerUrl.contains(QLatin1String("/series/"))) {
        return MediaType::Series;
    }
    if (lowerUrl.contains(QLatin1String("/movie/")) || lowerUrl.contains(QLatin1String("/vod/"))) {
        return MediaType::Movie;
    }
    if (lowerUrl.contains(QLatin1String("/live/"))) {
        return MediaType::Live;
    }

    const qsizetype queryPos = lowerUrl.indexOf(QLatin1Char('?'));
    const QStringView pathPart =
        (queryPos >= 0) ? QStringView(lowerUrl).left(queryPos) : QStringView(lowerUrl);

    if (pathPart.endsWith(QLatin1String(".mp4")) || pathPart.endsWith(QLatin1String(".mkv")) ||
        pathPart.endsWith(QLatin1String(".avi")) || pathPart.endsWith(QLatin1String(".mov"))) {
        return MediaType::Movie;
    }

    const QString lowerGroup = group.toLower();
    if (lowerGroup.contains(QLatin1String("series")) ||
        lowerGroup.contains(QStringLiteral("séries")) || hasSeasonEpisodePattern(name)) {
        return MediaType::Series;
    }
    if (lowerGroup.contains(QLatin1String("vod")) ||
        lowerGroup.contains(QLatin1String("movie")) ||
        lowerGroup.contains(QLatin1String("film"))) {
        return MediaType::Movie;
    }

    return MediaType::Live;
}
