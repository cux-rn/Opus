// SPDX-License-Identifier: GPL-3.0-or-later
#include "LyricsModel.h"

#include "Fonts.h"
#include "UserLibrary.h"
#include "opus/audio/Tags.h"
#include "opus/lyrics/JapaneseRomaji.h"
#include "opus/lyrics/LrcFormatter.h"
#include "opus/lyrics/LrcParser.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QStandardPaths>
#include <QtCore/QThreadPool>
#include <QtCore/QVariantMap>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <filesystem>

namespace opus::ui {

namespace {

constexpr double kLyricLeadSeconds = 0.12; // DESIGN_SYSTEM §9.3

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

} // namespace

LyricsModel::LyricsModel(QObject* parent)
    : QAbstractListModel(parent) {}

LyricsModel::~LyricsModel() {
    m_alive->store(false, std::memory_order_release);
    m_genAtomic->store(++m_generation, std::memory_order_release);
}

int LyricsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : count();
}

QVariant LyricsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= count()) {
        return {};
    }
    const lyrics::LyricLine& line = m_lyrics.lines[static_cast<std::size_t>(index.row())];
    switch (role) {
    case TextRole:
        return fromUtf8(line.text);
    case TranslationRole:
        return fromUtf8(line.translation);
    case RomajiRole:
        return fromUtf8(line.romaji);
    case RomajiSegmentsRole: {
        QVariantList segs;
        segs.reserve(static_cast<qsizetype>(line.romajiSegments.size()));
        for (const lyrics::RubySegment& s : line.romajiSegments) {
            segs.append(QVariantMap{{QStringLiteral("text"), fromUtf8(s.text)},
                                    {QStringLiteral("romaji"), fromUtf8(s.romaji)}});
        }
        return segs;
    }
    case TextFontRole:
        return design::Fonts::familyForText(fromUtf8(line.text));
    case TranslationFontRole:
        return design::Fonts::familyForText(fromUtf8(line.translation));
    case StartSecondsRole:
        return static_cast<double>(line.startMs) / 1000.0;
    case EndSecondsRole:
        return static_cast<double>(line.endMs) / 1000.0;
    case IsInterludeRole:
        return line.isInterlude;
    case WordsRole: {
        QVariantList words;
        words.reserve(static_cast<qsizetype>(line.words.size()));
        for (const lyrics::LyricWord& w : line.words) {
            words.append(
                QVariantMap{{QStringLiteral("text"), fromUtf8(w.text)},
                            {QStringLiteral("startSeconds"), static_cast<double>(w.startMs) / 1000.0},
                            {QStringLiteral("endSeconds"), static_cast<double>(w.endMs) / 1000.0}});
        }
        return words;
    }
    default:
        return {};
    }
}

QHash<int, QByteArray> LyricsModel::roleNames() const {
    return {{TextRole, "text"},
            {TranslationRole, "translation"},
            {RomajiRole, "romaji"},
            {RomajiSegmentsRole, "romajiSegments"},
            {TextFontRole, "textFont"},
            {TranslationFontRole, "translationFont"},
            {StartSecondsRole, "startSeconds"},
            {EndSecondsRole, "endSeconds"},
            {IsInterludeRole, "isInterlude"},
            {WordsRole, "words"}};
}

void LyricsModel::setTrackPath(const QString& path) {
    if (path == m_trackPath) {
        return;
    }
    m_trackPath = path;
    emit trackPathChanged();

    const int savedOffset = path.isEmpty() ? 0 : UserLibrary::trackLyricOffsetMs(path);
    if (savedOffset != m_offsetMs) {
        m_offsetMs = savedOffset;
        emit offsetChanged();
    }

    applyLyrics({}, {});
    if (path.isEmpty()) {
        m_genAtomic->store(++m_generation, std::memory_order_release);
        return;
    }
    loadFromDisk(path, UserLibrary::trackCustomLyricPath(path));
}

