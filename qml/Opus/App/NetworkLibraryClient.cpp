// SPDX-License-Identifier: GPL-3.0-or-later
#include "NetworkLibraryClient.h"

#include "AppSettings.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRandomGenerator>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtCore/QXmlStreamReader>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>

namespace opus::ui {

namespace {

constexpr int kRequestTimeoutMs = 15000;

QString trimTrailingSlash(QString url) {
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }
    return url;
}

bool isValidHttpUrl(const QString& url) {
    return url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) ||
           url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);
}

QString generateSalt() {
    static constexpr char kChars[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    QString salt;
    salt.reserve(10);
    auto* rng = QRandomGenerator::global();
    for (int i = 0; i < 10; ++i) {
        salt.append(QLatin1Char(kChars[rng->bounded(static_cast<int>(sizeof(kChars) - 1))]));
    }
    return salt;
}

bool isAudioFileName(const QString& name) {
    const QString lower = name.toLower();
    return lower.endsWith(QLatin1String(".flac")) || lower.endsWith(QLatin1String(".mp3")) ||
           lower.endsWith(QLatin1String(".ogg")) || lower.endsWith(QLatin1String(".opus")) ||
           lower.endsWith(QLatin1String(".wav")) || lower.endsWith(QLatin1String(".m4a")) ||
           lower.endsWith(QLatin1String(".aac")) || lower.endsWith(QLatin1String(".wv")) ||
           lower.endsWith(QLatin1String(".ape")) || lower.endsWith(QLatin1String(".aiff")) ||
           lower.endsWith(QLatin1String(".aif")) || lower.endsWith(QLatin1String(".dsf")) ||
           lower.endsWith(QLatin1String(".dff")) || lower.endsWith(QLatin1String(".wma"));
}

QString stripAudioExtension(const QString& fileName) {
    const qsizetype dot = fileName.lastIndexOf(QLatin1Char('.'));
    return dot > 0 ? fileName.left(dot) : fileName;
}

QString buildSubsonicStreamUrl(const QString& baseUrl, const QString& songId, const QString& username,
                               const QString& salt, const QString& token) {
    QUrl url(trimTrailingSlash(baseUrl) + QStringLiteral("/rest/stream"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("id"), songId);
    if (!username.isEmpty()) {
        q.addQueryItem(QStringLiteral("u"), username);
    }
    if (!token.isEmpty()) {
        q.addQueryItem(QStringLiteral("t"), token);
        q.addQueryItem(QStringLiteral("s"), salt);
    }
    q.addQueryItem(QStringLiteral("v"), QStringLiteral("1.16.1"));
    q.addQueryItem(QStringLiteral("c"), QStringLiteral("Opus"));
    url.setQuery(q);
    return QString::fromLatin1(url.toEncoded());
}

QString buildWebDavAuthUrl(const QUrl& target, const QString& username, const QString& password) {
    QUrl withCreds = target;
    if (!username.isEmpty()) {
        withCreds.setUserName(username);
        if (!password.isEmpty()) {
            withCreds.setPassword(password);
        }
    }
    return QString::fromLatin1(withCreds.toEncoded());
}

} // namespace

NetworkLibraryClient::NetworkLibraryClient(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this)) {}

NetworkLibraryClient::~NetworkLibraryClient() {
    abortInFlight();
}

QString NetworkLibraryClient::subsonicToken(const QString& password, const QString& salt) {
    const QByteArray payload = (password + salt).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Md5).toHex());
}

void NetworkLibraryClient::setBusy(bool busy) {
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged();
}

void NetworkLibraryClient::setError(const QString& error) {
    if (m_error == error) {
        return;
    }
    m_error = error;
    emit errorChanged();
}

