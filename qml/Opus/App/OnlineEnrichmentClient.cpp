// SPDX-License-Identifier: GPL-3.0-or-later
#include "OnlineEnrichmentClient.h"

#include "AppSettings.h"
#include "LibraryModel.h"
#include "LyricsModel.h"
#include "PlaybackController.h"
#include "PluginManager.h"
#include "UserLibrary.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtGui/QImage>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <cmath>
#include <memory>

namespace opus::ui {

namespace {

constexpr int kRequestTimeoutMs = 10000;
constexpr qint64 kMaxImageDownloadBytes = 12 * 1024 * 1024;
constexpr int kMaxCachedCoverEdge = 1000;
constexpr int kMaxCachedPortraitEdge = 640;

QByteArray userAgentHeader() {
    return QByteArrayLiteral("Opus/0.1 (https://github.com/cux-rn/Opus)");
}

QNetworkRequest makeJsonRequest(const QUrl& url) {
    QNetworkRequest req{url};
    req.setRawHeader("Accept", QByteArrayLiteral("application/json"));
    req.setRawHeader("User-Agent", userAgentHeader());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kRequestTimeoutMs);
    return req;
}

QNetworkRequest makeImageRequest(const QUrl& url) {
    QNetworkRequest req{url};
    req.setRawHeader("Accept", QByteArrayLiteral("image/*"));
    req.setRawHeader("User-Agent", userAgentHeader());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kRequestTimeoutMs);
    return req;
}

QString escapeLucenePhrase(QString value) {
    value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    value.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return value.trimmed();
}

QString formatArtistCredit(const QJsonArray& credits) {
    QString out;
    for (const QJsonValue& v : credits) {
        const QJsonObject obj = v.toObject();
        QString name = obj.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            name = obj.value(QStringLiteral("artist")).toObject().value(QStringLiteral("name")).toString();
        }
        out.append(name);
        out.append(obj.value(QStringLiteral("joinphrase")).toString());
    }
    return out.trimmed();
}

QString buildLyricsPreview(const QString& rawLyrics) {
    static const QRegularExpression kTimeTag(QStringLiteral(R"(\[\d{1,3}:\d{2}(?:[.:]\d{1,3})?\]|<[^>]+>)"));
    static const QRegularExpression kMetaTag(QStringLiteral(R"(^\[[a-zA-Z]+:.*\]$)"));
    const QStringList lines = rawLyrics.split(QLatin1Char('\n'));
    QStringList preview;
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || kMetaTag.match(line).hasMatch()) {
            continue;
        }
        line.remove(kTimeTag);
        line = line.trimmed();
        if (!line.isEmpty()) {
            preview.append(line);
            if (preview.size() >= 3) {
                break;
            }
        }
    }
    return preview.join(QStringLiteral(" / "));
}

QString normalizeCompare(QString text) {
    static const QRegularExpression kNonWord(QStringLiteral(R"([^\p{L}\p{N}]+)"));
    text = text.toLower().remove(kNonWord);
    return text;
}

