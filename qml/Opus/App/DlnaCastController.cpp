// SPDX-License-Identifier: GPL-3.0-or-later
#include "DlnaCastController.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtCore/QUuid>
#include <QtCore/QXmlStreamReader>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkInterface>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>
#include <QtNetwork/QUdpSocket>

#include <algorithm>
#include <functional>

namespace opus::ui {

namespace {

constexpr int kDiscoverWindowMs = 3000;
constexpr int kSoapTimeoutMs = 8000;
constexpr char kAvTransportService[] = "urn:schemas-upnp-org:service:AVTransport:1";

QString xmlEscape(QString s) {
    s.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    s.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    s.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    s.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    s.replace(QLatin1Char('\''), QStringLiteral("&apos;"));
    return s;
}

QString pickLanIpv4ForTarget(const QString& targetHost) {
    const QHostAddress targetAddr(targetHost);
    if (!targetAddr.isNull() && targetAddr.isLoopback()) {
        return QStringLiteral("127.0.0.1");
    }
    QString firstLan;
    const quint32 targetIp =
        targetAddr.protocol() == QAbstractSocket::IPv4Protocol ? targetAddr.toIPv4Address() : 0u;
    for (const QNetworkInterface& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry& entry : iface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol || ip.isLoopback()) {
                continue;
            }
            if (firstLan.isEmpty()) {
                firstLan = ip.toString();
            }
            if (targetIp != 0u && entry.netmask().protocol() == QAbstractSocket::IPv4Protocol) {
                const quint32 mask = entry.netmask().toIPv4Address();
                if ((ip.toIPv4Address() & mask) == (targetIp & mask)) {
                    return ip.toString();
                }
            }
        }
    }
    return firstLan.isEmpty() ? QStringLiteral("127.0.0.1") : firstLan;
}

} // namespace

DlnaCastController::DlnaCastController(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this)) {
    m_discoverTimer.setSingleShot(true);
    m_discoverTimer.setInterval(kDiscoverWindowMs);
    connect(&m_discoverTimer, &QTimer::timeout, this, &DlnaCastController::finishDiscovery);
}

DlnaCastController::~DlnaCastController() {
    finishDiscovery();
    stopMediaServer();
}

QVariantList DlnaCastController::devices() const {
    QVariantList out;
    out.reserve(static_cast<qsizetype>(m_devices.size()));
    for (const Device& d : m_devices) {
        out.append(QVariantMap{{QStringLiteral("id"), d.id},
                               {QStringLiteral("name"), d.name},
                               {QStringLiteral("model"), d.model},
                               {QStringLiteral("controlUrl"), d.controlUrl},
                               {QStringLiteral("host"), d.host}});
    }
    return out;
}

void DlnaCastController::setError(const QString& error) {
    if (m_error == error) {
        return;
    }
    m_error = error;
    emit errorChanged();
}

QString DlnaCastController::parseSsdpLocation(const QByteArray& datagram, QString* usnOut) {
    const QList<QByteArray> lines = datagram.split('\n');
    QString location;
    for (QByteArray line : lines) {
        line = line.trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        const QByteArray key = line.left(colon).trimmed().toLower();
        const QString val = QString::fromUtf8(line.mid(colon + 1).trimmed());
        if (key == "location") {
            location = val;
        } else if (key == "usn" && usnOut != nullptr) {
            *usnOut = val;
        }
    }
    return location;
}

