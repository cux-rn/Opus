// SPDX-License-Identifier: GPL-3.0-or-later
#include "LibraryGroups.h"

#include "Fonts.h"
#include "LibraryModel.h"
#include "UserLibrary.h"

#include <QtCore/QCollator>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QRandomGenerator>

#include <algorithm>

namespace opus::ui {

LibraryGroups::LibraryGroups(QObject* parent)
    : QAbstractListModel(parent) {}

int LibraryGroups::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant LibraryGroups::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= count()) {
        return {};
    }
    const Group& g = m_groups[static_cast<std::size_t>(index.row())];
    switch (role) {
    case KeyRole:
        return g.key;
    case NameRole:
        return g.name;
    case NameFontRole:
        return design::Fonts::familyForText(g.name);
    case SubtitleRole:
        return g.subtitle;
    case SubtitleFontRole:
        return design::Fonts::familyForText(g.subtitle);
    case SongCountRole:
        return g.songs;
    case ArtworkRole:
        return g.artwork;
    default:
        return {};
    }
}

QHash<int, QByteArray> LibraryGroups::roleNames() const {
    // "albumArtist" rather than "subtitle": a role named like a GridTile property would shadow it.
    return {{KeyRole, "key"},
            {NameRole, "name"},
            {NameFontRole, "nameFont"},
            {SubtitleRole, "albumArtist"},
            {SubtitleFontRole, "albumArtistFont"},
            {SongCountRole, "songCount"},
            {ArtworkRole, "artwork"}};
}

void LibraryGroups::setLibrary(LibraryModel* library) {
    if (library == m_library) {
        return;
    }
    if (m_library) {
        disconnect(m_library, nullptr, this, nullptr);
    }
    m_library = library;
    if (m_library) {
        connect(m_library, &LibraryModel::entriesChanged, this, &LibraryGroups::markStale);
        connect(m_library, &LibraryModel::filterChanged, this, &LibraryGroups::markStale);
    }
    emit libraryChanged();
    markStale();
}

void LibraryGroups::setKind(const QString& kind) {
    if (kind == m_kind) {
        return;
    }
    m_kind = kind;
    emit kindChanged();
    markStale();
}

void LibraryGroups::setActive(bool active) {
    if (active == m_active) {
        return;
    }
    m_active = active;
    emit activeChanged();
    if (m_active && m_stale) {
        rebuild();
    }
}

void LibraryGroups::setSortBy(const QString& sortBy) {
    const QString norm =
        (sortBy == QLatin1String("count")) ? QStringLiteral("count") : QStringLiteral("name");
    if (norm == m_sortBy) {
        return;
    }
    m_sortBy = norm;
    emit sortChanged();
    markStale();
}

void LibraryGroups::setLovedOnly(bool lovedOnly) {
    if (lovedOnly == m_lovedOnly) {
        return;
    }
    m_lovedOnly = lovedOnly;
    emit filterChanged();
    markStale();
}

QString LibraryGroups::randomGroupKey() const {
    if (m_groups.empty()) {
        return {};
    }
    const std::size_t idx =
        static_cast<std::size_t>(QRandomGenerator::global()->bounded(static_cast<quint32>(m_groups.size())));
    return m_groups[idx].key;
}

void LibraryGroups::refresh() {
    markStale();
}

void LibraryGroups::markStale() {
    m_stale = true;
    if (m_active) {
        rebuild();
    }
}

void LibraryGroups::rebuild() {
    m_stale = false;
    std::vector<Group> groups;
    if (m_library) {
        QHash<QString, std::size_t> byKey;
        const bool isAlbum = m_kind == QStringLiteral("album");
        const bool isFolder = m_kind == QStringLiteral("folder");
        for (const LibraryModel::Entry& entry : m_library->entries()) {
            if (!m_library->matchesFilter(entry)) {
                continue;
            }
            if (isFolder) {
                const QString key = LibraryModel::groupKey(entry, m_kind);
                if (key.isEmpty()) {
                    continue;
                }
                auto it = byKey.find(key);
                if (it == byKey.end()) {
                    it = byKey.insert(key, groups.size());
                    if (entry.source == QLatin1String("lazer")) {
                        QDir rootDir(entry.parentDir.trimmed());
                        // <lazerRoot>/files/<h0>/<h01> -> climb 3 levels to <lazerRoot>
                        rootDir.cdUp();
                        rootDir.cdUp();
                        rootDir.cdUp();
                        groups.push_back({key,
                                          QStringLiteral("osu! lazer"),
                                          QDir::toNativeSeparators(rootDir.absolutePath()),
                                          {},
                                          0});
                    } else {
                        const QString rawDir = entry.parentDir.trimmed().isEmpty()
                                                   ? QFileInfo(entry.path).absolutePath()
                                                   : entry.parentDir.trimmed();
                        const QDir dir(rawDir);
                        const QString leaf = dir.dirName().isEmpty() ? rawDir : dir.dirName();
                        groups.push_back({key, leaf, QDir::toNativeSeparators(rawDir), {}, 0});
                    }
                }
                Group& group = groups[it.value()];
                ++group.songs;
                if (group.artwork.isEmpty() && !entry.artwork.isEmpty()) {
                    group.artwork = LibraryModel::artworkUrl(entry);
                }
            } else if (isAlbum) {
                const QString key = LibraryModel::groupKey(entry, m_kind);
                if (key.isEmpty()) {
                    continue;
                }
                auto it = byKey.find(key);
                if (it == byKey.end()) {
                    it = byKey.insert(key, groups.size());
                    groups.push_back({key, entry.album.trimmed(), entry.artist.trimmed(), {}, 0});
                } else {
                    Group& existing = groups[it.value()];
                    const QString a = entry.artist.trimmed();
                    if (!a.isEmpty() && !existing.subtitle.isEmpty() &&
                        existing.subtitle.compare(a, Qt::CaseInsensitive) != 0) {
                        existing.subtitle = QStringLiteral("Various Artists");
                    }
                }
                Group& group = groups[it.value()];
                ++group.songs;
                if (group.artwork.isEmpty() && !entry.artwork.isEmpty()) {
                    group.artwork = LibraryModel::artworkUrl(entry);
                }
            } else {
                const QStringList artists = LibraryModel::artistNames(entry);
                for (const QString& artistName : artists) {
                    const QString key = artistName.toCaseFolded();
                    auto it = byKey.find(key);
                    if (it == byKey.end()) {
                        it = byKey.insert(key, groups.size());
                        groups.push_back({key, artistName, QString(), {}, 0});
                    }
                    Group& group = groups[it.value()];
                    ++group.songs;
                    if (group.artwork.isEmpty() && !entry.artwork.isEmpty()) {
                        group.artwork = LibraryModel::artworkUrl(entry);
                    }
                }
            }
        }
    }
    if (m_lovedOnly && (m_kind == QLatin1String("album") || m_kind == QLatin1String("artist"))) {
        std::erase_if(groups, [&](const Group& g) { return !UserLibrary::groupIsLoved(m_kind, g.key); });
    }
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    if (m_sortBy == QLatin1String("count")) {
        std::sort(groups.begin(), groups.end(), [&](const Group& a, const Group& b) {
            if (a.songs != b.songs) {
                return a.songs > b.songs;
            }
            return collator.compare(a.name, b.name) < 0;
        });
    } else {
        std::sort(groups.begin(), groups.end(),
                  [&](const Group& a, const Group& b) { return collator.compare(a.name, b.name) < 0; });
    }
    beginResetModel();
    m_groups = std::move(groups);
    endResetModel();
    emit countChanged();
}

} // namespace opus::ui