QString upgradeItunesArtworkUrl(QString url) {
    if (url.isEmpty()) {
        return url;
    }
    static const QRegularExpression kSizePat(QStringLiteral(R"(/\d+x\d+bb\.(jpg|png|webp)$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (kSizePat.match(url).hasMatch()) {
        url.replace(kSizePat, QStringLiteral("/600x600bb.jpg"));
    }
    return url;
}

QString saveValidatedImage(const QByteArray& bytes, const QString& dirPath, const QString& hashKey,
                           int maxEdge) {
    if (bytes.isEmpty() || bytes.size() > kMaxImageDownloadBytes) {
        return {};
    }
    QImage img;
    if (!img.loadFromData(bytes) || img.isNull() || img.width() < 16 || img.height() < 16) {
        return {};
    }
    if (img.width() > maxEdge || img.height() > maxEdge) {
        img = img.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QDir().mkpath(dirPath);
    const QString hex =
        QString::fromLatin1(QCryptographicHash::hash(hashKey.toUtf8(), QCryptographicHash::Sha1).toHex());
    const QString outPath = QDir(dirPath).filePath(hex + QStringLiteral(".jpg"));
    QSaveFile file(outPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    if (!img.convertToFormat(QImage::Format_RGB888).save(&file, "JPEG", 90)) {
        file.cancelWriting();
        return {};
    }
    if (!file.commit()) {
        return {};
    }
    return outPath;
}

QString wikipediaLangFromUi(const QString& uiLanguage) {
    const QString lower = uiLanguage.trimmed().toLower();
    if (lower.startsWith(QLatin1String("zh"))) {
        return QStringLiteral("zh");
    }
    if (lower.startsWith(QLatin1String("ja"))) {
        return QStringLiteral("ja");
    }
    return QStringLiteral("en");
}

QVariantList parseLrclibArray(const QByteArray& payload, double targetDurationSec) {
    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    QJsonArray arr;
    if (doc.isArray()) {
        arr = doc.array();
    } else if (doc.isObject() && !doc.object().isEmpty()) {
        arr.append(doc.object());
    }
    QVariantList out;
    out.reserve(std::min<qsizetype>(arr.size(), 12));
    for (const QJsonValue& val : arr) {
        const QJsonObject obj = val.toObject();
        const bool instrumental = obj.value(QStringLiteral("instrumental")).toBool(false);
        const QString synced = obj.value(QStringLiteral("syncedLyrics")).toString().trimmed();
        const QString plain = obj.value(QStringLiteral("plainLyrics")).toString().trimmed();
        const QString lyricsText = !synced.isEmpty() ? synced : plain;
        if (lyricsText.isEmpty() && !instrumental) {
            continue;
        }
        const double dur = obj.value(QStringLiteral("duration")).toDouble(0.0);
        const double delta =
            (targetDurationSec > 1.0 && dur > 1.0) ? std::abs(dur - targetDurationSec) : -1.0;
        out.append(QVariantMap{
            {QStringLiteral("title"), obj.value(QStringLiteral("trackName")).toString().trimmed()},
            {QStringLiteral("artist"), obj.value(QStringLiteral("artistName")).toString().trimmed()},
            {QStringLiteral("album"), obj.value(QStringLiteral("albumName")).toString().trimmed()},
            {QStringLiteral("source"), QStringLiteral("LRCLIB")},
            {QStringLiteral("sourceId"), QStringLiteral("lrclib")},
            {QStringLiteral("synced"), !synced.isEmpty()},
            {QStringLiteral("instrumental"), instrumental && lyricsText.isEmpty()},
            {QStringLiteral("durationSec"), dur},
            {QStringLiteral("durationDeltaSec"), delta},
            {QStringLiteral("preview"),
             !lyricsText.isEmpty() ? buildLyricsPreview(lyricsText) : QStringLiteral("Instrumental")},
            {QStringLiteral("lyrics"), lyricsText},
        });
        if (out.size() >= 12) {
            break;
        }
    }
    return out;
}

void sortLyricsCandidates(QVariantList& list, const QString& queryTitle, const QString& queryArtist,
                          const QString& queryAlbum = {}) {
    const QString normTitle = normalizeCompare(OnlineEnrichmentClient::cleanSearchTitle(queryTitle));
    const QString normArtist = normalizeCompare(OnlineEnrichmentClient::cleanPrimaryArtist(queryArtist));
    const QString normAlbum = normalizeCompare(queryAlbum);
    auto rank = [&](const QVariant& item) -> double {
        const QVariantMap m = item.toMap();
        double score = 0.0;
        if (m.value(QStringLiteral("sourceId")).toString() == QLatin1String("local")) {
            score += m.value(QStringLiteral("artistMismatch")).toBool() ? 25.0 : 65.0;
        }
        if (m.value(QStringLiteral("synced")).toBool()) {
            score += 40.0;
        }
        if (m.value(QStringLiteral("instrumental")).toBool()) {
            score -= 25.0;
        }
        const double delta = m.value(QStringLiteral("durationDeltaSec"), -1.0).toDouble();
        if (delta >= 0.0) {
            score += std::max(0.0, 30.0 - delta * 3.0);
        }
        const QString ct = normalizeCompare(m.value(QStringLiteral("title")).toString());
        const QString ca = normalizeCompare(m.value(QStringLiteral("artist")).toString());
        const QString cal = normalizeCompare(m.value(QStringLiteral("album")).toString());
        if (!normTitle.isEmpty() && ct == normTitle) {
            score += 20.0;
        } else if (!normTitle.isEmpty() && (ct.contains(normTitle) || normTitle.contains(ct))) {
            score += 10.0;
        }
        if (!normArtist.isEmpty() && ca == normArtist) {
            score += 15.0;
        } else if (!normArtist.isEmpty() && (ca.contains(normArtist) || normArtist.contains(ca))) {
            score += 7.0;
        }
        if (!normAlbum.isEmpty() && !cal.isEmpty() && (cal == normAlbum || cal.contains(normAlbum))) {
            score += 6.0;
        }
        return score;
    };
    std::stable_sort(list.begin(), list.end(),
                     [&](const QVariant& a, const QVariant& b) { return rank(a) > rank(b); });
}

QVariantList deduplicateLyrics(const QVariantList& list) {
    QVariantList out;
    out.reserve(list.size());
    QSet<QString> seen;
    for (const QVariant& item : list) {
        const QVariantMap m = item.toMap();
        const QString lyr = m.value(QStringLiteral("lyrics")).toString().trimmed();
        const QString sig = normalizeCompare(m.value(QStringLiteral("title")).toString()) + QLatin1Char('|') +
                            normalizeCompare(m.value(QStringLiteral("artist")).toString()) +
                            QLatin1Char('|') + (m.value(QStringLiteral("synced")).toBool() ? u'1' : u'0') +
                            QLatin1Char('|') + lyr.left(96);
        if (seen.contains(sig)) {
            continue;
        }
        seen.insert(sig);
        out.append(item);
    }
    return out;
}

} // namespace

OnlineEnrichmentClient::OnlineEnrichmentClient(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this)) {}

OnlineEnrichmentClient::~OnlineEnrichmentClient() {
    abortReplies(m_lyricsReplies);
    abortReplies(m_metadataReplies);
    abortReplies(m_artistReplies);
    if (m_coverReply) {
        m_coverReply->abort();
        m_coverReply->deleteLater();
    }
}

void OnlineEnrichmentClient::setBaseUrlsForTests(const QString& lrclibBase, const QString& itunesBase,
                                                 const QString& musicBrainzBase, const QString& coverArtBase,
                                                 const QString& wikipediaBase) {
    auto trimSlash = [](QString s) {
        s = s.trimmed();
        while (s.endsWith(QLatin1Char('/'))) {
            s.chop(1);
        }
        return s;
    };
    m_lrclibBase = lrclibBase.isEmpty() ? QStringLiteral("https://lrclib.net") : trimSlash(lrclibBase);
    m_itunesBase = itunesBase.isEmpty() ? QStringLiteral("https://itunes.apple.com") : trimSlash(itunesBase);
    m_musicBrainzBase =
        musicBrainzBase.isEmpty() ? QStringLiteral("https://musicbrainz.org") : trimSlash(musicBrainzBase);
    m_coverArtBase =
        coverArtBase.isEmpty() ? QStringLiteral("https://coverartarchive.org") : trimSlash(coverArtBase);
    m_wikipediaBase = trimSlash(wikipediaBase);
}

void OnlineEnrichmentClient::setCacheDirForTests(const QString& dir) {
    m_testCacheDir = dir.trimmed();
}

QString OnlineEnrichmentClient::coverCacheDir() const {
    if (!m_testCacheDir.isEmpty()) {
        return QDir(m_testCacheDir).filePath(QStringLiteral("online_covers"));
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/online_covers");
}

QString OnlineEnrichmentClient::artistPortraitCacheDir() const {
    if (!m_testCacheDir.isEmpty()) {
        return QDir(m_testCacheDir).filePath(QStringLiteral("artist_portraits"));
    }
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
           QStringLiteral("/artist_portraits");
}

void OnlineEnrichmentClient::abortReplies(std::vector<QPointer<QNetworkReply>>& replies) {
    for (QPointer<QNetworkReply>& rep : replies) {
        if (rep) {
            rep->abort();
            rep->deleteLater();
        }
    }
    replies.clear();
}

void OnlineEnrichmentClient::applyProxy() {
    const AppSettings settings;
    m_nam->setProxy(AppSettings::parseNetworkProxy(settings.networkProxyUrl()));
}

QString OnlineEnrichmentClient::cleanSearchTitle(const QString& title) {
    QString out = title.trimmed();
    if (out.isEmpty()) {
        return out;
    }
    static const QRegularExpression kSuffixes(
        QStringLiteral(
            R"(\s*[\(\[\{](?:tv\s*size|short\s*ver\.?|full\s*ver\.?|game\s*ver\.?|cut\s*ver\.?|nightcore|sped\s*up|slowed|official\s*(?:music\s*)?video|mv|pv|hd|hq|flac|lossless|\d+(?:\.\d+)?x|(?:feat|ft)\.?\s+[^\)\]\}]+)[\)\]\}]|\s+(?:feat|ft)\.?\s+.+$)"),
        QRegularExpression::CaseInsensitiveOption);
    out.remove(kSuffixes);
    out = out.simplified();
    return out.isEmpty() ? title.trimmed() : out;
}

QString OnlineEnrichmentClient::cleanPrimaryArtist(const QString& artist) {
    QString out = artist.trimmed();
    if (out.isEmpty()) {
        return out;
    }
    static const QRegularExpression kCollab(
        QStringLiteral(R"(\s+(?:feat\.?|ft\.?|featuring|vs\.?|with|x)\s+.+$)"),
        QRegularExpression::CaseInsensitiveOption);
    out.remove(kCollab);
    return out.simplified();
}

void OnlineEnrichmentClient::clearLyrics() {
    ++m_lyricsGen;
    abortReplies(m_lyricsReplies);
    if (!m_lyricsSearching && m_lyricsResults.isEmpty() && m_lyricsError.isEmpty() &&
        m_lyricsNotice.isEmpty()) {
        return;
    }
    m_lyricsSearching = false;
    m_lyricsResults.clear();
    m_lyricsError.clear();
    m_lyricsNotice.clear();
    emit lyricsStateChanged();
}

void OnlineEnrichmentClient::searchLyrics(const QString& title, const QString& artist, const QString& album,
                                          double durationSec, PluginManager* pluginManager,
                                          LibraryModel* libraryModel, const QString& currentTrackPath) {
    const QString trimmedTitle = title.trimmed();
    const QString trimmedArtist = artist.trimmed();
    if (trimmedTitle.isEmpty() && trimmedArtist.isEmpty()) {
        clearLyrics();
        return;
    }

    const AppSettings settings;
    const bool useLrclib = settings.onlineSourceLrclib();
    const bool usePlugins = settings.onlineSourcePlugins() && pluginManager != nullptr;

    ++m_lyricsGen;
    const std::uint64_t gen = m_lyricsGen;
    abortReplies(m_lyricsReplies);
    m_lyricsResults.clear();
    m_lyricsError.clear();
    m_lyricsNotice.clear();

    QVariantList initial;
    if (libraryModel != nullptr && !trimmedTitle.isEmpty()) {
        const QVariantList localHits =
            libraryModel->findLocalLyricsMatches(trimmedTitle, trimmedArtist, currentTrackPath, durationSec);
        for (const QVariant& hit : localHits) {
            initial.append(hit);
        }
    }

    if (!useLrclib && !usePlugins) {
        if (!initial.isEmpty()) {
            sortLyricsCandidates(initial, trimmedTitle, trimmedArtist, album);
            m_lyricsResults = deduplicateLyrics(initial);
            m_lyricsSearching = false;
            emit lyricsStateChanged();
            emit lyricsSearchFinished(true);
            return;
        }
        m_lyricsSearching = false;
        m_lyricsError = tr("All online lyrics sources are disabled in Settings.");
        emit lyricsStateChanged();
        emit lyricsSearchFinished(false);
        return;
    }

    const QString cleanedTitle = cleanSearchTitle(trimmedTitle);
    const QString cleanedArtist = cleanPrimaryArtist(trimmedArtist);
    const QString normQueryArtist = normalizeCompare(cleanedArtist);

    struct LyricsAccum {
        int pending = 0;
        QVariantList results;
        bool lrclibFailed = false;
        QString lrclibError;
    };
    auto accum = std::make_shared<LyricsAccum>();
    accum->results = initial;

    auto publish = [this, gen, trimmedTitle, trimmedArtist, album, accum]() {
        if (gen != m_lyricsGen) {
            return;
        }
        QVariantList ranked = accum->results;
        sortLyricsCandidates(ranked, trimmedTitle, trimmedArtist, album);
        m_lyricsResults = deduplicateLyrics(ranked);

        const bool allMismatch =
            !m_lyricsResults.isEmpty() &&
            std::all_of(m_lyricsResults.cbegin(), m_lyricsResults.cend(), [](const QVariant& v) {
                return v.toMap().value(QStringLiteral("artistMismatch")).toBool();
            });
        m_lyricsNotice = allMismatch
                             ? tr("No exact artist match — showing same-title candidates (covers / "
                                  "originals). Please verify the artist and lyrics preview before applying.")
                             : QString();

        if (accum->pending <= 0) {
            m_lyricsSearching = false;
            if (m_lyricsResults.isEmpty()) {
                if (accum->lrclibFailed && !accum->lrclibError.isEmpty()) {
                    m_lyricsError = accum->lrclibError;
                } else {
                    m_lyricsError = tr("No lyrics found in enabled sources. Try editing the title or "
                                       "artist (e.g. original language / vocalist), or add a "
                                       "third-party lyrics plugin in Settings → Plugins.");
                }
            } else {
                m_lyricsError.clear();
            }
            emit lyricsStateChanged();
            emit lyricsSearchFinished(!m_lyricsResults.isEmpty());
        } else {
            emit lyricsStateChanged();
        }
    };

    if (useLrclib) {
        ++accum->pending;
    }

    int pluginTasks = 0;
    if (usePlugins && pluginManager->enabledCount() > 0) {
        ++accum->pending;
        pluginTasks = pluginManager->queryPluginLyricsAsync(
            trimmedTitle, trimmedArtist,
            [gen, this, durationSec, normQueryArtist, accum, publish](const QVariantList& pluginHits) {
                if (gen != m_lyricsGen) {
                    return;
                }
                for (const QVariant& item : pluginHits) {
                    QVariantMap m = item.toMap();
                    const QString lyricsText = m.value(QStringLiteral("lyrics")).toString().trimmed();
                    if (lyricsText.isEmpty()) {
                        continue;
                    }
                    const QString customSrc = m.value(QStringLiteral("source")).toString().trimmed();
                    const QString srcName = !customSrc.isEmpty()
                                                ? customSrc
                                                : m.value(QStringLiteral("pluginName")).toString().trimmed();
                    m.insert(QStringLiteral("source"),
                             srcName.isEmpty() ? QStringLiteral("Plugin") : srcName);
                    m.insert(QStringLiteral("sourceId"),
                             QStringLiteral("plugin:") + m.value(QStringLiteral("pluginId")).toString());
                    const double pDur = m.value(QStringLiteral("durationSec"), 0.0).toDouble();
                    const double delta =
                        (durationSec > 1.0 && pDur > 1.0) ? std::abs(pDur - durationSec) : -1.0;
                    m.insert(QStringLiteral("durationDeltaSec"), delta);
                    if (!m.contains(QStringLiteral("artistMismatch")) && !normQueryArtist.isEmpty()) {
                        const QString ca = normalizeCompare(m.value(QStringLiteral("artist")).toString());
                        const bool overlap =
                            !ca.isEmpty() && (ca.contains(normQueryArtist) || normQueryArtist.contains(ca));
                        if (!overlap) {
                            m.insert(QStringLiteral("artistMismatch"), true);
                        }
                    }
                    m.insert(QStringLiteral("preview"), buildLyricsPreview(lyricsText));
                    accum->results.append(m);
                }
                publish();
            },
            [gen, this, accum, publish]() {
                if (gen != m_lyricsGen) {
                    return;
                }
                --accum->pending;
                publish();
            });
        if (pluginTasks == 0) {
            --accum->pending;
        }
    }

    if (accum->pending <= 0) {
        publish();
        return;
    }

    applyProxy();
    m_lyricsSearching = true;
    publish();

    if (!useLrclib) {
        return;
    }

    // 3-stage LRCLIB search (never passes album_name as a hard filter since local/rhythm-game
    // album tags rarely match LRCLIB verbatim; album is used purely for ranking):
    //   Stage 0: track_name + artist_name
    //   Stage 1: free-text q = "title artist"
    //   Stage 2: title-only track_name to catch covers / alternate artist credits.
    auto runStage = std::make_shared<std::function<void(int)>>();
    std::weak_ptr<std::function<void(int)>> weakRunStage = runStage;
    *runStage = [this, gen, cleanedTitle, cleanedArtist, durationSec, accum, publish,
                 weakRunStage](int stage) {
        QUrl reqUrl(m_lrclibBase + QStringLiteral("/api/search"));
        QUrlQuery q;
        if (stage == 0) {
            if (!cleanedTitle.isEmpty()) {
                q.addQueryItem(QStringLiteral("track_name"), cleanedTitle);
            }
            if (!cleanedArtist.isEmpty()) {
                q.addQueryItem(QStringLiteral("artist_name"), cleanedArtist);
            }
        } else if (stage == 1) {
            const QString qStr =
                !cleanedArtist.isEmpty() ? (cleanedTitle + QLatin1Char(' ') + cleanedArtist) : cleanedTitle;
            q.addQueryItem(QStringLiteral("q"), qStr.trimmed());
        } else {
            q.addQueryItem(QStringLiteral("track_name"), cleanedTitle);
        }
        reqUrl.setQuery(q);

        auto stageKeepAlive = weakRunStage.lock();
        QNetworkReply* reply = m_nam->get(makeJsonRequest(reqUrl));
        m_lyricsReplies.push_back(reply);
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, gen, cleanedTitle, cleanedArtist, durationSec, accum, publish, stage,
                 stageKeepAlive = std::move(stageKeepAlive)] {
                    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
                    const QByteArray payload = reply->readAll();
                    const QString netErr = reply->errorString();
                    reply->deleteLater();
                    if (gen != m_lyricsGen) {
                        return;
                    }

                    QVariantList hits = ok ? parseLrclibArray(payload, durationSec) : QVariantList{};
                    if (stage == 2 && !cleanedArtist.isEmpty() && !hits.isEmpty()) {
                        const QString normA = normalizeCompare(cleanedArtist);
                        for (QVariant& item : hits) {
                            QVariantMap m = item.toMap();
                            const QString ca = normalizeCompare(m.value(QStringLiteral("artist")).toString());
                            const bool artistOverlap = !normA.isEmpty() && !ca.isEmpty() &&
                                                       (ca.contains(normA) || normA.contains(ca));
                            if (!artistOverlap) {
                                m.insert(QStringLiteral("artistMismatch"), true);
                            }
                            item = std::move(m);
                        }
                    }

                    if (hits.isEmpty() && ok && stageKeepAlive) {
                        if (stage == 0 && !cleanedTitle.isEmpty()) {
                            (*stageKeepAlive)(1);
                            return;
                        }
                        if (stage == 1 && !cleanedTitle.isEmpty() && !cleanedArtist.isEmpty()) {
                            (*stageKeepAlive)(2);
                            return;
                        }
                    }

                    if (!ok) {
                        accum->lrclibFailed = true;
                        accum->lrclibError =
                            status > 0 ? tr("LRCLIB request failed (HTTP %1)").arg(status) : netErr;
                    }
                    for (const QVariant& h : hits) {
                        accum->results.append(h);
                    }
                    --accum->pending;
                    publish();
                });
    };

    (*runStage)(0);
}