DlnaCastController::Device DlnaCastController::parseDeviceDescriptionXml(const QByteArray& xml,
                                                                         const QString& locationUrl,
                                                                         const QString& usn) {
    QXmlStreamReader reader(xml);
    Device dev;
    const QUrl base(locationUrl);
    dev.host = base.host();
    dev.id = usn.isEmpty() ? locationUrl : usn;

    bool inService = false;
    QString serviceType;
    QString controlUrl;

    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const QString tag = reader.name().toString().toLower();
            if (tag == QLatin1String("friendlyname") && dev.name.isEmpty()) {
                dev.name = reader.readElementText().trimmed();
            } else if (tag == QLatin1String("modelname") && dev.model.isEmpty()) {
                dev.model = reader.readElementText().trimmed();
            } else if (tag == QLatin1String("udn") && usn.isEmpty()) {
                const QString udn = reader.readElementText().trimmed();
                if (!udn.isEmpty()) {
                    dev.id = udn;
                }
            } else if (tag == QLatin1String("service")) {
                inService = true;
                serviceType.clear();
                controlUrl.clear();
            } else if (inService && tag == QLatin1String("servicetype")) {
                serviceType = reader.readElementText().trimmed();
            } else if (inService && tag == QLatin1String("controlurl")) {
                controlUrl = reader.readElementText().trimmed();
            }
        } else if (reader.isEndElement()) {
            if (reader.name().toString().toLower() == QLatin1String("service") && inService) {
                inService = false;
                if (serviceType.contains(QLatin1String("AVTransport"), Qt::CaseInsensitive) &&
                    !controlUrl.isEmpty() && dev.controlUrl.isEmpty()) {
                    dev.controlUrl = base.resolved(QUrl(controlUrl)).toString();
                }
            }
        }
    }
    if (dev.name.isEmpty()) {
        dev.name = dev.host.isEmpty() ? locationUrl : dev.host;
    }
    return dev;
}

QString DlnaCastController::mimeTypeForFile(const QString& path) {
    const QString lower = path.toLower();
    if (lower.endsWith(QLatin1String(".flac"))) {
        return QStringLiteral("audio/flac");
    }
    if (lower.endsWith(QLatin1String(".mp3"))) {
        return QStringLiteral("audio/mpeg");
    }
    if (lower.endsWith(QLatin1String(".wav"))) {
        return QStringLiteral("audio/wav");
    }
    if (lower.endsWith(QLatin1String(".ogg")) || lower.endsWith(QLatin1String(".opus"))) {
        return QStringLiteral("audio/ogg");
    }
    if (lower.endsWith(QLatin1String(".m4a")) || lower.endsWith(QLatin1String(".aac"))) {
        return QStringLiteral("audio/mp4");
    }
    if (lower.endsWith(QLatin1String(".aiff")) || lower.endsWith(QLatin1String(".aif"))) {
        return QStringLiteral("audio/aiff");
    }
    return QStringLiteral("application/octet-stream");
}

QByteArray DlnaCastController::buildSoapEnvelope(const QString& action, const QString& innerXml) {
    const QString xml = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                                       "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                                       "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
                                       "<s:Body>"
                                       "<u:%1 xmlns:u=\"%2\">%3</u:%1>"
                                       "</s:Body>"
                                       "</s:Envelope>")
                            .arg(action, QString::fromLatin1(kAvTransportService), innerXml);
    return xml.toUtf8();
}

QString DlnaCastController::buildDidlLiteMetadata(const QString& title, const QString& artist,
                                                  const QString& mimeType, const QString& mediaUrl) {
    const QString safeTitle = xmlEscape(title.isEmpty() ? QStringLiteral("Opus Audio") : title);
    const QString safeArtist = xmlEscape(artist);
    const QString safeUrl = xmlEscape(mediaUrl);
    const QString proto = QStringLiteral("http-get:*:%1:*").arg(mimeType);
    return QStringLiteral("<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
                          "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
                          "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
                          "<item id=\"1\" parentID=\"0\" restricted=\"1\">"
                          "<dc:title>%1</dc:title>"
                          "<upnp:artist>%2</upnp:artist>"
                          "<upnp:class>object.item.audioItem.musicTrack</upnp:class>"
                          "<res protocolInfo=\"%3\">%4</res>"
                          "</item>"
                          "</DIDL-Lite>")
        .arg(safeTitle, safeArtist, proto, safeUrl);
}