void NetworkLibraryClient::abortInFlight() {
    if (m_reply) {
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
}

void NetworkLibraryClient::clear() {
    abortInFlight();
    setBusy(false);
    setError({});
    m_activeServerName.clear();
    m_activeKind.clear();
    m_baseUrl.clear();
    m_username.clear();
    m_secret.clear();
    m_currentPath.clear();
    m_pathStack.clear();
    m_items.clear();
    emit itemsChanged();
}

QVariantList NetworkLibraryClient::parseSubsonicResponse(const QByteArray& json, const QString& baseUrl,
                                                         const QString& username, const QString& salt,
                                                         const QString& token, QString* errorOut) {
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Invalid Subsonic JSON response.");
        }
        return {};
    }
    const QJsonObject root = doc.object().value(QStringLiteral("subsonic-response")).toObject();
    if (root.isEmpty()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Missing subsonic-response payload.");
        }
        return {};
    }
    if (root.value(QStringLiteral("status")).toString() != QLatin1String("ok")) {
        const QJsonObject errObj = root.value(QStringLiteral("error")).toObject();
        if (errorOut != nullptr) {
            const QString msg = errObj.value(QStringLiteral("message")).toString();
            *errorOut = msg.isEmpty() ? QStringLiteral("Subsonic server returned an error.") : msg;
        }
        return {};
    }

    QJsonArray songs;
    if (root.contains(QStringLiteral("searchResult3"))) {
        songs =
            root.value(QStringLiteral("searchResult3")).toObject().value(QStringLiteral("song")).toArray();
    } else if (root.contains(QStringLiteral("randomSongs"))) {
        songs = root.value(QStringLiteral("randomSongs")).toObject().value(QStringLiteral("song")).toArray();
    }

    QVariantList out;
    out.reserve(songs.size());
    for (const QJsonValue& v : songs) {
        const QJsonObject obj = v.toObject();
        const QString id = obj.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const QString title = obj.value(QStringLiteral("title")).toString().trimmed();
        const QString artist = obj.value(QStringLiteral("artist")).toString().trimmed();
        const QString album = obj.value(QStringLiteral("album")).toString().trimmed();
        const double duration = obj.value(QStringLiteral("duration")).toDouble(0.0);
        const QString streamUrl = buildSubsonicStreamUrl(baseUrl, id, username, salt, token);
        out.append(QVariantMap{{QStringLiteral("isDir"), false},
                               {QStringLiteral("title"), title.isEmpty() ? id : title},
                               {QStringLiteral("artist"), artist},
                               {QStringLiteral("album"), album},
                               {QStringLiteral("duration"), duration},
                               {QStringLiteral("streamUrl"), streamUrl},
                               {QStringLiteral("path"), id}});
    }
    return out;
}