void OnlineEnrichmentClient::clearMetadata() {
    ++m_metadataGen;
    abortReplies(m_metadataReplies);
    if (!m_metadataSearching && m_metadataResults.isEmpty() && m_metadataError.isEmpty()) {
        return;
    }
    m_metadataSearching = false;
    m_metadataResults.clear();
    m_metadataError.clear();
    emit metadataStateChanged();
}

void OnlineEnrichmentClient::searchMetadata(const QString& title, const QString& artist,
                                            PluginManager* pluginManager) {
    const QString trimmedTitle = title.trimmed();
    const QString trimmedArtist = artist.trimmed();
    if (trimmedTitle.isEmpty() && trimmedArtist.isEmpty()) {
        clearMetadata();
        return;
    }

    const AppSettings settings;
    const bool useItunes = settings.onlineSourceItunes();
    const bool useMb = settings.onlineSourceMusicBrainz();
    const bool usePlugins = settings.onlineSourcePlugins() && pluginManager != nullptr;

    ++m_metadataGen;
    const std::uint64_t gen = m_metadataGen;
    abortReplies(m_metadataReplies);
    m_metadataResults.clear();
    m_metadataError.clear();

    if (!useItunes && !useMb && !usePlugins) {
        m_metadataSearching = false;
        m_metadataError = tr("All online metadata sources are disabled in Settings.");
        emit metadataStateChanged();
        emit metadataSearchFinished(false);
        return;
    }

    struct SearchAccum {
        int pending = 0;
        QVariantList results;
        QStringList errors;
    };
    auto accum = std::make_shared<SearchAccum>();

    auto finalizeIfDone = [this, gen, accum]() {
        if (gen != m_metadataGen) {
            return;
        }
        m_metadataResults = accum->results;
        if (accum->pending <= 0) {
            m_metadataSearching = false;
            if (m_metadataResults.isEmpty()) {
                m_metadataError = !accum->errors.isEmpty() ? accum->errors.join(QStringLiteral(" · "))
                                                           : tr("No matching recordings or covers found.");
            }
            emit metadataStateChanged();
            emit metadataSearchFinished(!m_metadataResults.isEmpty());
        } else {
            emit metadataStateChanged();
        }
    };

    if (usePlugins && pluginManager->enabledCount() > 0) {
        ++accum->pending;
        const int tasks = pluginManager->queryPluginMetadataAsync(
            trimmedTitle, trimmedArtist,
            [this, gen, accum, finalizeIfDone](const QVariantList& hits) {
                if (gen != m_metadataGen) {
                    return;
                }
                for (const QVariant& item : hits) {
                    QVariantMap m = item.toMap();
                    const QString customSrc = m.value(QStringLiteral("source")).toString().trimmed();
                    const QString srcName = !customSrc.isEmpty()
                                                ? customSrc
                                                : m.value(QStringLiteral("pluginName")).toString().trimmed();
                    m.insert(QStringLiteral("source"),
                             srcName.isEmpty() ? QStringLiteral("Plugin") : srcName);
                    m.insert(QStringLiteral("sourceId"),
                             QStringLiteral("plugin:") + m.value(QStringLiteral("pluginId")).toString());
                    accum->results.append(m);
                }
                finalizeIfDone();
            },
            [this, gen, accum, finalizeIfDone]() {
                if (gen != m_metadataGen) {
                    return;
                }
                --accum->pending;
                finalizeIfDone();
            });
        if (tasks == 0) {
            --accum->pending;
        }
    }

    if (!useItunes && !useMb) {
        if (accum->pending > 0) {
            m_metadataSearching = true;
            emit metadataStateChanged();
        } else {
            finalizeIfDone();
        }
        return;
    }

    applyProxy();
    m_metadataSearching = true;
    m_metadataResults = accum->results;
    emit metadataStateChanged();

    const QString cleanT = cleanSearchTitle(trimmedTitle);
    const QString cleanA = cleanPrimaryArtist(trimmedArtist);

    if (useItunes) {
        ++accum->pending;
        QUrl url(m_itunesBase + QStringLiteral("/search"));
        QUrlQuery q;
        const QString term = (!cleanT.isEmpty() && !cleanA.isEmpty()) ? (cleanT + QLatin1Char(' ') + cleanA)
                                                                      : (!cleanT.isEmpty() ? cleanT : cleanA);
        q.addQueryItem(QStringLiteral("term"), term);
        q.addQueryItem(QStringLiteral("media"), QStringLiteral("music"));
        q.addQueryItem(QStringLiteral("entity"), QStringLiteral("song"));
        q.addQueryItem(QStringLiteral("limit"), QStringLiteral("6"));
        url.setQuery(q);

        QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
        m_metadataReplies.push_back(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, gen, accum, finalizeIfDone] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const QByteArray payload = reply->readAll();
            const QString netErr = reply->errorString();
            reply->deleteLater();
            if (gen != m_metadataGen) {
                return;
            }
            --accum->pending;
            if (!ok) {
                accum->errors.append(status > 0 ? tr("iTunes HTTP %1").arg(status) : netErr);
            } else {
                const QJsonArray rows =
                    QJsonDocument::fromJson(payload).object().value(QStringLiteral("results")).toArray();
                for (const QJsonValue& val : rows) {
                    const QJsonObject obj = val.toObject();
                    const QString t = obj.value(QStringLiteral("trackName")).toString().trimmed();
                    if (t.isEmpty()) {
                        continue;
                    }
                    const QString cover =
                        upgradeItunesArtworkUrl(obj.value(QStringLiteral("artworkUrl100")).toString());
                    const QString date = obj.value(QStringLiteral("releaseDate")).toString().left(10);
                    accum->results.append(QVariantMap{
                        {QStringLiteral("title"), t},
                        {QStringLiteral("artist"),
                         obj.value(QStringLiteral("artistName")).toString().trimmed()},
                        {QStringLiteral("album"),
                         obj.value(QStringLiteral("collectionName")).toString().trimmed()},
                        {QStringLiteral("date"), date},
                        {QStringLiteral("genre"),
                         obj.value(QStringLiteral("primaryGenreName")).toString().trimmed()},
                        {QStringLiteral("coverArtUrl"), cover},
                        {QStringLiteral("source"), QStringLiteral("iTunes")},
                        {QStringLiteral("sourceId"), QStringLiteral("itunes")},
                    });
                }
            }
            finalizeIfDone();
        });
    }

    if (useMb) {
        ++accum->pending;
        const QString escT = escapeLucenePhrase(cleanT);
        const QString escA = escapeLucenePhrase(cleanA);
        QString lucene;
        if (!escT.isEmpty()) {
            lucene += QStringLiteral("recording:\"") + escT + QLatin1Char('"');
        }
        if (!escA.isEmpty()) {
            if (!lucene.isEmpty()) {
                lucene += QStringLiteral(" AND ");
            }
            lucene += QStringLiteral("artist:\"") + escA + QLatin1Char('"');
        }
        QUrl url(m_musicBrainzBase + QStringLiteral("/ws/2/recording/"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("query"), lucene);
        q.addQueryItem(QStringLiteral("fmt"), QStringLiteral("json"));
        q.addQueryItem(QStringLiteral("limit"), QStringLiteral("5"));
        url.setQuery(q);

        QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
        m_metadataReplies.push_back(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, gen, accum, finalizeIfDone] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const QByteArray payload = reply->readAll();
            const QString netErr = reply->errorString();
            reply->deleteLater();
            if (gen != m_metadataGen) {
                return;
            }
            --accum->pending;
            if (!ok) {
                accum->errors.append(status > 0 ? tr("MusicBrainz HTTP %1").arg(status) : netErr);
            } else {
                const QJsonArray recs =
                    QJsonDocument::fromJson(payload).object().value(QStringLiteral("recordings")).toArray();
                for (const QJsonValue& val : recs) {
                    const QJsonObject rec = val.toObject();
                    const QString t = rec.value(QStringLiteral("title")).toString().trimmed();
                    if (t.isEmpty()) {
                        continue;
                    }
                    const QString a =
                        formatArtistCredit(rec.value(QStringLiteral("artist-credit")).toArray());
                    QString album;
                    QString date;
                    QString releaseId;
                    const QJsonArray rels = rec.value(QStringLiteral("releases")).toArray();
                    if (!rels.isEmpty()) {
                        const QJsonObject rel = rels.first().toObject();
                        album = rel.value(QStringLiteral("title")).toString().trimmed();
                        date = rel.value(QStringLiteral("date")).toString().trimmed();
                        releaseId = rel.value(QStringLiteral("id")).toString().trimmed();
                    }
                    const QString cover = !releaseId.isEmpty()
                                              ? (m_coverArtBase + QStringLiteral("/release/") + releaseId +
                                                 QStringLiteral("/front-500"))
                                              : QString();
                    accum->results.append(QVariantMap{
                        {QStringLiteral("title"), t},
                        {QStringLiteral("artist"), a},
                        {QStringLiteral("album"), album},
                        {QStringLiteral("date"), date},
                        {QStringLiteral("genre"), QString()},
                        {QStringLiteral("coverArtUrl"), cover},
                        {QStringLiteral("source"), QStringLiteral("MusicBrainz")},
                        {QStringLiteral("sourceId"), QStringLiteral("musicbrainz")},
                        {QStringLiteral("score"), rec.value(QStringLiteral("score")).toInt()},
                    });
                }
            }
            finalizeIfDone();
        });
    }
}

