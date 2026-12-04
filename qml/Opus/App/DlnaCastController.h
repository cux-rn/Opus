// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QTcpServer;
class QUdpSocket;

namespace opus::ui {

/// Discovers LAN DLNA / UPnP MediaRenderer devices on demand via SSDP M-SEARCH, streams the
/// active local track over an ephemeral token-protected HTTP Range server, and controls remote
/// playback via UPnP AVTransport:1 SOAP actions (SetAVTransportURI / Play / Pause / Stop).
/// Strictly opt-in: zero open sockets or background traffic until the user scans or casts.
/// [thread: ui]
class DlnaCastController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(bool casting READ casting NOTIFY castStateChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY castStateChanged)
    Q_PROPERTY(QString activeDeviceId READ activeDeviceId NOTIFY castStateChanged)
    Q_PROPERTY(QString activeDeviceName READ activeDeviceName NOTIFY castStateChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY castStateChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    /// Discovered renderers: { id, name, model, controlUrl, host }.
    Q_PROPERTY(QVariantList devices READ devices NOTIFY devicesChanged)

public:
    struct Device {
        QString id;
        QString name;
        QString model;
        QString controlUrl;
        QString host;
    };

    explicit DlnaCastController(QObject* parent = nullptr);
    ~DlnaCastController() override;

    [[nodiscard]] bool scanning() const { return m_scanning; }
    [[nodiscard]] bool casting() const { return m_casting; }
    [[nodiscard]] bool paused() const { return m_paused; }
    [[nodiscard]] QString activeDeviceId() const { return m_activeDeviceId; }
    [[nodiscard]] QString activeDeviceName() const { return m_activeDeviceName; }
    [[nodiscard]] QString statusMessage() const { return m_statusMessage; }
    [[nodiscard]] QString error() const { return m_error; }
    [[nodiscard]] QVariantList devices() const;

    /// Broadcasts a 3-second SSDP M-SEARCH for UPnP MediaRenderer:1 devices on the LAN.
    Q_INVOKABLE void discoverDevices();
    /// Registers a renderer directly (useful for manual IP or unit tests).
    Q_INVOKABLE void addDeviceForTests(const QString& id, const QString& name, const QString& model,
                                       const QString& controlUrl, const QString& host);
    /// Casts a local audio file or HTTP(S) stream URL to `deviceId` and starts playback.
    Q_INVOKABLE void castTrack(const QString& deviceId, const QString& pathOrUrl, const QString& title,
                               const QString& artist);
    Q_INVOKABLE void pauseCast();
    Q_INVOKABLE void resumeCast();
    Q_INVOKABLE void stopCast();

    /// Pure protocol helpers exposed for deterministic unit testing.
    [[nodiscard]] static QString parseSsdpLocation(const QByteArray& datagram, QString* usnOut = nullptr);
    [[nodiscard]] static Device parseDeviceDescriptionXml(const QByteArray& xml, const QString& locationUrl,
                                                          const QString& usn = {});
    [[nodiscard]] static QString mimeTypeForFile(const QString& path);
    [[nodiscard]] static QByteArray buildSoapEnvelope(const QString& action, const QString& innerXml);
    [[nodiscard]] static QString buildDidlLiteMetadata(const QString& title, const QString& artist,
                                                       const QString& mimeType, const QString& mediaUrl);

    /// Active ephemeral HTTP media URL (for unit test verification of the local file streamer).
    [[nodiscard]] QString activeStreamUrl() const { return m_servedUrl; }

signals:
    void scanningChanged();
    void devicesChanged();
    void castStateChanged();
    void errorChanged();

private:
    void setError(const QString& error);
    void finishDiscovery();
    void fetchDeviceDescription(const QString& locationUrl, const QString& usn);
    bool startMediaServer(const QString& localFilePath, const QString& targetHost);
    void stopMediaServer();
    void handleMediaConnection();
    void sendSoapAction(const QString& controlUrl, const QString& action, const QString& innerXml,
                        const std::function<void(bool, const QString&)>& onDone);
    const Device* findDevice(const QString& id) const;

    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QUdpSocket> m_ssdpSocket;
    QTimer m_discoverTimer;
    QPointer<QTcpServer> m_mediaServer;

    bool m_scanning = false;
    bool m_casting = false;
    bool m_paused = false;
    QString m_activeDeviceId;
    QString m_activeDeviceName;
    QString m_activeControlUrl;
    QString m_statusMessage;
    QString m_error;

    QString m_servedFilePath;
    QString m_servedToken;
    QString m_servedMime;
    QString m_servedUrl;

    QSet<QString> m_seenLocations;
    std::vector<Device> m_devices;
};

} // namespace opus::ui
