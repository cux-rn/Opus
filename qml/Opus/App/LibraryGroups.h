// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "LibraryModel.h" // complete type: moc needs it for the `library` property

#include <QtCore/QAbstractListModel>
#include <QtCore/QPointer>
#include <QtCore/QUrl>
#include <QtQml/qqmlregistration.h>

#include <vector>

namespace opus::ui {

/// Artists or albums of the library, for the grid pages (PRODUCT §3.6). Built from the library's
/// entries that match the current search; rebuilt only while `active`, so a page nobody looks
/// at costs nothing.
/// [thread: ui]
class LibraryGroups : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(opus::ui::LibraryModel* library READ library WRITE setLibrary NOTIFY libraryChanged)
    /// "artist" or "album".
    Q_PROPERTY(QString kind READ kind WRITE setKind NOTIFY kindChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    /// Sort mode: "name" (A-Z) or "count" (most songs first).
    Q_PROPERTY(QString sortBy READ sortBy WRITE setSortBy NOTIFY sortChanged)
    /// When true, restricts the grid to albums / artists loved by the user.
    Q_PROPERTY(bool lovedOnly READ lovedOnly WRITE setLovedOnly NOTIFY filterChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role {
        KeyRole = Qt::UserRole + 1,
        NameRole,
        NameFontRole,
        SubtitleRole, ///< The album's artist; empty for artists.
        SubtitleFontRole,
        SongCountRole,
        ArtworkRole,
    };

    explicit LibraryGroups(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] LibraryModel* library() const { return m_library; }
    void setLibrary(LibraryModel* library);
    [[nodiscard]] QString kind() const { return m_kind; }
    void setKind(const QString& kind);
    [[nodiscard]] bool active() const { return m_active; }
    void setActive(bool active);
    [[nodiscard]] QString sortBy() const { return m_sortBy; }
    void setSortBy(const QString& sortBy);
    [[nodiscard]] bool lovedOnly() const { return m_lovedOnly; }
    void setLovedOnly(bool lovedOnly);
    [[nodiscard]] int count() const { return static_cast<int>(m_groups.size()); }
    /// Returns a random visible group's key for one-click "Random Album / Artist" playback.
    Q_INVOKABLE [[nodiscard]] QString randomGroupKey() const;
    Q_INVOKABLE void refresh();

signals:
    void libraryChanged();
    void kindChanged();
    void activeChanged();
    void sortChanged();
    void filterChanged();
    void countChanged();

private:
    struct Group {
        QString key;
        QString name;
        QString subtitle;
        QUrl artwork;
        int songs = 0;
    };

    void markStale();
    void rebuild();

    QPointer<LibraryModel> m_library;
    QString m_kind = QStringLiteral("artist");
    QString m_sortBy = QStringLiteral("name");
    bool m_lovedOnly = false;
    bool m_active = false;
    bool m_stale = true;
    std::vector<Group> m_groups;
};

} // namespace opus::ui