void OnlineEnrichmentClient::downloadAndApplyCover(const QString& trackPath, const QString& coverUrl,
                                                   LibraryModel* libraryModel,
                                                   PlaybackController* playbackController,
                                                   UserLibrary* userLibrary) {
    const QString trimmedPath = trackPath.trimmed();
    const QUrl url(coverUrl.trimmed());
    if (trimmedPath.isEmpty() || !url.isValid() ||
        (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https"))) {
        m_coverStatus = tr("No valid cover art URL for this match.");
        emit coverStateChanged();
        return;
    }

    ++m_coverGen;
    const std::uint64_t gen = m_coverGen;
    if (m_coverReply) {
        m_coverReply->abort();
        m_coverReply->deleteLater();
        m_coverReply.clear();
    }

    applyProxy();
    m_coverDownloading = true;
    m_coverStatus = tr("Downloading cover art…");
    emit coverStateChanged();

    const QPointer<LibraryModel> libPtr(libraryModel);
    const QPointer<PlaybackController> playPtr(playbackController);
    const QPointer<UserLibrary> userPtr(userLibrary);

    QNetworkReply* reply = m_nam->get(makeImageRequest(url));
    m_coverReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, gen, trimmedPath, libPtr, playPtr, userPtr] {
        if (m_coverReply == reply) {
            m_coverReply.clear();
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
        const QByteArray bytes = reply->readAll();
        const QString netErr = reply->errorString();
        reply->deleteLater();
        if (gen != m_coverGen) {
            return;
        }
        m_coverDownloading = false;
        if (!ok) {
            m_coverStatus = status == 404
                                ? tr("No cover art available for this release.")
                                : (status > 0 ? tr("Cover download failed (HTTP %1)").arg(status) : netErr);
            emit coverStateChanged();
            return;
        }

        const QString saved =
            saveValidatedImage(bytes, coverCacheDir(), trimmedPath + QLatin1Char('|') + QString::number(gen),
                               kMaxCachedCoverEdge);
        if (saved.isEmpty()) {
            m_coverStatus = tr("Downloaded file was not a valid image.");
            emit coverStateChanged();
            return;
        }

        if (userPtr) {
            userPtr->setCustomArtworkPath(trimmedPath, saved);
        } else {
            UserLibrary::setTrackCustomArtworkPath(trimmedPath, saved);
        }
        if (libPtr) {
            libPtr->applyMetadataOverrides();
        }
        if (playPtr) {
            playPtr->updateTrackArtwork(trimmedPath, saved, false);
        }

        m_coverStatus = tr("Cover art cached and applied (original file untouched).");
        emit coverStateChanged();
        emit coverApplied(trimmedPath, saved);
    });
}