void DlnaCastController::discoverDevices() {
    finishDiscovery();
    setError({});
    m_seenLocations.clear();
    m_devices.clear();
    emit devicesChanged();

    auto* sock = new QUdpSocket(this);
    if (!sock->bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress)) {
        setError(QStringLiteral("Cannot open UDP socket for SSDP discovery."));
        sock->deleteLater();
        return;
    }
    m_ssdpSocket = sock;
    m_scanning = true;
    emit scanningChanged();

    connect(sock, &QUdpSocket::readyRead, this, [this, sock] {
        while (sock->hasPendingDatagrams()) {
            QByteArray datagram;
            datagram.resize(static_cast<qsizetype>(sock->pendingDatagramSize()));
            sock->readDatagram(datagram.data(), datagram.size());
            QString usn;
            const QString location = parseSsdpLocation(datagram, &usn);
            if (!location.isEmpty() && !m_seenLocations.contains(location)) {
                m_seenLocations.insert(location);
                fetchDeviceDescription(location, usn);
            }
        }
    });

    const QByteArray msearch = "M-SEARCH * HTTP/1.1\r\n"
                               "HOST: 239.255.255.250:1900\r\n"
                               "MAN: \"ssdp:discover\"\r\n"
                               "MX: 2\r\n"
                               "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n";
    sock->writeDatagram(msearch, QHostAddress(QStringLiteral("239.255.255.250")), 1900);
    m_discoverTimer.start();
}

void DlnaCastController::finishDiscovery() {
    m_discoverTimer.stop();
    if (m_ssdpSocket) {
        m_ssdpSocket->close();
        m_ssdpSocket->deleteLater();
        m_ssdpSocket = nullptr;
    }
    if (m_scanning) {
        m_scanning = false;
        emit scanningChanged();
    }
}

void DlnaCastController::fetchDeviceDescription(const QString& locationUrl, const QString& usn) {
    QNetworkRequest req{QUrl(locationUrl)};
    req.setTransferTimeout(kSoapTimeoutMs);
    QNetworkReply* reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, locationUrl, usn] {
        const auto err = reply->error();
        const QByteArray xml = reply->readAll();
        reply->deleteLater();
        if (err != QNetworkReply::NoError || xml.isEmpty()) {
            return;
        }
        Device dev = parseDeviceDescriptionXml(xml, locationUrl, usn);
        if (dev.controlUrl.isEmpty()) {
            return;
        }
        const bool exists = std::any_of(m_devices.begin(), m_devices.end(),
                                        [&](const Device& d) { return d.controlUrl == dev.controlUrl; });
        if (!exists) {
            m_devices.push_back(std::move(dev));
            emit devicesChanged();
        }
    });
}

void DlnaCastController::addDeviceForTests(const QString& id, const QString& name, const QString& model,
                                           const QString& controlUrl, const QString& host) {
    m_devices.push_back({id, name, model, controlUrl, host});
    emit devicesChanged();
}

const DlnaCastController::Device* DlnaCastController::findDevice(const QString& id) const {
    for (const Device& d : m_devices) {
        if (d.id == id) {
            return &d;
        }
    }
    return nullptr;
}

bool DlnaCastController::startMediaServer(const QString& localFilePath, const QString& targetHost) {
    if (!QFileInfo::exists(localFilePath)) {
        setError(QStringLiteral("Audio file does not exist on disk."));
        return false;
    }
    if (!m_mediaServer) {
        auto* srv = new QTcpServer(this);
        if (!srv->listen(QHostAddress::AnyIPv4, 0)) {
            setError(QStringLiteral("Cannot start LAN audio streamer for DLNA."));
            srv->deleteLater();
            return false;
        }
        connect(srv, &QTcpServer::newConnection, this, &DlnaCastController::handleMediaConnection);
        m_mediaServer = srv;
    }
    m_servedFilePath = localFilePath;
    m_servedToken = QUuid::createUuid().toString(QUuid::Id128);
    m_servedMime = mimeTypeForFile(localFilePath);

    const QFileInfo fi(localFilePath);
    const QString suffix = fi.suffix().isEmpty() ? QStringLiteral("audio") : fi.suffix().toLower();
    const QString lanIp = pickLanIpv4ForTarget(targetHost);
    m_servedUrl = QStringLiteral("http://%1:%2/cast/%3/track.%4")
                      .arg(lanIp)
                      .arg(m_mediaServer->serverPort())
                      .arg(m_servedToken, suffix);
    return true;
}

void DlnaCastController::stopMediaServer() {
    if (m_mediaServer) {
        m_mediaServer->close();
        m_mediaServer->deleteLater();
        m_mediaServer = nullptr;
    }
    m_servedFilePath.clear();
    m_servedToken.clear();
    m_servedMime.clear();
    m_servedUrl.clear();
}