void LyricsModel::loadFromDisk(const QString& trackPath, const QString& customLrcPath) {
    const std::uint64_t generation = ++m_generation;
    m_genAtomic->store(generation, std::memory_order_release);
    const std::filesystem::path fsPath(trackPath.toStdWString());
    const std::filesystem::path customPath = customLrcPath.isEmpty()
                                                 ? std::filesystem::path()
                                                 : std::filesystem::path(customLrcPath.toStdWString());

    auto alive = m_alive;
    auto genAtomic = m_genAtomic;
    LyricsModel* rawSelf = this;
    QThreadPool::globalInstance()->start([rawSelf, alive, genAtomic, fsPath, customPath, generation] {
        if (!alive->load(std::memory_order_acquire) ||
            genAtomic->load(std::memory_order_acquire) != generation) {
            return;
        }
        lyrics::Lyrics parsed;
        QString source;
        if (!customPath.empty()) {
            if (auto custom = lyrics::loadLyricsFile(customPath); custom && !custom->empty()) {
                parsed = std::move(*custom);
                source = QStringLiteral("custom");
            }
        }
        if (parsed.empty()) {
            if (auto sidecar = lyrics::loadSidecarLyrics(fsPath); sidecar && !sidecar->empty()) {
                parsed = std::move(*sidecar);
                source = QStringLiteral("lrc");
            } else if (auto embedded = audio::readEmbeddedLyrics(fsPath); embedded && !embedded->empty()) {
                parsed = lyrics::parseLyrics(*embedded);
                if (!parsed.empty()) {
                    source = QStringLiteral("embedded");
                }
            }
        }
        if (!alive->load(std::memory_order_acquire) ||
            genAtomic->load(std::memory_order_acquire) != generation) {
            return;
        }
        if (!parsed.empty()) {
            lyrics::populateJapaneseRomaji(parsed);
        }
        if (!alive->load(std::memory_order_acquire) ||
            genAtomic->load(std::memory_order_acquire) != generation) {
            return;
        }
        QMetaObject::invokeMethod(
            rawSelf,
            [rawSelf, alive, generation, parsed = std::move(parsed), source]() mutable {
                if (!alive->load(std::memory_order_acquire) || generation != rawSelf->m_generation) {
                    return;
                }
                const bool found = !parsed.empty();
                rawSelf->applyLyrics(std::move(parsed), source);
                emit rawSelf->diskLoadFinished(found);
            },
            Qt::QueuedConnection);
    });
}

void LyricsModel::setOffsetMs(int offsetMs) {
    offsetMs = std::clamp(offsetMs, -300000, 300000);
    if (offsetMs == m_offsetMs) {
        return;
    }
    m_offsetMs = offsetMs;
    if (!m_trackPath.isEmpty()) {
        UserLibrary::setTrackLyricOffsetMs(m_trackPath, offsetMs);
    }
    emit offsetChanged();
}

void LyricsModel::adjustOffsetMs(int deltaMs) {
    setOffsetMs(m_offsetMs + deltaMs);
}

bool LyricsModel::alignLineToPosition(int row, double playbackPositionSec) {
    if (!m_lyrics.synced || row < 0 || row >= count() || !std::isfinite(playbackPositionSec) ||
        playbackPositionSec < 0.0) {
        return false;
    }
    const double rawStartSec =
        static_cast<double>(m_lyrics.lines[static_cast<std::size_t>(row)].startMs) / 1000.0;
    const int targetOffsetMs = static_cast<int>(std::llround((rawStartSec - playbackPositionSec) * 1000.0));
    setOffsetMs(targetOffsetMs);
    return true;
}