void OnlineEnrichmentClient::clearArtist() {
    ++m_artistGen;
    abortReplies(m_artistReplies);
    if (!m_artistFetching && m_artistResult.isEmpty() && m_artistError.isEmpty()) {
        return;
    }
    m_artistFetching = false;
    m_artistResult.clear();
    m_artistError.clear();
    emit artistStateChanged();
}

void OnlineEnrichmentClient::finishArtistFetch(std::uint64_t gen, const QString& artistName,
                                               const QVariantMap& merged, const QString& portraitUrl,
                                               QPointer<UserLibrary> userLibrary) {
    if (gen != m_artistGen) {
        return;
    }
    auto commitResult = [this, gen, artistName, userLibrary](QVariantMap finalMap) {
        if (gen != m_artistGen) {
            return;
        }
        const bool hasUseful = !finalMap.value(QStringLiteral("bio")).toString().trimmed().isEmpty() ||
                               !finalMap.value(QStringLiteral("country")).toString().trimmed().isEmpty() ||
                               !finalMap.value(QStringLiteral("tags")).toString().trimmed().isEmpty() ||
                               !finalMap.value(QStringLiteral("imagePath")).toString().trimmed().isEmpty();
        m_artistFetching = false;
        if (!hasUseful) {
            m_artistError = tr("No public artist profile found for \"%1\".").arg(artistName);
            emit artistStateChanged();
            emit artistFetchFinished(false);
            return;
        }
        finalMap.insert(QStringLiteral("hasInfo"), true);
        finalMap.insert(QStringLiteral("updatedAtMs"), QDateTime::currentMSecsSinceEpoch());
        if (userLibrary) {
            userLibrary->setArtistInfo(artistName, finalMap);
            m_artistResult = userLibrary->artistInfo(artistName);
        } else {
            UserLibrary::setArtistInfoRecord(artistName, finalMap);
            m_artistResult = UserLibrary::artistInfoRecord(artistName);
        }
        m_artistError.clear();
        emit artistStateChanged();
        emit artistFetchFinished(true);
    };

    const QUrl pUrl(portraitUrl.trimmed());
    if (!pUrl.isValid() ||
        (pUrl.scheme() != QLatin1String("http") && pUrl.scheme() != QLatin1String("https"))) {
        commitResult(merged);
        return;
    }

    QNetworkReply* imgReply = m_nam->get(makeImageRequest(pUrl));
    m_artistReplies.push_back(imgReply);
    connect(imgReply, &QNetworkReply::finished, this,
            [this, imgReply, gen, artistName, merged, commitResult] {
                const int status = imgReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const bool ok = imgReply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
                const QByteArray bytes = imgReply->readAll();
                imgReply->deleteLater();
                if (gen != m_artistGen) {
                    return;
                }
                QVariantMap updated = merged;
                if (ok) {
                    const QString saved = saveValidatedImage(bytes, artistPortraitCacheDir(),
                                                             artistName.toLower(), kMaxCachedPortraitEdge);
                    if (!saved.isEmpty()) {
                        updated.insert(QStringLiteral("imagePath"), saved);
                    }
                }
                commitResult(std::move(updated));
            });
}

