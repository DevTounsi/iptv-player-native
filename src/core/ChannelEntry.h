#pragma once

#include <QString>

/**
 * @brief Category inferred for a playlist entry.
 */
enum class MediaType : int {
    Live = 0,
    Movie = 1,
    Series = 2,
};

/**
 * @brief Single parsed entry from an M3U / M3U Plus playlist.
 */
struct ChannelEntry {
    QString name;
    QString url;
    QString group;
    QString tvgId;
    QString tvgName;
    QString tvgLogo;
    MediaType mediaType = MediaType::Live;
};
