// SPDX-License-Identifier: GPL-3.0-or-later
#include "opus/audio/Decoder.h"

#include <gtest/gtest.h>

#include <QtCore/QByteArray>
#include <QtCore/QThread>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

namespace opus::ui {
namespace {

QByteArray buildStereoToneWav(int sampleRate, int frameCount) {
    constexpr std::uint16_t kChannels = 2;
    const auto dataBytes = static_cast<std::uint32_t>(frameCount * kChannels * 2);
    QByteArray out;
    out.reserve(static_cast<qsizetype>(44u + dataBytes));
    auto putU16 = [&out](std::uint16_t v) {
        out.append(static_cast<char>(v & 0xFFu));
        out.append(static_cast<char>((v >> 8) & 0xFFu));
    };
    auto putU32 = [&out](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out.append(static_cast<char>((v >> (i * 8)) & 0xFFu));
        }
    };
    out.append("RIFF", 4);
    putU32(36u + dataBytes);
    out.append("WAVEfmt ", 8);
    putU32(16u);
    putU16(1u);
    putU16(kChannels);
    putU32(static_cast<std::uint32_t>(sampleRate));
    putU32(static_cast<std::uint32_t>(sampleRate * kChannels * 2));
    putU16(static_cast<std::uint16_t>(kChannels * 2));
    putU16(16u);
    out.append("data", 4);
    putU32(dataBytes);
    for (int i = 0; i < frameCount; ++i) {
        const double v = 0.5 * std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<double>(i) / sampleRate);
        const auto s = static_cast<std::int16_t>(std::lround(v * 32767.0));
        putU16(static_cast<std::uint16_t>(s));
        putU16(static_cast<std::uint16_t>(s));
    }
    return out;
}

/// Runs a minimal HTTP audio stream server on its own QThread so FFmpeg can connect synchronously.
class LoopbackRadioServer final : public QThread {
public:
    explicit LoopbackRadioServer(QByteArray wavPayload)
        : m_payload(std::move(wavPayload)) {}

    ~LoopbackRadioServer() override {
        m_stop.store(true);
        quit();
        wait();
    }

    [[nodiscard]] std::uint16_t waitForPort() {
        while (m_port.load() == 0 && isRunning()) {
            QThread::msleep(5);
        }
        return m_port.load();
    }

protected:
    void run() override {
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHost, 0)) {
            return;
        }
        m_port.store(server.serverPort());
        while (!m_stop.load()) {
            if (server.waitForNewConnection(25)) {
                while (QTcpSocket* sock = server.nextPendingConnection()) {
                    if (sock->waitForReadyRead(1000)) {
                        (void)sock->readAll();
                    }
                    const QByteArray header = "HTTP/1.1 200 OK\r\n"
                                              "Content-Type: audio/wav\r\n"
                                              "icy-name: Opus Test FM\r\n"
                                              "Content-Length: " +
                                              QByteArray::number(m_payload.size()) +
                                              "\r\nConnection: close\r\n\r\n";
                    sock->write(header);
                    sock->write(m_payload);
                    sock->flush();
                    sock->waitForBytesWritten(2000);
                    sock->disconnectFromHost();
                    delete sock;
                }
            }
        }
    }

private:
    QByteArray m_payload;
    std::atomic<std::uint16_t> m_port{0};
    std::atomic_bool m_stop{false};
};

TEST(RadioStreamTest, DecodesLiveHttpAudioStreamAndReadsIcyNameHeader) {
    EXPECT_TRUE(audio::Decoder::isStreamUrl("http://example.com/live.mp3"));
    EXPECT_TRUE(audio::Decoder::isStreamUrl("HTTPS://radio.local/stream"));
    EXPECT_FALSE(audio::Decoder::isStreamUrl("file:///C:/music.flac"));
    EXPECT_FALSE(audio::Decoder::isStreamUrl("C:/music.flac"));

    LoopbackRadioServer server(buildStereoToneWav(44100, 11025));
    server.start();
    const std::uint16_t port = server.waitForPort();
    ASSERT_NE(port, 0);

    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/live.wav";
    auto opened = audio::Decoder::openUrl(url);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;

    audio::Decoder& decoder = **opened;
    EXPECT_TRUE(decoder.isLiveStream());
    EXPECT_EQ(decoder.format().sampleRate, 44100);
    EXPECT_EQ(decoder.format().channels, 2);
    EXPECT_EQ(decoder.streamTitle(), "Opus Test FM");

    std::vector<double> pcm(2048 * 2, 0.0);
    const auto frames = decoder.read(pcm);
    ASSERT_TRUE(frames.has_value()) << frames.error().message;
    EXPECT_GT(*frames, 0u);

    double peak = 0.0;
    for (std::size_t i = 0; i < (*frames) * 2; ++i) {
        peak = std::max(peak, std::abs(pcm[i]));
    }
    EXPECT_GT(peak, 0.4);
    EXPECT_LT(peak, 0.6);
}

TEST(RadioStreamTest, RejectsNonHttpSchemes) {
    const auto bad = audio::Decoder::openUrl("ftp://127.0.0.1/stream.mp3");
    EXPECT_FALSE(bad.has_value());
}

} // namespace
} // namespace opus::ui