bool LyricsModel::alignFirstVocalLineToPosition(double playbackPositionSec) {
    if (!m_lyrics.synced || m_lyrics.empty()) {
        return false;
    }
    auto isCreditHeader = [](const QString& raw) {
        const QString t = raw.trimmed();
        if (t.isEmpty()) {
            return true;
        }
        static const QStringList kPrefixes = {
            QStringLiteral("作词"),   QStringLiteral("作詞"),   QStringLiteral("作曲"),
            QStringLiteral("编曲"),   QStringLiteral("編曲"),   QStringLiteral("词"),
            QStringLiteral("曲"),     QStringLiteral("演唱"),   QStringLiteral("原唱"),
            QStringLiteral("歌手"),   QStringLiteral("制作"),   QStringLiteral("製作"),
            QStringLiteral("混音"),   QStringLiteral("母带"),   QStringLiteral("和声"),
            QStringLiteral("监制"),   QStringLiteral("出品"),   QStringLiteral("录音"),
            QStringLiteral("吉他"),   QStringLiteral("贝斯"),   QStringLiteral("鼓"),
            QStringLiteral("词曲"),   QStringLiteral("Lyrics"), QStringLiteral("Composed"),
            QStringLiteral("Music"),  QStringLiteral("Arrange"), QStringLiteral("Producer"),
            QStringLiteral("Vocal"),  QStringLiteral("Mix"),
        };
        for (const QString& p : kPrefixes) {
            if (t.startsWith(p, Qt::CaseInsensitive) && t.size() > p.size()) {
                const QChar sep = t.at(p.size());
                if (sep == QLatin1Char(':') || sep == QChar(0xFF1A) || sep == QLatin1Char(' ') ||
                    sep == QLatin1Char('/') || sep == QLatin1Char('-')) {
                    return true;
                }
            }
        }
        return false;
    };

    int fallbackRow = -1;
    for (int i = 0; i < count(); ++i) {
        const auto& line = m_lyrics.lines[static_cast<std::size_t>(i)];
        if (line.isInterlude || line.text.empty()) {
            continue;
        }
        if (fallbackRow < 0) {
            fallbackRow = i;
        }
        const QString txt = fromUtf8(line.text);
        if (!isCreditHeader(txt)) {
            return alignLineToPosition(i, playbackPositionSec);
        }
    }
    return fallbackRow >= 0 && alignLineToPosition(fallbackRow, playbackPositionSec);
}

bool LyricsModel::bindLyricFile(const QUrl& fileUrl) {
    if (m_trackPath.isEmpty() || !fileUrl.isLocalFile()) {
        return false;
    }
    const QString localPath = fileUrl.toLocalFile();
    const QFileInfo info(localPath);
    const QString ext = info.suffix().toLower();
    if (!info.isFile() || (ext != QStringLiteral("lrc") && ext != QStringLiteral("ttml") &&
                           ext != QStringLiteral("yrc") && ext != QStringLiteral("txt"))) {
        return false;
    }
    UserLibrary::setTrackCustomLyricPath(m_trackPath, localPath);
    loadFromDisk(m_trackPath, localPath);
    return true;
}

bool LyricsModel::saveAndBindLyricsText(const QString& lrcText) {
    const QString trimmed = lrcText.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }
    if (m_trackPath.isEmpty()) {
        loadLrcText(trimmed);
        return hasLyrics();
    }
    const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    const QString cacheDir = QDir(base).filePath(QStringLiteral("lyrics"));
    if (!QDir().mkpath(cacheDir)) {
        return false;
    }
    const QString hash =
        QString::fromLatin1(
            QCryptographicHash::hash(m_trackPath.toUtf8(), QCryptographicHash::Sha256).toHex())
            .left(24);
    const QString filePath = QDir(cacheDir).filePath(hash + QStringLiteral(".lrc"));
    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(trimmed.toUtf8());
    f.close();

    m_genAtomic->store(++m_generation, std::memory_order_release);
    UserLibrary::setTrackCustomLyricPath(m_trackPath, filePath);
    const QByteArray utf8 = trimmed.toUtf8();
    lyrics::Lyrics parsed =
        lyrics::parseLyrics(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
    lyrics::populateJapaneseRomaji(parsed);
    applyLyrics(std::move(parsed), QStringLiteral("plugin"));
    return hasLyrics();
}

bool LyricsModel::hasBoundLyrics() const {
    return !m_trackPath.isEmpty() && !UserLibrary::trackCustomLyricPath(m_trackPath).isEmpty();
}

void LyricsModel::clearBoundLyrics() {
    if (m_trackPath.isEmpty()) {
        return;
    }
    UserLibrary::setTrackCustomLyricPath(m_trackPath, {});
    applyLyrics({}, {});
    loadFromDisk(m_trackPath, {});
}

QString LyricsModel::exportCurrentLrcText() const {
    return fromUtf8(lyrics::serializeLrc(m_lyrics));
}