void OnlineEnrichmentClient::fetchArtistInfo(const QString& artistName, const QString& uiLanguage,
                                             UserLibrary* userLibrary, PluginManager* pluginManager) {
    const QString primary = cleanPrimaryArtist(artistName);
    if (primary.isEmpty()) {
        clearArtist();
        return;
    }

    const AppSettings settings;
    const bool useWiki = settings.onlineSourceWikipedia();
    const bool useMb = settings.onlineSourceMusicBrainz();
    const bool usePlugins = settings.onlineSourcePlugins() && pluginManager != nullptr;

    ++m_artistGen;
    const std::uint64_t gen = m_artistGen;
    abortReplies(m_artistReplies);
    m_artistResult.clear();
    m_artistError.clear();

    if (!useWiki && !useMb && !usePlugins) {
        m_artistFetching = false;
        m_artistError = tr("All online artist info sources are disabled in Settings.");
        emit artistStateChanged();
        emit artistFetchFinished(false);
        return;
    }

    struct ArtistAccum {
        int pending = 0;
        QString name;
        QString bio;
        QString country;
        QString activeYears;
        QString tags;
        QString portraitUrl;
        QString sourceUrl;
        QStringList sources;
    };
    auto accum = std::make_shared<ArtistAccum>();
    accum->name = primary;

    const QPointer<UserLibrary> userPtr(userLibrary);
    auto finishIfReady = [this, gen, artistName, accum, userPtr]() {
        if (gen != m_artistGen || accum->pending > 0) {
            return;
        }
        accum->sources.removeDuplicates();
        const QVariantMap merged{{QStringLiteral("name"), accum->name},
                                 {QStringLiteral("bio"), accum->bio},
                                 {QStringLiteral("country"), accum->country},
                                 {QStringLiteral("activeYears"), accum->activeYears},
                                 {QStringLiteral("tags"), accum->tags},
                                 {QStringLiteral("source"), accum->sources.join(QStringLiteral(" + "))},
                                 {QStringLiteral("sourceUrl"), accum->sourceUrl}};
        finishArtistFetch(gen, artistName.trimmed(), merged, accum->portraitUrl, userPtr);
    };

    if (usePlugins && pluginManager->enabledCount() > 0) {
        ++accum->pending;
        const int tasks = pluginManager->queryPluginArtistInfoAsync(
            primary,
            [this, gen, accum](const QVariantList& hits) {
                if (gen != m_artistGen) {
                    return;
                }
                for (const QVariant& item : hits) {
                    const QVariantMap m = item.toMap();
                    bool contributed = false;
                    if (accum->bio.isEmpty() &&
                        !m.value(QStringLiteral("bio")).toString().trimmed().isEmpty()) {
                        accum->bio = m.value(QStringLiteral("bio")).toString().trimmed();
                        contributed = true;
                    }
                    if (accum->country.isEmpty() &&
                        !m.value(QStringLiteral("country")).toString().trimmed().isEmpty()) {
                        accum->country = m.value(QStringLiteral("country")).toString().trimmed();
                        contributed = true;
                    }
                    if (accum->activeYears.isEmpty() &&
                        !m.value(QStringLiteral("activeYears")).toString().trimmed().isEmpty()) {
                        accum->activeYears = m.value(QStringLiteral("activeYears")).toString().trimmed();
                        contributed = true;
                    }
                    if (accum->tags.isEmpty() &&
                        !m.value(QStringLiteral("tags")).toString().trimmed().isEmpty()) {
                        accum->tags = m.value(QStringLiteral("tags")).toString().trimmed();
                        contributed = true;
                    }
                    if (accum->portraitUrl.isEmpty() &&
                        !m.value(QStringLiteral("imageUrl")).toString().trimmed().isEmpty()) {
                        accum->portraitUrl = m.value(QStringLiteral("imageUrl")).toString().trimmed();
                        contributed = true;
                    }
                    if (accum->sourceUrl.isEmpty() &&
                        !m.value(QStringLiteral("sourceUrl")).toString().trimmed().isEmpty()) {
                        accum->sourceUrl = m.value(QStringLiteral("sourceUrl")).toString().trimmed();
                        contributed = true;
                    }
                    if (contributed) {
                        const QString customSrc = m.value(QStringLiteral("source")).toString().trimmed();
                        const QString srcName =
                            !customSrc.isEmpty() ? customSrc
                                                 : m.value(QStringLiteral("pluginName")).toString().trimmed();
                        accum->sources.append(srcName.isEmpty() ? QStringLiteral("Plugin") : srcName);
                    }
                }
            },
            [this, gen, accum, finishIfReady]() {
                if (gen != m_artistGen) {
                    return;
                }
                --accum->pending;
                finishIfReady();
            });
        if (tasks == 0) {
            --accum->pending;
        }
    }

    if (!useWiki && !useMb) {
        if (accum->pending > 0) {
            m_artistFetching = true;
            emit artistStateChanged();
        } else {
            finishIfReady();
        }
        return;
    }

    applyProxy();
    m_artistFetching = true;
    emit artistStateChanged();

    if (useWiki) {
        ++accum->pending;
        const QString prefLang = wikipediaLangFromUi(uiLanguage);
        auto fetchWiki = std::make_shared<std::function<void(const QString&, bool)>>();
        std::weak_ptr<std::function<void(const QString&, bool)>> weakFetchWiki = fetchWiki;
        *fetchWiki = [this, gen, primary, accum, finishIfReady, weakFetchWiki](const QString& lang,
                                                                               bool allowEnFallback) {
            const QString base = m_wikipediaBase.isEmpty()
                                     ? (QStringLiteral("https://") + lang + QStringLiteral(".wikipedia.org"))
                                     : m_wikipediaBase;
            QString encoded = primary;
            encoded.replace(QLatin1Char(' '), QLatin1Char('_'));
            const QUrl url(base + QStringLiteral("/api/rest_v1/page/summary/") +
                           QString::fromLatin1(QUrl::toPercentEncoding(encoded)));
            auto wikiKeepAlive = weakFetchWiki.lock();
            QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
            m_artistReplies.push_back(reply);
            connect(reply, &QNetworkReply::finished, this,
                    [this, reply, gen, lang, allowEnFallback, accum, finishIfReady,
                     wikiKeepAlive = std::move(wikiKeepAlive)] {
                        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                        const bool ok =
                            reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
                        const QByteArray payload = reply->readAll();
                        reply->deleteLater();
                        if (gen != m_artistGen) {
                            return;
                        }
                        bool usable = false;
                        if (ok) {
                            const QJsonObject obj = QJsonDocument::fromJson(payload).object();
                            const QString type = obj.value(QStringLiteral("type")).toString();
                            const QString extract = obj.value(QStringLiteral("extract")).toString().trimmed();
                            if (type != QLatin1String("disambiguation") && !extract.isEmpty()) {
                                usable = true;
                                accum->bio = extract;
                                const QString title = obj.value(QStringLiteral("title")).toString().trimmed();
                                if (!title.isEmpty()) {
                                    accum->name = title;
                                }
                                const QString thumb = obj.value(QStringLiteral("thumbnail"))
                                                          .toObject()
                                                          .value(QStringLiteral("source"))
                                                          .toString()
                                                          .trimmed();
                                if (!thumb.isEmpty()) {
                                    accum->portraitUrl = thumb;
                                }
                                const QString pageUrl = obj.value(QStringLiteral("content_urls"))
                                                            .toObject()
                                                            .value(QStringLiteral("desktop"))
                                                            .toObject()
                                                            .value(QStringLiteral("page"))
                                                            .toString()
                                                            .trimmed();
                                if (!pageUrl.isEmpty()) {
                                    accum->sourceUrl = pageUrl;
                                }
                                accum->sources.append(QStringLiteral("Wikipedia"));
                            }
                        }
                        if (!usable && allowEnFallback && lang != QLatin1String("en") &&
                            m_wikipediaBase.isEmpty() && wikiKeepAlive) {
                            (*wikiKeepAlive)(QStringLiteral("en"), false);
                            return;
                        }
                        --accum->pending;
                        finishIfReady();
                    });
        };
        (*fetchWiki)(prefLang, true);
    }

    if (useMb) {
        ++accum->pending;
        QUrl url(m_musicBrainzBase + QStringLiteral("/ws/2/artist/"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("query"),
                       QStringLiteral("artist:\"") + escapeLucenePhrase(primary) + QLatin1Char('"'));
        q.addQueryItem(QStringLiteral("fmt"), QStringLiteral("json"));
        q.addQueryItem(QStringLiteral("limit"), QStringLiteral("3"));
        url.setQuery(q);

        QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
        m_artistReplies.push_back(reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, gen, accum, finishIfReady] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const QByteArray payload = reply->readAll();
            reply->deleteLater();
            if (gen != m_artistGen) {
                return;
            }
            if (ok) {
                const QJsonArray artists =
                    QJsonDocument::fromJson(payload).object().value(QStringLiteral("artists")).toArray();
                if (!artists.isEmpty()) {
                    const QJsonObject art = artists.first().toObject();
                    QString area = art.value(QStringLiteral("area"))
                                       .toObject()
                                       .value(QStringLiteral("name"))
                                       .toString()
                                       .trimmed();
                    if (area.isEmpty()) {
                        area = art.value(QStringLiteral("country")).toString().trimmed();
                    }
                    if (!area.isEmpty()) {
                        accum->country = area;
                    }
                    const QJsonObject life = art.value(QStringLiteral("life-span")).toObject();
                    const QString begin = life.value(QStringLiteral("begin")).toString().left(4);
                    const QString end = life.value(QStringLiteral("end")).toString().left(4);
                    const bool ended = life.value(QStringLiteral("ended")).toBool(false);
                    if (!begin.isEmpty()) {
                        accum->activeYears = !end.isEmpty() ? (begin + QStringLiteral("–") + end)
                                                            : (ended ? begin : (begin + QStringLiteral("–")));
                    }
                    const QJsonArray tags = art.value(QStringLiteral("tags")).toArray();
                    QStringList tagList;
                    for (const QJsonValue& tv : tags) {
                        const QString tn = tv.toObject().value(QStringLiteral("name")).toString().trimmed();
                        if (!tn.isEmpty() && !tagList.contains(tn, Qt::CaseInsensitive)) {
                            tagList.append(tn);
                            if (tagList.size() >= 5) {
                                break;
                            }
                        }
                    }
                    if (!tagList.isEmpty()) {
                        accum->tags = tagList.join(QStringLiteral(" · "));
                    }
                    if (accum->bio.isEmpty()) {
                        const QString disamb =
                            art.value(QStringLiteral("disambiguation")).toString().trimmed();
                        const QString type = art.value(QStringLiteral("type")).toString().trimmed();
                        if (!disamb.isEmpty()) {
                            accum->bio = disamb;
                        } else if (!type.isEmpty()) {
                            accum->bio = type;
                        }
                    }
                    accum->sources.append(QStringLiteral("MusicBrainz"));
                }
            }
            --accum->pending;
            finishIfReady();
        });
    }
}