QVariantList NetworkLibraryClient::parseJellyfinResponse(const QByteArray& json, const QString& baseUrl,
                                                         const QString& apiKey, QString* errorOut) {
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Invalid Jellyfin/Emby JSON response.");
        }
        return {};
    }
    const QJsonArray items = doc.object().value(QStringLiteral("Items")).toArray();
    const QString cleanBase = trimTrailingSlash(baseUrl);
    QVariantList out;
    out.reserve(items.size());
    for (const QJsonValue& v : items) {
        const QJsonObject obj = v.toObject();
        const QString id = obj.value(QStringLiteral("Id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        const QString title = obj.value(QStringLiteral("Name")).toString().trimmed();
        QString artist;
        const QJsonArray artists = obj.value(QStringLiteral("Artists")).toArray();
        if (!artists.isEmpty()) {
            QStringList names;
            for (const QJsonValue& a : artists) {
                const QString s = a.toString().trimmed();
                if (!s.isEmpty()) {
                    names.append(s);
                }
            }
            artist = names.join(QStringLiteral(", "));
        }
        if (artist.isEmpty()) {
            artist = obj.value(QStringLiteral("AlbumArtist")).toString().trimmed();
        }
        const QString album = obj.value(QStringLiteral("Album")).toString().trimmed();
        const double duration = obj.value(QStringLiteral("RunTimeTicks")).toDouble(0.0) / 10000000.0;

        QUrl streamUrl(cleanBase + QStringLiteral("/Audio/") + id + QStringLiteral("/stream"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("static"), QStringLiteral("true"));
        if (!apiKey.isEmpty()) {
            q.addQueryItem(QStringLiteral("api_key"), apiKey);
        }
        streamUrl.setQuery(q);

        out.append(QVariantMap{{QStringLiteral("isDir"), false},
                               {QStringLiteral("title"), title.isEmpty() ? id : title},
                               {QStringLiteral("artist"), artist},
                               {QStringLiteral("album"), album},
                               {QStringLiteral("duration"), duration},
                               {QStringLiteral("streamUrl"), streamUrl.toString()},
                               {QStringLiteral("path"), id}});
    }
    return out;
}

QVariantList NetworkLibraryClient::parseWebDavPropfind(const QByteArray& xml, const QString& requestUrl,
                                                       const QString& username, const QString& password,
                                                       QString* errorOut) {
    QXmlStreamReader reader(xml);
    const QUrl base(requestUrl);
    QString basePath = base.path();
    while (basePath.endsWith(QLatin1Char('/')) && basePath.size() > 1) {
        basePath.chop(1);
    }

    struct DavItem {
        bool isDir = false;
        QString name;
        QString url;
    };
    std::vector<DavItem> dirs;
    std::vector<DavItem> files;

    bool inResponse = false;
    bool inResourceType = false;
    QString href;
    QString displayName;
    bool isCollection = false;

    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const QString tag = reader.name().toString().toLower();
            if (tag == QLatin1String("response")) {
                inResponse = true;
                href.clear();
                displayName.clear();
                isCollection = false;
            } else if (inResponse && tag == QLatin1String("href")) {
                href = reader.readElementText().trimmed();
            } else if (inResponse && tag == QLatin1String("displayname")) {
                displayName = reader.readElementText().trimmed();
            } else if (inResponse && tag == QLatin1String("resourcetype")) {
                inResourceType = true;
            } else if (inResourceType && tag == QLatin1String("collection")) {
                isCollection = true;
            }
        } else if (reader.isEndElement()) {
            const QString tag = reader.name().toString().toLower();
            if (tag == QLatin1String("resourcetype")) {
                inResourceType = false;
            } else if (tag == QLatin1String("response") && inResponse) {
                inResponse = false;
                if (href.isEmpty()) {
                    continue;
                }
                const QUrl resolved = base.resolved(QUrl(href));
                QString itemPath = resolved.path();
                while (itemPath.endsWith(QLatin1Char('/')) && itemPath.size() > 1) {
                    itemPath.chop(1);
                }
                // Skip the directory itself in PROPFIND Depth: 1 responses.
                if (itemPath == basePath) {
                    continue;
                }
                QString label = displayName;
                if (label.isEmpty()) {
                    const qsizetype slash = itemPath.lastIndexOf(QLatin1Char('/'));
                    label =
                        QUrl::fromPercentEncoding((slash >= 0 ? itemPath.mid(slash + 1) : itemPath).toUtf8());
                }
                if (label.isEmpty()) {
                    continue;
                }
                if (isCollection || href.endsWith(QLatin1Char('/'))) {
                    dirs.push_back({true, label, resolved.toString()});
                } else if (isAudioFileName(label)) {
                    files.push_back({false, stripAudioExtension(label),
                                     buildWebDavAuthUrl(resolved, username, password)});
                }
            }
        }
    }

    if (reader.hasError()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Invalid WebDAV XML response.");
        }
        return {};
    }

    auto byName = [](const DavItem& a, const DavItem& b) {
        return QString::localeAwareCompare(a.name, b.name) < 0;
    };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(files.begin(), files.end(), byName);

    QVariantList out;
    out.reserve(static_cast<qsizetype>(dirs.size() + files.size()));
    for (const DavItem& d : dirs) {
        out.append(QVariantMap{{QStringLiteral("isDir"), true},
                               {QStringLiteral("title"), d.name},
                               {QStringLiteral("artist"), QString()},
                               {QStringLiteral("album"), QString()},
                               {QStringLiteral("duration"), 0.0},
                               {QStringLiteral("streamUrl"), QString()},
                               {QStringLiteral("path"), d.url}});
    }
    for (const DavItem& f : files) {
        out.append(QVariantMap{{QStringLiteral("isDir"), false},
                               {QStringLiteral("title"), f.name},
                               {QStringLiteral("artist"), QString()},
                               {QStringLiteral("album"), QString()},
                               {QStringLiteral("duration"), 0.0},
                               {QStringLiteral("streamUrl"), f.url},
                               {QStringLiteral("path"), f.url}});
    }
    return out;
}

