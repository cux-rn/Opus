// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/lyrics/Lyrics.h"

#include <QtCore/QAbstractListModel>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtCore/QVariantList>
#include <QtCore/QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace opus::ui {

/// Loads and exposes lyrics for the currently playing track (sidecar .lrc or embedded tags).
/// Disk and FFmpeg header reads run on a worker thread so the UI thread never blocks.
/// [thread: ui]
class LyricsModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString trackPath READ trackPath WRITE setTrackPath NOTIFY trackPathChanged)
    Q_PROPERTY(bool hasLyrics READ hasLyrics NOTIFY lyricsChanged)
    /// True when at least one lyric line currently has a bilingual translation.
    Q_PROPERTY(bool hasTranslation READ hasTranslation NOTIFY lyricsChanged)
    /// True while an on-demand online translation request is running.
    Q_PROPERTY(bool translating READ translating NOTIFY translationStatusChanged)
    /// Error message from the most recent online translation attempt, if any.
    Q_PROPERTY(QString translationError READ translationError NOTIFY translationStatusChanged)
    /// True when the loaded lyric file contains only instrumental placeholder notices
    /// (e.g. "纯音乐，请欣赏" / "Pure Music" / "Instrumental") and/or credit lines.
    Q_PROPERTY(bool instrumentalOnly READ instrumentalOnly NOTIFY lyricsChanged)
    Q_PROPERTY(bool synced READ synced NOTIFY lyricsChanged)
    Q_PROPERTY(bool wordSynced READ wordSynced NOTIFY lyricsChanged)
    Q_PROPERTY(int count READ count NOTIFY lyricsChanged)
    /// "lrc", "embedded", "inline" or "".
    Q_PROPERTY(QString source READ source NOTIFY lyricsChanged)
    /// True when the active track has a user-bound / online-cached custom lyric override in user.db.
    Q_PROPERTY(bool hasBoundLyrics READ hasBoundLyrics NOTIFY lyricsChanged)
    /// Per-track lyric sync offset in milliseconds (-10000..+10000, persisted in UserLibrary).
    Q_PROPERTY(int offsetMs READ offsetMs WRITE setOffsetMs NOTIFY offsetChanged)