void DlnaCastController::handleMediaConnection() {
    while (m_mediaServer && m_mediaServer->hasPendingConnections()) {
        QTcpSocket* sock = m_mediaServer->nextPendingConnection();
        connect(sock, &QTcpSocket::readyRead, sock, [this, sock] {
            const QByteArray raw = sock->readAll();
            const qsizetype firstEol = raw.indexOf("\r\n");
            const QByteArray reqLine = firstEol >= 0 ? raw.left(firstEol) : raw;
            const QList<QByteArray> parts = reqLine.split(' ');
            if (parts.size() < 2) {
                sock->disconnectFromHost();
                return;
            }
            const QByteArray method = parts[0].toUpper();
            const QByteArray path = parts[1];
            const QByteArray expectedPrefix = ("/cast/" + m_servedToken + "/").toUtf8();
            if ((method != "GET" && method != "HEAD") || !path.startsWith(expectedPrefix) ||
                m_servedFilePath.isEmpty()) {
                sock->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                sock->flush();
                sock->disconnectFromHost();
                return;
            }

            QFile file(m_servedFilePath);
            if (!file.open(QIODevice::ReadOnly)) {
                sock->write(
                    "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                sock->flush();
                sock->disconnectFromHost();
                return;
            }
            const qint64 totalSize = file.size();
            qint64 start = 0;
            qint64 end = totalSize > 0 ? totalSize - 1 : 0;
            bool isPartial = false;

            const QRegularExpression rangeRe(QStringLiteral(R"(Range:\s*bytes=(\d*)-(\d*))"),
                                             QRegularExpression::CaseInsensitiveOption);
            const auto match = rangeRe.match(QString::fromLatin1(raw));
            if (match.hasMatch() && totalSize > 0) {
                const QString s1 = match.captured(1);
                const QString s2 = match.captured(2);
                if (!s1.isEmpty()) {
                    start = std::clamp<qint64>(s1.toLongLong(), 0, totalSize - 1);
                    if (!s2.isEmpty()) {
                        end = std::clamp<qint64>(s2.toLongLong(), start, totalSize - 1);
                    }
                    isPartial = true;
                }
            }

            const qint64 contentLen = totalSize > 0 ? (end - start + 1) : 0;
            QByteArray header;
            if (isPartial) {
                header = "HTTP/1.1 206 Partial Content\r\n"
                         "Content-Range: bytes " +
                         QByteArray::number(start) + "-" + QByteArray::number(end) + "/" +
                         QByteArray::number(totalSize) + "\r\n";
            } else {
                header = "HTTP/1.1 200 OK\r\n";
            }
            header += "Content-Type: " + m_servedMime.toLatin1() + "\r\n" +
                      "Accept-Ranges: bytes\r\n"
                      "transferMode.dlna.org: Streaming\r\n"
                      "Content-Length: " +
                      QByteArray::number(contentLen) + "\r\nConnection: close\r\n\r\n";
            sock->write(header);

            if (method == "GET" && contentLen > 0) {
                file.seek(start);
                qint64 remaining = contentLen;
                constexpr qint64 kChunk = 65536;
                while (remaining > 0 && sock->state() == QAbstractSocket::ConnectedState) {
                    const QByteArray chunk = file.read(std::min(remaining, kChunk));
                    if (chunk.isEmpty()) {
                        break;
                    }
                    sock->write(chunk);
                    remaining -= chunk.size();
                }
            }
            sock->flush();
            sock->disconnectFromHost();
        });
        connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
    }
}

void DlnaCastController::sendSoapAction(const QString& controlUrl, const QString& action,
                                        const QString& innerXml,
                                        const std::function<void(bool, const QString&)>& onDone) {
    QNetworkRequest req{QUrl(controlUrl)};
    req.setTransferTimeout(kSoapTimeoutMs);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/xml; charset=\"utf-8\""));
    req.setRawHeader(
        "SOAPACTION",
        QStringLiteral("\"%1#%2\"").arg(QString::fromLatin1(kAvTransportService), action).toUtf8());
    QNetworkReply* reply = m_nam->post(req, buildSoapEnvelope(action, innerXml));
    connect(reply, &QNetworkReply::finished, this, [reply, onDone] {
        const bool ok = reply->error() == QNetworkReply::NoError;
        const QString err = ok ? QString() : reply->errorString();
        reply->deleteLater();
        if (onDone) {
            onDone(ok, err);
        }
    });
}