void NetworkLibraryClient::browseServer(const QString& name, const QString& kind, const QString& baseUrl,
                                        const QString& username, const QString& secret,
                                        const QString& searchQuery, const QString& proxyUrl) {
    const QString cleanedBase = trimTrailingSlash(baseUrl);
    if (!isValidHttpUrl(cleanedBase)) {
        setError(QStringLiteral("Server URL must start with http:// or https://."));
        return;
    }

    abortInFlight();
    m_activeServerName = name.trimmed().isEmpty() ? cleanedBase : name.trimmed();
    const QString kLower = kind.trimmed().toLower();
    m_activeKind = (kLower == QLatin1String("jellyfin") || kLower == QLatin1String("webdav"))
                       ? kLower
                       : QStringLiteral("subsonic");
    m_baseUrl = cleanedBase;
    m_username = username.trimmed();
    m_secret = secret;
    m_currentPath = cleanedBase;
    m_pathStack.clear();

    m_nam->setProxy(AppSettings::parseNetworkProxy(proxyUrl));

    if (m_activeKind == QLatin1String("webdav")) {
        sendWebDavPropfind(cleanedBase + QStringLiteral("/"), proxyUrl);
        return;
    }

    setError({});
    setBusy(true);

    if (m_activeKind == QLatin1String("subsonic")) {
        const QString salt = generateSalt();
        const QString token = m_secret.isEmpty() ? QString() : subsonicToken(m_secret, salt);
        const QString qText = searchQuery.trimmed();
        const QString endpoint =
            qText.isEmpty() ? QStringLiteral("/rest/getRandomSongs") : QStringLiteral("/rest/search3");
        QUrl url(cleanedBase + endpoint);
        QUrlQuery q;
        if (qText.isEmpty()) {
            q.addQueryItem(QStringLiteral("size"), QStringLiteral("60"));
        } else {
            q.addQueryItem(QStringLiteral("query"), qText);
            q.addQueryItem(QStringLiteral("songCount"), QStringLiteral("80"));
            q.addQueryItem(QStringLiteral("albumCount"), QStringLiteral("0"));
            q.addQueryItem(QStringLiteral("artistCount"), QStringLiteral("0"));
        }
        if (!m_username.isEmpty()) {
            q.addQueryItem(QStringLiteral("u"), m_username);
        }
        if (!token.isEmpty()) {
            q.addQueryItem(QStringLiteral("t"), token);
            q.addQueryItem(QStringLiteral("s"), salt);
        }
        q.addQueryItem(QStringLiteral("v"), QStringLiteral("1.16.1"));
        q.addQueryItem(QStringLiteral("c"), QStringLiteral("Opus"));
        q.addQueryItem(QStringLiteral("f"), QStringLiteral("json"));
        url.setQuery(q);

        QNetworkRequest req(url);
        req.setTransferTimeout(kRequestTimeoutMs);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("OpusMusicPlayer/1.0"));
        QNetworkReply* reply = m_nam->get(req);
        m_reply = reply;
        connect(reply, &QNetworkReply::finished, this, [this, reply, cleanedBase, salt, token] {
            if (m_reply == reply) {
                m_reply = nullptr;
            }
            const QNetworkReply::NetworkError netErr = reply->error();
            const QString errStr = reply->errorString();
            const QByteArray body = reply->readAll();
            reply->deleteLater();
            setBusy(false);
            if (netErr != QNetworkReply::NoError) {
                if (netErr != QNetworkReply::OperationCanceledError) {
                    setError(errStr);
                }
                return;
            }
            QString parseErr;
            m_items = parseSubsonicResponse(body, cleanedBase, m_username, salt, token, &parseErr);
            if (!parseErr.isEmpty()) {
                setError(parseErr);
            }
            emit itemsChanged();
        });
        return;
    }

    // Jellyfin / Emby
    QUrl url(cleanedBase + QStringLiteral("/Items"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("Recursive"), QStringLiteral("true"));
    q.addQueryItem(QStringLiteral("IncludeItemTypes"), QStringLiteral("Audio"));
    q.addQueryItem(QStringLiteral("Fields"), QStringLiteral("Album,Artists,RunTimeTicks"));
    q.addQueryItem(QStringLiteral("Limit"), QStringLiteral("80"));
    q.addQueryItem(QStringLiteral("SortBy"), QStringLiteral("DateCreated"));
    q.addQueryItem(QStringLiteral("SortOrder"), QStringLiteral("Descending"));
    if (!searchQuery.trimmed().isEmpty()) {
        q.addQueryItem(QStringLiteral("SearchTerm"), searchQuery.trimmed());
    }
    if (!m_secret.isEmpty()) {
        q.addQueryItem(QStringLiteral("api_key"), m_secret);
    }
    url.setQuery(q);

    QNetworkRequest req(url);
    req.setTransferTimeout(kRequestTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("OpusMusicPlayer/1.0"));
    if (!m_secret.isEmpty()) {
        req.setRawHeader("X-Emby-Token", m_secret.toUtf8());
    }
    QNetworkReply* reply = m_nam->get(req);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, cleanedBase] {
        if (m_reply == reply) {
            m_reply = nullptr;
        }
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        setBusy(false);
        if (netErr != QNetworkReply::NoError) {
            if (netErr != QNetworkReply::OperationCanceledError) {
                setError(errStr);
            }
            return;
        }
        QString parseErr;
        m_items = parseJellyfinResponse(body, cleanedBase, m_secret, &parseErr);
        if (!parseErr.isEmpty()) {
            setError(parseErr);
        }
        emit itemsChanged();
    });
}

