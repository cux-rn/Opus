// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QHash>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtNetwork/QNetworkAccessManager>
#include <QtQml/qqmlregistration.h>

#include <optional>
#include <vector>

namespace opus::ui {

/// Plugin sources and installing plugins from them (ADR-0005, docs/PLUGIN_DEVELOPMENT.md §4).
///
/// A source is an `index.json` listing plugins and their files with SHA-256 sums. The official
/// source (the project's opus-plugins repository, open and official APIs only) is built in and
/// cannot be removed; the user may add other sources, which Opus does not review. Nothing is
/// fetched until the user opens the store or presses Refresh.
///
/// Only JavaScript plugins install this way (manifest, scripts, text and images): native container
/// DLLs never come from the internet. Every file is checked against its SHA-256 before the plugin
/// folder is replaced; the plugin's own `storage.json` (its settings, e.g. API keys) survives
/// updates. An update that asks for new permissions leaves the plugin disabled until the user
/// enables it again (signal `installed`).
/// [thread: ui]
class PluginCatalog : public QObject { // not final: QML registration derives from it
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// Index URLs: the official one first, then the user's.
    Q_PROPERTY(QStringList sources READ sources NOTIFY sourcesChanged)
    /// Plugins on offer: { id, name, version, description, author, homepage, permissions,
    /// sourceUrl, sourceName, official, installedVersion, state: "install" | "update" | "installed" }.
    Q_PROPERTY(QVariantList available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    /// The last problem (a source that failed, an install that was refused), or empty.
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
    struct File {
        QString path;
        QUrl url;
        QByteArray sha256; ///< lower-case hex
    };
    struct Entry {
        QString id;
        QString name;
        QString version;
        QString description;
        QString author;
        QString homepage;
        QStringList permissions;
        std::vector<File> files;
    };
    struct Index {
        QString name;
        std::vector<Entry> plugins;
    };

    static constexpr auto kOfficialSource =
        "https://raw.githubusercontent.com/cux-rn/opus-plugins/main/index.json";

    explicit PluginCatalog(QObject* parent = nullptr);

    /// Parses and checks an index; on failure returns nullopt and says why in `error`. Entries that
    /// break a rule (bad id or version, a path outside the plugin folder, a file type that is not
    /// allowed, a native plugin, no manifest) are refused as a whole.
    [[nodiscard]] static std::optional<Index> parseIndex(const QByteArray& json, QString* error);
    /// Whether `url` may serve an index or a plugin file: https, or http to this computer (tests).
    [[nodiscard]] static bool isAllowedUrl(const QUrl& url);

    [[nodiscard]] QStringList sources() const;
    [[nodiscard]] QVariantList available() const { return m_available; }
    [[nodiscard]] bool busy() const { return m_pending > 0; }
    [[nodiscard]] QString status() const { return m_status; }

    /// Fetches every source again.
    Q_INVOKABLE void refresh();
    /// Adds a source (an https URL of an index.json) and fetches it; false if the URL is not usable.
    Q_INVOKABLE bool addSource(const QString& url);
    Q_INVOKABLE void removeSource(const QString& url);
    /// Downloads, checks and installs plugin `id` from `sourceUrl` (replacing an installed copy).
    Q_INVOKABLE void install(const QString& sourceUrl, const QString& id);

    /// Tests: use `url` instead of the official source.
    void setOfficialSourceForTests(const QUrl& url) { m_official = url; }

signals:
    void sourcesChanged();
    void availableChanged();
    void busyChanged();
    void statusChanged();
    /// A plugin was installed or updated. `needsApproval`: it asks for permissions the installed
    /// copy did not have, so it must stay disabled until the user enables it.
    void installed(const QString& id, bool needsApproval);

private:
    void fetchSource(const QString& url);
    void rebuildAvailable();
    void finishInstall(const QString& sourceUrl, const Entry& entry, const QHash<QString, QByteArray>& files);
    void setStatus(const QString& status);
    void beginWork();
    void endWork();
    [[nodiscard]] QStringList userSources() const;

    QNetworkAccessManager m_network;
    QUrl m_official{QString::fromLatin1(kOfficialSource)};
    QHash<QString, Index> m_indexes; ///< by source URL
    QVariantList m_available;
    QString m_status;
    int m_pending = 0;
};

} // namespace opus::ui