public:
    enum Role {
        TextRole = Qt::UserRole + 1,
        TranslationRole,
        RomajiRole,
        RomajiSegmentsRole,
        TextFontRole,
        TranslationFontRole,
        StartSecondsRole,
        EndSecondsRole,
        IsInterludeRole,
        WordsRole,
    };

    explicit LyricsModel(QObject* parent = nullptr);
    ~LyricsModel() override;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QString trackPath() const { return m_trackPath; }
    void setTrackPath(const QString& path);

    [[nodiscard]] bool hasLyrics() const { return !m_lyrics.empty(); }
    [[nodiscard]] bool hasTranslation() const { return m_hasTranslation; }
    [[nodiscard]] bool translating() const { return m_translating; }
    [[nodiscard]] QString translationError() const { return m_translationError; }
    [[nodiscard]] bool instrumentalOnly() const { return m_instrumentalOnly; }
    [[nodiscard]] bool synced() const { return m_lyrics.synced; }
    [[nodiscard]] bool wordSynced() const { return m_lyrics.wordSynced; }
    [[nodiscard]] int count() const { return static_cast<int>(m_lyrics.lines.size()); }
    [[nodiscard]] QString source() const { return m_source; }
    [[nodiscard]] bool hasBoundLyrics() const;
    [[nodiscard]] int offsetMs() const { return m_offsetMs; }
    void setOffsetMs(int offsetMs);

    /// Index of the active line at `seconds` (with 120 ms lead + user offset), or -1.
    Q_INVOKABLE [[nodiscard]] int lineIndexAt(double seconds) const;
    /// Full line payload for `row` ({ text, translation, textFont, translationFont, startSeconds,
    /// endSeconds, isInterlude, words }), used by DesktopLyricsWindow.
    Q_INVOKABLE [[nodiscard]] QVariantMap lineAt(int row) const;
    /// Start time of `row` in seconds (adjusted for user offset, for click-to-seek).
    Q_INVOKABLE [[nodiscard]] double lineStartSeconds(int row) const;
    /// Steps the per-track lyric offset by `deltaMs` (e.g. -100 / +100 / -5000 / +5000).
    Q_INVOKABLE void adjustOffsetMs(int deltaMs);
    /// Aligns lyric row `row` to the current playback position (`playbackPositionSec`) in one click
    /// by computing `offsetMs = round((lineStartSec - playbackPositionSec) * 1000)`.
    Q_INVOKABLE bool alignLineToPosition(int row, double playbackPositionSec);
    /// Aligns the first actual vocal line (skipping interlude & credit header lines) to
    /// `playbackPositionSec`, ideal for DJ remixes or extended intros shifted by tens of seconds.
    Q_INVOKABLE bool alignFirstVocalLineToPosition(double playbackPositionSec);
    /// Binds a dropped external .lrc/.txt file to the current track and loads it immediately.
    Q_INVOKABLE bool bindLyricFile(const QUrl& fileUrl);
    /// Saves plugin/edited LRC text into Opus's own cache folder (never touches user's music folder),
    /// binds it to the current track in user.db, and loads it immediately.
    Q_INVOKABLE bool saveAndBindLyricsText(const QString& lrcText);
    /// Removes any user-bound / online-cached custom lyric override for the current track and reloads
    /// the original sidecar/embedded lyrics (if any).
    Q_INVOKABLE void clearBoundLyrics();
    /// Exports currently loaded lyrics back into editable UTF-8 LRC text for Lyrics Studio.
    Q_INVOKABLE [[nodiscard]] QString exportCurrentLrcText() const;
    /// Parses plain text or LRC into editable draft rows `{ text, timeMs }` for Tap-to-Sync Studio.
    Q_INVOKABLE [[nodiscard]] QVariantList parseStudioDraft(const QString& text) const;
    /// Formats draft rows `{ text, timeMs }` back into standard UTF-8 LRC text.
    Q_INVOKABLE [[nodiscard]] QString buildStudioLrc(const QVariantList& lines) const;
    /// Formats a position in seconds as `[MM:SS.xx]`.
    Q_INVOKABLE [[nodiscard]] QString formatTimestamp(double seconds) const;
    /// Copies exported LRC text to the system clipboard.
    Q_INVOKABLE void copyTextToClipboard(const QString& text) const;
    /// Parses inline LRC text directly (used by previews and tests).
    Q_INVOKABLE void loadLrcText(const QString& lrcText);
    /// On-demand async online translation for lyric lines missing a translation (or all lines when
    /// `forceOverwrite` is true). Respects the configured network proxy; zero background traffic.
    Q_INVOKABLE void translateCurrentLyrics(const QString& targetLang = QStringLiteral("zh-CN"),
                                            const QString& proxyUrl = {}, bool forceOverwrite = false);

signals:
    void trackPathChanged();
    void lyricsChanged();
    void offsetChanged();
    void diskLoadFinished(bool found);
    void translationStatusChanged();

private:
    void loadFromDisk(const QString& trackPath, const QString& customLrcPath);
    void applyLyrics(lyrics::Lyrics parsed, const QString& source);

    QString m_trackPath;
    lyrics::Lyrics m_lyrics;
    QString m_source;
    bool m_instrumentalOnly = false;
    bool m_hasTranslation = false;
    bool m_translating = false;
    QString m_translationError;
    int m_offsetMs = 0;
    std::shared_ptr<std::atomic_bool> m_alive = std::make_shared<std::atomic_bool>(true);
    std::shared_ptr<std::atomic<std::uint64_t>> m_genAtomic = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t m_generation = 0;
    std::uint64_t m_translateGen = 0;
    mutable std::vector<std::optional<QVariantMap>> m_lineCache;
};

} // namespace opus::ui