QVariantList LyricsModel::parseStudioDraft(const QString& text) const {
    const QByteArray utf8 = text.toUtf8();
    const auto draft =
        lyrics::parseDraftLines(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
    QVariantList out;
    out.reserve(static_cast<qsizetype>(draft.size()));
    for (const lyrics::DraftLyricLine& line : draft) {
        out.append(QVariantMap{{QStringLiteral("text"), fromUtf8(line.text)},
                               {QStringLiteral("timeMs"), static_cast<qint64>(line.timeMs)}});
    }
    return out;
}

QString LyricsModel::buildStudioLrc(const QVariantList& lines) const {
    std::vector<lyrics::DraftLyricLine> draft;
    draft.reserve(static_cast<std::size_t>(lines.size()));
    for (const QVariant& item : lines) {
        const QVariantMap map = item.toMap();
        const QByteArray t = map.value(QStringLiteral("text")).toString().toUtf8();
        const qint64 ms = map.value(QStringLiteral("timeMs"), -1).toLongLong();
        draft.push_back({std::string(t.constData(), static_cast<std::size_t>(t.size())), ms});
    }
    return fromUtf8(lyrics::formatDraftLines(draft));
}

QString LyricsModel::formatTimestamp(double seconds) const {
    if (seconds < 0.0) {
        return QStringLiteral("--:--.--");
    }
    return fromUtf8(lyrics::formatLrcTimestamp(static_cast<std::int64_t>(seconds * 1000.0)));
}

void LyricsModel::copyTextToClipboard(const QString& text) const {
    if (QClipboard* cb = QGuiApplication::clipboard()) {
        cb->setText(text);
    }
}

int LyricsModel::lineIndexAt(double seconds) const {
    return m_lyrics.lineIndexAt(seconds + static_cast<double>(m_offsetMs) / 1000.0, kLyricLeadSeconds);
}

QVariantMap LyricsModel::lineAt(int row) const {
    if (row < 0 || row >= count()) {
        return {};
    }
    const auto idx = static_cast<std::size_t>(row);
    if (idx < m_lineCache.size() && m_lineCache[idx].has_value()) {
        return *m_lineCache[idx];
    }
    const lyrics::LyricLine& line = m_lyrics.lines[idx];
    const QString text = fromUtf8(line.text);
    const QString translation = fromUtf8(line.translation);
    QVariantList words;
    words.reserve(static_cast<qsizetype>(line.words.size()));
    for (const lyrics::LyricWord& w : line.words) {
        words.append(QVariantMap{{QStringLiteral("text"), fromUtf8(w.text)},
                                 {QStringLiteral("startSeconds"), static_cast<double>(w.startMs) / 1000.0},
                                 {QStringLiteral("endSeconds"), static_cast<double>(w.endMs) / 1000.0}});
    }
    QVariantList segs;
    segs.reserve(static_cast<qsizetype>(line.romajiSegments.size()));
    for (const lyrics::RubySegment& s : line.romajiSegments) {
        segs.append(QVariantMap{{QStringLiteral("text"), fromUtf8(s.text)},
                                {QStringLiteral("romaji"), fromUtf8(s.romaji)}});
    }
    QVariantMap built{{QStringLiteral("text"), text},
                      {QStringLiteral("translation"), translation},
                      {QStringLiteral("romaji"), fromUtf8(line.romaji)},
                      {QStringLiteral("romajiSegments"), segs},
                      {QStringLiteral("textFont"), design::Fonts::familyForText(text)},
                      {QStringLiteral("translationFont"), design::Fonts::familyForText(translation)},
                      {QStringLiteral("startSeconds"), static_cast<double>(line.startMs) / 1000.0},
                      {QStringLiteral("endSeconds"), static_cast<double>(line.endMs) / 1000.0},
                      {QStringLiteral("isInterlude"), line.isInterlude},
                      {QStringLiteral("words"), words}};
    if (idx < m_lineCache.size()) {
        m_lineCache[idx] = built;
    }
    return built;
}

double LyricsModel::lineStartSeconds(int row) const {
    if (row < 0 || row >= count()) {
        return 0.0;
    }
    const double raw = static_cast<double>(m_lyrics.lines[static_cast<std::size_t>(row)].startMs) / 1000.0;
    return std::max(0.0, raw - static_cast<double>(m_offsetMs) / 1000.0);
}

void LyricsModel::loadLrcText(const QString& lrcText) {
    m_genAtomic->store(++m_generation, std::memory_order_release);
    const QByteArray utf8 = lrcText.toUtf8();
    lyrics::Lyrics parsed =
        lyrics::parseLyrics(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
    lyrics::populateJapaneseRomaji(parsed);
    applyLyrics(std::move(parsed), QStringLiteral("inline"));
}

namespace {

bool isInstrumentalPlaceholderLine(const QString& raw) {
    const QString t = raw.trimmed();
    if (t.isEmpty()) {
        return true;
    }
    const QString low = t.toLower();
    static const QStringList kMarkers = {
        QStringLiteral("纯音乐"),       QStringLiteral("純音樂"),       QStringLiteral("请欣赏"),
        QStringLiteral("请您欣赏"),     QStringLiteral("没有填词"),     QStringLiteral("无歌词"),
        QStringLiteral("無歌詞"),       QStringLiteral("暂无歌词"),     QStringLiteral("pure music"),
        QStringLiteral("instrumental"), QStringLiteral("no lyrics"),    QStringLiteral("off vocal"),
        QStringLiteral("インスト"),     QStringLiteral("オフボーカル"), QStringLiteral("演奏のみ"),
    };
    for (const QString& m : kMarkers) {
        if (low.contains(m)) {
            return true;
        }
    }
    return false;
}

bool isMetadataCreditLine(const QString& raw) {
    const QString t = raw.trimmed();
    if (t.isEmpty()) {
        return true;
    }
    // NetEase JSON credit header lines (e.g. `{"t":0,"c":[{"tx":"作曲: "},{"tx":"Yooh"}]}`)
    if (t.startsWith(QLatin1String("{\"")) && t.endsWith(QLatin1Char('}'))) {
        return true;
    }
    const QString low = t.toLower();
    static const QStringList kPrefixes = {
        QStringLiteral("作词"),        QStringLiteral("作詞"),        QStringLiteral("作曲"),
        QStringLiteral("编曲"),        QStringLiteral("編曲"),        QStringLiteral("制作人"),
        QStringLiteral("混音"),        QStringLiteral("演唱"),        QStringLiteral("歌手"),
        QStringLiteral("词："),        QStringLiteral("曲："),        QStringLiteral("词:"),
        QStringLiteral("曲:"),         QStringLiteral("lyricist"),    QStringLiteral("composer"),
        QStringLiteral("arranger"),    QStringLiteral("composed by"), QStringLiteral("written by"),
        QStringLiteral("produced by"), QStringLiteral("artist:"),     QStringLiteral("title:"),
    };
    for (const QString& p : kPrefixes) {
        if (low.startsWith(p)) {
            return true;
        }
    }
    return false;
}

bool detectInstrumentalOnly(const lyrics::Lyrics& lyr) {
    if (lyr.empty()) {
        return false;
    }
    bool sawInstrumental = false;
    int realVocalLines = 0;
    for (const lyrics::LyricLine& line : lyr.lines) {
        if (line.isInterlude) {
            continue;
        }
        const QString txt =
            QString::fromUtf8(line.text.data(), static_cast<qsizetype>(line.text.size())).trimmed();
        if (txt.isEmpty()) {
            continue;
        }
        if (isInstrumentalPlaceholderLine(txt)) {
            sawInstrumental = true;
            continue;
        }
        if (isMetadataCreditLine(txt)) {
            continue;
        }
        ++realVocalLines;
        if (realVocalLines > 0) {
            return false;
        }
    }
    return sawInstrumental && realVocalLines == 0;
}

} // namespace

void LyricsModel::applyLyrics(lyrics::Lyrics parsed, const QString& source) {
    beginResetModel();
    m_lyrics = std::move(parsed);
    m_lineCache.assign(m_lyrics.lines.size(), std::nullopt);
    m_source = m_lyrics.empty() ? QString() : source;
    m_instrumentalOnly = detectInstrumentalOnly(m_lyrics);
    endResetModel();
    emit lyricsChanged();
}

} // namespace opus::ui