void DlnaCastController::castTrack(const QString& deviceId, const QString& pathOrUrl, const QString& title,
                                   const QString& artist) {
    const Device* dev = findDevice(deviceId);
    if (dev == nullptr || pathOrUrl.trimmed().isEmpty()) {
        setError(QStringLiteral("Select a DLNA device and a track first."));
        return;
    }
    setError({});

    QString mediaUrl = pathOrUrl.trimmed();
    QString mime = mimeTypeForFile(mediaUrl);
    if (!mediaUrl.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) &&
        !mediaUrl.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        if (!startMediaServer(mediaUrl, dev->host)) {
            return;
        }
        mediaUrl = m_servedUrl;
        mime = m_servedMime;
    }

    const QString devId = dev->id;
    const QString devName = dev->name;
    const QString controlUrl = dev->controlUrl;
    const QString didl = buildDidlLiteMetadata(title, artist, mime, mediaUrl);
    const QString setUriBody = QStringLiteral("<InstanceID>0</InstanceID>"
                                              "<CurrentURI>%1</CurrentURI>"
                                              "<CurrentURIMetaData>%2</CurrentURIMetaData>")
                                   .arg(xmlEscape(mediaUrl), xmlEscape(didl));

    sendSoapAction(controlUrl, QStringLiteral("SetAVTransportURI"), setUriBody,
                   [this, devId, devName, controlUrl, title](bool ok, const QString& err) {
                       if (!ok) {
                           setError(QStringLiteral("DLNA SetAVTransportURI failed: ") + err);
                           return;
                       }
                       const QString playBody = QStringLiteral("<InstanceID>0</InstanceID><Speed>1</Speed>");
                       sendSoapAction(
                           controlUrl, QStringLiteral("Play"), playBody,
                           [this, devId, devName, controlUrl, title](bool playOk, const QString& playErr) {
                               if (!playOk) {
                                   setError(QStringLiteral("DLNA Play failed: ") + playErr);
                                   return;
                               }
                               m_casting = true;
                               m_paused = false;
                               m_activeDeviceId = devId;
                               m_activeDeviceName = devName;
                               m_activeControlUrl = controlUrl;
                               m_statusMessage = QStringLiteral("Casting \"%1\" to %2").arg(title, devName);
                               emit castStateChanged();
                           });
                   });
}

void DlnaCastController::pauseCast() {
    if (!m_casting || m_activeControlUrl.isEmpty()) {
        return;
    }
    sendSoapAction(m_activeControlUrl, QStringLiteral("Pause"), QStringLiteral("<InstanceID>0</InstanceID>"),
                   [this](bool ok, const QString& err) {
                       if (!ok) {
                           setError(err);
                           return;
                       }
                       m_paused = true;
                       emit castStateChanged();
                   });
}

void DlnaCastController::resumeCast() {
    if (!m_casting || m_activeControlUrl.isEmpty()) {
        return;
    }
    sendSoapAction(m_activeControlUrl, QStringLiteral("Play"),
                   QStringLiteral("<InstanceID>0</InstanceID><Speed>1</Speed>"),
                   [this](bool ok, const QString& err) {
                       if (!ok) {
                           setError(err);
                           return;
                       }
                       m_paused = false;
                       emit castStateChanged();
                   });
}

void DlnaCastController::stopCast() {
    const QString controlUrl = m_activeControlUrl;
    m_casting = false;
    m_paused = false;
    m_activeDeviceId.clear();
    m_activeDeviceName.clear();
    m_activeControlUrl.clear();
    m_statusMessage.clear();
    stopMediaServer();
    emit castStateChanged();

    if (!controlUrl.isEmpty()) {
        sendSoapAction(controlUrl, QStringLiteral("Stop"), QStringLiteral("<InstanceID>0</InstanceID>"),
                       nullptr);
    }
}

} // namespace opus::ui