void NetworkLibraryClient::sendWebDavPropfind(const QString& folderUrl, const QString& proxyUrl) {
    abortInFlight();
    m_nam->setProxy(AppSettings::parseNetworkProxy(proxyUrl));
    setError({});
    setBusy(true);
    m_currentPath = folderUrl;

    QNetworkRequest req{QUrl(folderUrl)};
    req.setTransferTimeout(kRequestTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("OpusMusicPlayer/1.0"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/xml; charset=utf-8"));
    req.setRawHeader("Depth", "1");
    if (!m_username.isEmpty() || !m_secret.isEmpty()) {
        const QByteArray cred = (m_username + QLatin1Char(':') + m_secret).toUtf8().toBase64();
        req.setRawHeader("Authorization", "Basic " + cred);
    }

    auto* body = new QBuffer();
    body->setData(QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                                    "<d:propfind xmlns:d=\"DAV:\">"
                                    "<d:prop><d:displayname/><d:resourcetype/></d:prop>"
                                    "</d:propfind>"));
    body->open(QIODevice::ReadOnly);

    QNetworkReply* reply = m_nam->sendCustomRequest(req, "PROPFIND", body);
    body->setParent(reply);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, folderUrl] {
        if (m_reply == reply) {
            m_reply = nullptr;
        }
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        const QByteArray payload = reply->readAll();
        reply->deleteLater();
        setBusy(false);
        if (netErr != QNetworkReply::NoError) {
            if (netErr != QNetworkReply::OperationCanceledError) {
                setError(errStr);
            }
            return;
        }
        QString parseErr;
        m_items = parseWebDavPropfind(payload, folderUrl, m_username, m_secret, &parseErr);
        if (!parseErr.isEmpty()) {
            setError(parseErr);
        }
        emit itemsChanged();
    });
}

void NetworkLibraryClient::openWebDavFolder(const QString& folderUrl, const QString& proxyUrl) {
    if (m_activeKind != QLatin1String("webdav") || !isValidHttpUrl(folderUrl)) {
        return;
    }
    if (!m_currentPath.isEmpty()) {
        m_pathStack.append(m_currentPath);
    }
    sendWebDavPropfind(folderUrl, proxyUrl);
}

void NetworkLibraryClient::goUp(const QString& proxyUrl) {
    if (m_activeKind != QLatin1String("webdav") || m_pathStack.isEmpty()) {
        return;
    }
    const QString prev = m_pathStack.takeLast();
    sendWebDavPropfind(prev, proxyUrl);
}

} // namespace opus::ui