void OnlineEnrichmentClient::maybeAutoFetchForTrack(
    const QString& trackPath, const QString& title, const QString& artist, const QString& album,
    double durationSec, bool hasLocalLyrics, bool hasLocalCover, LyricsModel* lyricsModel,
    LibraryModel* libraryModel, PlaybackController* playbackController, UserLibrary* userLibrary,
    PluginManager* /*pluginManager*/) {
    const QString trimmedPath = trackPath.trimmed();
    const QString cleanT = cleanSearchTitle(title);
    const QString cleanA = cleanPrimaryArtist(artist);
    if (trimmedPath.isEmpty() || cleanT.isEmpty()) {
        return;
    }

    const AppSettings settings;
    const bool wantLyrics = settings.onlineAutoFetchLyrics() && settings.onlineSourceLrclib() &&
                            !hasLocalLyrics && lyricsModel != nullptr &&
                            !m_autoFetchedLyricsKeys.contains(trimmedPath);
    const bool wantCover = settings.onlineAutoFetchCover() && settings.onlineSourceItunes() &&
                           !hasLocalCover && !m_autoFetchedCoverKeys.contains(trimmedPath);
    if (!wantLyrics && !wantCover) {
        return;
    }

    applyProxy();

    if (wantLyrics) {
        m_autoFetchedLyricsKeys.insert(trimmedPath);
        QUrl url(m_lrclibBase + QStringLiteral("/api/get"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("track_name"), cleanT);
        if (!cleanA.isEmpty()) {
            q.addQueryItem(QStringLiteral("artist_name"), cleanA);
        }
        if (!album.trimmed().isEmpty()) {
            q.addQueryItem(QStringLiteral("album_name"), album.trimmed());
        }
        if (durationSec > 5.0) {
            q.addQueryItem(QStringLiteral("duration"), QString::number(std::lround(durationSec)));
        }
        url.setQuery(q);
        const QPointer<LyricsModel> lyricsPtr(lyricsModel);
        QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
        connect(reply, &QNetworkReply::finished, this, [reply, trimmedPath, lyricsPtr] {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
            const QByteArray payload = reply->readAll();
            reply->deleteLater();
            if (!ok || !lyricsPtr || lyricsPtr->trackPath() != trimmedPath || lyricsPtr->hasLyrics()) {
                return;
            }
            const QJsonObject obj = QJsonDocument::fromJson(payload).object();
            const QString synced = obj.value(QStringLiteral("syncedLyrics")).toString().trimmed();
            const QString plain = obj.value(QStringLiteral("plainLyrics")).toString().trimmed();
            const QString best = !synced.isEmpty() ? synced : plain;
            if (!best.isEmpty()) {
                (void)lyricsPtr->saveAndBindLyricsText(best);
            }
        });
    }

    if (wantCover) {
        m_autoFetchedCoverKeys.insert(trimmedPath);
        QUrl url(m_itunesBase + QStringLiteral("/search"));
        QUrlQuery q;
        const QString term = !cleanA.isEmpty() ? (cleanT + QLatin1Char(' ') + cleanA) : cleanT;
        q.addQueryItem(QStringLiteral("term"), term);
        q.addQueryItem(QStringLiteral("media"), QStringLiteral("music"));
        q.addQueryItem(QStringLiteral("entity"), QStringLiteral("song"));
        q.addQueryItem(QStringLiteral("limit"), QStringLiteral("3"));
        url.setQuery(q);

        const QPointer<LibraryModel> libPtr(libraryModel);
        const QPointer<PlaybackController> playPtr(playbackController);
        const QPointer<UserLibrary> userPtr(userLibrary);
        const QString normT = normalizeCompare(cleanT);
        const QString normA = normalizeCompare(cleanA);

        QNetworkReply* reply = m_nam->get(makeJsonRequest(url));
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, trimmedPath, normT, normA, libPtr, playPtr, userPtr] {
                    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                    const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
                    const QByteArray payload = reply->readAll();
                    reply->deleteLater();
                    if (!ok) {
                        return;
                    }
                    const QJsonArray rows =
                        QJsonDocument::fromJson(payload).object().value(QStringLiteral("results")).toArray();
                    for (const QJsonValue& v : rows) {
                        const QJsonObject obj = v.toObject();
                        const QString rt = normalizeCompare(
                            cleanSearchTitle(obj.value(QStringLiteral("trackName")).toString()));
                        const QString ra = normalizeCompare(
                            cleanPrimaryArtist(obj.value(QStringLiteral("artistName")).toString()));
                        const bool titleOk = !normT.isEmpty() && (rt == normT || rt.contains(normT));
                        const bool artistOk = normA.isEmpty() || ra == normA || ra.contains(normA);
                        const QString cover =
                            upgradeItunesArtworkUrl(obj.value(QStringLiteral("artworkUrl100")).toString());
                        if (titleOk && artistOk && !cover.isEmpty()) {
                            downloadAndApplyCover(trimmedPath, cover, libPtr.data(), playPtr.data(),
                                                  userPtr.data());
                            break;
                        }
                    }
                });
    }
}

} // namespace opus::ui
